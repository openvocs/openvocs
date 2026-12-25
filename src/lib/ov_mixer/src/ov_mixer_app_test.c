/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mixer_app_test.c
        @author         Markus Töpfer

        @date           2022-11-11


        ------------------------------------------------------------------------
*/
#include <ov_app/ov_app.h>

/* As many messages of the mixer cannot be sent (check_register_not_sent) */
static size_t sends_to_fail = 0;
static bool test_app_send(ov_app *self, int socket, const ov_value *msg) {

    if (0 == sends_to_fail) return ov_app_send(self, socket, msg);

    --sends_to_fail;
    return false;
}

#define ov_app_send test_app_send
#include "ov_mixer_app.c"
#undef ov_app_send

#include <ov_app/ov_peer_login.h>
#include <ov_test/testrun.h>

#include <fcntl.h>

/* The mixer logs in at its manager with this password */
/* (with the pid: another run on this host has its own) */
static const char *test_password_path(void) {

    static char path[100];
    snprintf(path, sizeof(path), "/tmp/ov_mixer_app_test_password_%li", (long)getpid());
    return path;
}
#define TEST_PASSWORD_PATH test_password_path()

static bool write_password(const char *path, const char *password) {

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (-1 == fd) return false;

    size_t len = strlen(password);
    bool ok = (ssize_t)len == write(fd, password, len);
    close(fd);
    return ok;
}

/* config with the login of the test */
static ov_mixer_app_config with_login(ov_mixer_app_config config) {

    snprintf(config.login.path, sizeof(config.login.path), "%s",
             TEST_PASSWORD_PATH);
    return config;
}

/* Bytes of the first JSON object of buf, 0 if it is not complete yet */
static size_t json_end(const char *buf, size_t size) {

    int depth = 0;
    bool string = false;

    for (size_t i = 0; i < size; i++) {

        if (string) {
            if ('\\' == buf[i])
                i++;
            else if ('"' == buf[i])
                string = false;
        } else if ('"' == buf[i]) {
            string = true;
        } else if ('{' == buf[i]) {
            depth++;
        } else if ('}' == buf[i]) {
            if (1 == depth) return i + 1;
            depth--;
        }
    }

    return 0;
}

/* The login the mixer sends first, before its register. @returns false if
 * the first message is no login */
static bool read_login(ov_event_loop *loop, int conn) {

    char buf[4096] = {0};

    for (size_t i = 0; i < 10000; i++) {

        loop->run(loop, OV_RUN_ONCE);

        ssize_t bytes = recv(conn, buf, sizeof(buf), MSG_PEEK | MSG_DONTWAIT);
        if (bytes <= 0) continue;

        size_t end = json_end(buf, (size_t)bytes);
        if (0 == end) continue;

        ov_value *msg =
            ov_value_json_parse(buf, end, ov_value_config_default(), NULL);
        bool login = ov_value_api_event_is(msg, OV_PEER_LOGIN_EVENT);
        msg = ov_value_free(msg);

        return login && ((ssize_t)end == recv(conn, buf, end, 0));
    }

    return false;
}

/* manager does not block: the connection may not be there yet */
static int accept_mixer(ov_event_loop *loop, int manager) {

    int conn = -1;

    for (size_t i = 0; (-1 == conn) && (i < 1000); i++) {
        loop->run(loop, 1000);
        conn = accept(manager, NULL, NULL);
    }

    return conn;
}

/* The connection of the mixer to the manager, after its login */
static int accept_logged_in(ov_event_loop *loop, int manager) {

    int conn = accept_mixer(loop, manager);

    if ((-1 != conn) && !read_login(loop, conn)) {
        close(conn);
        return -1;
    }

    return conn;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

/* The next message of the mixer, -1 if none comes */
static ssize_t receive_some(ov_event_loop *loop, int conn, char buf[1024]) {

    ssize_t bytes = -1;

    for (size_t i = 0; (-1 == bytes) && (i < 10000); i++) {

        bytes = recv(conn, buf, 1024, 0);
        loop->run(loop, OV_RUN_ONCE);
    }

    return bytes;
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_app_create(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app_config config = with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m});

    ov_mixer_app *app = ov_mixer_app_create(config);
    testrun(app);
    testrun(ov_mixer_app_cast(app));
    testrun(app->app);
    testrun(app->mixer);

    char buf[1024] = {0};
    ssize_t bytes = -1;

    int conn = accept_logged_in(loop, manager);
    testrun(-1 != conn);
    testrun(ov_socket_ensure_nonblocking(conn));

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    ov_value *msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    testrun(ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_KEY_UUID));
    testrun(ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_KEY_TYPE));
    testrun(OV_APP_PROTOCOL_SAME == ov_app_protocol_check(msg, "x", 1));
    msg = ov_value_free(msg);

    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_app_free(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app_config config = with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m});

    ov_mixer_app *app = ov_mixer_app_create(config);
    testrun(app);

    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_app_cast(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app_config config = with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m});

    ov_mixer_app *app = ov_mixer_app_create(config);
    testrun(app);

    for (size_t i = 0; i < 0xffff; i++) {

        app->magic_bytes = i;

        if (i == OV_MIXER_APP_MAGIC_BYTES) {
            testrun(ov_mixer_app_cast(app));
        } else {
            testrun(!ov_mixer_app_cast(app));
        }
    }

    app->magic_bytes = OV_MIXER_APP_MAGIC_BYTES;

    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_app_config_from_value(void) {

    ov_value *in = ov_value_json_decode(
        "{\"mixer\":{\"manager\":{\"host\":\"127.0.0.1\",\"port\":12346,"
        "\"type\":\"TCP\"},\"login\":{\"path\":\"/etc/openvocs/password\"},"
        "\"vad\":{\"enabled\":true,\"drop\":true}}}");
    testrun(in);

    for (size_t i = 0; i < 2; i++) {

        ov_mixer_app_config config = ov_mixer_app_config_from_value(
            (0 == i) ? in : ov_value_object_get(in, "mixer"));
        testrun(0 == strcmp(config.manager.host, "127.0.0.1"));
        testrun(TCP == config.manager.type);
        testrun(12346 == config.manager.port);
        testrun(0 == strcmp("/etc/openvocs/password", config.login.path));
        testrun(config.mixer.incoming_vad);
        testrun(config.mixer.drop_no_va);
    }

    testrun(NULL == ov_value_free(in));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cb_event_configure(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app_config config = with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m});

    ov_mixer_app *app = ov_mixer_app_create(config);
    testrun(app);

    char buf[1024] = {0};
    ssize_t bytes = -1;

    int conn = accept_logged_in(loop, manager);
    testrun(-1 != conn);
    testrun(ov_socket_ensure_nonblocking(conn));

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    ov_value *msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    msg = ov_value_free(msg);

    ov_value *in = ov_mixer_msg_configure((ov_mixer_config){.drop_no_va = true});
    testrun(in);

    cb_event_configure(app, "name", app->socket, in);
    testrun(-1 != app->socket);

    in = ov_value_free(in);
    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cb_event_acquire(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app_config config = with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m});

    ov_mixer_app *app = ov_mixer_app_create(config);
    testrun(app);

    char buf[1024] = {0};
    ssize_t bytes = -1;

    int conn = accept_logged_in(loop, manager);
    testrun(-1 != conn);
    testrun(ov_socket_ensure_nonblocking(conn));

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    ov_value *msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    msg = ov_value_free(msg);

    ov_value *in = ov_mixer_msg_acquire(
        "username", (ov_mixer_forward){.ssrc = 12345,
                                               .payload_type = 1,
                                               .socket.host = "127.0.0.1",
                                               .socket.port = 12345,
                                               .socket.type = UDP});
    testrun(in);

    cb_event_acquire(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_ACQUIRE));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // check success
    testrun(0 == strcmp(ov_mixer_core_get_name(app->mixer), "username"));
    ov_mixer_forward forward = ov_mixer_core_get_forward(app->mixer);
    testrun(12345 == forward.ssrc);
    testrun(0 == strcmp("127.0.0.1", forward.socket.host));
    testrun(UDP == forward.socket.type);
    testrun(12345 == forward.socket.port);

    // reacquire to different user

    in = ov_value_free(in);
    in = ov_mixer_msg_acquire(
        "name", (ov_mixer_forward){.ssrc = 12345,
                                           .payload_type = 1,
                                           .socket.host = "127.0.0.1",
                                           .socket.port = 12345,
                                           .socket.type = UDP});
    testrun(in);

    cb_event_acquire(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_ACQUIRE));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // check success
    testrun(0 == strcmp(ov_mixer_core_get_name(app->mixer), "name"));
    forward = ov_mixer_core_get_forward(app->mixer);
    testrun(12345 == forward.ssrc);
    testrun(0 == strcmp("127.0.0.1", forward.socket.host));
    testrun(UDP == forward.socket.type);
    testrun(12345 == forward.socket.port);

    // input error

    in = ov_value_free(in);
    in = ov_mixer_msg_acquire(
        "name", (ov_mixer_forward){
                    .ssrc = 12345, .socket.port = 12345, .socket.type = UDP});
    testrun(in);

    cb_event_acquire(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_ACQUIRE));
    testrun(OV_ERROR_CODE_PROCESSING_ERROR == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // check nothing changed in acquisition
    testrun(0 == strcmp(ov_mixer_core_get_name(app->mixer), "name"));
    forward = ov_mixer_core_get_forward(app->mixer);
    testrun(12345 == forward.ssrc);
    testrun(0 == strcmp("127.0.0.1", forward.socket.host));
    testrun(UDP == forward.socket.type);
    testrun(12345 == forward.socket.port);

    in = ov_value_free(in);
    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cb_event_release(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app_config config = with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m});

    ov_mixer_app *app = ov_mixer_app_create(config);
    testrun(app);

    char buf[1024] = {0};
    ssize_t bytes = -1;

    int conn = accept_logged_in(loop, manager);
    testrun(-1 != conn);
    testrun(ov_socket_ensure_nonblocking(conn));

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    ov_value *msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    msg = ov_value_free(msg);

    ov_value *in = ov_mixer_msg_release("username");
    testrun(in);

    cb_event_release(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_RELEASE));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // acquire to user

    in = ov_value_free(in);
    in = ov_mixer_msg_acquire(
        "username", (ov_mixer_forward){.ssrc = 12345,
                                               .payload_type = 1,
                                               .socket.host = "127.0.0.1",
                                               .socket.port = 12345,
                                               .socket.type = UDP});
    testrun(in);

    cb_event_acquire(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_ACQUIRE));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // check success
    testrun(0 == strcmp(ov_mixer_core_get_name(app->mixer), "username"));
    ov_mixer_forward forward = ov_mixer_core_get_forward(app->mixer);
    testrun(12345 == forward.ssrc);
    testrun(0 == strcmp("127.0.0.1", forward.socket.host));
    testrun(UDP == forward.socket.type);
    testrun(12345 == forward.socket.port);

    in = ov_value_free(in);
    in = ov_mixer_msg_release("username");
    testrun(in);

    cb_event_release(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // check release
    testrun(NULL == ov_mixer_core_get_name(app->mixer));

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_RELEASE));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    in = ov_value_free(in);
    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cb_event_join(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app_config config = with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m});

    ov_mixer_app *app = ov_mixer_app_create(config);
    testrun(app);

    char buf[1024] = {0};
    ssize_t bytes = -1;

    int conn = accept_logged_in(loop, manager);
    testrun(-1 != conn);
    testrun(ov_socket_ensure_nonblocking(conn));

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    ov_value *msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    msg = ov_value_free(msg);

    // join without acquisition

    ov_value *in =
        ov_mixer_msg_join((ov_mc_loop_data){.socket.host = "229.0.0.1",
                                               .socket.port = 12345,
                                               .socket.type = UDP,
                                               .name = "loop1",
                                               .volume = 50});
    testrun(in);

    cb_event_join(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_JOIN));
    testrun(OV_ERROR_CODE_PROCESSING_ERROR == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // acquire to user

    in = ov_value_free(in);
    in = ov_mixer_msg_acquire(
        "username", (ov_mixer_forward){.ssrc = 12345,
                                               .payload_type = 1,
                                               .socket.host = "127.0.0.1",
                                               .socket.port = 12345,
                                               .socket.type = UDP});
    testrun(in);

    cb_event_acquire(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_ACQUIRE));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    in = ov_value_free(in);
    in = ov_mixer_msg_join((ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                .socket.port = 12345,
                                                .socket.type = UDP,
                                                .name = "loop1",
                                                .volume = 50});
    testrun(in);

    cb_event_join(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_JOIN));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    in = ov_value_free(in);
    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cb_event_leave(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app_config config = with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m});

    ov_mixer_app *app = ov_mixer_app_create(config);
    testrun(app);

    char buf[1024] = {0};
    ssize_t bytes = -1;

    int conn = accept_logged_in(loop, manager);
    testrun(-1 != conn);
    testrun(ov_socket_ensure_nonblocking(conn));

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    ov_value *msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    msg = ov_value_free(msg);

    // leave without acquisition

    ov_value *in = ov_mixer_msg_leave("loop1");
    testrun(in);

    cb_event_leave(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_LEAVE));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // acquire to user

    in = ov_value_free(in);
    in = ov_mixer_msg_acquire(
        "username", (ov_mixer_forward){.ssrc = 12345,
                                               .payload_type = 1,
                                               .socket.host = "127.0.0.1",
                                               .socket.port = 12345,
                                               .socket.type = UDP});
    testrun(in);

    cb_event_acquire(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_ACQUIRE));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    in = ov_value_free(in);
    in = ov_mixer_msg_join((ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                .socket.port = 12345,
                                                .socket.type = UDP,
                                                .name = "loop1",
                                                .volume = 50});
    testrun(in);

    cb_event_join(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_JOIN));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    in = ov_value_free(in);
    in = ov_mixer_msg_leave("loop1");
    testrun(in);

    cb_event_leave(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_LEAVE));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    in = ov_value_free(in);
    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cb_event_volume(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app_config config = with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m});

    ov_mixer_app *app = ov_mixer_app_create(config);
    testrun(app);

    char buf[1024] = {0};
    ssize_t bytes = -1;

    int conn = accept_logged_in(loop, manager);
    testrun(-1 != conn);
    testrun(ov_socket_ensure_nonblocking(conn));

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    ov_value *msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    msg = ov_value_free(msg);

    // leave without acquisition

    ov_value *in = ov_mixer_msg_volume("loop1", 50);
    testrun(in);

    cb_event_volume(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_VOLUME));
    testrun(OV_ERROR_CODE_PROCESSING_ERROR == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // acquire to user

    in = ov_value_free(in);
    in = ov_mixer_msg_acquire(
        "username", (ov_mixer_forward){.ssrc = 12345,
                                               .payload_type = 1,
                                               .socket.host = "127.0.0.1",
                                               .socket.port = 12345,
                                               .socket.type = UDP});
    testrun(in);

    cb_event_acquire(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_ACQUIRE));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    in = ov_value_free(in);
    in = ov_mixer_msg_join((ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                .socket.port = 12345,
                                                .socket.type = UDP,
                                                .name = "loop1",
                                                .volume = 50});
    testrun(in);

    cb_event_join(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_JOIN));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // a volume which is no number does not mute the loop: refused
    const char *invalid[] = {
        "{\"event\":\"volume\",\"parameter\":{\"loop\":\"loop1\"}}",
        "{\"event\":\"volume\",\"parameter\":{\"loop\":\"loop1\","
        "\"volume\":\"x\"}}"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        in = ov_value_free(in);
        in = ov_value_json_decode(invalid[i]);
        testrun(in);

        cb_event_volume(app, "name", app->socket, in);

        bytes = receive_some(loop, conn, buf);
        testrun(-1 != bytes);
        msg = ov_value_json_parse(buf, (size_t)bytes,
                                  ov_value_config_default(), NULL);
        testrun(ov_value_api_event_is(msg, OV_KEY_VOLUME));
        testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
                ov_value_api_get_error_code(msg));
        msg = ov_value_free(msg);
        testrun(50 == ov_mixer_core_get_volume(app->mixer, "loop1"));
    }

    in = ov_value_free(in);
    in = ov_mixer_msg_volume("loop1", 50);
    testrun(in);

    cb_event_volume(app, "name", app->socket, in);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_VOLUME));
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    in = ov_value_free(in);
    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cb_event_shutdown(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app_config config = with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m});

    ov_mixer_app *app = ov_mixer_app_create(config);
    testrun(app);

    char buf[1024] = {0};
    ssize_t bytes = -1;

    int conn = accept_logged_in(loop, manager);
    testrun(-1 != conn);
    testrun(ov_socket_ensure_nonblocking(conn));

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    // fprintf(stdout, "%s", buf);

    ov_value *msg = ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    msg = ov_value_free(msg);

    // shutdown without acquisition

    ov_value *in = ov_mixer_msg_shutdown();
    testrun(in);

    /* exit() ended the process from within the callback - the test was
     * disabled for it. The loop is stopped now. */
    cb_event_shutdown(app, "name", app->socket, in);
    testrun(-1 == app->socket);

    bytes = receive_some(loop, conn, buf);
    testrun(-1 != bytes);

    testrun(0 == bytes);
    in = ov_value_free(in);
    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *receive_msg(ov_event_loop *loop, int conn) {

    char buf[4096] = {0};
    ssize_t bytes = -1;

    for (size_t i = 0; (-1 == bytes) && (i < 10000); i++) {

        bytes = recv(conn, buf, sizeof(buf), 0);
        loop->run(loop, OV_RUN_ONCE);
    }

    if (bytes <= 0)
        return NULL;

    return ov_value_json_parse(buf, (size_t)bytes,
                                        ov_value_config_default(), NULL);
}

/*----------------------------------------------------------------------------*/

int check_invalid_input(void) {

    /* join / leave / state with malformed input are answered with an error
     * and must not abort the mixer */

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager > 0);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app *app = ov_mixer_app_create(with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m}));
    testrun(app);

    int conn = accept_logged_in(loop, manager);
    testrun(conn > 0);
    testrun(ov_socket_ensure_nonblocking(conn));

    ov_value *msg = receive_msg(loop, conn);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    msg = ov_value_free(msg);

    ov_value *in = ov_mixer_msg_acquire(
        "username", (ov_mixer_forward){.ssrc = 12345,
                                               .payload_type = 1,
                                               .socket.host = "127.0.0.1",
                                               .socket.port = 12345,
                                               .socket.type = UDP});
    testrun(in);
    cb_event_acquire(app, "name", app->socket, in);
    in = ov_value_free(in);

    msg = receive_msg(loop, conn);
    testrun(msg);
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // join without loop name

    in = ov_mixer_msg_join((ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                .socket.port = 12345,
                                                .socket.type = UDP,
                                                .name = "loop1",
                                                .volume = 50});
    testrun(in);
    testrun(ov_value_object_del(ov_value_api_get_parameter(in), OV_KEY_NAME));
    cb_event_join(app, "name", app->socket, in);
    in = ov_value_free(in);

    msg = receive_msg(loop, conn);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_JOIN));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // join without multicast socket

    in = ov_mixer_msg_join((ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                .socket.port = 12345,
                                                .socket.type = UDP,
                                                .name = "loop1",
                                                .volume = 50});
    testrun(in);
    testrun(ov_value_object_del(ov_value_api_get_parameter(in), OV_KEY_SOCKET));
    cb_event_join(app, "name", app->socket, in);
    in = ov_value_free(in);

    msg = receive_msg(loop, conn);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_JOIN));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // join with nothing but the event

    in = ov_value_api_message_create(OV_KEY_JOIN, NULL, 0);
    testrun(in);
    cb_event_join(app, "name", app->socket, in);
    in = ov_value_free(in);

    msg = receive_msg(loop, conn);
    testrun(msg);
    testrun(OV_ERROR_CODE_PARAMETER_ERROR == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // leave without loop

    in = ov_value_api_message_create(OV_KEY_LEAVE, NULL, 0);
    testrun(in);
    cb_event_leave(app, "name", app->socket, in);
    in = ov_value_free(in);

    msg = receive_msg(loop, conn);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_LEAVE));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // the mixer still works

    in = ov_mixer_msg_join((ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                .socket.port = 12345,
                                                .socket.type = UDP,
                                                .name = "loop1",
                                                .volume = 50});
    testrun(in);
    cb_event_join(app, "name", app->socket, in);
    in = ov_value_free(in);

    msg = receive_msg(loop, conn);
    testrun(msg);
    testrun(0 == ov_value_api_get_error_code(msg));
    msg = ov_value_free(msg);

    // forward, received from the manager: answered once

    in = ov_mixer_msg_forward(
        "username", (ov_mixer_forward){.ssrc = 54321,
                                       .payload_type = 1,
                                       .socket.host = "127.0.0.1",
                                       .socket.port = 12345,
                                       .socket.type = UDP});
    testrun(in);
    char *str = ov_value_json_encode(in);
    testrun(str);
    testrun((ssize_t)strlen(str) == send(conn, str, strlen(str), 0));
    str = ov_data_pointer_free(str);
    in = ov_value_free(in);

    msg = receive_msg(loop, conn);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_FORWARD));
    testrun(!ov_value_api_get_error(msg));
    testrun(54321 == ov_mixer_core_get_forward(app->mixer).ssrc);
    msg = ov_value_free(msg);

    // state is sent

    in = ov_value_api_message_create(OV_KEY_STATE, NULL, 0);
    testrun(in);
    cb_event_state(app, "name", app->socket, in);
    in = ov_value_free(in);

    msg = receive_msg(loop, conn);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_STATE));
    testrun(ov_value_is_object(ov_value_pointer_get(msg, "/" OV_KEY_RESPONSE)));
    msg = ov_value_free(msg);

    close(conn);
    close(manager);

    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int check_register_answers(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    // a connection closed is opened again soon
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager > 0);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app *app = ov_mixer_app_create(with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m}));
    testrun(app);

    int conn = accept_logged_in(loop, manager);
    testrun(conn > 0);
    testrun(ov_socket_ensure_nonblocking(conn));

    ov_value *msg = receive_msg(loop, conn);
    testrun(msg);
    testrun(getpid() ==
            (int)ov_value_get_number(ov_value_object_get(
                ov_value_api_get_parameter(msg), OV_MIXER_MSG_KEY_PID)));

    // refused, with and without a description: the connection is closed,
    // and opened again
    ov_value *in = ov_value_api_create_error_response(msg, 1, "no");
    cb_event_register(app, "register", app->socket, in);
    in = ov_value_free(in);
    testrun(-1 == app->socket);
    close(conn);

    conn = accept_logged_in(loop, manager);
    testrun(conn > 0);
    testrun(ov_socket_ensure_nonblocking(conn));
    msg = ov_value_free(msg);
    msg = receive_msg(loop, conn);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    testrun(-1 != app->socket);

    in = ov_value_json_decode("{\"event\":\"register\",\"error\":"
                              "{\"code\":1}}");
    testrun(in);
    cb_event_register(app, "register", app->socket, in);
    in = ov_value_free(in);
    testrun(-1 == app->socket);
    close(conn);

    conn = accept_logged_in(loop, manager);
    testrun(conn > 0);
    testrun(ov_socket_ensure_nonblocking(conn));
    msg = ov_value_free(msg);
    msg = receive_msg(loop, conn);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    testrun(-1 != app->socket);

    // the manager tells where ov_cc is
    ov_socket_configuration c = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});
    int cc = ov_socket_create(c, false, NULL);
    testrun(cc > 0);
    testrun(ov_socket_ensure_nonblocking(cc));

    char text[256] = {0};
    snprintf(text, sizeof(text),
             "{\"event\":\"register\",\"response\":{\"cc\":{\"socket\":"
             "{\"host\":\"127.0.0.1\",\"port\":%i,\"type\":\"TCP\"}}}}",
             c.port);
    in = ov_value_json_decode(text);
    testrun(in);
    cb_event_register(app, "register", app->socket, in);
    in = ov_value_free(in);

    int control = accept_mixer(loop, cc);
    testrun(-1 != control);

    // events without input are ignored
    cb_event_register(app, "x", app->socket, NULL);
    cb_event_configure(app, "x", app->socket, NULL);
    cb_event_acquire(app, "x", app->socket, NULL);
    cb_event_release(app, "x", app->socket, NULL);
    cb_event_join(app, "x", app->socket, NULL);
    cb_event_leave(app, "x", app->socket, NULL);
    cb_event_volume(app, "x", app->socket, NULL);
    cb_event_shutdown(app, "x", app->socket, NULL);
    cb_event_state(app, "x", app->socket, NULL);
    testrun(-1 != app->socket);

    // an answer to a connection gone is dropped
    cb_event_release(app, "x", 99, msg);

    msg = ov_value_free(msg);
    close(control);
    close(cc);
    close(conn);
    close(manager);
    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The registration cannot be sent: the mixer connects again, until it can */
int check_register_not_sent(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(manager > 0);
    testrun(ov_socket_ensure_nonblocking(manager));

    sends_to_fail = 2;

    ov_mixer_app *app = ov_mixer_app_create(with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m}));
    testrun(app);

    for (size_t left = 2; left > 0; left--) {

        int conn = accept_logged_in(loop, manager);
        testrun(conn > 0);

        // closed by the mixer, nothing was sent
        testrun(ov_socket_ensure_nonblocking(conn));
        char c = 0;
        ssize_t bytes = -1;
        for (size_t i = 0; (i < 1000) && (0 != bytes); i++) {
            loop->run(loop, 10000);
            bytes = recv(conn, &c, 1, 0);
            testrun(0 >= bytes);
        }
        testrun(0 == bytes);
        testrun(left - 1 == sends_to_fail);
        close(conn);
    }

    int conn = accept_logged_in(loop, manager);
    testrun(conn > 0);
    testrun(ov_socket_ensure_nonblocking(conn));
    ov_value *msg = receive_msg(loop, conn);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    testrun(-1 != app->socket);

    msg = ov_value_free(msg);
    close(conn);
    close(manager);
    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_config_invalid(void) {

    // a path cut would be another file: none is used
    char path[2 * PATH_MAX] = {0};
    memset(path, 'a', sizeof(path) - 1);

    ov_value *in = ov_value_object();
    ov_value *login = ov_value_object();
    testrun(ov_value_object_set(login, "path", ov_value_string(path)));
    testrun(ov_value_object_set(in, "login", login));

    ov_mixer_app_config config = ov_mixer_app_config_from_value(in);
    testrun(0 == config.login.path[0]);
    in = ov_value_free(in);

    testrun(!ov_mixer_app_create(config));

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    // without manager
    testrun(!ov_mixer_app_create(
        (ov_mixer_app_config){.loop = loop, .io = io}));

    // without login: the manager accepts none
    ov_mixer_app_config some = {
        .loop = loop,
        .io = io,
        .manager = {.host = "127.0.0.1", .port = 1, .type = TCP}};
    testrun(!ov_mixer_app_create(some));

    // with a password which cannot be read
    snprintf(some.login.path, sizeof(some.login.path), "%s",
             "/nonexistent/password");
    testrun(!ov_mixer_app_create(some));

    ov_mixer_app *app = ov_mixer_app_create(with_login(some));
    testrun(app);
    testrun(NULL == ov_mixer_app_free(app));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static double ignored(const ov_mixer_app *app) {

    ov_value *state = ov_mixer_core_state(app->mixer);
    ov_value *count = ov_value_object_get(state, "ignored");
    const double number = count ? ov_value_get_number(count) : -1;
    ov_value_free(state);
    return number;
}

/* The SSRCs to ignore are the ones of a user. There is no response, a message
 * which is not valid closes the connection. */
int check_cb_event_ignore(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_socket_configuration m = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int manager = ov_socket_create(m, false, NULL);
    testrun(-1 != manager);
    testrun(ov_socket_ensure_nonblocking(manager));

    ov_mixer_app *app = ov_mixer_app_create(with_login(
        (ov_mixer_app_config){.loop = loop, .io = io, .manager = m}));
    testrun(app);

    int conn = accept_logged_in(loop, manager);
    testrun(-1 != conn);
    testrun(ov_socket_ensure_nonblocking(conn));

    char buf[1024] = {0};
    testrun(0 < receive_some(loop, conn, buf)); // register

    ov_value *acquire = ov_mixer_msg_acquire(
        "username", (ov_mixer_forward){.ssrc = 12345,
                                       .payload_type = 1,
                                       .socket.host = "127.0.0.1",
                                       .socket.port = 12345,
                                       .socket.type = UDP});
    ov_value *ignore = ov_mixer_msg_ignore((uint32_t[]){7, 8}, 2);
    ov_value *none = ov_mixer_msg_ignore(NULL, 0);
    ov_value *invalid = ov_value_json_decode(
        "{\"event\":\"ignore\",\"parameter\":{\"ssrcs\":[0]}}");
    testrun(acquire && ignore && none && invalid);

    cb_event_ignore(NULL, "ignore", app->socket, ignore);
    cb_event_ignore(app, "ignore", app->socket, NULL);

    // no user: neither used nor an error
    cb_event_ignore(app, "ignore", app->socket, ignore);
    testrun(0 == ignored(app));

    cb_event_acquire(app, "acquire", app->socket, acquire);
    testrun(0 < receive_some(loop, conn, buf));

    cb_event_ignore(app, "ignore", app->socket, ignore);
    testrun(2 == ignored(app));
    cb_event_ignore(app, "ignore", app->socket, none);
    testrun(0 == ignored(app));

    // an acquire starts without
    cb_event_ignore(app, "ignore", app->socket, ignore);
    cb_event_acquire(app, "acquire", app->socket, acquire);
    testrun(0 == ignored(app));
    testrun(0 < receive_some(loop, conn, buf));

    // no response to any of them
    for (size_t i = 0; i < 20; i++)
        loop->run(loop, 1000);
    testrun(-1 == recv(conn, buf, sizeof(buf), 0));

    // not valid: closed
    cb_event_ignore(app, "ignore", app->socket, invalid);
    testrun(0 == receive_some(loop, conn, buf));

    ov_value_free(acquire);
    ov_value_free(ignore);
    ov_value_free(none);
    ov_value_free(invalid);

    close(conn);
    close(manager);
    testrun(NULL == ov_mixer_app_free(app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    if (!write_password(TEST_PASSWORD_PATH, "secret\n"))
        return -1;
    testrun_test(test_ov_mixer_app_create);
    testrun_test(test_ov_mixer_app_free);
    testrun_test(test_ov_mixer_app_cast);
    testrun_test(test_ov_mixer_app_config_from_value);

    testrun_test(check_cb_event_configure);
    testrun_test(check_cb_event_acquire);
    testrun_test(check_cb_event_release);
    testrun_test(check_cb_event_join);
    testrun_test(check_cb_event_leave);
    testrun_test(check_cb_event_volume);
    testrun_test(check_cb_event_ignore);
    testrun_test(check_invalid_input);
    testrun_test(check_register_answers);
    testrun_test(check_register_not_sent);
    testrun_test(check_config_invalid);
    testrun_test(check_cb_event_shutdown);

    unlink(TEST_PASSWORD_PATH);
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
