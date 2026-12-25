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
        @file           ov_app_test_helper.h
        @author         Markus Töpfer

        @date           2026-11-06

        Shared test fixtures and helpers for the split ov_app unit test suites.

        ------------------------------------------------------------------------
*/
#ifndef ov_app_test_helper_h
#define ov_app_test_helper_h

#include <ov_test/testrun.h>
#include "ov_app_internal.h"

#include <ov_net/ov_event_loop.h>
#include <ov_base/ov_dir.h>

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static inline char *client_data(const char *type, const char *challenge) {

    char json[512] = {0};
    snprintf(json, sizeof(json),
             "{\"type\":\"%s\",\"challenge\":\"%s\",\"origin\":\"https://localhost\"}",
             type, challenge);

    uint8_t *out = NULL;
    size_t len = 0;
    if (!ov_base64_url_encode((uint8_t *)json, strlen(json), &out, &len))
        return NULL;
    ov_base64_url_strip_equals(out, &len);
    return (char *)out;
}

/*----------------------------------------------------------------------------*/

static inline ov_value *mfa_params(const char *type, const char *challenge) {

    char *cd = client_data(type, challenge);
    ov_value *out = ov_value_object();
    ov_value *res = ov_value_object();
    ov_value_object_set(out, "response", res);
    ov_value_object_set(res, "clientDataJSON", ov_value_string(cd));
    ov_data_pointer_free(cd);
    return out;
}

/*----------------------------------------------------------------------------*/

static inline ov_value *challenge_json(const char *challenge) {

    ov_value *out = ov_value_object();
    ov_value_object_set(out, "challenge", ov_value_string(challenge));
    return out;
}

/*----------------------------------------------------------------------------*/

static inline void set_password_user(ov_app *app, int socket, const char *user) {

    ov_value *data = ov_app_i_login_get(app, socket);
    ov_value_object_set(data, AUTH_KEY_USER, ov_value_string(user));
    ov_value_object_set(data, AUTH_KEY_PASSWORD, ov_value_true());
    ov_app_i_login_set(app, socket, &data);
    ov_value_free(data);
}

/*----------------------------------------------------------------------------*/

static inline void stub_app_init(ov_app *app) {

    memset(app, 0, sizeof(*app));
    app->magic_bytes = MAGIC_BYTES;
    ov_thread_lock_init(&app->connections.lock, 500000);
    app->connections.lock_init = true;
    ov_thread_lock_init(&app->events.lock, 500000);
    app->events.lock_init = true;
}

static inline void stub_app_clear(ov_app *app) {

    if (app->events.lock_init) ov_thread_lock_clear(&app->events.lock);
    if (app->connections.lock_init)
        ov_thread_lock_clear(&app->connections.lock);
}


static inline ov_value *login_msg(const char *uuid, const char *user) {

    ov_value *msg = ov_value_api_message_create("login", uuid, 0);
    ov_value_object_set(msg, "client", ov_value_string("client-1"));
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value_object_set(par, "user", ov_value_string(user));
    ov_value_object_set(par, "password", ov_value_string("secret"));
    return msg;
}

/*----------------------------------------------------------------------------*/

static inline ov_value *user_msg(const char *event, const char *user) {

    ov_value *msg = ov_value_api_message_create(event, "u-1", 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    if (user) ov_value_object_set(par, "user", ov_value_string(user));
    return msg;
}

/*----------------------------------------------------------------------------*/

static inline bool has_challenge(ov_app *app, int socket) {

    ov_value *data = ov_app_i_login_get(app, socket);
    bool out = (NULL != ov_value_pointer_get(data, "/" AUTH_KEY_CHALLENGE));
    ov_value_free(data);
    return out;
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      FIXTURE                                                         #FIXTURE
 *
 *      Full app with ov_io, a TCP listener on 127.0.0.1 and one raw client
 *      connected to it. conn is the server side socket of the client.
 *
 *      ------------------------------------------------------------------------
 */

typedef struct {

    pthread_mutex_t lock;

    int calls;
    int socket;
    char event[64];
    ov_value *last;

    int connected;
    int connected_socket;
    int closed;
    int closed_socket;

    /* result of a register attempt from within a callback */
    int nested_register;

} capture;

/*----------------------------------------------------------------------------*/

typedef struct {

    char dir[PATH_MAX];

    ov_event_loop *loop;
    ov_io *io;
    ov_app *app;

    ov_io_socket_config listener_config;
    int listener;
    int client;
    int conn;

    capture cap;

    bool set_up; // to be torn down

} fixture;

/* The fixture of a test. It is torn down whenever the test returns, also by a
 * failed check: the threads of the app used the capture on the stack of a
 * test which was gone, and the use after return hid the check. */
#define FIXTURE(name)                                                          \
    __attribute__((cleanup(fixture_teardown))) fixture name = {0}

static inline void fixture_teardown(fixture *f);

/*----------------------------------------------------------------------------*/

static inline void capture_init(capture *cap) {

    memset(cap, 0, sizeof(*cap));
    pthread_mutex_init(&cap->lock, NULL);
    cap->nested_register = -1;
}

/*----------------------------------------------------------------------------*/

static inline void capture_clear(capture *cap) {

    pthread_mutex_lock(&cap->lock);
    cap->last = ov_value_free(cap->last);
    pthread_mutex_unlock(&cap->lock);
    pthread_mutex_destroy(&cap->lock);
}

/*----------------------------------------------------------------------------*/

static inline int capture_calls(capture *cap) {

    pthread_mutex_lock(&cap->lock);
    int calls = cap->calls;
    pthread_mutex_unlock(&cap->lock);
    return calls;
}

/*----------------------------------------------------------------------------*/

static inline void cb_capture_event(void *userdata, const char *name, int socket,
                             const ov_value *input) {

    capture *cap = userdata;

    pthread_mutex_lock(&cap->lock);
    cap->calls++;
    cap->socket = socket;
    snprintf(cap->event, sizeof(cap->event), "%s", name ? name : "");
    cap->last = ov_value_free(cap->last);
    ov_value_copy((void **)&cap->last, input);
    pthread_mutex_unlock(&cap->lock);
}

/*----------------------------------------------------------------------------*/


static inline void cb_connected_capture(void *userdata, int socket) {

    capture *cap = userdata;
    pthread_mutex_lock(&cap->lock);
    cap->connected++;
    cap->connected_socket = socket;
    pthread_mutex_unlock(&cap->lock);
}

/*----------------------------------------------------------------------------*/

static inline void cb_close_capture(void *userdata, int socket) {

    capture *cap = userdata;
    pthread_mutex_lock(&cap->lock);
    cap->closed++;
    cap->closed_socket = socket;
    pthread_mutex_unlock(&cap->lock);
}

/*----------------------------------------------------------------------------*/

static inline bool wait_calls(fixture *f, int calls) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {

        if (capture_calls(&f->cap) >= calls) return true;
        ov_event_loop_run(f->loop, 10000);
    }

    return capture_calls(&f->cap) >= calls;
}

/*----------------------------------------------------------------------------*/

static inline bool client_send(fixture *f, const char *str) {

    ssize_t len = strlen(str);
    return len == send(f->client, str, len, 0);
}

/*----------------------------------------------------------------------------*/

/**
    Receive the next JSON message on the raw client, NULL on timeout (~30s).
    Only one message is expected to be in flight.

    The time is the one of a slow check: the password of a user unknown to
    the DB is checked against a hash made first (two key derivations), which
    under ASan, next to other tests, took more than the 3s waited before.
*/
static inline ov_value *client_recv(fixture *f) {

    char buf[16000] = {0};
    size_t len = 0;

    for (size_t i = 0; i < 3000; ++i) {

        ov_event_loop_run(f->loop, 10000);

        ssize_t r = recv(f->client, buf + len, sizeof(buf) - 1 - len, 0);
        if (r > 0) {
            len += (size_t)r;
            /* Extract the first complete JSON object from the stream */
            size_t depth = 0;
            bool in_str = false;
            bool esc = false;
            size_t start = 0;
            bool started = false;
            for (size_t j = 0; j < len; ++j) {
                char c = buf[j];
                if (!started) {
                    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
                    if (c == '{' || c == '[') {
                        started = true;
                        start = j;
                        depth = 1;
                    } else {
                        break;
                    }
                } else if (in_str) {
                    if (esc) esc = false;
                    else if (c == '\\') esc = true;
                    else if (c == '"') in_str = false;
                } else {
                    if (c == '"') in_str = true;
                    else if (c == '{' || c == '[') depth++;
                    else if (c == '}' || c == ']') {
                        if (--depth == 0) {
                            ov_value *out = ov_value_json_parse(
                                buf + start, j - start + 1,
                                ov_value_config_default(), NULL);
                            if (out) return out;
                            break;
                        }
                    }
                }
            }
        }
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/**
    Check nothing is received on the client within ~100ms.
*/
static inline bool client_recv_nothing(fixture *f) {

    char buf[1024];

    for (size_t i = 0; i < 10; ++i) {

        ov_event_loop_run(f->loop, 10000);
        if (recv(f->client, buf, sizeof(buf), 0) > 0) return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static inline bool fixture_setup(fixture *f, ov_vocs_db *db,
                          uint64_t threadlock_timeout_usec) {

    memset(f, 0, sizeof(*f));
    f->listener = -1;
    f->client = -1;
    f->set_up = true;
    capture_init(&f->cap);

    snprintf(f->dir, sizeof(f->dir), "%s", "/tmp/ov_app_test_XXXXXX");
    if (!mkdtemp(f->dir)) return false;

    f->loop = ov_event_loop_default(ov_event_loop_config_default());
    if (!f->loop) return false;

    f->io = ov_io_create((ov_io_config){
        .loop = f->loop, .limits.reconnect_interval_usec = 50000});
    if (!f->io) return false;

    ov_app_config config = {.loop = f->loop, .io = f->io, .db = db};
    config.limits.threads = 4;
    config.limits.threadlock_timeout_usec = threadlock_timeout_usec;
    config.callbacks.userdata = &f->cap;
    config.callbacks.connected = cb_connected_capture;
    config.callbacks.close = cb_close_capture;
    snprintf(config.name, sizeof(config.name), "%s", "test_app");
    snprintf(config.session, sizeof(config.session), "%s", f->dir);

    f->app = ov_app_create(config);
    if (!f->app) return false;

    if (!ov_app_register(f->app, "hello", &f->cap, cb_capture_event))
        return false;

    f->listener_config = (ov_io_socket_config){
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"})};

    f->listener = ov_app_open_listener(f->app, f->listener_config);
    if (-1 == f->listener) return false;

    f->client = ov_socket_create(f->listener_config.socket, true, NULL);
    if (-1 == f->client) return false;

    /* a blocking client would hang the test in recv: fail instead */
    if (!ov_socket_ensure_nonblocking(f->client)) return false;

    /* learn the server side socket by a first message */
    if (!client_send(f, "{\"event\":\"hello\",\"uuid\":\"h-1\"}"))
        return false;

    if (!wait_calls(f, 1)) return false;

    pthread_mutex_lock(&f->cap.lock);
    f->conn = f->cap.socket;
    f->cap.calls = 0;
    f->cap.last = ov_value_free(f->cap.last);
    pthread_mutex_unlock(&f->cap.lock);

    /* The first message is the one of the fixture: a test starts as an app
     * which processed no event yet (plugins are loaded then only) */
    if (!lock(&f->app->events.lock)) return false;
    f->app->events.started = false;
    unlock(&f->app->events.lock);

    return f->conn > 0;
}

/*----------------------------------------------------------------------------*/

static inline void fixture_teardown(fixture *f) {

    if (!f->set_up) return;
    f->set_up = false;

    if (-1 != f->client) close(f->client);

    /* io first, it may call back into the app on connection close */
    f->io = ov_io_free(f->io);
    f->app = ov_app_free(f->app);
    f->loop = ov_event_loop_free(f->loop);

    capture_clear(&f->cap);

    if (f->dir[0]) ov_dir_tree_remove(f->dir);
}

/*----------------------------------------------------------------------------*/

static inline ov_value *event_msg(const char *event, const char *uuid) {

    ov_value *msg = ov_value_api_message_create(event, uuid, 0);
    ov_value_object_set(msg, "client", ov_value_string("client-1"));
    return msg;
}

/*----------------------------------------------------------------------------*/

static inline ov_value *login_params_msg(const char *uuid, const char *user,
                                       const char *pass) {

    ov_value *msg = event_msg("login", uuid);
    ov_value *par = ov_value_api_set_parameter(msg);
    if (user) ov_value_object_set(par, "user", ov_value_string(user));
    if (pass) ov_value_object_set(par, "password", ov_value_string(pass));
    return msg;
}

/*----------------------------------------------------------------------------*/

static inline bool is_error(const ov_value *msg, uint64_t code) {

    return msg && ov_value_api_get_error(msg) &&
           (code == ov_value_api_get_error_code(msg));
}

/*----------------------------------------------------------------------------*/

static inline bool is_success(const ov_value *msg, const char *uuid) {

    return msg && !ov_value_api_get_error(msg) &&
           ov_value_api_get_response(msg) &&
           (0 == ov_string_compare(uuid, ov_value_api_get_uuid(msg)));
}

/*----------------------------------------------------------------------------*/

static inline ov_vocs_db *app_test_db(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    if (!db) goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain1",
                                  OV_VOCS_DB_SCOPE_DOMAIN, NULL))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "alice",
                                  OV_VOCS_DB_SCOPE_DOMAIN, "domain1"))
        goto error;

    if (!ov_vocs_db_set_password(db, "alice", "secret")) goto error;

    return db;
error:
    ov_vocs_db_free(db);
    return NULL;
}


/* Marks user of domain as one imported from LDAP ("ldap" : true) or not
 * (ldap false: a local user), which the API of the DB does not set */
static inline bool app_test_set_ldap(ov_vocs_db *db, const char *domain,
                                     const char *user, bool ldap) {

    ov_value *all = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    ov_value *entry = ov_value_object_get(
        ov_value_object_get(ov_value_object_get(all, domain), "users"), user);

    if (!entry ||
        !ov_value_object_set(entry, "ldap",
                             ldap ? ov_value_true() : ov_value_false()) ||
        !ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, all)) {
        ov_value_free(all);
        return false;
    }

    return ldap == ov_vocs_db_user_is_ldap(db, user);
}

static inline bool app_test_mark_ldap(ov_vocs_db *db, const char *domain,
                                      const char *user) {

    return app_test_set_ldap(db, domain, user, true);
}

/* A directory for the auth of a fixture (see ov_auth_i_swap_ldap): it
 * checks the passwords of the DB given to app_test_fake_ldap, at once within
 * the calling thread, as LDAP within the loop */

static inline ov_vocs_db **app_test_fake_ldap_db(void) {
    static ov_vocs_db *db = NULL;
    return &db;
}

static inline bool app_test_fake_ldap_password(ov_ldap *self,
                                               const char *user,
                                               const char *password,
                                               const char *uuid,
                                               ov_ldap_auth_callback cb) {

    ov_vocs_db *db = *app_test_fake_ldap_db();
    if (!self || !db || !user || !password || !uuid) return false;

    ov_ldap_auth_result result = ov_vocs_db_authenticate(db, user, password)
                                     ? OV_LDAP_AUTH_GRANTED
                                     : OV_LDAP_AUTH_REJECTED;

    if (cb.callback) cb.callback(cb.userdata, uuid, result);
    return true;
}

static inline ov_ldap *app_test_fake_ldap_free(ov_ldap *self) {
    (void)self;
    return NULL;
}

static inline ov_ldap *app_test_fake_ldap(ov_vocs_db *db) {

    static ov_ldap fake = {.magic_byte = OV_LDAP_MAGIC_BYTE,
                           .free = app_test_fake_ldap_free,
                           .authenticate.password =
                               app_test_fake_ldap_password};

    *app_test_fake_ldap_db() = db;
    return &fake;
}

static inline bool run_until_closed(fixture *f) {

    for (size_t i = 0; i < 200; ++i) {
        ov_event_loop_run(f->loop, 10000);
        pthread_mutex_lock(&f->cap.lock);
        bool closed = (0 < f->cap.closed);
        pthread_mutex_unlock(&f->cap.lock);
        if (closed) return true;
    }
    return false;
}

/*----------------------------------------------------------------------------*/


static inline int connect_client(fixture *f) {

    int socket = ov_socket_create(f->listener_config.socket, true, NULL);
    if (-1 == socket) return -1;

    /* never go on with a blocking socket */
    if (!ov_socket_ensure_nonblocking(socket)) {
        close(socket);
        return -1;
    }

    ov_event_loop_run(f->loop, 5000);
    return socket;
}

static inline bool send_str(int socket, const char *str) {

    return (ssize_t)strlen(str) == send(socket, str, strlen(str), MSG_NOSIGNAL);
}

/* With small queues each connection is served nevertheless */

static inline void set_flags(ov_app *app, int socket, bool password, bool mfa,
                             const char *interest) {

    ov_value *data = ov_app_i_login_get(app, socket);
    ov_value_object_set(data, AUTH_KEY_PASSWORD,
                       password ? ov_value_true() : ov_value_false());
    ov_value_object_set(data, AUTH_KEY_MFA,
                       mfa ? ov_value_true() : ov_value_false());
    ov_app_i_login_set(app, socket, &data);
    ov_value_free(data);

    if (interest) ov_app_set_interest(app, socket, interest, true);
}

#endif /* ov_app_test_helper_h */
