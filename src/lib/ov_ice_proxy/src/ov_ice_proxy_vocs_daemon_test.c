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
        @file           ov_ice_proxy_vocs_daemon_test.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>

/* Password files of the test are not in /etc/openvocs */
#undef OV_ICE_PROXY_VOCS_DAEMON_PASSWORD_DIR
#define OV_ICE_PROXY_VOCS_DAEMON_PASSWORD_DIR "/tmp/"
#include "ov_ice_proxy_vocs_daemon.c"

#include <ov_app/ov_app.h>
#include <ov_base/ov_time.h>
#include <ov_value/ov_value_api.h>
#include <ov_test/ov_test.h>

#include <fcntl.h>
#include <stdatomic.h>
#include <unistd.h>

#define PASSWORD_PATH "/tmp/ov_ice_proxy_vocs_daemon_test_password"

static bool write_password(const char *path) {

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (-1 == fd) return false;

    bool ok = 7 == write(fd, "secret\n", 7);
    close(fd);
    return ok;
}

/* The control, and the manager of the proxy as well */
typedef struct Control {

    ov_app *app;
    _Atomic int daemons; // registered as ice_proxy
    _Atomic int proxies; // registered at the manager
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

    if (!type) {
        control->proxies++;
    } else if (0 == strcmp(type, "ice_proxy")) {
        control->socket = socket;
        control->daemons++;
    }

    answer(control, socket, input, NULL);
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
                       bool multiplexing, const char *cert) {

    snprintf(out, 2048,
             "{\"proxy\":{\"multiplexing\":%s,"
             "\"ssl\":{\"certificate\":\"%s\",\"key\":\"%s\"},"
             "\"login\":{\"path\":\"" PASSWORD_PATH "\"},"
             "\"manager\":{\"host\":\"127.0.0.1\",\"port\":%i,\"type\":\"TCP\"},"
             "\"external\":{\"host\":\"127.0.0.1\",\"port\":0,\"type\":\"UDP\"},"
             "\"internal\":{\"host\":\"127.0.0.1\",\"port\":0,\"type\":\"UDP\"}}}",
             multiplexing ? "true" : "false", cert, OV_TEST_CERT_KEY,
             manager.port);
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

int test_ov_ice_proxy_vocs_daemon_create(void) {

    testrun(NULL == ov_ice_proxy_vocs_daemon_create(
                        (ov_ice_proxy_vocs_daemon_config){0}));

    uint16_t other = 0x1234;
    testrun(NULL == ov_ice_proxy_vocs_daemon_cast(NULL));
    testrun(NULL == ov_ice_proxy_vocs_daemon_cast(&other));
    testrun(NULL == ov_ice_proxy_vocs_daemon_free(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_vocs_daemon_config_from_value(void) {

    ov_value *val = ov_value_json_decode(
        "{\"control\":{\"name\":\"proxy1\",\"socket\":{\"host\":\"127.0.0.1\","
        "\"port\":10020,\"type\":\"TLS\"}}}");
    testrun(val);

    for (size_t i = 0; i < 2; i++) {

        ov_ice_proxy_vocs_daemon_config config =
            ov_ice_proxy_vocs_daemon_config_from_value(
                (0 == i) ? val : ov_value_object_get(val, "control"));
        testrun(0 == strcmp("proxy1", config.control.name));
        testrun(10020 == config.control.connection.socket.port);
        // the default password of the services, never in the clear
        testrun(0 == strcmp(OV_ICE_PROXY_VOCS_DAEMON_PASSWORD_DIR
                            OV_PEER_LOGIN_LOCAL_DEFAULT_FILE,
                            config.login.path));
        testrun(!config.plaintext);
    }

    val = ov_value_free(val);

    val = ov_value_json_decode(
        "{\"control\":{\"service\":{\"plaintext\":true,\"login\":"
        "{\"path\":\"/x/y\"}}}}");
    testrun(val);
    ov_ice_proxy_vocs_daemon_config config =
        ov_ice_proxy_vocs_daemon_config_from_value(val);
    testrun(0 == strcmp("/x/y", config.login.path));
    testrun(config.plaintext);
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

    // registered, but no proxy without a config
    ov_ice_proxy_vocs_daemon_config daemon_config = {
        .loop = loop,
        .io = io,
        .control.connection.socket = socket,
        .control.limits.retry_usec = 100000};
    snprintf(daemon_config.login.path, sizeof(daemon_config.login.path), "%s",
             PASSWORD_PATH);
    ov_ice_proxy_vocs_daemon *daemon =
        ov_ice_proxy_vocs_daemon_create(daemon_config);
    testrun(daemon);
    testrun(daemon == ov_ice_proxy_vocs_daemon_cast(daemon));
    WAIT(1 == control.daemons);
    run_msec(loop, 300);
    testrun(NULL == daemon->proxy);

    // nor with one which cannot be used
    char invalid[2048] = {0};
    set_config(invalid, socket, false, "/nonexistent.crt");
    control.config = invalid;
    WAIT(daemon->proxy_config);
    run_msec(loop, 300);
    testrun(NULL == daemon->proxy);
    testrun(0 == control.proxies);

    /* nor with a manager over TCP which is not at a loopback address: the
     * control does not allow plaintext, whatever it says, and the file it
     * names is not used */
    const char *logins[] = {"", "\"login\":{\"path\":\"/etc/passwd\"},",
                            "\"login\":{\"path\":\"" PASSWORD_PATH "\"},"};
    char refused[2048] = {0};
    for (size_t i = 0; i < sizeof(logins) / sizeof(logins[0]); i++) {
        snprintf(
            refused, sizeof(refused),
            "{\"proxy\":{\"multiplexing\":false,\"plaintext\":true,"
            "\"ssl\":{\"certificate\":\"%s\",\"key\":\"%s\"},%s"
            "\"manager\":{\"host\":\"192.0.2.1\",\"port\":%i,\"type\":\"TCP\"},"
            "\"external\":{\"host\":\"127.0.0.1\",\"port\":0,\"type\":\"UDP\"},"
            "\"internal\":{\"host\":\"127.0.0.1\",\"port\":0,\"type\":\"UDP\"}}}",
            OV_TEST_CERT, OV_TEST_CERT_KEY, logins[i], socket.port);
        control.config = refused;
        testrun(tell_changed(&control));
        run_msec(loop, 200);
        testrun(NULL == daemon->proxy);
        testrun(0 == control.proxies);
    }

    // started once it is assigned, and registers at the manager
    char dynamic[2048] = {0};
    set_config(dynamic, socket, false, OV_TEST_CERT);
    control.config = dynamic;
    WAIT(daemon->proxy);
    WAIT(1 == control.proxies);

    // the same config again, or none any more: kept
    const ov_ice_proxy_vocs_app *proxy = daemon->proxy;
    testrun(tell_changed(&control));
    run_msec(loop, 100);
    testrun(proxy == daemon->proxy);
    control.config = NULL;
    testrun(tell_changed(&control));
    run_msec(loop, 100);
    testrun(proxy == daemon->proxy);
    testrun(1 == control.proxies);

    // the connection to the control is lost: kept
    testrun(ov_app_close(control.app, control.socket));
    WAIT(2 == control.daemons);
    run_msec(loop, 100);
    testrun(proxy == daemon->proxy);
    testrun(1 == control.proxies);

    // another one, of the other kind, and back
    char multiplexing[2048] = {0};
    set_config(multiplexing, socket, true, OV_TEST_CERT);

    for (int count = 2; count < 6; count++) {
        control.config = (0 == count % 2) ? multiplexing : dynamic;
        testrun(tell_changed(&control));
        WAIT(count == control.proxies);
        testrun(daemon->proxy);
    }

    testrun(NULL == ov_ice_proxy_vocs_daemon_free(daemon));
    testrun(NULL == ov_app_free(control.app));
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

static bool password_path_allowed(const char *path) {

    return ov_peer_login_path_allowed(path,
                                      OV_ICE_PROXY_VOCS_DAEMON_PASSWORD_DIR);
}

int test_password_path_allowed(void) {

    char dir[] = "/tmp/ov_ice_proxy_daemon_pw_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char regular[PATH_MAX] = {0};
    snprintf(regular, sizeof(regular), "%s/password", dir);
    testrun(write_password(regular));

    char link_file[PATH_MAX] = {0};
    snprintf(link_file, sizeof(link_file), "%s/link", dir);
    testrun(0 == symlink(regular, link_file));

    char link_dir[PATH_MAX] = {0};
    snprintf(link_dir, sizeof(link_dir), "%s/link_dir", dir);
    testrun(0 == symlink("/etc", link_dir));

    char link_dir_target[PATH_MAX] = {0};
    snprintf(link_dir_target, sizeof(link_dir_target), "%s/passwd", link_dir);

    testrun(!password_path_allowed(NULL));
    testrun(!password_path_allowed(""));
    testrun(!password_path_allowed("/tmp/"));
    testrun(!password_path_allowed("/etc/passwd"));
    testrun(!password_path_allowed("/tmp/../etc/shadow"));
    testrun(!password_path_allowed(dir));
    testrun(!password_path_allowed(link_file));
    testrun(!password_path_allowed(link_dir_target));
    testrun(password_path_allowed(regular));

    unlink(link_dir);
    unlink(link_file);
    unlink(regular);
    rmdir(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    if (!write_password(PASSWORD_PATH)) return -1;
    testrun_test(test_password_path_allowed);
    testrun_test(test_ov_ice_proxy_vocs_daemon_create);
    testrun_test(test_ov_ice_proxy_vocs_daemon_config_from_value);
    testrun_test(test_configuration);
    unlink(PASSWORD_PATH);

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
