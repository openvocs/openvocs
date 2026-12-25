/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ice_proxy_vocs_app_test.c
        @author         Markus

        @date           2024-05-08


        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_vocs_app.c"
#include <ov_base/ov_time.h>
#include <ov_test/testrun.h>

#include <fcntl.h>
#include <sys/socket.h>

/* (of this process: the test may run more than once at the same time) */
static char test_login_path[100] = {0};

/* Deadline for what is to happen, nothing but a defect reaches it */
#define WAIT_MAX_USECS (60ULL * 1000 * 1000)

static bool write_test_password(const char *path) {

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (-1 == fd) return false;
    bool ok = (7 == write(fd, "secret\n", 7));
    close(fd);
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_case(void) {
    testrun(1 == 1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_app_config_from_value(void) {

    /* "cc" replaced the manager, with nothing if not set */

    ov_value *v = ov_value_json_decode("{\"proxy\":{\"manager\":"
                                      "{\"host\":\"127.0.0.1\","
                                      "\"port\":12345,\"type\":\"TCP\"},"
                                      "\"login\":{\"path\":\"/etc/pw\"}}}");
    testrun(v);

    ov_ice_proxy_vocs_app_config config =
        ov_ice_proxy_vocs_app_config_from_value(v);

    testrun(12345 == config.manager.port);
    testrun(0 == strcmp("127.0.0.1", config.manager.host));
    testrun(TCP == config.manager.type);

    // The password the manager requires
    testrun(0 == strcmp("/etc/pw", config.login.path));

    v = ov_value_free(v);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_ice_proxy_vocs_app test_app(void) {

    // nothing to send to, no proxy: every request fails
    ov_ice_proxy_vocs_app app = {0};
    app.magic_bytes = ov_ice_proxy_vocs_APP_MAGIC_BYTES;
    return app;
}

/*----------------------------------------------------------------------------*/

int test_cb_event_ice_session_drop(void) {

    ov_ice_proxy_vocs_app app = test_app();

    /* A message without a session aborted with OV_ASSERT(id) */

    ov_value *input = ov_value_json_decode(
        "{\"event\":\"ice_session_drop\",\"uuid\":\"1\",\"parameter\":{}}");
    testrun(input);
    cb_event_ice_session_drop(&app, "ice_session_drop", 7, input);
    input = ov_value_free(input);

    input = ov_value_json_decode("{\"event\":\"ice_session_drop\",\"uuid\":\"1\"}");
    testrun(input);
    cb_event_ice_session_drop(&app, "ice_session_drop", 7, input);
    input = ov_value_free(input);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cb_event_ice_session_update(void) {

    ov_ice_proxy_vocs_app app = test_app();

    static const char template[] =
        "{\"event\":\"ice_session_update\",\"uuid\":\"1\","
        "\"parameter\":{\"type\":\"%s\",\"session\":\"1\","
        "\"sdp\":\"v=0\\r\\no=- 0 0 IN IP4 0.0.0.0\\r\\ns=-\\r\\n"
        "t=0 0\\r\\nm=audio 9 UDP/TLS/RTP/SAVPF 100\\r\\n\"}}";

    char buffer[1024];

    /* An unknown type aborted with OV_ASSERT(1 == 0), the SDP leaked with
     * any error: LeakSanitizer tells */

    const char *types[] = {"unknown", "answer", "offer"};

    for (size_t i = 0; i < 3; i++) {

        snprintf(buffer, sizeof(buffer), template, types[i]);
        ov_value *input = ov_value_json_decode(buffer);
        testrun(input);
        cb_event_ice_session_update(&app, "ice_session_update", 7, input);
        input = ov_value_free(input);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_ice_proxy_vocs_app_config
app_config(ov_event_loop *loop, ov_io *io, ov_socket_configuration manager) {

    ov_ice_proxy_vocs_app_config c = {0};

    c.loop = loop;
    c.io = io;
    c.manager = manager;
    snprintf(c.login.path, sizeof(c.login.path), "%s", test_login_path);

    c.proxy.multiplexing = true;
    c.proxy.socket.internal =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP};
    c.proxy.proxy.external =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP};
    strcpy(c.proxy.proxy.config.dtls.cert, OV_TEST_CERT);
    strcpy(c.proxy.proxy.config.dtls.key, OV_TEST_CERT_KEY);

    return c;
}

/*----------------------------------------------------------------------------*/

static int accept_manager_connection(ov_event_loop *loop, int listener) {

    // (more than the reconnect interval and its jitter)
    const uint64_t deadline = ov_time_get_current_time_usecs() + WAIT_MAX_USECS;

    while (ov_time_get_current_time_usecs() < deadline) {

        loop->run(loop, 10000);

        int fd = accept(listener, NULL, NULL);
        if (fd >= 0)
            return fd;
    }

    return -1;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_app_create(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration manager = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int listener = ov_socket_create(manager, false, NULL);
    testrun(listener >= 0);
    testrun(ov_socket_ensure_nonblocking(listener));

    // The proxy could not be created: no app, which would register as one
    ov_ice_proxy_vocs_app_config config = app_config(loop, io, manager);
    strcpy(config.proxy.proxy.config.dtls.cert, "/nonexistent.crt");
    testrun(NULL == ov_ice_proxy_vocs_app_create(config));

    // Without a manager nobody would use us
    config = app_config(loop, io, (ov_socket_configuration){0});
    testrun(NULL == ov_ice_proxy_vocs_app_create(config));

    // Without login.path or with unreadable login.path: refused
    config = app_config(loop, io, manager);
    config.login.path[0] = 0;
    testrun(NULL == ov_ice_proxy_vocs_app_create(config));

    config = app_config(loop, io, manager);
    snprintf(config.login.path, sizeof(config.login.path), "%s",
             "/nonexistent/password");
    testrun(NULL == ov_ice_proxy_vocs_app_create(config));

    // Non-loopback plain TCP cc socket without plaintext: refused
    config = app_config(loop, io, manager);
    config.cc.socket =
        (ov_socket_configuration){.type = TCP, .host = "192.0.2.1", .port = 1};
    config.plaintext = false;
    testrun(NULL == ov_ice_proxy_vocs_app_create(config));

    config = app_config(loop, io, manager);
    ov_ice_proxy_vocs_app *app = ov_ice_proxy_vocs_app_create(config);
    testrun(app);

    int conn = accept_manager_connection(loop, listener);
    testrun(conn >= 0);

    uint64_t start = ov_time_get_current_time_usecs();

    while ((app->socket < 0) &&
           (ov_time_get_current_time_usecs() - start < WAIT_MAX_USECS))
        loop->run(loop, 10000);

    testrun(app->socket >= 0);
    int socket = app->socket;

    // Success response and ignored register request keep the socket open
    ov_value *msg = ov_ice_proxy_vocs_msg_register(app->uuid);
    testrun(msg);
    ov_value *res = ov_value_api_create_success_response(msg);
    cb_event_register(app, OV_KEY_REGISTER, socket, res);
    res = ov_value_free(res);
    cb_event_register(app, OV_KEY_REGISTER, socket, msg);
    testrun(socket == app->socket);

    // Sessions created by the manager

    ov_ice_proxy_vocs_session_data data[2] = {0};
    data[0] = ov_ice_proxy_vocs_create_session(app->proxy);
    data[1] = ov_ice_proxy_vocs_create_session(app->proxy);
    testrun(data[0].uuid[0] && data[1].uuid[0]);
    testrun(2 == ov_ice_proxy_vocs_count_sessions(app->proxy));

    // Another socket closed: the sessions stay
    cb_close(app, socket + 1000);
    testrun(2 == ov_ice_proxy_vocs_count_sessions(app->proxy));
    testrun(socket == app->socket);

    // Refused register closes the socket (triggering reconnect) and drops sessions
    res = ov_value_api_create_error_response(msg, OV_ERROR_CODE_AUTH,
                                             OV_ERROR_DESC_AUTH);
    cb_event_register(app, OV_KEY_REGISTER, socket, res);
    res = ov_value_free(res);
    msg = ov_value_free(msg);

    start = ov_time_get_current_time_usecs();

    while ((app->socket >= 0) &&
           (ov_time_get_current_time_usecs() - start < WAIT_MAX_USECS))
        loop->run(loop, 10000);

    testrun(-1 == app->socket);
    testrun(0 == ov_ice_proxy_vocs_count_sessions(app->proxy));
    close(conn);

    ov_ice_proxy_vocs_session_data_clear(&data[0]);
    ov_ice_proxy_vocs_session_data_clear(&data[1]);

    // We connect again
    conn = accept_manager_connection(loop, listener);
    testrun(conn >= 0);
    close(conn);

    testrun(NULL == ov_ice_proxy_vocs_app_free(app));
    testrun(NULL == ov_io_free(io));
    close(listener);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An app connected to a manager of the test: what the app sends is read
 * from the connection of the manager */

typedef struct {

    ov_event_loop *loop;
    ov_io *io;
    int listener;
    int conn;
    ov_ice_proxy_vocs_app *app;

    char buffer[64000];
    size_t used;

} Manager;

/*----------------------------------------------------------------------------*/

static bool manager_setup(Manager *m) {

    memset(m, 0, sizeof(Manager));
    m->listener = -1;
    m->conn = -1;

    m->loop = ov_event_loop_default(ov_event_loop_config_default());
    if (!m->loop)
        return false;

    m->io = ov_io_create((ov_io_config){.loop = m->loop});
    if (!m->io)
        return false;

    ov_socket_configuration manager = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    m->listener = ov_socket_create(manager, false, NULL);
    if (m->listener < 0)
        return false;
    ov_socket_ensure_nonblocking(m->listener);

    m->app = ov_ice_proxy_vocs_app_create(app_config(m->loop, m->io, manager));
    if (!m->app)
        return false;

    m->conn = accept_manager_connection(m->loop, m->listener);
    if (m->conn < 0)
        return false;
    ov_socket_ensure_nonblocking(m->conn);

    const uint64_t start = ov_time_get_current_time_usecs();

    while ((m->app->socket < 0) &&
           (ov_time_get_current_time_usecs() - start < WAIT_MAX_USECS))
        m->loop->run(m->loop, 10000);

    return m->app->socket >= 0;
}

/*----------------------------------------------------------------------------*/

static void manager_clear(Manager *m) {

    m->app = ov_ice_proxy_vocs_app_free(m->app);
    if (m->conn >= 0)
        close(m->conn);
    if (m->listener >= 0)
        close(m->listener);
    m->io = ov_io_free(m->io);
    if (m->loop)
        m->loop = ov_event_loop_free(m->loop);
}

/*----------------------------------------------------------------------------*/

/* The next JSON object of the buffer, NULL if none complete */
static ov_value *manager_next(Manager *m) {

    int depth = 0;
    bool string = false;
    bool escape = false;
    size_t start = 0;

    while ((start < m->used) && ('{' != m->buffer[start]))
        start++;

    for (size_t i = start; i < m->used; i++) {

        char c = m->buffer[i];

        if (string) {
            if (escape)
                escape = false;
            else if ('\\' == c)
                escape = true;
            else if ('"' == c)
                string = false;
            continue;
        }

        if ('"' == c) {
            string = true;
        } else if ('{' == c) {
            depth++;
        } else if ('}' == c) {
            depth--;
            if (0 == depth) {
                char *json = strndup(m->buffer + start, i + 1 - start);
                memmove(m->buffer, m->buffer + i + 1, m->used - i - 1);
                m->used -= i + 1;
                ov_value *v = ov_value_json_decode(json);
                free(json);
                return v;
            }
        }
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The message sent to the manager with the uuid or event given */
static ov_value *manager_read_until(Manager *m, const char *uuid,
                                    const char *event, uint64_t usecs) {

    const uint64_t start = ov_time_get_current_time_usecs();

    // (each takes 1 ms: at least 20 of them)
    for (size_t i = 0;
         (i < 20) || (ov_time_get_current_time_usecs() - start < usecs); i++) {

        ov_value *v = NULL;
        while ((v = manager_next(m))) {

            const char *u = ov_value_api_get_uuid(v);
            const char *e = ov_value_api_get_event(v);

            if (uuid && u && (0 == strcmp(u, uuid)))
                return v;
            if (event && e && (0 == strcmp(e, event)))
                return v;

            v = ov_value_free(v);
        }

        m->loop->run(m->loop, 1000);

        ssize_t n = recv(m->conn, m->buffer + m->used,
                         sizeof(m->buffer) - m->used - 1, 0);
        if (n > 0)
            m->used += n;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *manager_read(Manager *m, const char *uuid, const char *event) {

    return manager_read_until(m, uuid, event, WAIT_MAX_USECS);
}

/* Nothing sent: a short wait only */
static bool manager_read_none(Manager *m, const char *uuid) {

    ov_value *v = manager_read_until(m, uuid, NULL, 0);
    bool none = (NULL == v);
    v = ov_value_free(v);
    return none;
}

/*----------------------------------------------------------------------------*/

typedef void (*event_cb)(void *, const char *, int, const ov_value *);

/* Calls the callback with the JSON given, returns the code of the error
 * response, 0 for success, -1 if nothing was answered. The response is
 * returned in out if given. */
static int64_t request(Manager *m, event_cb cb, const char *json,
                       ov_value **out) {

    ov_value *input = ov_value_json_decode(json);
    if (!input)
        return -2;

    cb(m->app, ov_value_api_get_event(input), m->app->socket, input);

    ov_value *response = manager_read(m, ov_value_api_get_uuid(input), NULL);
    input = ov_value_free(input);

    if (!response)
        return -1;

    int64_t code = ov_value_api_get_error_code(response);

    if (out)
        *out = response;
    else
        response = ov_value_free(response);

    return code;
}

/*----------------------------------------------------------------------------*/

static const char *response_string(const ov_value *response, const char *key) {

    return ov_value_get_string(
        ov_value_object_get(ov_value_api_get_response(response), key));
}

/*----------------------------------------------------------------------------*/

/* A new session of the proxy, its id in id */
static bool create_session(Manager *m, char *id) {

    ov_value *response = NULL;
    if (0 != request(m, cb_event_ice_session_create,
                     "{\"event\":\"ice_session_create\",\"uuid\":\"c\","
                     "\"parameter\":{\"type\":\"offer\"}}",
                     &response))
        return false;

    const char *session = response_string(response, OV_KEY_SESSION);
    if (session)
        strcpy(id, session);
    response = ov_value_free(response);
    return session != NULL;
}

/*----------------------------------------------------------------------------*/

int test_app_session_create(void) {

    Manager m;
    testrun(manager_setup(&m));

    // our register was sent at connect
    ov_value *reg = manager_read(&m, NULL, OV_VALUE_API_REGISTER);
    testrun(reg);
    testrun(0 == strcmp(m.app->uuid,
                        ov_value_get_string(ov_value_pointer_get(
                            reg, "/" OV_KEY_PARAMETER "/" OV_KEY_UUID))));
    reg = ov_value_free(reg);

    // no parameter
    testrun(OV_ERROR_CODE ==
            request(&m, cb_event_ice_session_create,
                    "{\"event\":\"ice_session_create\",\"uuid\":\"1\"}", NULL));

    // not an offer
    testrun(OV_ERROR_CODE ==
            request(&m, cb_event_ice_session_create,
                    "{\"event\":\"ice_session_create\",\"uuid\":\"2\","
                    "\"parameter\":{\"type\":\"answer\"}}",
                    NULL));
    testrun(0 == ov_ice_proxy_vocs_count_sessions(m.app->proxy));

    ov_value *response = NULL;
    testrun(0 == request(&m, cb_event_ice_session_create,
                         "{\"event\":\"ice_session_create\",\"uuid\":\"3\","
                         "\"parameter\":{\"type\":\"offer\"}}",
                         &response));

    testrun(0 == strcmp("offer", response_string(response, OV_KEY_TYPE)));
    const char *id = response_string(response, OV_KEY_SESSION);
    testrun(id);
    testrun(ov_value_object_get(ov_value_api_get_response(response), OV_KEY_SDP));
    testrun(
        ov_value_object_get(ov_value_api_get_response(response), OV_KEY_PROXY));
    testrun(1 == ov_ice_proxy_vocs_count_sessions(m.app->proxy));
    response = ov_value_free(response);

    // invalid calls are ignored
    ov_value *input = ov_value_json_decode(
        "{\"event\":\"ice_session_create\",\"uuid\":\"4\","
        "\"parameter\":{\"type\":\"offer\"}}");
    cb_event_ice_session_create(NULL, "x", m.app->socket, input);
    cb_event_ice_session_create(m.app, "x", -1, input);
    cb_event_ice_session_create(m.app, "x", m.app->socket, NULL);
    testrun(manager_read_none(&m, "4"));
    testrun(1 == ov_ice_proxy_vocs_count_sessions(m.app->proxy));
    input = ov_value_free(input);

    manager_clear(&m);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_app_session_drop(void) {

    Manager m;
    testrun(manager_setup(&m));

    char id[100] = {0};
    testrun(create_session(&m, id));
    testrun(1 == ov_ice_proxy_vocs_count_sessions(m.app->proxy));

    // no session
    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_ice_session_drop,
                    "{\"event\":\"ice_session_drop\",\"uuid\":\"1\","
                    "\"parameter\":{}}",
                    NULL));
    testrun(1 == ov_ice_proxy_vocs_count_sessions(m.app->proxy));

    char json[500];
    snprintf(json, sizeof(json),
             "{\"event\":\"ice_session_drop\",\"uuid\":\"2\","
             "\"parameter\":{\"session\":\"%s\"}}",
             id);

    ov_value *response = NULL;
    testrun(0 == request(&m, cb_event_ice_session_drop, json, &response));
    testrun(0 == strcmp(id, response_string(response, OV_KEY_SESSION)));
    response = ov_value_free(response);
    testrun(0 == ov_ice_proxy_vocs_count_sessions(m.app->proxy));

    ov_value *input = ov_value_json_decode(json);
    cb_event_ice_session_drop(NULL, "x", m.app->socket, input);
    cb_event_ice_session_drop(m.app, "x", -1, input);
    cb_event_ice_session_drop(m.app, "x", m.app->socket, NULL);
    input = ov_value_free(input);

    manager_clear(&m);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_app_session_update(void) {

    Manager m;
    testrun(manager_setup(&m));

    char id[100] = {0};
    testrun(create_session(&m, id));

    // no parameter
    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_ice_session_update,
                    "{\"event\":\"ice_session_update\",\"uuid\":\"1\"}", NULL));

    // no SDP
    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_ice_session_update,
                    "{\"event\":\"ice_session_update\",\"uuid\":\"2\","
                    "\"parameter\":{\"type\":\"answer\",\"session\":\"x\"}}",
                    NULL));

    static const char template[] =
        "{\"event\":\"ice_session_update\",\"uuid\":\"%s\","
        "\"parameter\":{\"type\":\"%s\"%s%s%s,"
        "\"sdp\":\"v=0\\r\\no=- 0 0 IN IP4 0.0.0.0\\r\\ns=-\\r\\n"
        "t=0 0\\r\\nm=audio 9 UDP/TLS/RTP/SAVPF 100\\r\\n\"}}";

    char json[1000];

    // no session
    snprintf(json, sizeof(json), template, "3", "answer", "", "", "");
    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_ice_session_update, json, NULL));

    // offers are not implemented
    snprintf(json, sizeof(json), template, "4", "offer", ",\"session\":\"", id,
             "\"");
    testrun(OV_ERROR_CODE_NOT_IMPLEMENTED ==
            request(&m, cb_event_ice_session_update, json, NULL));

    // unknown type
    snprintf(json, sizeof(json), template, "5", "unknown", ",\"session\":\"",
             id, "\"");
    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_ice_session_update, json, NULL));

    // unknown session
    snprintf(json, sizeof(json), template, "6", "answer", ",\"session\":\"",
             "unknown", "\"");
    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            request(&m, cb_event_ice_session_update, json, NULL));

    // an answer to the session
    snprintf(json, sizeof(json),
             "{\"event\":\"ice_session_update\",\"uuid\":\"7\","
             "\"parameter\":{\"type\":\"answer\",\"session\":\"%s\","
             "\"sdp\":\"v=0\\r\\no=- 1 1 IN IP4 127.0.0.1\\r\\ns=-\\r\\n"
             "t=0 0\\r\\na=ice-options:trickle\\r\\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\\r\\n"
             "c=IN IP4 127.0.0.1\\r\\n"
             "a=ice-ufrag:abcd\\r\\na=ice-pwd:0123456789012345678901\\r\\n"
             "a=setup:active\\r\\n"
             "a=fingerprint:sha-256 "
             "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"
             "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\\r\\n"
             "a=ssrc:1234 cname:x\\r\\n\"}}",
             id);

    ov_value *response = NULL;
    testrun(0 == request(&m, cb_event_ice_session_update, json, &response));
    testrun(0 == strcmp(id, response_string(response, OV_KEY_SESSION)));
    response = ov_value_free(response);

    ov_value *input = ov_value_json_decode(json);
    cb_event_ice_session_update(NULL, "x", m.app->socket, input);
    cb_event_ice_session_update(m.app, "x", -1, input);
    cb_event_ice_session_update(m.app, "x", m.app->socket, NULL);

    /* state requests are not implemented: answered as such (they got no
     * response at all) */
    cb_event_ice_session_state(NULL, "x", m.app->socket, input);
    cb_event_ice_session_state(m.app, "x", m.app->socket, NULL);
    cb_event_ice_session_state(m.app, "x", -1, input);
    testrun(manager_read_none(&m, "7"));
    input = ov_value_free(input);

    testrun(OV_ERROR_CODE_NOT_IMPLEMENTED ==
            request(&m, cb_event_ice_session_state,
                    "{\"event\":\"ice_session_state\",\"uuid\":\"8\"}",
                    NULL));

    manager_clear(&m);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_app_candidates(void) {

    Manager m;
    testrun(manager_setup(&m));

    char id[100] = {0};
    testrun(create_session(&m, id));

    // no parameter
    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_ice_candidate,
                    "{\"event\":\"candidate\",\"uuid\":\"1\"}", NULL));

    // no session
    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_ice_candidate,
                    "{\"event\":\"candidate\",\"uuid\":\"2\","
                    "\"parameter\":{\"ufrag\":\"abcd\",\"candidate\":"
                    "\"candidate:1 1 UDP 2130706431 127.0.0.1 9 typ host\"}}",
                    NULL));

    char json[1000];

    // no ufrag
    snprintf(json, sizeof(json),
             "{\"event\":\"candidate\",\"uuid\":\"3\",\"parameter\":{"
             "\"session\":\"%s\",\"candidate\":"
             "\"candidate:1 1 UDP 2130706431 127.0.0.1 9 typ host\"}}",
             id);
    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_ice_candidate, json, NULL));

    // not a candidate
    snprintf(json, sizeof(json),
             "{\"event\":\"candidate\",\"uuid\":\"4\",\"parameter\":{"
             "\"session\":\"%s\",\"ufrag\":\"abcd\",\"candidate\":"
             "\"something else\"}}",
             id);
    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_ice_candidate, json, NULL));

    // unknown session
    testrun(OV_ERROR_CODE_CANDIDATE_PROCESSING ==
            request(&m, cb_event_ice_candidate,
                    "{\"event\":\"candidate\",\"uuid\":\"5\","
                    "\"parameter\":{\"session\":\"unknown\","
                    "\"ufrag\":\"abcd\",\"candidate\":"
                    "\"candidate:1 1 UDP 2130706431 127.0.0.1 9 typ host\"}}",
                    NULL));

    snprintf(json, sizeof(json),
             "{\"event\":\"candidate\",\"uuid\":\"6\",\"parameter\":{"
             "\"session\":\"%s\",\"ufrag\":\"abcd\",\"sdpMLineIndex\":0,"
             "\"candidate\":"
             "\"candidate:1 1 UDP 2130706431 127.0.0.1 9 typ host\"}}",
             id);
    ov_value *response = NULL;
    testrun(0 == request(&m, cb_event_ice_candidate, json, &response));
    testrun(0 == strcmp(id, response_string(response, OV_KEY_SESSION)));
    response = ov_value_free(response);

    ov_value *input = ov_value_json_decode(json);
    cb_event_ice_candidate(NULL, "x", m.app->socket, input);
    cb_event_ice_candidate(m.app, "x", -1, input);
    cb_event_ice_candidate(m.app, "x", m.app->socket, NULL);
    input = ov_value_free(input);

    // end of candidates

    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_ice_end_of_candidates,
                    "{\"event\":\"end-of-candidates\",\"uuid\":\"7\"}", NULL));

    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_ice_end_of_candidates,
                    "{\"event\":\"end-of-candidates\",\"uuid\":\"8\","
                    "\"parameter\":{}}",
                    NULL));

    testrun(OV_ERROR_CODE_CANDIDATE_PROCESSING ==
            request(&m, cb_event_ice_end_of_candidates,
                    "{\"event\":\"end-of-candidates\",\"uuid\":\"9\","
                    "\"parameter\":{\"session\":\"unknown\"}}",
                    NULL));

    snprintf(json, sizeof(json),
             "{\"event\":\"end-of-candidates\",\"uuid\":\"10\","
             "\"parameter\":{\"session\":\"%s\"}}",
             id);
    testrun(0 == request(&m, cb_event_ice_end_of_candidates, json, &response));
    testrun(0 == strcmp(id, response_string(response, OV_KEY_SESSION)));
    response = ov_value_free(response);

    input = ov_value_json_decode(json);
    cb_event_ice_end_of_candidates(NULL, "x", m.app->socket, input);
    cb_event_ice_end_of_candidates(m.app, "x", -1, input);
    cb_event_ice_end_of_candidates(m.app, "x", m.app->socket, NULL);
    input = ov_value_free(input);

    manager_clear(&m);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_app_talk(void) {

    Manager m;
    testrun(manager_setup(&m));

    char id[100] = {0};
    testrun(create_session(&m, id));

    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            request(&m, cb_event_talk, "{\"event\":\"talk\",\"uuid\":\"1\"}",
                    NULL));

    static const char loop[] =
        "{\"name\":\"loop1\",\"socket\":{\"host\":\"127.0.0.1\","
        "\"port\":12345,\"type\":\"UDP\"}}";

    char json[1000];

    // no session
    snprintf(json, sizeof(json),
             "{\"event\":\"talk\",\"uuid\":\"2\",\"parameter\":{"
             "\"on\":true,\"loop\":%s}}",
             loop);
    testrun(OV_ERROR_CODE_INPUT_ERROR == request(&m, cb_event_talk, json, NULL));

    // no loop name
    snprintf(json, sizeof(json),
             "{\"event\":\"talk\",\"uuid\":\"3\",\"parameter\":{"
             "\"session\":\"%s\",\"on\":true,\"loop\":{\"socket\":"
             "{\"host\":\"127.0.0.1\",\"port\":1,\"type\":\"UDP\"}}}}",
             id);
    testrun(OV_ERROR_CODE_INPUT_ERROR == request(&m, cb_event_talk, json, NULL));

    // on without a socket
    snprintf(json, sizeof(json),
             "{\"event\":\"talk\",\"uuid\":\"4\",\"parameter\":{"
             "\"session\":\"%s\",\"on\":true,\"loop\":{\"name\":\"loop1\"}}}",
             id);
    testrun(OV_ERROR_CODE_INPUT_ERROR == request(&m, cb_event_talk, json, NULL));

    // unknown session
    snprintf(json, sizeof(json),
             "{\"event\":\"talk\",\"uuid\":\"5\",\"parameter\":{"
             "\"session\":\"unknown\",\"on\":true,\"loop\":%s}}",
             loop);
    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            request(&m, cb_event_talk, json, NULL));

    snprintf(json, sizeof(json),
             "{\"event\":\"talk\",\"uuid\":\"6\",\"parameter\":{"
             "\"session\":\"%s\",\"on\":true,\"loop\":%s}}",
             id, loop);
    ov_value *response = NULL;
    testrun(0 == request(&m, cb_event_talk, json, &response));
    testrun(0 == strcmp(id, response_string(response, OV_KEY_SESSION)));
    ov_value *res = ov_value_api_get_response(response);
    testrun(ov_value_is_true(ov_value_object_get(res, OV_KEY_ON)));
    testrun(0 == strcmp("loop1", ov_value_get_string(ov_value_pointer_get(
                                     res, "/" OV_KEY_LOOP "/" OV_KEY_NAME))));
    response = ov_value_free(response);

    // off needs the name only - and was not answered without the socket
    snprintf(json, sizeof(json),
             "{\"event\":\"talk\",\"uuid\":\"7\",\"parameter\":{"
             "\"session\":\"%s\",\"on\":false,\"loop\":{\"name\":\"loop1\"}}}",
             id);
    testrun(0 == request(&m, cb_event_talk, json, &response));
    res = ov_value_api_get_response(response);
    testrun(ov_value_is_false(ov_value_object_get(res, OV_KEY_ON)));
    testrun(0 == strcmp("loop1", ov_value_get_string(ov_value_pointer_get(
                                     res, "/" OV_KEY_LOOP "/" OV_KEY_NAME))));
    response = ov_value_free(response);

    ov_value *input = ov_value_json_decode(json);
    cb_event_talk(NULL, "x", m.app->socket, input);
    cb_event_talk(m.app, "x", -1, input);
    cb_event_talk(m.app, "x", m.app->socket, NULL);
    input = ov_value_free(input);

    manager_clear(&m);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_app_proxy_callbacks(void) {

    Manager m;
    testrun(manager_setup(&m));

    char id[100] = {0};
    testrun(create_session(&m, id));

    // candidates of the proxy are sent to the manager
    ov_ice_candidate_info info = {
        .candidate = "candidate:1 1 UDP 2130706431 127.0.0.1 9 typ host",
        .ufrag = "abcd"};

    testrun(!send_candidate(NULL, ov_ice_proxy_vocs_msg_candidate(id, &info)));
    testrun(!send_candidate(m.app, NULL));
    testrun(send_candidate(m.app, ov_ice_proxy_vocs_msg_candidate(id, &info)));

    ov_value *msg = manager_read(&m, NULL, OV_ICE_STRING_CANDIDATE);
    testrun(msg);
    testrun(0 == strcmp(id, ov_ice_proxy_vocs_msg_get_session_id(msg)));
    msg = ov_value_free(msg);

    testrun(!send_end_of_candidates(NULL, id));
    testrun(!send_end_of_candidates(m.app, NULL));
    testrun(send_end_of_candidates(m.app, id));

    msg = manager_read(&m, NULL, OV_ICE_STRING_END_OF_CANDIDATES);
    testrun(msg);
    testrun(0 == strcmp(id, ov_ice_proxy_vocs_msg_get_session_id(msg)));
    msg = ov_value_free(msg);

    /* Without the connection to the manager nothing is sent: reported (it
     * was true, sent to socket -1) */

    int socket = m.app->socket;
    m.app->socket = -1;
    testrun(!send_candidate(m.app, ov_ice_proxy_vocs_msg_candidate(id, &info)));
    testrun(!send_end_of_candidates(m.app, id));
    m.app->socket = socket;
    testrun(manager_read_none(&m, NULL));

    // completed: reported, the session stays
    testrun(!session_completed(NULL, id, OV_ICE_COMPLETED));
    testrun(!session_completed(m.app, NULL, OV_ICE_COMPLETED));
    testrun(session_completed(m.app, id, OV_ICE_COMPLETED));

    msg = manager_read(&m, NULL, OV_KEY_ICE_SESSION_COMPLETED);
    testrun(msg);
    testrun(0 == strcmp(id, ov_ice_proxy_vocs_msg_get_session_id(msg)));
    testrun(0 == strcmp(ov_ice_state_to_string(OV_ICE_COMPLETED),
                        ov_value_get_string(ov_value_pointer_get(
                            msg, "/" OV_KEY_PARAMETER "/" OV_KEY_STATE))));
    msg = ov_value_free(msg);
    testrun(1 == ov_ice_proxy_vocs_count_sessions(m.app->proxy));

    // failed: reported, the session dropped
    testrun(session_completed(m.app, id, OV_ICE_FAILED));
    msg = manager_read(&m, NULL, OV_KEY_ICE_SESSION_COMPLETED);
    testrun(msg);
    testrun(0 == strcmp(ov_ice_state_to_string(OV_ICE_FAILED),
                        ov_value_get_string(ov_value_pointer_get(
                            msg, "/" OV_KEY_PARAMETER "/" OV_KEY_STATE))));
    msg = ov_value_free(msg);
    testrun(0 == ov_ice_proxy_vocs_count_sessions(m.app->proxy));

    // the connection callbacks without app
    cb_close(NULL, m.app->socket);
    cb_connected(NULL, m.app->socket);
    testrun(m.app->socket >= 0);

    manager_clear(&m);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_app_create_invalid(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration manager = {
        .type = TCP, .host = "127.0.0.1", .port = 1};

    ov_ice_proxy_vocs_app_config config = app_config(NULL, io, manager);
    testrun(!ov_ice_proxy_vocs_app_create(config));

    config = app_config(loop, NULL, manager);
    testrun(!ov_ice_proxy_vocs_app_create(config));

    testrun(NULL == ov_ice_proxy_vocs_app_free(NULL));
    testrun(NULL == ov_ice_proxy_vocs_app_cast(NULL));

    uint16_t other = 0x1234;
    testrun(NULL == ov_ice_proxy_vocs_app_cast(&other));
    testrun((void *)&other ==
            (void *)ov_ice_proxy_vocs_app_free((ov_ice_proxy_vocs_app *)&other));

    testrun(NULL == ov_io_free(io));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_app_config_from_value_more(void) {

    ov_ice_proxy_vocs_app_config config =
        ov_ice_proxy_vocs_app_config_from_value(NULL);
    testrun(0 == config.manager.host[0]);
    testrun(0 == config.login.path[0]);

    // without the key proxy, with password and cc
    ov_value *v = ov_value_json_decode(
        "{\"manager\":{\"host\":\"127.0.0.2\",\"port\":1,\"type\":\"TCP\"},"
        "\"multiplexing\":true,"
        "\"cc\":{\"socket\":{\"host\":\"127.0.0.3\",\"port\":2,"
        "\"type\":\"TCP\"}}}");
    testrun(v);

    config = ov_ice_proxy_vocs_app_config_from_value(v);
    testrun(0 == strcmp("127.0.0.2", config.manager.host));
    testrun(0 == config.login.path[0]);
    testrun(config.proxy.multiplexing);
    testrun(0 == strcmp("127.0.0.3", config.cc.socket.host));
    testrun(2 == config.cc.socket.port);

    v = ov_value_free(v);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    snprintf(test_login_path, sizeof(test_login_path),
             "/tmp/ov_ice_proxy_vocs_app_test_password_%i", (int)getpid());
    if (!write_test_password(test_login_path)) return -1;
    testrun_test(test_case);
    testrun_test(test_ov_ice_proxy_vocs_app_config_from_value);
    testrun_test(test_ov_ice_proxy_vocs_app_create);
    testrun_test(test_cb_event_ice_session_drop);
    testrun_test(test_cb_event_ice_session_update);
    testrun_test(test_app_session_create);
    testrun_test(test_app_session_drop);
    testrun_test(test_app_session_update);
    testrun_test(test_app_candidates);
    testrun_test(test_app_talk);
    testrun_test(test_app_proxy_callbacks);
    testrun_test(test_app_create_invalid);
    testrun_test(test_app_config_from_value_more);
    unlink(test_login_path);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
