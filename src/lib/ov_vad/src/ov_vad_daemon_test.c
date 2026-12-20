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
        @file           ov_vad_daemon_test.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>

/* Password files of the test are not in /etc/openvocs */
#undef OV_VAD_DAEMON_PASSWORD_DIR
#define OV_VAD_DAEMON_PASSWORD_DIR "/tmp/"
#include "ov_vad_daemon.c"

#include <ov_app/ov_app.h>
#include <ov_base/ov_time.h>
#include <ov_value/ov_value_api.h>

#include <stdatomic.h>
#include <unistd.h>

#define PASSWORD_PATH "/tmp/ov_vad_daemon_test_password"

/* The control, and the manager of the VAD */
typedef struct Control {

    ov_app *app;
    ov_app *manager;
    _Atomic int daemons; // registered as vad
    _Atomic int vads; // registered at the manager
    _Atomic int socket;  // of the last daemon
    _Atomic(const char *) config;

} Control;

static void answer(Control *control, int socket, const ov_value *input,
                   ov_value *response) {

    ov_value *out = ov_value_api_create_success_response(input);
    if (response && !ov_value_object_set(out, OV_KEY_RESPONSE, response))
        ov_value_free(response);
    ov_app_send(control->app, socket, out);
    ov_value_free(out);
}

static void control_register(void *userdata, const char *name, int socket,
                             const ov_value *input) {

    UNUSED(name);

    Control *control = userdata;
    const char *type = ov_value_get_string(
        ov_value_object_get(ov_value_api_get_parameter(input), "type"));

    if (type && (0 == strcmp(type, "vad"))) {
        control->socket = socket;
        control->daemons++;
    }

    answer(control, socket, input, NULL);
}

static void manager_register(void *userdata, const char *name, int socket,
                             const ov_value *input) {

    UNUSED(name);

    Control *control = userdata;
    control->vads++;

    ov_value *out = ov_value_api_create_success_response(input);
    ov_app_send(control->manager, socket, out);
    ov_value_free(out);
}

static void control_get_configuration(void *userdata, const char *name,
                                      int socket, const ov_value *input) {

    UNUSED(name);

    Control *control = userdata;
    const char *config = control->config;
    answer(control, socket, input, ov_value_json_decode(config ? config : "{}"));
}

static ov_socket_configuration free_socket(void) {
    return ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});
}

static void set_config(char out[2048], ov_socket_configuration manager,
                       int activate) {

    snprintf(out, 2048,
             "{\"vad\":{\"limits\":{\"activate\":%i,\"deactivate\":25},"
             "\"login\":{\"path\":\"" PASSWORD_PATH "\"},\"socket\":"
             "{\"host\":\"127.0.0.1\",\"port\":%i,\"type\":\"TCP\"}}}",
             activate, manager.port);
}

#define WAIT(condition)                                                        \
    do {                                                                       \
        for (size_t i = 0; (i < 1000) && !(condition); i++)                    \
            ov_event_loop_run(loop, 10000);                                    \
        testrun(condition);                                                    \
    } while (0)

static void run_msec(ov_event_loop *loop, size_t msec) {

    uint64_t end = ov_time_get_current_time_usecs() + msec * 1000;
    while (ov_time_get_current_time_usecs() < end)
        ov_event_loop_run(loop, 10000);
}

static bool tell_changed(Control *control) {

    ov_value *msg = ov_value_api_message_create("configuration_changed", NULL, 0);
    bool ok = ov_app_send(control->app, control->socket, msg);
    ov_value_free(msg);
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_vad_daemon_create(void) {

    testrun(NULL == ov_vad_daemon_create(
                        (ov_vad_daemon_config){0}));

    uint16_t other = 0x1234;
    testrun(NULL == ov_vad_daemon_cast(NULL));
    testrun(NULL == ov_vad_daemon_cast(&other));
    testrun(NULL == ov_vad_daemon_free(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_daemon_config_from_value(void) {

    ov_value *val = ov_value_json_decode(
        "{\"control\":{\"name\":\"vad1\",\"socket\":{\"host\":\"127.0.0.1\","
        "\"port\":10020,\"type\":\"TLS\"}}}");
    testrun(val);

    for (size_t i = 0; i < 2; i++) {

        ov_vad_daemon_config config =
            ov_vad_daemon_config_from_value(
                (0 == i) ? val : ov_value_object_get(val, "control"));
        testrun(0 == strcmp("vad1", config.control.name));
        testrun(10020 == config.control.connection.socket.port);
    }

    val = ov_value_free(val);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_configuration(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_socket_configuration socket = free_socket();

    Control control = {0};
    control.app = ov_app_create(
        (ov_app_config){.loop = loop, .io = io, .name = "control"});
    testrun(control.app);
    testrun(ov_app_register(control.app, OV_KEY_REGISTER, &control,
                            control_register));
    testrun(ov_app_register(control.app, "get_configuration", &control,
                            control_get_configuration));
    testrun(-1 != ov_app_open_listener(
                      control.app, (ov_io_socket_config){.socket = socket}));

    FILE *file = fopen(PASSWORD_PATH, "w");
    testrun(file);
    testrun(0 < fprintf(file, "secret\n"));
    testrun(0 == fclose(file));

    ov_socket_configuration vad_socket = free_socket();
    control.manager = ov_app_create(
        (ov_app_config){.loop = loop, .io = io, .name = "manager",
                        .events_in_loop = true,
                        .peer.password_path = PASSWORD_PATH});
    testrun(control.manager);
    testrun(ov_app_register(control.manager, OV_KEY_REGISTER, &control,
                            manager_register));
    testrun(-1 !=
            ov_app_open_listener(control.manager, (ov_io_socket_config){
                                                      .socket = vad_socket}));

    // registered, but no VAD without a config
    ov_vad_daemon *daemon =
        ov_vad_daemon_create((ov_vad_daemon_config){
            .loop = loop,
            .io = io,
            .control.connection.socket = socket,
            .control.limits.retry_usec = 100000});
    testrun(daemon);
    testrun(daemon == ov_vad_daemon_cast(daemon));
    WAIT(1 == control.daemons);
    run_msec(loop, 300);
    testrun(NULL == daemon->vad);

    // nor with one which cannot be used
    control.config = "{\"vad\":{}}";
    WAIT(daemon->vad_config);
    run_msec(loop, 300);
    testrun(NULL == daemon->vad);
    testrun(0 == control.vads);

    // nor with a file the VAD may not send to its manager
    const char *paths[] = {"/etc/passwd", "/tmp/../etc/passwd", "tmp/x"};
    char refused[2048] = {0};

    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {

        snprintf(refused, sizeof(refused),
                 "{\"vad\":{\"login\":{\"path\":\"%s\"},\"socket\":"
                 "{\"host\":\"127.0.0.1\",\"port\":%i,\"type\":\"TCP\"}}}",
                 paths[i], vad_socket.port);
        control.config = refused;
        testrun(tell_changed(&control));
        run_msec(loop, 200);
        testrun(NULL == daemon->vad);
        testrun(0 == control.vads);
    }

    // started once it is assigned, and registers at the manager
    char plain[2048] = {0};
    set_config(plain, vad_socket, 3);
    control.config = plain;
    WAIT(daemon->vad);
    WAIT(1 == control.vads);

    // the same config again, or none any more: kept
    const ov_vad_app *vad = daemon->vad;
    testrun(tell_changed(&control));
    run_msec(loop, 100);
    testrun(vad == daemon->vad);
    control.config = NULL;
    testrun(tell_changed(&control));
    run_msec(loop, 100);
    testrun(vad == daemon->vad);
    testrun(1 == control.vads);

    // the connection to the control is lost: kept
    testrun(ov_app_close(control.app, control.socket));
    WAIT(2 == control.daemons);
    run_msec(loop, 100);
    testrun(vad == daemon->vad);
    testrun(1 == control.vads);

    // another one, and back
    char other[2048] = {0};
    set_config(other, vad_socket, 4);

    for (int count = 2; count < 6; count++) {
        control.config = (0 == count % 2) ? other : plain;
        testrun(tell_changed(&control));
        WAIT(count == control.vads);
        testrun(daemon->vad);
        testrun(((0 == count % 2) ? 4 : 3) ==
                ov_vad_app_config_from_value(daemon->vad_config)
                        .core.limits.frames_activate);
    }

    testrun(NULL == ov_vad_daemon_free(daemon));
    testrun(NULL == ov_app_free(control.manager));
    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    unlink(PASSWORD_PATH);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int test_password_path_allowed(void) {

    char dir[] = "/tmp/ov_vad_daemon_pw_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char regular[PATH_MAX] = {0};
    snprintf(regular, sizeof(regular), "%s/password", dir);
    FILE *file = fopen(regular, "w");
    testrun(file && (0 < fprintf(file, "secret\n")) && (0 == fclose(file)));

    char dotdot_name[PATH_MAX] = {0};
    snprintf(dotdot_name, sizeof(dotdot_name), "%s/..b", dir);
    file = fopen(dotdot_name, "w");
    testrun(file && (0 < fprintf(file, "secret\n")) && (0 == fclose(file)));

    char link_file[PATH_MAX] = {0};
    snprintf(link_file, sizeof(link_file), "%s/link", dir);
    testrun(0 == symlink(regular, link_file));

    char link_dir[PATH_MAX] = {0};
    snprintf(link_dir, sizeof(link_dir), "%s/link_dir", dir);
    testrun(0 == symlink("/etc", link_dir));

    char link_dir_target[PATH_MAX] = {0};
    snprintf(link_dir_target, sizeof(link_dir_target), "%s/passwd", link_dir);

    testrun(!password_path_allowed(NULL));
    testrun(!password_path_allowed("/tmp/"));
    testrun(!password_path_allowed("/etc/passwd"));
    testrun(!password_path_allowed("/tmp/../etc/shadow"));
    testrun(!password_path_allowed("/tmp/a/.."));
    testrun(!password_path_allowed(dir));
    testrun(!password_path_allowed(link_file));
    testrun(!password_path_allowed(link_dir_target));
    testrun(password_path_allowed(regular));
    testrun(password_path_allowed(dotdot_name));

    unlink(link_dir);
    unlink(link_file);
    unlink(dotdot_name);
    unlink(regular);
    rmdir(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_password_path_allowed);
    testrun_test(test_ov_vad_daemon_create);
    testrun_test(test_ov_vad_daemon_config_from_value);
    testrun_test(test_configuration);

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
