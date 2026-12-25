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
        @file           ov_merge_app_test.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "ov_merge_app.c"

#include <ov_base/ov_error_codes.h>
#include <ov_net/ov_mc_socket.h>
#include <ov_test/ov_test_multicast.h>
#include <ov_test/testrun.h>

#include <stdio.h>

/* (with the pid: another run on this host has its own) */
static const char *password_file(void) {

    static char path[100];
    snprintf(path, sizeof(path), "/tmp/ov_merge_app_test_password_%li", (long)getpid());
    return path;
}
#define PASSWORD_FILE password_file()

#define WAIT(condition)                                                        \
    do {                                                                       \
        for (size_t i = 0; (i < 1000) && !(condition); i++)                    \
            ov_event_loop_run(loop, 10000);                                    \
        testrun(condition);                                                    \
    } while (0)

/*----------------------------------------------------------------------------*/

/* Some ov_cc_vocs */
typedef struct {

    ov_app *app;
    int socket;
    bool refuse;        // register
    const char *merges; // JSON of the answer, NULL: an error

    size_t registered;
    size_t versions; // registered with the one of the protocol
    size_t asked;
    size_t on;
    size_t off;
    char last[100];

} Manager;

static void answer(Manager *manager, int socket, const ov_value *input,
                   bool ok, ov_value *response) {

    ov_value *msg = ok ? ov_value_api_create_success_response(input)
                       : ov_value_api_create_error_response(
                             input, OV_ERROR_CODE_ALREADY_SET, "refused");
    if (response) ov_value_object_set(msg, OV_KEY_RESPONSE, response);
    ov_app_send(manager->app, socket, msg);
    ov_value_free(msg);
}

static void on_register(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    UNUSED(name);
    Manager *manager = userdata;
    manager->registered++;
    if (OV_APP_PROTOCOL_SAME == ov_app_protocol_check(input, "merge", socket))
        manager->versions++;
    manager->socket = socket;
    answer(manager, socket, input, !manager->refuse, NULL);
}

static void on_merges(void *userdata, const char *name, int socket,
                      const ov_value *input) {

    UNUSED(name);
    Manager *manager = userdata;
    manager->asked++;
    answer(manager, socket, input, NULL != manager->merges,
           manager->merges ? ov_value_json_decode(manager->merges) : NULL);
}

static void on_merge(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    UNUSED(name);
    UNUSED(socket);
    Manager *manager = userdata;
    const ov_value *par = ov_value_api_get_parameter(input);

    if (ov_value_is_true(ov_value_object_get(par, OV_KEY_ACTIVE)))
        manager->on++;
    else
        manager->off++;

    snprintf(manager->last, sizeof(manager->last), "%s",
             ov_value_get_string(ov_value_object_get(par, OV_KEY_ID)));
}

static bool send_merges(Manager *manager, const char *json) {

    ov_value *msg = ov_value_api_message_create(OV_KEY_MERGES, NULL, 0);
    ov_value_object_set(msg, OV_KEY_PARAMETER, ov_value_json_decode(json));
    bool ok = ov_app_send(manager->app, manager->socket, msg);
    ov_value_free(msg);
    return ok;
}

static ov_socket_configuration any_port(ov_socket_transport type,
                                        const char *host) {

    ov_socket_configuration config = {.type = type};
    snprintf(config.host, sizeof(config.host), "%s", host);
    return ov_socket_load_dynamic_port(config);
}

static void run_msec(ov_event_loop *loop, int msec) {

    for (int i = 0; i < msec / 10; i++) {
        ov_event_loop_run(loop, 10000);
        usleep(1000);
    }
}

/*----------------------------------------------------------------------------*/

int test_config_from_value(void) {

    const char *json = "{\"merge\":{\"plaintext\":true,\"login\":{\"path\":"
                       "\"/a/b\"},\"socket\":{\"host\":\"127.0.0.1\","
                       "\"port\":11614,\"type\":\"TCP\"}}}";

    ov_value *value = ov_value_json_decode(json);
    testrun(value);

    for (size_t i = 0; i < 2; i++) {
        ov_merge_app_config config = ov_merge_app_config_from_value(
            (0 == i) ? value : ov_value_object_get(value, "merge"));
        testrun(11614 == config.manager.port);
        testrun(0 == strcmp("127.0.0.1", config.manager.host));
        testrun(0 == strcmp("/a/b", config.login.path));
        testrun(config.plaintext);
    }

    value = ov_value_free(value);

    ov_merge_app_config config = ov_merge_app_config_from_value(NULL);
    testrun(0 == config.manager.host[0]);
    testrun(!config.plaintext);

    // too long: no other file is used
    char path[PATH_MAX + 10] = {0};
    memset(path, 'x', sizeof(path) - 1);
    ov_value *login = ov_value_object();
    testrun(ov_value_object_set(login, "path", ov_value_string(path)));
    value = ov_value_object();
    testrun(ov_value_object_set(value, "login", login));
    config = ov_merge_app_config_from_value(value);
    testrun(0 == config.login.path[0]);
    ov_value_free(value);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_app(void) {

    FILE *file = fopen(PASSWORD_FILE, "w");
    testrun(file);
    testrun(0 < fprintf(file, "secret\n"));
    testrun(0 == fclose(file));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_merge_app_config config = {.loop = loop,
                                  .io = io,
                                  .manager = any_port(TCP, "127.0.0.1")};
    snprintf(config.login.path, sizeof(config.login.path), "%s", PASSWORD_FILE);

    ov_merge_app_config wrong = config;
    wrong.loop = NULL;
    testrun(!ov_merge_app_create(wrong));
    wrong = config;
    wrong.manager.host[0] = 0;
    testrun(!ov_merge_app_create(wrong));
    wrong = config;
    wrong.login.path[0] = 0;
    testrun(!ov_merge_app_create(wrong));
    wrong = config;
    strcpy(wrong.login.path, "/nonexistent/password");
    testrun(!ov_merge_app_create(wrong));
    // the password would be sent in the clear
    wrong = config;
    strcpy(wrong.manager.host, "192.0.2.1");
    testrun(!ov_merge_app_create(wrong));

    uint16_t other = 0x1234;
    testrun(!ov_merge_app_cast(NULL));
    testrun(!ov_merge_app_free(NULL));
    testrun((void *)&other == (void *)ov_merge_app_free((void *)&other));

    // the manager is not there yet
    ov_merge_app *self = ov_merge_app_create(config);
    testrun(self);
    testrun(self == ov_merge_app_cast(self));
    ov_event_loop_run(loop, 10000);
    testrun(-1 == self->socket);

    const ov_socket_configuration a = any_port(UDP, "239.255.42.3");
    const ov_socket_configuration b = any_port(UDP, "239.255.42.3");
    char merges[2][1024] = {0};

    snprintf(merges[0], sizeof(merges[0]),
             "{\"merges\":{\"m1\":{\"loops\":["
             "{\"id\":\"a\",\"multicast\":{\"host\":\"%s\",\"port\":%i}},"
             "{\"id\":\"b\",\"multicast\":{\"host\":\"%s\",\"port\":%i}}]},"
             "\"m2\":{\"loops\":[{\"id\":\"c\"},{\"id\":\"d\"}]},"
             "\"m3\":{\"loops\":[{\"id\":\"c\"}]},\"m4\":1}}",
             a.host, a.port, b.host, b.port);

    Manager manager = {.socket = -1, .refuse = true, .merges = NULL};
    ov_app_config manager_config = {
        .loop = loop, .io = io, .name = "manager", .events_in_loop = true};
    snprintf(manager_config.peer.password_path,
             sizeof(manager_config.peer.password_path), "%s", PASSWORD_FILE);
    manager.app = ov_app_create(manager_config);
    testrun(manager.app);
    testrun(ov_app_register(manager.app, OV_KEY_REGISTER, &manager,
                            on_register));
    testrun(ov_app_register(manager.app, OV_KEY_MERGES, &manager, on_merges));
    testrun(ov_app_register(manager.app, OV_KEY_MERGE, &manager, on_merge));
    testrun(-1 != ov_app_open_listener(
                      manager.app,
                      (ov_io_socket_config){.socket = config.manager}));

    // refused: tried again, and nothing is asked for
    WAIT(2 <= manager.registered);
    testrun(manager.versions == manager.registered);
    testrun(0 == manager.asked);
    manager.refuse = false;

    // an error: tried again with another connection, it stayed idle for good
    WAIT(2 <= manager.asked);

    // something else than merges: nothing is merged
    size_t asked = manager.asked;
    manager.merges = "{\"merges\":{}}";
    WAIT(asked < manager.asked);
    testrun(send_merges(&manager, "{\"merges\":[]}"));
    testrun(send_merges(&manager, "{}"));
    run_msec(loop, 100);
    testrun(0 == ov_merge_core_count(self->core));

    if (ov_test_multicast_delivered()) {

        // told on its own: the ones which are none do not matter
        testrun(send_merges(&manager, merges[0]));
        WAIT(1 <= manager.on);
        testrun(0 == strcmp("m1", manager.last));
        testrun(1 == ov_merge_core_count(self->core));
        testrun(ov_merge_core_is_active(self->core, "m1"));

        // the ones which are refused are told as not active
        WAIT(3 <= manager.off);
        run_msec(loop, 100);
        testrun(3 == manager.off);
        manager.off = 0;

        // the connection is lost: ended, and back with the next one
        manager.merges = merges[0];
        manager.on = 0;
        testrun(ov_app_close(manager.app, manager.socket));
        WAIT(0 == ov_merge_core_count(self->core));
        WAIT(1 <= manager.on);
        testrun(ov_merge_core_is_active(self->core, "m1"));
        WAIT(3 <= manager.off);
        manager.off = 0;

        // one which is not active any more is told as well
        cb_state(self, "m1", false);
        WAIT(1 == manager.off);
    }

    // all are gone
    testrun(send_merges(&manager, "{\"merges\":{}}"));
    WAIT(0 == ov_merge_core_count(self->core));

    // nobody to tell to
    self->socket = -1;
    cb_state(self, "x", true);

    testrun(!ov_merge_app_free(self));
    testrun(!ov_app_free(manager.app));
    testrun(!ov_io_free(io));
    testrun(!ov_event_loop_free(loop));
    unlink(PASSWORD_FILE);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_config_from_value);
    testrun_test(test_app);

    return testrun_counter;
}

testrun_run(all_tests);
