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
        @file           ov_core_client.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "../include/ov_core_client.h"
#include "../include/ov_app.h"
#include "../include/ov_app_protocol.h"
#include "../include/ov_core_admin.h"
#include "../include/ov_peer_login.h"

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>
#include <ov_log/ov_log_forward.h>

#include <ov_value/ov_value_api.h>
#include <ov_os/ov_host.h>
#include <ov_value/ov_log_value.h>
#include <ov_net/ov_timer_keep.h>

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define OV_CORE_CLIENT_MAGIC_BYTES 0x70c7

#define DEFAULT_RETRY_USEC (60ULL * 1000 * 1000)

/* A lock which is waited for that long is logged, see ov_thread_lock_lock */
#define LOCK_USEC (1000ULL * 1000)

/* Longest password, with the newline of the file and the terminating 0 */
#define PASSWORD_MAX 1024

/* (the users of a large DB do not fit into the 1 MB of a connection of ov_app,
 * which was closed and opened again forever) */
#define MESSAGE_MAX OV_CORE_CLIENT_MESSAGE_MAX

/* Data of the socket, set once "register" was sent. It is bound to the
 * connection by ov_app, and gone with it. */
#define KEY_REGISTERED "registered"

/* Set once the control accepted the register, it takes log messages then */
#define KEY_ACCEPTED "accepted"

/* What the daemon tells about itself: parameter of register, and the event
 * the daemon sends once it changes */
#define KEY_INFO "info"
#define EVENT_INFO "info"

/* Log messages are sent together, each LOG_USEC: the control writes each event
 * to disk before it confirms it. If there are more than fit into one event, the
 * next one follows at once with the confirmation, not with the next check: the
 * messages of a process are limited by the time the control takes to write
 * them, not by LOG_BYTES each LOG_CHECK_USEC. The control closes a
 * connection with a message of more than 1 MB: LOG_BYTES is far below, as the
 * JSON of a message may be longer than its text */
#define LOG_USEC (1000ULL * 1000)
#define LOG_CHECK_USEC (100ULL * 1000)
#define LOG_ENTRIES 1000
#define LOG_BYTES (64 * 1024)

/* Longest time to send the last ones, once the client is freed */
#ifndef LAST_LOG_USEC
#define LAST_LOG_USEC (1000ULL * 1000)
#endif
#define LAST_LOG_POLL_USEC (5ULL * 1000)

/* Time until the next login after the control was busy */
#define BUSY_MIN_USEC (200ULL * 1000)
#define BUSY_MAX_USEC (3000ULL * 1000)

/*----------------------------------------------------------------------------*/

struct ov_core_client {

    uint16_t magic_bytes;
    ov_core_client_config config;

    ov_app *app;

    // all used by the thread of the event loop only
    int socket;
    uint32_t timer;
    bool configured; // the last one returned by callback.configuration

    /* Something of the control was lost for want of memory: the connection is
     * closed, the control sends everything with the next one */
    atomic_bool lost;

    /* Received by a thread of the app, until the event loop takes it: the
     * callbacks are called there only */
    struct {

        ov_thread_lock lock;
        ov_value *config;
        ov_value *update;
        char changes[37];      // uuid of the last ones sent, if not answered
        bool changes_answered;
        bool changes_accepted;
        bool changed;     // the configuration in use is an old one
        bool login_again; // the control was busy
        uint32_t timer;

        /* What the daemon tells about itself, see ov_core_client_set_info:
         * sent with each register, by a thread of the app too */
        ov_value *info;

        /* Events of the admins of the control, each { "socket" : <n>,
         * "input" : <event> }, NULL if there are none. See cb_admin. */
        ov_value *admin;

    } received;

    /* Log messages of the process on their way to the control. The ones sent
     * are kept until the control has confirmed them, and sent again at the
     * next connection otherwise: one may arrive twice, with the same uuid. */
    struct {

        // used by the thread of the event loop only
        bool started; // sent at all
        uint32_t timer;
        ov_log_entry *sent;
        uint64_t sent_usec; // 0: to be sent (again)
        uint64_t next_usec; // earliest time of the next ones

        // the answer is received by a thread of the app, see received.lock
        char uuid[37];
        enum { LOG_NO_ANSWER = 0, LOG_CONFIRMED, LOG_REFUSED } answer;

    } log;
};

/*
 *      ------------------------------------------------------------------------
 *
 *      MESSAGES
 *
 *      ------------------------------------------------------------------------
 */

/* Read the password without a trailing newline.
 * @returns false if there is none, or if it is too long */
static bool read_password(const char *path, char buffer[PASSWORD_MAX]) {

    size_t size = PASSWORD_MAX - 1;
    uint8_t *ptr = (uint8_t *)buffer;

    memset(buffer, 0, PASSWORD_MAX);

    if (OV_FILE_SUCCESS != ov_file_read(path, &ptr, &size)) goto error;

    buffer[PASSWORD_MAX - 1] = 0;
    buffer[strcspn(buffer, "\r\n")] = 0;

    if (0 == buffer[0]) goto error;

    return true;
error:
    ov_arch_explicit_bzero(buffer, PASSWORD_MAX);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool set_string(ov_value *object, const char *key, const char *string) {

    ov_value *val = string ? ov_value_string(string) : NULL;

    if (val && ov_value_object_set(object, key, val)) return true;

    ov_value_free(val);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Remember that "register" was sent, and whether it was accepted */
static void set_registered(ov_core_client *self, int socket, bool accepted) {

    ov_value *data = ov_value_object();
    ov_value *flag = ov_value_true();

    if (!ov_value_object_set(data, KEY_REGISTERED, flag)) ov_value_free(flag);

    flag = accepted ? ov_value_true() : NULL;

    if (flag && !ov_value_object_set(data, KEY_ACCEPTED, flag))
        ov_value_free(flag);

    // not stored: it is sent once more, which replaces the first one
    if (!ov_app_set_socket_data(self->app, socket, &data)) ov_value_free(data);
}

/*----------------------------------------------------------------------------*/

static bool send_register(ov_core_client *self, int socket) {

    bool ok = false;

    ov_value *msg = ov_value_api_message_create(OV_KEY_REGISTER, NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);

    if (!par || !set_string(par, OV_KEY_TYPE, self->config.type) ||
        !set_string(par, OV_KEY_NAME, self->config.name))
        goto done;

    if (!ov_thread_lock_lock(&self->received.lock)) goto done;

    ov_value *info = ov_value_clone(self->received.info);
    ov_thread_lock_unlock(&self->received.lock);

    if (info && !ov_value_object_set(par, KEY_INFO, info)) {
        ov_value_free(info);
        goto done;
    }

    if (!ov_app_protocol_set(par)) goto done;

    // the control sends the events of the admins to those which tell so
    ov_value *version = self->config.callback.admin
                            ? ov_value_number(OV_CORE_ADMIN_VERSION)
                            : NULL;

    if (version &&
        !ov_value_object_set(par, OV_CORE_ADMIN_KEY_CAPABILITY, version)) {
        ov_value_free(version);
        goto done;
    }

    if (!ov_app_send(self->app, socket, msg)) goto done;

    set_registered(self, socket, false);

    // not answered by the control, unless it is refused
    ov_log_info("register sent as %s %s at socket %i", self->config.type,
                self->config.name, socket);
    ok = true;

done:
    if (!ok) ov_log_error("failed to send the register at socket %i", socket);
    ov_value_free(msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool send_login(ov_core_client *self, int socket) {

    bool ok = false;
    char password[PASSWORD_MAX] = {0};

    ov_value *msg = ov_value_api_message_create(OV_VALUE_API_LOGIN, NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);

    if (!read_password(self->config.login.path, password)) {
        ov_log_error("failed to read the password from %s",
                     self->config.login.path);
        goto done;
    }

    if (!par || !set_string(par, OV_KEY_USER, self->config.login.user) ||
        !set_string(par, OV_KEY_PASSWORD, password))
        goto done;

    ok = ov_app_send(self->app, socket, msg);

done:
    if (!ok) ov_log_error("failed to send the login at socket %i", socket);

    const char *copy =
        ov_value_get_string(ov_value_object_get(par, OV_KEY_PASSWORD));
    if (copy) ov_arch_explicit_bzero((void *)copy, strlen(copy));

    ov_arch_explicit_bzero(password, sizeof(password));
    ov_value_free(msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool send_get_configuration(ov_core_client *self, int socket) {

    bool ok = false;

    ov_value *msg = ov_value_api_message_create("get_configuration", NULL, 0);
    ok = ov_app_send(self->app, socket, msg);

    if (!ok) ov_log_error("failed to send get_configuration at socket %i", socket);
    ov_value_free(msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* The control accepts the register after the login only: with a login the
 * register is sent by cb_login */
static void sign_on(ov_core_client *self) {

    if (0 != self->config.login.user[0])
        send_login(self, self->socket);
    else
        send_register(self, self->socket);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CALLBACKS OF THE EVENT LOOP
 *
 *      ------------------------------------------------------------------------
 */

static bool cb_retry(uint32_t id, void *userdata);
static bool cb_received(uint32_t id, void *userdata);

/*----------------------------------------------------------------------------*/

/* @param key  KEY_REGISTERED or KEY_ACCEPTED */
static bool is_set(ov_core_client *self, int socket, const char *key) {

    ov_value *data = ov_app_get_socket_data(self->app, socket);
    bool set = ov_value_is_true(ov_value_object_get(data, key));
    ov_value_free(data);
    return set;
}

static bool is_registered(ov_core_client *self, int socket) {

    return is_set(self, socket, KEY_REGISTERED);
}

/*----------------------------------------------------------------------------*/

static void timer_unset(ov_core_client *self) {

    ov_timer_keep_unset(self->config.loop, self->timer, self, cb_retry);
    self->timer = OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

static void timer_set(ov_core_client *self, uint64_t usec) {

    timer_unset(self);

    if (!ov_timer_keep_set(self->config.loop, usec, self, cb_retry,
                           &self->timer))
        ov_log_error("failed to set the timer of the login");
}

/*----------------------------------------------------------------------------*/

/* All daemons are connected again at the same time once the control is: each
 * one tries again at some time of its own, 0.5 to 1.5 times the one set */
static uint64_t retry_usec(const ov_core_client *self) {

    const uint64_t usec = self->config.limits.retry_usec;
    return ov_random_range(usec / 2, usec + usec / 2);
}

/*----------------------------------------------------------------------------*/

/* A login refused, or not answered, is not sent again at once, nor is the
 * connection closed (and opened again by the io): the control answers failed
 * logins with a backoff, for the user and for everybody at this host. */
static bool cb_retry(uint32_t id, void *userdata) {

    UNUSED(id);

    ov_core_client *self = ov_core_client_cast(userdata);
    if (!self) return false;

    self->timer = OV_TIMER_INVALID;

    if (-1 == self->socket) return true;

    // not closed at once, see start_over (cb_close resets the socket)
    if (atomic_load(&self->lost) && ov_app_close(self->app, self->socket))
        return true;

    if (!is_registered(self, self->socket))
        sign_on(self);
    else if (!is_set(self, self->socket, KEY_ACCEPTED))
        send_register(self, self->socket); // refused, or not answered
    else if (!self->configured)
        send_get_configuration(self, self->socket);

    timer_set(self, retry_usec(self));
    return true;
}

/*----------------------------------------------------------------------------*/

/* With TLS this is called before the handshake is done. The io keeps the
 * login until then, and drops it if the certificate of the control is refused:
 * the password is not sent to anybody else. */
static void cb_connected(void *userdata, int socket) {

    ov_core_client *self = ov_core_client_cast(userdata);
    if (!self) return;

    ov_log_info("connected to the control %s:%i at socket %i",
                self->config.connection.socket.host,
                self->config.connection.socket.port, socket);

    self->socket = socket;
    self->log.sent_usec = 0;
    atomic_store(&self->lost, false);

    // it may have changed meanwhile: asked for until it is there
    self->configured = false;

    sign_on(self);
    timer_set(self, retry_usec(self));
}

/*----------------------------------------------------------------------------*/

static void cb_close(void *userdata, int socket) {

    ov_core_client *self = ov_core_client_cast(userdata);
    if (!self || (socket != self->socket)) return;

    // a certificate refused, by either side, is told by a close only
    if ((TLS == self->config.connection.socket.type) &&
        !is_registered(self, socket))
        ov_log_error("connection to the control closed before the login at "
                     "socket %i - certificate refused?", socket);
    else
        ov_log_warning("connection to the control closed at socket %i", socket);

    self->socket = -1;
    timer_unset(self);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS (called by the threads of the app)
 *
 *      ------------------------------------------------------------------------
 */

static void log_refused(const char *what, const ov_value *input) {

    const char *desc = ov_value_api_get_error_desc(input);
    ov_log_error("the control refused the %s: %s", what,
                 desc ? ov_string_sanitize(desc) : "no reason given");
}

/*----------------------------------------------------------------------------*/

/* With received.lock locked */
static bool set_received_timer(ov_core_client *self) {

    // (without one it may wait to be set, which stays so)
    return (OV_TIMER_INVALID != self->received.timer) ||
           ov_timer_keep_set(self->config.loop, 1, self, cb_received,
                             &self->received.timer);
}

/* Tell the event loop about something received, flag is one of received */
static bool receive_flag(ov_core_client *self, bool *flag) {

    if (!ov_thread_lock_lock(&self->received.lock)) return false;
    *flag = true;
    bool ok = set_received_timer(self);
    ov_thread_lock_unlock(&self->received.lock);
    return ok;
}

/*----------------------------------------------------------------------------*/

static void cb_login(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    ov_core_client *self = ov_core_client_cast(userdata);
    if (!self || !name || !input) return;

    if (ov_value_api_get_error(input)) {

        /* All services of a host start together, with the same user: the
         * control checks some logins at once only. Not refused, and tried
         * again soon. */
        if ((OV_ERROR_CODE_AUTH_BUSY == ov_value_api_get_error_code(input)) &&
            receive_flag(self, &self->received.login_again)) {
            ov_log_info("the control is busy with other logins, trying again");
            return;
        }

        log_refused("login", input);
        return;
    }

    // we are no server: nobody logs in here
    if (!ov_value_api_get_response(input)) return;

    ov_log_info("logged in at the control");
    send_register(self, socket);
}

/*----------------------------------------------------------------------------*/

static void cb_register(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    ov_core_client *self = ov_core_client_cast(userdata);
    if (!self || !name || !input) return;

    if (!ov_value_api_get_error(input)) {

        ov_log_info("registered at the control");
        set_registered(self, socket, true);
        send_get_configuration(self, socket);
        return;
    }

    log_refused("register", input);

    // tried again by cb_retry
    ov_app_drop_socket_data(self->app, socket);
}

/*----------------------------------------------------------------------------*/

/* Answer an event of the admins of the control with an error */
static void refuse_admin(ov_core_client *self, int socket,
                         const ov_value *input, uint64_t code,
                         const char *desc) {

    // a response contains its request: not the message once more
    ov_value *request = ov_value_api_message_create(
        ov_value_api_get_event(input), ov_value_api_get_uuid(input), 0);

    ov_value *out = ov_value_api_create_error_response(request, code, desc);
    if (!ov_app_send(self->app, socket, out))
        ov_log_error("failed to answer an event of the control at socket %i",
                     socket);

    ov_value_free(out);
    ov_value_free(request);
}

/*----------------------------------------------------------------------------*/

static const char *admin_error_desc(uint64_t code) {

    switch (code) {

        case OV_ERROR_CODE_AUTH:
            return OV_ERROR_DESC_AUTH;

        case OV_ERROR_CODE_PARAMETER_ERROR:
            return OV_ERROR_DESC_PARAMETER_ERROR;

        case OV_ERROR_CODE_NOT_ENABLED_ERROR:
            return OV_ERROR_DESC_NOT_ENABLED_ERROR;

        case OV_ERROR_CODE_UNKNOWN_EVENT_ERROR:
            return OV_ERROR_DESC_UNKNOWN_EVENT_ERROR;

        default:
            return OV_ERROR_DESC_PROCESSING_ERROR;
    }
}

static bool response_fits(const ov_value *out) {

    char *json = ov_value_json_encode(out);
    bool ok = json && (strlen(json) <= OV_CORE_ADMIN_RESPONSE_MAX);
    free(json);
    return ok;
}

/* The events of the admins received meanwhile, see cb_admin. On the event
 * loop: only those of the connection which is the one to the control right
 * now are answered, the others were of a connection which is gone. */
static void answer_admin(ov_core_client *self, const ov_value *list) {

    for (size_t i = 0; i < ov_value_array_count(list); i++) {

        const ov_value *item = ov_value_array_get(list, i);
        const ov_value *input = ov_value_object_get(item, "input");
        const int socket =
            (int)ov_value_get_number(ov_value_object_get(item, "socket"));

        if ((-1 == self->socket) || (socket != self->socket) ||
            !is_set(self, socket, KEY_ACCEPTED)) {
            ov_log_warning("event of the control at socket %i dropped: the "
                           "connection is gone", socket);
            continue;
        }

        ov_value *response = NULL;
        uint64_t code = self->config.callback.admin(
            self->config.callback.userdata, ov_value_api_get_event(input),
            ov_value_api_get_parameter(input), &response);

        if (!code && !response_fits(response)) {
            ov_log_error("response to %s of the control is longer than %d "
                         "bytes, not sent", ov_value_api_get_event(input),
                         OV_CORE_ADMIN_RESPONSE_MAX);
            code = OV_ERROR_CODE_PROCESSING_ERROR;
        }

        if (code) {
            ov_value_free(response);
            refuse_admin(self, socket, input, code, admin_error_desc(code));
            continue;
        }

        ov_value *request = ov_value_api_message_create(
            ov_value_api_get_event(input), ov_value_api_get_uuid(input), 0);
        ov_value *out = ov_value_api_create_success_response(request);

        if (!response || !ov_value_object_set(out, OV_KEY_RESPONSE, response))
            ov_value_free(response);

        if (!ov_app_send(self->app, socket, out))
            ov_log_error("failed to answer %s of the control",
                         ov_value_api_get_event(input));

        ov_value_free(out);
        ov_value_free(request);
    }
}

/*----------------------------------------------------------------------------*/

static void forward_log(ov_core_client *self, bool last);

/* On the event loop */
static bool cb_received(uint32_t id, void *userdata) {

    UNUSED(id);

    ov_core_client *self = ov_core_client_cast(userdata);
    if (!self) return false;

    if (!ov_thread_lock_lock(&self->received.lock)) return false;
    ov_value *config = self->received.config;
    ov_value *update = self->received.update;
    char changes[sizeof(self->received.changes)] = {0};
    bool accepted = self->received.changes_accepted;
    if (self->received.changes_answered) {
        memcpy(changes, self->received.changes, sizeof(changes));
        self->received.changes[0] = 0;
        self->received.changes_answered = false;
    }
    self->received.config = NULL;
    self->received.update = NULL;
    self->received.timer = OV_TIMER_INVALID;
    bool changed = self->received.changed;
    bool login_again = self->received.login_again;
    ov_value *admin = self->received.admin;
    self->received.admin = NULL;
    self->received.changed = false;
    self->received.login_again = false;
    ov_thread_lock_unlock(&self->received.lock);

    answer_admin(self, admin);
    ov_value_free(admin);

    // until the new one is there (which may be the one received)
    if (changed) self->configured = false;

    // at some time of its own, not together with the others again
    if (login_again && (-1 != self->socket) &&
        !is_registered(self, self->socket))
        timer_set(self, ov_random_range(BUSY_MIN_USEC, BUSY_MAX_USEC));

    /* Refused: before the update, which is the one without the changes.
     * Accepted: the update may be older than that, the changes are kept until it
     * was used (a user who was created was gone again). */
    if (changes[0] && !accepted)
        self->config.callback.changes(self->config.callback.userdata, changes,
                                      false);

    if (update)
        self->config.callback.update(self->config.callback.userdata, update);

    if (changes[0] && accepted)
        self->config.callback.changes(self->config.callback.userdata, changes,
                                      true);

    ov_value_free(update);

    if (config)
        self->configured = self->config.callback.configuration(
            self->config.callback.userdata, config);

    ov_value_free(config);

    // log messages confirmed while more were waiting, see cb_log
    ov_log_forward_pause(true);
    forward_log(self, false);
    ov_log_forward_pause(false);

    return true;
}

/*----------------------------------------------------------------------------*/

/* Hand a copy of value to the event loop. The last one counts.
 * @param slot  received.config or received.update */
static bool receive(ov_core_client *self, ov_value **slot,
                    const ov_value *value) {

    ov_value *copy = NULL;
    if (!ov_value_copy((void **)&copy, value)) return false;

    if (!ov_thread_lock_lock(&self->received.lock)) {
        ov_value_free(copy);
        return false;
    }

    ov_value_free(*slot);
    *slot = copy;

    bool ok = set_received_timer(self);
    ov_thread_lock_unlock(&self->received.lock);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* What the control sent could not be taken (no memory). It is not asked for
 * again, and the control sends an update only once: users, roles and loops
 * were the ones before until the next change. */
static void start_over(ov_core_client *self, int socket, const char *what) {

    ov_log_error("failed to take the %s of the control, the connection is "
                 "closed: it is sent again with the next one", what);

    // else with the next cb_retry
    if (!ov_app_close(self->app, socket)) atomic_store(&self->lost, true);
}

/*----------------------------------------------------------------------------*/

static void cb_get_configuration(void *userdata, const char *name, int socket,
                                 const ov_value *input) {

    ov_core_client *self = ov_core_client_cast(userdata);
    if (!self || !name || !input) return;

    if (ov_value_api_get_error(input)) {
        log_refused("get_configuration", input);
        return;
    }

    // nobody asks us for a configuration
    const ov_value *response = ov_value_api_get_response(input);
    if (!ov_value_is_object(response)) return;

    if (!receive(self, &self->received.config, response))
        start_over(self, socket, "configuration");
}

/*----------------------------------------------------------------------------*/

static void cb_update_configuration(void *userdata, const char *name,
                                    int socket, const ov_value *input) {

    UNUSED(name);

    ov_core_client *self = ov_core_client_cast(userdata);
    const ov_value *par = ov_value_api_get_parameter(input);
    if (!self || !ov_value_is_object(par)) return;

    if (!receive(self, &self->received.update, par))
        start_over(self, socket, "update");
}

/*----------------------------------------------------------------------------*/

static void cb_db_changed(void *userdata, const char *name, int socket,
                          const ov_value *input) {

    UNUSED(name);
    UNUSED(socket);

    ov_core_client *self = ov_core_client_cast(userdata);
    const char *uuid = ov_value_api_get_uuid(input);
    if (!self || !uuid) return;

    const bool error = (NULL != ov_value_api_get_error(input));
    if (!error && !ov_value_api_get_response(input)) return;

    /* Not refused, e.g. its DB was in use for too long: as without an answer,
     * they are sent again */
    if (error && (OV_ERROR_CODE_PROCESSING_ERROR ==
                  ov_value_api_get_error_code(input))) {
        ov_log_warning("the control could not take the changes of the DB, "
                       "they are sent again");
        return;
    }

    if (!ov_thread_lock_lock(&self->received.lock)) return;

    // not the answer to the ones before
    const bool found = self->received.changes[0] &&
                       (0 == strcmp(uuid, self->received.changes));

    /* All of it at once: if others were sent in between, they were taken for
     * answered */
    if (found) {
        self->received.changes_accepted = !error;
        self->received.changes_answered = true;
        set_received_timer(self);
    }

    ov_thread_lock_unlock(&self->received.lock);

    if (found && error) log_refused("changes of the DB", input);
}

/*----------------------------------------------------------------------------*/

static void cb_configuration_changed(void *userdata, const char *name,
                                     int socket, const ov_value *input) {

    UNUSED(name);
    UNUSED(input);

    ov_core_client *self = ov_core_client_cast(userdata);
    if (!self) return;

    receive_flag(self, &self->received.changed);
    send_get_configuration(self, socket);
}

/*----------------------------------------------------------------------------*/

/* An event of the admins of the control (see ov_core_admin.h). By a thread of
 * the app: it is handed to the event loop, which calls callback.admin.
 *
 * The app of the client has the connection to the control only, nobody else
 * connects to it. Still taken only from a connection where the control
 * accepted the register: whatever answers at the socket of the control before
 * (a certificate of the control is checked with TLS only) is no control. */
static void cb_admin(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    UNUSED(name);

    ov_core_client *self = ov_core_client_cast(userdata);
    if (!self || !input) return;

    // an answer is not answered: two apps would answer each other
    if (ov_value_api_get_response(input)) return;

    if (!is_set(self, socket, KEY_ACCEPTED)) {
        ov_log_error("event %s at socket %i refused: no control accepted the "
                     "register there", name, socket);
        refuse_admin(self, socket, input, OV_ERROR_CODE_AUTH,
                     OV_ERROR_DESC_AUTH);
        return;
    }

    ov_value *item = ov_value_object();
    ov_value *copy = ov_value_clone(input);
    ov_value *number = ov_value_number(socket);

    if (!copy || !ov_value_object_set(item, "input", copy)) ov_value_free(copy);
    if (!ov_value_object_set(item, "socket", number)) ov_value_free(number);

    bool ok = false;
    bool full = false;

    if (ov_value_object_get(item, "input") &&
        ov_thread_lock_lock(&self->received.lock)) {

        if (!self->received.admin) self->received.admin = ov_value_array();

        full = (OV_CORE_CLIENT_ADMIN_QUEUE_MAX <=
                ov_value_array_count(self->received.admin));

        /* The timer first: once queued, the event is run by whatever sets the
         * timer the next time, though its sender was told that it failed */
        ok = !full && set_received_timer(self) &&
             ov_value_array_push(self->received.admin, item);
        if (ok) item = NULL;

        ov_thread_lock_unlock(&self->received.lock);
    }

    ov_value_free(item);
    if (ok) return;

    ov_log_error("event %s of the control not taken%s",
                 name, full ? ": too many at once" : "");
    refuse_admin(self, socket, input,
                 full ? OV_ERROR_CODE_MAX_ERROR
                      : OV_ERROR_CODE_PROCESSING_ERROR,
                 full ? OV_ERROR_DESC_MAX_ERROR
                      : OV_ERROR_DESC_PROCESSING_ERROR);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LOG MESSAGES
 *
 *      ------------------------------------------------------------------------
 */

static void cb_log(void *userdata, const char *name, int socket,
                   const ov_value *input) {

    UNUSED(name);
    UNUSED(socket);

    ov_core_client *self = ov_core_client_cast(userdata);
    const char *uuid = ov_value_api_get_uuid(input);
    if (!self || !uuid) return;

    const bool refused = (NULL != ov_value_api_get_error(input));
    const bool more = (0 < ov_log_forward_waiting());

    if (!ov_thread_lock_lock(&self->received.lock)) return;

    if (0 == strcmp(uuid, self->log.uuid)) {

        self->log.answer = refused ? LOG_REFUSED : LOG_CONFIRMED;

        /* the next ones at once, by the event loop (see cb_received). If the
         * timer cannot be set, they wait for the next check */
        if (!refused && more) set_received_timer(self);
    }

    ov_thread_lock_unlock(&self->received.lock);
}

/*----------------------------------------------------------------------------*/

/* Send log.sent */
static void send_log(ov_core_client *self) {

    const char *uuid = self->log.sent->uuid;

    if (!ov_thread_lock_lock(&self->received.lock)) return;
    snprintf(self->log.uuid, sizeof(self->log.uuid), "%s", uuid);
    self->log.answer = LOG_NO_ANSWER;
    ov_thread_lock_unlock(&self->received.lock);

    ov_value *msg = ov_value_api_message_create("log", uuid, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value *val = ov_log_value_from_entries(self->log.sent);

    if (!par || !val || !ov_value_object_set(par, "messages", val))
        ov_value_free(val);
    else if (!ov_app_send(self->app, self->socket, msg))
        ov_log_error("failed to send log messages to the control");

    // failed: tried again later, as if it was not answered
    self->log.sent_usec = ov_time_get_current_time_usecs();
    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

/* @param last  do not wait for more messages */
static void forward_log(ov_core_client *self, bool last) {

    if (!ov_thread_lock_lock(&self->received.lock)) return;
    int answer = self->log.answer;
    self->log.answer = LOG_NO_ANSWER;
    ov_thread_lock_unlock(&self->received.lock);

    if (LOG_CONFIRMED == answer)
        self->log.sent = ov_log_entry_free(self->log.sent);

    if (LOG_REFUSED == answer)
        ov_log_error("the control refused log messages, sent again later");

    if ((-1 == self->socket) || !is_set(self, self->socket, KEY_ACCEPTED))
        return;

    uint64_t now = ov_time_get_current_time_usecs();

    if (!self->log.sent) {

        // (the clock may be set back meanwhile)
        if (!last && (now < self->log.next_usec) &&
            (self->log.next_usec - now <= LOG_USEC))
            return;

        self->log.sent = ov_log_forward_take(LOG_ENTRIES, LOG_BYTES);
        self->log.sent_usec = 0;
        self->log.next_usec = now;
        if (!self->log.sent) return;

        if (0 == ov_log_forward_waiting()) self->log.next_usec += LOG_USEC;
    }

    // not answered yet, or refused (the clock may be set back meanwhile)
    if ((0 != self->log.sent_usec) && (now >= self->log.sent_usec) &&
        (now - self->log.sent_usec < self->config.limits.retry_usec))
        return;

    send_log(self);
}

/*----------------------------------------------------------------------------*/

static bool cb_forward_log(uint32_t id, void *userdata) {

    UNUSED(id);

    ov_core_client *self = ov_core_client_cast(userdata);
    if (!self) return false;

    // whatever is logged by sending would be the next one to be sent
    ov_log_forward_pause(true);

    forward_log(self, false);

    if (!ov_timer_keep_set(self->config.loop, LOG_CHECK_USEC, self,
                           cb_forward_log, &self->log.timer))
        ov_log_error("log messages are not sent to the control any more");

    ov_log_forward_pause(false);
    return true;
}

/*----------------------------------------------------------------------------*/

/* The last messages, e.g. why the process ends. The loop does not run any more,
 * but the connection must not be closed before the control has them: it drops
 * what it did not handle yet. */
static void forward_last_log(ov_core_client *self) {

    const uint64_t start = ov_time_get_current_time_usecs();

    ov_log_forward_pause(true);

    // (with messages of other threads this never ends by itself)
    while (ov_time_get_current_time_usecs() - start < LAST_LOG_USEC) {

        forward_log(self, true);

        // all confirmed, or not registered
        if (!self->log.sent || (0 == self->log.sent_usec)) break;

        // the answer is handled by a thread of the app
        if (!ov_io_poll(self->config.io, self->socket, LAST_LOG_POLL_USEC))
            break;
    }

    if (self->log.sent)
        ov_log_warning("the last log messages were not sent to the control");

    ov_log_forward_pause(false);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/* The io tells not why a connection with unusable certificates fails, and
 * tries it again and again: checked once at the start. */
static bool certificates_usable(const ov_io_ssl_config *ssl) {

    const char *failed = NULL;
    const char *file = ssl->ca.file[0] ? ssl->ca.file : NULL;
    const char *path = ssl->ca.path[0] ? ssl->ca.path : NULL;

    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());

    if (!ctx)
        failed = "context";
    else if (1 != SSL_CTX_use_certificate_chain_file(ctx,
                                                     ssl->certificate.cert))
        failed = ssl->certificate.cert;
    else if ((1 != SSL_CTX_use_PrivateKey_file(ctx, ssl->certificate.key,
                                               SSL_FILETYPE_PEM)) ||
             (1 != SSL_CTX_check_private_key(ctx)))
        failed = ssl->certificate.key;
    else if (1 != SSL_CTX_load_verify_locations(ctx, file, path))
        failed = file ? file : path;

    SSL_CTX_free(ctx);

    if (!failed) return true;

    char reason[256] = {0};
    ERR_error_string_n(ERR_get_error(), reason, sizeof(reason));
    ERR_clear_error();

    ov_log_error("control client cannot use %s for TLS: %s", failed, reason);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_ssl(const ov_io_socket_config *connection, bool plaintext) {

    const ov_io_ssl_config *ssl = &connection->ssl;

    bool cert = (0 != ssl->certificate.cert[0]);
    bool key = (0 != ssl->certificate.key[0]);
    bool ca = (0 != ssl->ca.file[0]) || (0 != ssl->ca.path[0]);

    if (TLS != connection->socket.type) {

        if (cert || key || ca) {
            // the password was sent in plain text
            ov_log_error("control client config with certificates, but the type of the "
                         "socket is not TLS: they would not be used");
            return false;
        }

        return ov_peer_login_socket_allowed(&connection->socket, plaintext,
                                            "control client socket");
    }

    if (!cert || !key || !ca) {
        ov_log_error("control client config with TLS needs certificate, key and the CA "
                     "of the control");
        return false;
    }

    return certificates_usable(ssl);
}

/*----------------------------------------------------------------------------*/

static bool register_events(ov_core_client *self){

    if (!self || !self->app) goto error;

    if (!ov_app_register(self->app,
        OV_VALUE_API_LOGIN,
        self,
        cb_login)) goto error;

    if (!ov_app_register(self->app,
        OV_KEY_REGISTER,
        self,
        cb_register)) goto error;

    if (!ov_app_register(self->app,
        "get_configuration",
        self,
        cb_get_configuration)) goto error;

    if (!ov_app_register(self->app,
        "configuration_changed",
        self,
        cb_configuration_changed)) goto error;

    if (!ov_app_register(self->app,
        "log",
        self,
        cb_log)) goto error;

    if (self->config.callback.changes && !ov_app_register(self->app,
        "db_changed",
        self,
        cb_db_changed)) goto error;

    if (self->config.callback.update && !ov_app_register(self->app,
        "update_configuration",
        self,
        cb_update_configuration)) goto error;

    if (self->config.callback.admin && !ov_app_register(self->app,
        OV_CORE_ADMIN_BROADCAST,
        self,
        cb_admin)) goto error;

    if (self->config.callback.admin && !ov_app_register(self->app,
        OV_CORE_ADMIN_STATE,
        self,
        cb_admin)) goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool init_config(ov_core_client_config *config) {

    const ov_socket_configuration *socket = &config->connection.socket;

    if (!config->loop || !config->io || !config->callback.configuration ||
        (0 == config->type[0]))
        goto error;

    if (0 == config->name[0]) {
        char *host = ov_get_hostname();
        snprintf(config->name, sizeof(config->name), "%s", host ? host : "");
        ov_data_pointer_free(host);
        if (0 == config->name[0]) goto error;
    }

    if ((0 == socket->host[0]) ||
        ((LOCAL != socket->type) && (0 == socket->port))) {
        ov_log_error("control client config without socket of the control");
        goto error;
    }

    if (!check_ssl(&config->connection, config->plaintext)) goto error;

    if (0 != config->login.user[0]) {

        char password[PASSWORD_MAX] = {0};
        bool ok = read_password(config->login.path, password);
        ov_arch_explicit_bzero(password, sizeof(password));

        if (!ok) {
            ov_log_error("cannot read a password of the user %s from \"%s\"",
                         config->login.user, config->login.path);
            goto error;
        }
    }

    /* Nothing but some messages of one connection: not a thread for each
     * processor */
    if (0 == config->limits.threads) config->limits.threads = 1;

    if (0 == config->limits.retry_usec)
        config->limits.retry_usec = DEFAULT_RETRY_USEC;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_core_client *ov_core_client_create(ov_core_client_config config) {

    ov_core_client *self = NULL;

    if (!init_config(&config)) goto error;

    self = calloc(1, sizeof(ov_core_client));
    if (!self) goto error;

    // (free needs the lock)
    if (!ov_thread_lock_init(&self->received.lock, LOCK_USEC)) {
        free(self);
        self = NULL;
        goto error;
    }

    self->magic_bytes = OV_CORE_CLIENT_MAGIC_BYTES;
    self->config = config;
    self->socket = -1;
    self->timer = OV_TIMER_INVALID;
    self->received.timer = OV_TIMER_INVALID;
    self->log.timer = OV_TIMER_INVALID;

    self->app = ov_app_create(
        (ov_app_config){.loop = config.loop,
                        .io = config.io,
                        .name = "control_client",
                        .callbacks.userdata = self,
                        .callbacks.connected = cb_connected,
                        .callbacks.close = cb_close,
                        .limits.max_connection_bytes = MESSAGE_MAX,
                        .limits.threads = config.limits.threads});

    if (!self->app) goto error;

    if (!register_events(self)) goto error;

    /* (there is nothing to send, unless the application started the queue) */
    if (ov_log_forward_is_started()) {

        self->log.timer = config.loop->timer.set(config.loop, LOG_CHECK_USEC,
                                                 self, cb_forward_log);
        if (OV_TIMER_INVALID == self->log.timer) goto error;
        self->log.started = true;
    }

    /* Not connected is no error: the io tries again, and cb_connected tells
     * the socket in any case */
    config.connection.auto_reconnect = true;
    ov_app_open_connection(self->app, config.connection);

    return self;
error:
    ov_core_client_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_core_client *ov_core_client_free(ov_core_client *self) {

    if (!ov_core_client_cast(self)) return self;

    timer_unset(self);

    if (self->log.started) {

        ov_timer_keep_unset(self->config.loop, self->log.timer, self,
                            cb_forward_log);
        self->log.timer = OV_TIMER_INVALID;
        self->log.started = false;
        if (self->app) forward_last_log(self);
    }

    // its threads call back with self: kept as long as the app is there
    self->app = ov_app_free(self->app);
    if (self->app) return self;

    // set by the threads of the app, which are gone now
    ov_timer_keep_unset(self->config.loop, self->received.timer, self,
                        cb_received);
    self->received.timer = OV_TIMER_INVALID;

    self->received.config = ov_value_free(self->received.config);
    self->received.update = ov_value_free(self->received.update);
    self->received.info = ov_value_free(self->received.info);
    self->received.admin = ov_value_free(self->received.admin);
    self->log.sent = ov_log_entry_free(self->log.sent);
    ov_thread_lock_clear(&self->received.lock);

    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_core_client_send_changes(ov_core_client *self,
                                    const ov_value *changes,
                                    const char *uuid) {

    if (!ov_core_client_cast(self) || !self->config.callback.changes ||
        !ov_value_is_array(changes) || !uuid || !uuid[0] ||
        (sizeof(self->received.changes) <= strlen(uuid)))
        return false;

    if (-1 == self->socket) return false;

    // Always require register acceptance (including mTLS) before sending db_changed
    if (!is_set(self, self->socket, KEY_ACCEPTED))
        return false;

    if (!ov_thread_lock_lock(&self->received.lock)) return false;
    memcpy(self->received.changes, uuid, strlen(uuid) + 1);
    self->received.changes_answered = false;
    ov_thread_lock_unlock(&self->received.lock);

    ov_value *msg = ov_value_api_message_create("db_changed", uuid, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value *copy = ov_value_clone(changes);
    bool ok = false;

    if (!par || !copy || !ov_value_object_set(par, "changes", copy))
        ov_value_free(copy);
    else
        ok = ov_app_send(self->app, self->socket, msg);

    if (!ok) ov_log_error("failed to send changes of the DB to the control");
    ov_value_free(msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_core_client_set_info(ov_core_client *self, const ov_value *info) {

    if (!ov_core_client_cast(self) || !ov_value_is_object(info)) return false;

    ov_value *copy = ov_value_clone(info);
    if (!copy) return false;

    char *json = ov_value_json_encode(copy);
    size_t length = json ? strlen(json) : 0;
    free(json);

    if ((0 == length) || (OV_CORE_CLIENT_INFO_MAX < length)) {
        ov_log_error("the info of the daemon is too large: %zu bytes", length);
        ov_value_free(copy);
        return false;
    }

    if (!ov_thread_lock_lock(&self->received.lock)) {
        ov_value_free(copy);
        return false;
    }

    ov_value *old = self->received.info;
    self->received.info = copy;
    ov_thread_lock_unlock(&self->received.lock);
    ov_value_free(old);

    // else with the next register
    if ((-1 == self->socket) || !is_set(self, self->socket, KEY_ACCEPTED))
        return true;

    ov_value *msg = ov_value_api_message_create(EVENT_INFO, NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value *value = ov_value_clone(info);

    if (!par || !value || !ov_value_object_set(par, KEY_INFO, value)) {
        ov_value_free(value);
    } else if (!ov_app_send(self->app, self->socket, msg)) {
        ov_log_error("failed to send the info to the control");
    }

    ov_value_free(msg);
    return true;
}

/*----------------------------------------------------------------------------*/

ov_core_client *ov_core_client_cast(const void *data) {

    if (!data || (OV_CORE_CLIENT_MAGIC_BYTES != ov_magic_u16(data))) return NULL;

    return (ov_core_client *)data;
}

/*----------------------------------------------------------------------------*/

/* Not cut if it is too long: some other user or file was used */
static void copy_string(char *out, size_t size, const ov_value *value,
                        const char *name) {

    const char *str = ov_value_get_string(value);
    size_t len = str ? strlen(str) : 0;

    if (len < size)
        memcpy(out, str ? str : "", len + 1);
    else
        ov_log_error("control client config: %s is too long, ignored", name);
}

/*----------------------------------------------------------------------------*/

ov_core_client_config ov_core_client_config_from_value(const ov_value *input) {

    ov_core_client_config out = {0};

    out.connection = ov_io_socket_config_from_value(input);
    out.plaintext = ov_value_is_true(ov_value_object_get(input, "plaintext"));

    copy_string(out.name, sizeof(out.name), ov_value_object_get(input, "name"),
                "name");

    copy_string(out.login.user, sizeof(out.login.user),
                ov_value_pointer_get(input, "/login/user"), "login/user");

    copy_string(out.login.path, sizeof(out.login.path),
                ov_value_pointer_get(input, "/login/path"), "login/path");

    uint64_t number = 0;

    if (ov_value_get_uint64(ov_value_pointer_get(input, "/limits/retry_usec"),
                            UINT64_MAX, &number))
        out.limits.retry_usec = number;

    if (ov_value_get_uint64(ov_value_pointer_get(input, "/limits/threads"),
                            SIZE_MAX, &number))
        out.limits.threads = (size_t)number;

    return out;
}
