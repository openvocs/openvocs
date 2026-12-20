/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 Spacecomms GmbH

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_app_peer.c
        @author         Markus Töpfer
        @date           2026-12-13

        Login of services (peer of ov_app_config), and the log of events at
        another server.

        ------------------------------------------------------------------------
*/
#include "ov_app_internal.h"

/*----------------------------------------------------------------------------*/

/* A connection we log in at. The login is sent again until it succeeds, or
 * the connection is closed: it stayed open without a login otherwise, and the
 * manager took none of our events. */
typedef struct PeerRetry {

    ov_app *app;
    int socket;
    uint32_t timer;
    uint64_t delay_usec;

} PeerRetry;

/*
 *      ------------------------------------------------------------------------
 *
 *      LOGIN AT A MANAGER (event loop)
 *
 *      ------------------------------------------------------------------------
 */

static void *retry_free(void *data) {

    PeerRetry *self = data;
    if (!self) return NULL;

    ov_event_loop *loop = self->app->config.loop;

    if (OV_TIMER_INVALID != self->timer)
        loop->timer.unset(loop, self->timer, NULL);

    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool login_send(ov_app *self, int socket) {

    ov_value *msg = ov_peer_login_message(self->config.peer.login_path);

    if (!msg) {
        ov_log_error("%s: no password in %s, not logged in", self->config.name,
                     self->config.peer.login_path);
        return false;
    }

    bool sent = ov_app_send(self, socket, msg);

    if (!sent)
        ov_log_error("%s: login at %i not sent", self->config.name, socket);

    ov_peer_login_message_free(msg);
    return sent;
}

/*----------------------------------------------------------------------------*/

static bool cb_retry(uint32_t id, void *userdata);

static void retry_later(PeerRetry *self) {

    if (OV_TIMER_INVALID != self->timer) return;

    ov_app *app = self->app;
    ov_event_loop *loop = app->config.loop;

    self->timer = loop->timer.set(loop, self->delay_usec, self, cb_retry);

    if (OV_TIMER_INVALID == self->timer)
        ov_log_error("%s: login at %i not tried again", app->config.name,
                     self->socket);

    self->delay_usec = (self->delay_usec > app->peer.max_usec / 2)
                           ? app->peer.max_usec
                           : 2 * self->delay_usec;
}

/*----------------------------------------------------------------------------*/

static bool cb_retry(uint32_t id, void *userdata) {

    UNUSED(id);

    PeerRetry *self = userdata;

    self->timer = OV_TIMER_INVALID;
    if (!login_send(self->app, self->socket)) retry_later(self);

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_app_i_peer_connected(ov_app *self, int socket) {

    void *key = (void *)(intptr_t)socket;

    if (!self->peer.retries) return;

    PeerRetry *retry = calloc(1, sizeof(PeerRetry));

    if (retry) {

        *retry = (PeerRetry){.app = self,
                             .socket = socket,
                             .timer = OV_TIMER_INVALID,
                             .delay_usec = self->peer.first_usec};

        if (!ov_dict_set(self->peer.retries, key, retry, NULL))
            retry = retry_free(retry);
    }

    if (!login_send(self, socket) && retry) retry_later(retry);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LOGIN OF A SERVICE
 *
 *      ------------------------------------------------------------------------
 */

static void set_logged_in(ov_app *self, int socket) {

    uint64_t id = ov_app_i_connection_id(self, socket);

    if (!lock(&self->connections.lock)) return;

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);

    // (not the connection which got the socket meanwhile)
    if (conn && (conn->id == id)) conn->peer = true;

    unlock(&self->connections.lock);

    // the io closes the connection once it is idle otherwise
    ov_app_i_io_authenticated(self, socket, id, true);
}

/*----------------------------------------------------------------------------*/

static void cb_login_request(ov_app *self, int socket, const ov_value *input) {

    // a manager which asks us
    if (!self->peer.check) return;

    uint64_t code = ov_peer_login_check(self->peer.check, socket, input);

    if (0 == code) set_logged_in(self, socket);

    // without the password
    ov_value *request = ov_auth_sanitize_request(input);
    ov_value *out =
        code ? ov_value_api_create_error_response(
                   request, code,
                   (OV_ERROR_CODE_AUTH == code)
                       ? OV_ERROR_DESC_AUTH
                       : OV_ERROR_DESC_PROCESSING_ERROR)
             : ov_value_api_create_success_response(request);

    if (code)
        ov_log_error("%s: login at socket %i refused", self->config.name,
                     socket);

    if (!ov_app_send(self, socket, out))
        ov_log_error("%s: login at socket %i not answered", self->config.name,
                     socket);

    ov_value_free(out);
    ov_value_free(request);
}

/*----------------------------------------------------------------------------*/

static void cb_login(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    UNUSED(name);

    ov_app *self = ov_app_cast(userdata);
    if (!self) return;

    uint64_t code = ov_value_api_get_error_code(input);

    if (!ov_value_api_get_response(input) && (0 == code)) {
        cb_login_request(self, socket, input);
        return;
    }

    /* The answer of a manager. One who answers a login nobody sent gets no
     * password: there is no PeerRetry for it. */
    PeerRetry *retry =
        self->peer.retries
            ? ov_dict_get(self->peer.retries, (void *)(intptr_t)socket)
            : NULL;

    if (!retry) return;

    if (0 == code) {
        ov_dict_del(self->peer.retries, (void *)(intptr_t)socket);
        return;
    }

    ov_log_error("%s: login at %i refused, trying again", self->config.name,
                 socket);
    retry_later(retry);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_app_i_peer_init(ov_app *self) {

    const char *password = self->config.peer.password_path;
    const char *login = self->config.peer.login_path;

    self->peer.first_usec = PEER_RETRY_FIRST_USEC;
    self->peer.max_usec = PEER_RETRY_MAX_USEC;

    if (password[0]) {

        ov_peer_login_check_file(password);

        self->peer.check = ov_peer_login_create(password, self->config.name);
        if (!self->peer.check) return false;
    }

    if (login[0]) {

        ov_peer_login_check_file(login);

        ov_dict_config config = ov_dict_intptr_key_config(255);
        config.value.data_function.free = retry_free;

        self->peer.retries = ov_dict_create(config);
        if (!self->peer.retries) return false;
    }

    return (!password[0] && !login[0]) ||
           ov_app_register_public(self, OV_PEER_LOGIN_EVENT, self, cb_login);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_peer_free(ov_app *self) {

    self->peer.retries = ov_dict_free(self->peer.retries);
    self->peer.check = ov_peer_login_free(self->peer.check);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_peer_closed(ov_app *self, int socket) {

    if (self->peer.retries)
        ov_dict_del(self->peer.retries, (void *)(intptr_t)socket);

    ov_peer_login_closed(self->peer.check, socket);
}

/*----------------------------------------------------------------------------*/

bool ov_app_connect_cc(ov_app *self, ov_io_socket_config config) {

    if (!ov_app_cast(self) || (0 == config.socket.host[0])) return false;

    if (!self->config.events_in_loop) {
        ov_log_error("%s: events are logged without threads only",
                     self->config.name);
        return false;
    }

    if (!self->cc) {

        ov_event_cc_config cc = {.loop = self->config.loop,
                                 .io = self->config.io};

        snprintf(cc.name, sizeof(cc.name), "%s", self->config.name);
        self->cc = ov_event_cc_create(cc);
    }

    return ov_event_cc_connect(self->cc, config);
}
