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
        @file           ov_mixer_daemon_test.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>

/* Password files of the test are not in /etc/openvocs */
#undef OV_MIXER_DAEMON_PASSWORD_DIR
#define OV_MIXER_DAEMON_PASSWORD_DIR "/tmp/"
#include "ov_mixer_daemon.c"
#include <sys/stat.h>

#include <ov_app/ov_app.h>
#include <ov_base/ov_time.h>
#include <ov_value/ov_value_api.h>

#include <fcntl.h>
#include <stdatomic.h>
#include <unistd.h>

/* (with the pid: another run on this host has its own) */
static const char *password_path(void) {

    static char path[100];
    snprintf(path, sizeof(path), "/tmp/ov_mixer_daemon_test_password_%li", (long)getpid());
    return path;
}
#define PASSWORD_PATH password_path()

static bool write_password(const char *path) {

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (-1 == fd) return false;

    bool ok = 7 == write(fd, "secret\n", 7);
    close(fd);
    return ok;
}

/* The control, and the manager of the mixer as well */
typedef struct Control {

    ov_app *app;
    _Atomic int daemons; // registered as mixer
    _Atomic int mixers; // registered at the manager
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

    if (type && (0 == strcmp(type, OV_KEY_AUDIO))) {
        control->mixers++;
    } else if (type && (0 == strcmp(type, "mixer"))) {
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
                       bool vad) {

    snprintf(out, 2048,
             "{\"mixer\":{\"vad\":{\"enabled\":%s},\"manager\":"
             "{\"host\":\"127.0.0.1\",\"port\":%i,\"type\":\"TCP\"},"
             "\"login\":{\"path\":\"%s\"}}}",
             vad ? "true" : "false", manager.port, PASSWORD_PATH);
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

int test_ov_mixer_daemon_create(void) {

    testrun(NULL == ov_mixer_daemon_create(
                        (ov_mixer_daemon_config){0}));

    uint16_t other = 0x1234;
    testrun(NULL == ov_mixer_daemon_cast(NULL));
    testrun(NULL == ov_mixer_daemon_cast(&other));
    testrun(NULL == ov_mixer_daemon_free(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_daemon_config_from_value(void) {

    ov_value *val = ov_value_json_decode(
        "{\"control\":{\"name\":\"mixer1\",\"socket\":{\"host\":\"127.0.0.1\","
        "\"port\":10020,\"type\":\"TLS\"}}}");
    testrun(val);

    for (size_t i = 0; i < 2; i++) {

        ov_mixer_daemon_config config =
            ov_mixer_daemon_config_from_value(
                (0 == i) ? val : ov_value_object_get(val, "control"));
        testrun(0 == strcmp("mixer1", config.control.name));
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

    // registered, but no mixer without a config
    ov_mixer_daemon_config daemon_config = {
        .loop = loop,
        .io = io,
        .control.connection.socket = socket,
        .control.limits.retry_usec = 100000};
    snprintf(daemon_config.login.path, sizeof(daemon_config.login.path), "%s",
             PASSWORD_PATH);
    ov_mixer_daemon *daemon = ov_mixer_daemon_create(daemon_config);
    testrun(daemon);
    testrun(daemon == ov_mixer_daemon_cast(daemon));
    WAIT(1 == control.daemons);
    run_msec(loop, 300);
    testrun(NULL == daemon->mixer);

    // nor with one which cannot be used
    control.config = "{\"mixer\":{}}";
    WAIT(daemon->mixer_config);
    run_msec(loop, 300);
    testrun(NULL == daemon->mixer);
    testrun(0 == control.mixers);

    // nor with a manager over TCP which is not at a loopback address, even
    // if the control allows plaintext
    char refused[2048] = {0};
    snprintf(refused, sizeof(refused),
             "{\"mixer\":{\"manager\":{\"host\":\"192.0.2.1\","
             "\"port\":%i,\"type\":\"TCP\"},\"plaintext\":true}}",
             socket.port);
    control.config = refused;
    testrun(tell_changed(&control));
    run_msec(loop, 200);
    testrun(NULL == daemon->mixer);
    testrun(0 == control.mixers);

    // started once it is assigned, and registers at the manager
    char plain[2048] = {0};
    set_config(plain, socket, false);
    control.config = plain;
    WAIT(daemon->mixer);
    WAIT(1 == control.mixers);

    // the same config again, or none any more: kept
    const ov_mixer_app *mixer = daemon->mixer;
    testrun(tell_changed(&control));
    run_msec(loop, 100);
    testrun(mixer == daemon->mixer);
    control.config = NULL;
    testrun(tell_changed(&control));
    run_msec(loop, 100);
    testrun(mixer == daemon->mixer);
    testrun(1 == control.mixers);

    /* one ov_mixer_app_create refuses: the mixer which runs was stopped
     * before that was noticed */
    control.config = refused;
    testrun(tell_changed(&control));
    run_msec(loop, 100);
    testrun(mixer == daemon->mixer);
    char noise[2048] = {0};
    snprintf(noise, sizeof(noise),
             "{\"mixer\":{\"noise\":5,\"manager\":{\"host\":\"127.0.0.1\","
             "\"port\":%i,\"type\":\"TCP\"}}}",
             socket.port);
    control.config = noise;
    testrun(tell_changed(&control));
    run_msec(loop, 100);
    testrun(mixer == daemon->mixer);

    // and one while the password cannot be read (root reads any file)
    if (0 != geteuid()) {
        char other[2048] = {0};
        set_config(other, socket, true);
        testrun(0 == chmod(PASSWORD_PATH, 0));
        control.config = other;
        testrun(tell_changed(&control));
        run_msec(loop, 100);
        testrun(0 == chmod(PASSWORD_PATH, 0600));
        testrun(mixer == daemon->mixer);
    }

    control.config = NULL;

    // the connection to the control is lost: kept
    testrun(ov_app_close(control.app, control.socket));
    WAIT(2 == control.daemons);
    run_msec(loop, 100);
    testrun(mixer == daemon->mixer);
    testrun(1 == control.mixers);

    // another one, and back
    char vad[2048] = {0};
    set_config(vad, socket, true);

    for (int count = 2; count < 6; count++) {
        control.config = (0 == count % 2) ? vad : plain;
        testrun(tell_changed(&control));
        WAIT(count == control.mixers);
        testrun(daemon->mixer);
        testrun((0 == count % 2) ==
                ov_mixer_app_config_from_value(daemon->mixer_config)
                    .mixer.incoming_vad);
    }

    testrun(NULL == ov_mixer_daemon_free(daemon));
    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Started by some manager, which tells its socket */
int test_manager(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_socket_configuration socket = free_socket();
    ov_socket_configuration other = free_socket();

    Control control = {0};
    control.app = ov_app_create(
        (ov_app_config){.loop = loop, .io = io, .name = "control"});
    testrun(control.app);
    testrun(ov_app_register(control.app, OV_KEY_REGISTER, &control,
                            control_register));
    testrun(ov_app_register(control.app, "get_configuration", &control,
                            control_get_configuration));

    // nobody answers: started with the default settings
    ov_mixer_daemon_config config = {.loop = loop,
                                     .io = io,
                                     .control.connection.socket = socket,
                                     .control.limits.retry_usec = 100000,
                                     .manager = socket,
                                     .limits.wait_usec = 200000};
    snprintf(config.login.path, sizeof(config.login.path), "%s",
             PASSWORD_PATH);
    ov_mixer_daemon *daemon = ov_mixer_daemon_create(config);
    testrun(daemon);
    run_msec(loop, 50);
    testrun(NULL == daemon->mixer);
    WAIT(daemon->mixer);

    // no configuration there: kept
    testrun(-1 != ov_app_open_listener(
                      control.app, (ov_io_socket_config){.socket = socket}));
    WAIT(1 == control.daemons);
    WAIT(1 == control.mixers);
    const ov_mixer_app *mixer = daemon->mixer;
    run_msec(loop, 300);
    testrun(mixer == daemon->mixer);

    // audio settings of the configuration, but not its manager
    char text[2048] = {0};
    set_config(text, other, true);
    control.config = text;
    testrun(tell_changed(&control));
    WAIT(2 == control.mixers);

    ov_mixer_app_config used =
        ov_mixer_app_config_from_value(daemon->mixer_config);
    testrun(used.mixer.incoming_vad);
    testrun(used.manager.port == socket.port);

    // another manager there changes nothing
    char moved[2048] = {0};
    set_config(moved, free_socket(), true);
    control.config = moved;
    mixer = daemon->mixer;
    testrun(tell_changed(&control));
    run_msec(loop, 200);
    testrun(mixer == daemon->mixer);
    testrun(2 == control.mixers);
    testrun(NULL == ov_mixer_daemon_free(daemon));

    // the configuration is there in time, and the timer not used
    config.limits.wait_usec = 0;
    daemon = ov_mixer_daemon_create(config);
    testrun(daemon);
    testrun(OV_TIMER_INVALID != daemon->timer);
    WAIT(3 == control.mixers);
    testrun(OV_TIMER_INVALID == daemon->timer);
    testrun(NULL == ov_mixer_daemon_free(daemon));

    // freed while it waits
    daemon = ov_mixer_daemon_create(config);
    testrun(daemon);
    testrun(NULL == ov_mixer_daemon_free(daemon));

    // the login of its manager is the choice of who started it
    snprintf(config.login.path, sizeof(config.login.path), "/tmp/..%s",
             PASSWORD_PATH);
    daemon = ov_mixer_daemon_create(config);
    testrun(daemon);
    WAIT(4 == control.mixers);
    testrun(NULL == ov_mixer_daemon_free(daemon));

    // without one: the one of the services
    config.login.path[0] = 0;
    daemon = ov_mixer_daemon_create(config);
    testrun(daemon);
    testrun(0 == strcmp(OV_MIXER_DAEMON_PASSWORD_DIR
                        OV_PEER_LOGIN_LOCAL_DEFAULT_FILE,
                        daemon->config.login.path));
    testrun(NULL == ov_mixer_daemon_free(daemon));

    // login of the manager only
    struct ov_mixer_daemon some = {.config = config};
    strcpy(some.config.login.path, "/some/path");
    ov_value *input =
        ov_value_json_decode("{\"login\":{\"path\":\"/a\"},\"noise\":-40}");
    ov_value *out = create_config(&some, input);
    testrun(0 == strcmp("/some/path", ov_value_get_string(ov_value_pointer_get(
                                          out, "/login/path"))));
    testrun(ov_value_object_get(out, "noise"));
    ov_value_free(out);
    some.config.login.path[0] = 0;
    out = create_config(&some, input);
    testrun(!ov_value_pointer_get(out, "/login/path"));
    ov_value_free(out);
    ov_value_free(input);

    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void manager_register(void *userdata, const char *name, int socket,
                             const ov_value *input) {

    UNUSED(name);

    Control *manager = userdata;
    manager->mixers++;
    manager->socket = socket;
    answer(manager, socket, input, NULL);
}

/* The password and plaintext are the ones of the local config, never the ones
 * of the control: it must not send the password anywhere, or in the clear */
int test_login_of_local_config(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    char other_path[100] = {0};
    snprintf(other_path, sizeof(other_path),
             "/tmp/ov_mixer_daemon_test_other_%li", (long)getpid());
    int fd = open(other_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    testrun(-1 != fd);
    testrun(6 == write(fd, "wrong\n", 6));
    close(fd);

    ov_socket_configuration socket = free_socket();
    ov_socket_configuration msocket = free_socket();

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

    // the manager knows the password of the local config only
    Control manager = {0};
    ov_app_config manager_config = {
        .loop = loop, .io = io, .name = "manager", .events_in_loop = true};
    snprintf(manager_config.peer.password_path,
             sizeof(manager_config.peer.password_path), "%s", PASSWORD_PATH);
    manager.app = ov_app_create(manager_config);
    testrun(manager.app);
    testrun(ov_app_register(manager.app, OV_KEY_REGISTER, &manager,
                            manager_register));
    testrun(-1 != ov_app_open_listener(
                      manager.app, (ov_io_socket_config){.socket = msocket}));

    char local_text[200] = {0};
    snprintf(local_text, sizeof(local_text),
             "{\"control\":{\"service\":{\"login\":{\"path\":\"%s\"}}}}",
             PASSWORD_PATH);
    ov_value *local = ov_value_json_decode(local_text);
    testrun(local);
    ov_mixer_daemon_config config = ov_mixer_daemon_config_from_value(local);
    local = ov_value_free(local);
    testrun(0 == strcmp(PASSWORD_PATH, config.login.path));
    testrun(!config.plaintext);

    config.loop = loop;
    config.io = io;
    config.control.connection.socket = socket;
    config.control.limits.retry_usec = 100000;

    // another file of the passwords named by the control is not sent
    char text[2048] = {0};
    snprintf(text, sizeof(text),
             "{\"mixer\":{\"manager\":{\"host\":\"127.0.0.1\",\"port\":%i,"
             "\"type\":\"TCP\"},\"login\":{\"path\":\"%s\"}}}",
             msocket.port, other_path);
    control.config = text;

    ov_mixer_daemon *daemon = ov_mixer_daemon_create(config);
    testrun(daemon);
    WAIT(daemon->mixer);
    WAIT(1 == manager.mixers);

    // the control allows plaintext: ignored, the mixer which runs is kept
    const ov_mixer_app *mixer = daemon->mixer;
    snprintf(text, sizeof(text),
             "{\"mixer\":{\"manager\":{\"host\":\"192.0.2.1\",\"port\":%i,"
             "\"type\":\"TCP\"},\"plaintext\":true}}",
             msocket.port);
    testrun(tell_changed(&control));
    run_msec(loop, 200);
    testrun(mixer == daemon->mixer);
    testrun(NULL == ov_mixer_daemon_free(daemon));

    // nor is one started with it
    daemon = ov_mixer_daemon_create(config);
    testrun(daemon);
    WAIT(daemon->mixer_config);
    testrun(NULL == daemon->mixer);
    testrun(NULL == ov_mixer_daemon_free(daemon));

    // the local config does
    config.plaintext = true;
    daemon = ov_mixer_daemon_create(config);
    testrun(daemon);
    WAIT(daemon->mixer);
    testrun(NULL == ov_mixer_daemon_free(daemon));

    unlink(other_path);

    testrun(NULL == ov_app_free(manager.app));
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

    return ov_peer_login_path_allowed(path, OV_MIXER_DAEMON_PASSWORD_DIR);
}

int test_password_path_allowed(void) {

    char dir[] = "/tmp/ov_mixer_daemon_pw_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char regular[PATH_MAX] = {0};
    snprintf(regular, sizeof(regular), "%s/password", dir);
    testrun(write_password(regular));

    char dotdot_name[PATH_MAX] = {0};
    snprintf(dotdot_name, sizeof(dotdot_name), "%s/..password", dir);
    testrun(write_password(dotdot_name));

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
    testrun(!password_path_allowed("/tmp"));
    testrun(!password_path_allowed("tmp/password"));
    testrun(!password_path_allowed("/etc/openvocs/services/password"));
    testrun(!password_path_allowed("/tmp/../etc/shadow"));
    testrun(!password_path_allowed("/tmp/a/../../etc/shadow"));
    testrun(!password_path_allowed("/tmp/.."));
    testrun(!password_path_allowed("/tmpx/password"));
    testrun(!password_path_allowed(dir));
    testrun(!password_path_allowed(link_file));
    testrun(!password_path_allowed(link_dir_target));

    testrun(password_path_allowed(PASSWORD_PATH));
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

    if (!write_password(PASSWORD_PATH)) return -1;

    testrun_test(test_password_path_allowed);
    testrun_test(test_ov_mixer_daemon_create);
    testrun_test(test_ov_mixer_daemon_config_from_value);
    testrun_test(test_configuration);
    testrun_test(test_manager);
    testrun_test(test_login_of_local_config);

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
