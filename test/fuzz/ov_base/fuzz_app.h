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
        @file           fuzz_app.h

        An ov_app for the fuzzers of whoever uses one, without connections and
        threads: to be included before the file under test, which calls the
        functions here instead.

        The input is a list of lines, each one a step. A step which starts with
        a digit is a message: the digit is the socket it is received at, the
        rest is the JSON. A "$" within is replaced by the uuid of the last
        message sent to this socket. What any other step does is up to the
        target, see fuzz_steps.

        ------------------------------------------------------------------------
*/
#ifndef fuzz_app_h
#define fuzz_app_h

#include "fuzz.h"

#include <ov_app/ov_app.h>
#include <ov_app/ov_peer_login.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_string.h>
#include <ov_value/ov_value_api.h>
#include <ov_value/ov_value.h>

#define FUZZ_SOCKETS 10
#define FUZZ_STEPS 64
#define FUZZ_PASSWORD "secret"

static struct {

    ov_value *data;      // socket data
    char uuid[128];      // of the last message sent
    char event[64];      // its event
    const char *user;    // who is logged in, or NULL

} fuzz_sockets[FUZZ_SOCKETS];

static ov_app_config fuzz_config;

static bool fuzz_socket(int socket) {
    return (0 <= socket) && (socket < FUZZ_SOCKETS);
}

/*----------------------------------------------------------------------------*/

static ov_app *fuzz_app_create(ov_app_config config) {
    fuzz_config = config;
    return (ov_app *)&fuzz_config;
}

static ov_app *fuzz_app_free(ov_app *app) {
    (void)app;
    return NULL;
}

static bool fuzz_app_send(ov_app *app, int socket, const ov_value *msg) {

    (void)app;
    if (!fuzz_socket(socket)) return false;

    // what is sent has to be a message: it is encoded as by the app
    char *text = ov_value_json_encode(msg);
    FUZZ_CHECK(text);
    free(text);

    const char *uuid = ov_value_api_get_uuid(msg);
    const char *event = ov_value_api_get_event(msg);
    snprintf(fuzz_sockets[socket].uuid, sizeof(fuzz_sockets[socket].uuid),
             "%s", uuid ? uuid : "");
    snprintf(fuzz_sockets[socket].event, sizeof(fuzz_sockets[socket].event),
             "%s", event ? event : "");
    return true;
}

static ov_value *fuzz_app_get_socket_data(ov_app *app, int socket) {

    (void)app;
    ov_value *out = NULL;
    if (fuzz_socket(socket) && fuzz_sockets[socket].data)
        ov_value_copy((void **)&out, fuzz_sockets[socket].data);
    return out ? out : ov_value_object();
}

static bool fuzz_app_set_socket_data(ov_app *app, int socket,
                                     ov_value **data) {

    (void)app;
    if (!fuzz_socket(socket)) return false;
    ov_value_free(fuzz_sockets[socket].data);
    fuzz_sockets[socket].data = *data;
    *data = NULL;
    return true;
}

/* As the app: the callback first, the data of the socket is dropped then */
static bool fuzz_app_close(ov_app *app, int socket) {

    (void)app;
    if (!fuzz_socket(socket)) return false;
    if (fuzz_config.callbacks.close)
        fuzz_config.callbacks.close(fuzz_config.callbacks.userdata, socket);
    fuzz_sockets[socket].data = ov_value_free(fuzz_sockets[socket].data);
    return true;
}

static int fuzz_app_open_listener(ov_app *app, ov_io_socket_config config) {
    (void)app;
    (void)config;
    return 100;
}

static int fuzz_app_open_connection(ov_app *app, ov_io_socket_config config) {
    (void)app;
    (void)config;
    return 100;
}

static bool fuzz_app_connect_cc(ov_app *app, ov_io_socket_config config) {
    (void)app;
    (void)config;
    return true;
}

static bool fuzz_app_drop_sessions(ov_app *app, const char *user) {
    return app && user;
}

static bool fuzz_app_push(ov_app *app, int socket, ov_value *msg) {

    (void)app;
    (void)socket;
    ov_value_free(msg);
    return true;
}

static bool fuzz_app_register(ov_app *app, const char *name, void *userdata,
                              void (*callback)(void *, const char *, int,
                                               const ov_value *)) {
    (void)app;
    (void)name;
    (void)userdata;
    (void)callback;
    return true;
}

static bool fuzz_app_enable_login(ov_app *app) { return NULL != app; }

static bool fuzz_app_is_authenticated(ov_app *app, int socket) {
    (void)app;
    return fuzz_socket(socket) && fuzz_sockets[socket].user;
}

static char *fuzz_app_get_user(ov_app *app, int socket) {
    return fuzz_app_is_authenticated(app, socket)
               ? ov_string_dup(fuzz_sockets[socket].user)
               : NULL;
}

static bool fuzz_app_logout(ov_app *app, int socket) {
    return fuzz_app_is_authenticated(app, socket);
}

static bool fuzz_app_set_interest(ov_app *app, int socket,
                                  const char *interest, bool on) {
    (void)app;
    (void)on;
    return interest && fuzz_socket(socket);
}

static bool fuzz_app_broadcast_loop(ov_app *app, const ov_value *msg,
                                    const char *interest) {

    (void)app;
    char *text = ov_value_json_encode(msg);
    FUZZ_CHECK(text);
    free(text);
    return NULL != interest;
}

/*----------------------------------------------------------------------------*/

static ov_peer_login *fuzz_login_create(const char *path, const char *peers) {
    (void)path;
    return (ov_peer_login *)peers;
}

static ov_peer_login *fuzz_login_free(ov_peer_login *self) {
    (void)self;
    return NULL;
}

static void fuzz_login_closed(ov_peer_login *self, int socket) {
    (void)self;
    (void)socket;
}

static uint64_t fuzz_login_check(ov_peer_login *self, int socket,
                                 const ov_value *input) {
    (void)self;
    (void)socket;
    const char *password = ov_value_get_string(ov_value_object_get(
        ov_value_api_get_parameter(input), OV_KEY_PASSWORD));
    return (password && (0 == strcmp(password, FUZZ_PASSWORD)))
               ? 0
               : OV_ERROR_CODE_AUTH;
}

/*----------------------------------------------------------------------------*/

#define ov_io_set_authenticated(io, socket, id, on) ((io) && (0 <= (socket)))
#define ov_app_create fuzz_app_create
#define ov_app_free fuzz_app_free
#define ov_app_send fuzz_app_send
#define ov_app_get_socket_data fuzz_app_get_socket_data
#define ov_app_set_socket_data fuzz_app_set_socket_data
#define ov_app_close fuzz_app_close
#define ov_app_open_listener fuzz_app_open_listener
#define ov_app_open_connection fuzz_app_open_connection
#define ov_app_connect_cc fuzz_app_connect_cc
#define ov_app_drop_sessions(app, user) fuzz_app_drop_sessions(app, user)
#define ov_app_reset_mfa fuzz_app_drop_sessions
#define ov_app_push fuzz_app_push
#define ov_app_register fuzz_app_register
#define ov_app_register_public fuzz_app_register
#define ov_app_enable_login fuzz_app_enable_login
#define ov_app_is_authenticated fuzz_app_is_authenticated
#define ov_app_get_user fuzz_app_get_user
#define ov_app_get_password_user fuzz_app_get_user
#define ov_app_logout fuzz_app_logout
#define ov_app_set_interest fuzz_app_set_interest
#define ov_app_broadcast_loop fuzz_app_broadcast_loop
#define ov_peer_login_create fuzz_login_create
#define ov_peer_login_free fuzz_login_free
#define ov_peer_login_closed fuzz_login_closed
#define ov_peer_login_check fuzz_login_check

/*----------------------------------------------------------------------------*/

/* Call message for each message of the input, and step for anything else. */
static inline void fuzz_steps(const uint8_t *data, size_t size, void *userdata,
                              void (*message)(void *userdata, int socket,
                                              const char *event,
                                              const ov_value *input),
                              void (*step)(void *userdata, const char *line)) {

    char line[4096];
    size_t pos = 0;

    for (size_t n = 0; (n < FUZZ_STEPS) && (pos < size); n++) {

        bool digit = (data[pos] >= '0') && (data[pos] <= '9');
        int socket = digit ? data[pos] - '0' : -1;
        size_t len = 0;

        for (; (pos < size) && ('\n' != data[pos]); pos++) {

            const char *uuid = fuzz_sockets[digit ? socket : 0].uuid;

            if (digit && ('$' == data[pos])) {
                if (len + strlen(uuid) < sizeof(line) - 1)
                    len += (size_t)snprintf(line + len, sizeof(line) - len,
                                            "%s", uuid);
            } else if (len < sizeof(line) - 1) {
                line[len++] = (char)data[pos];
            }
        }

        pos++;
        line[len] = 0;

        if (!digit) {
            if (step && len) step(userdata, line);
            continue;
        }

        ov_value *input = ov_value_json_parse(
            line + 1, len - 1, ov_value_config_default(), NULL);
        const char *event = ov_value_api_get_event(input);
        if (event) message(userdata, socket, event, input);
        ov_value_free(input);
    }
}

/* For the next input */
static inline void fuzz_app_clear(void) {

    for (size_t i = 0; i < FUZZ_SOCKETS; i++) {
        ov_value_free(fuzz_sockets[i].data);
        fuzz_sockets[i].data = NULL;
        fuzz_sockets[i].uuid[0] = 0;
        fuzz_sockets[i].event[0] = 0;
    }
}

#endif /* fuzz_app_h */
