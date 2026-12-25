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
        @file           ov_interconnect_daemon_test.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
/* Password files of the test are not in /etc/openvocs */
#undef OV_INTERCONNECT_DAEMON_PASSWORD_DIR
#define OV_INTERCONNECT_DAEMON_PASSWORD_DIR "/tmp/"
#include "ov_interconnect_daemon.c"
#include "ov_interconnect_test_helper.h"

#include <ov_app/ov_app.h>
#include <ov_value/ov_value_api.h>

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <sys/wait.h>

/*----------------------------------------------------------------------------*/

/* Some control */
typedef struct Control {

    ov_app *app;
    _Atomic int daemons; // registered as interconnect
    _Atomic int asked;   // for the configuration
    _Atomic int socket;  // of the last daemon

    // asked for by the threads of the app, see control_assign
    pthread_mutex_t lock;
    ov_value *config;

} Control;

/* A copy of config (NULL: none) is what the daemon is told from now on */
static bool control_assign(Control *control, const ov_value *config) {

    ov_value *copy = config ? ov_value_clone(config) : NULL;

    pthread_mutex_lock(&control->lock);
    ov_value *former = control->config;
    control->config = copy;
    pthread_mutex_unlock(&control->lock);

    ov_value_free(former);
    return !config || copy;
}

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

    if (type && (0 == strcmp(type, "interconnect"))) {
        control->socket = socket;
        control->daemons++;
    }

    answer(control, socket, input, NULL);
}

static void control_get_configuration(void *userdata, const char *name,
                                      int socket, const ov_value *input) {

    UNUSED(name);

    Control *control = userdata;

    pthread_mutex_lock(&control->lock);
    ov_value *config =
        control->config ? ov_value_clone(control->config) : ov_value_object();
    pthread_mutex_unlock(&control->lock);

    answer(control, socket, input, config);
    control->asked++;
}

static bool tell_changed(Control *control) {

    ov_value *msg =
        ov_value_api_message_create("configuration_changed", NULL, 0);
    bool ok = ov_app_send(control->app, control->socket, msg);
    ov_value_free(msg);
    return ok;
}

static bool set_text(ov_value *object, const char *key, const char *text) {
    return ov_value_object_set(object, key, ov_value_string(text));
}

static bool set_socket(ov_value *sockets, const char *key,
                       ov_socket_configuration socket) {

    ov_value *value = NULL;
    return ov_socket_configuration_to_value(socket, &value) &&
           ov_value_object_set(sockets, key, value);
}

/* As it is set at the control, of the config of the other tests */
static ov_value *create_configuration(const char *binary) {

    ov_interconnect_config config = test_config(NULL, NULL);

    ov_value *out = ov_value_json_decode(
        "{\"interconnect\":{\"socket\":{\"client\":false},\"tls\":{\"dtls\":{}},"
        "\"mixer_process\":{\"password\":{}},"
        "\"loops\":{\"loop1\":{\"host\":\"224.0.0.1\",\"port\":12345}}}}");

    ov_value *ic = ov_value_object_get(out, "interconnect");
    ov_value *sockets = ov_value_object_get(ic, "socket");
    ov_value *tls = ov_value_object_get(ic, "tls");
    ov_value *dtls = ov_value_object_get(tls, "dtls");
    ov_value *process = ov_value_object_get(ic, "mixer_process");

    bool ok = set_text(ic, "name", config.name) &&
              set_text(ic, "password", config.password) &&
              set_socket(sockets, "signaling", config.socket.signaling) &&
              set_socket(sockets, "media", config.socket.media) &&
              set_socket(sockets, "internal", config.socket.internal) &&
              set_socket(sockets, "mixer", config.socket.mixer) &&
              set_text(tls, "domains", config.tls.domains) &&
              set_text(dtls, "certificate", config.dtls.cert) &&
              set_text(dtls, "key", config.dtls.key) &&
              set_text(dtls, "CA file", config.dtls.ca.file) &&
              set_text(process, "binary", binary) &&
              set_text(ov_value_object_get(process, "password"), "path",
                       config.mixer_process.password);

    return ok ? out : ov_value_free(out);
}

static bool set_volume(ov_value *config, double volume) {

    return ov_value_object_set(ov_value_object_get(config, "interconnect"),
                               "volume", ov_value_number(volume));
}

#define WAIT(condition)                                                        \
    do {                                                                       \
        for (size_t i = 0; (i < 1000) && !(condition); i++)                    \
            ov_event_loop_run(loop, 10000);                                    \
        testrun(condition);                                                    \
    } while (0)

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_interconnect_daemon_create(void) {

    testrun(NULL ==
            ov_interconnect_daemon_create((ov_interconnect_daemon_config){0}));

    uint16_t other = 0x1234;
    testrun(NULL == ov_interconnect_daemon_cast(NULL));
    testrun(NULL == ov_interconnect_daemon_cast(&other));
    testrun(NULL == ov_interconnect_daemon_free(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_daemon_config_from_value(void) {

    ov_value *val = ov_value_json_decode(
        "{\"control\":{\"name\":\"ic1\",\"socket\":{\"host\":\"127.0.0.1\","
        "\"port\":10020,\"type\":\"TLS\"},"
        "\"mixer_process\":{\"binary\":\"/opt/local/mixer\"}}}");
    testrun(val);

    for (size_t i = 0; i < 2; i++) {

        ov_interconnect_daemon_config config =
            ov_interconnect_daemon_config_from_value(
                (0 == i) ? val : ov_value_object_get(val, "control"));
        testrun(0 == strcmp("ic1", config.control.name));
        testrun(10020 == config.control.connection.socket.port);
        testrun(0 == strcmp("/opt/local/mixer", config.mixer_process.binary));
        testrun(0 == config.path[0]);
        testrun(!config.plaintext);
    }

    val = ov_value_free(val);

    val = ov_value_json_decode(
        "{\"control\":{\"service\":{\"plaintext\":true}}}");
    testrun(val);
    testrun(ov_interconnect_daemon_config_from_value(val).plaintext);
    val = ov_value_free(val);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_configuration(void) {

    /* The mixer is a script, which tells how it was started */
    char binary[64] = {0};
    char args[64] = {0};
    snprintf(binary, sizeof(binary), "/tmp/ov_ic_daemon_test_%i", getpid());
    snprintf(args, sizeof(args), "%s.args", binary);

    FILE *file = fopen(binary, "w");
    testrun(file);
    testrun(0 < fprintf(file,
                        "#!/bin/sh\necho \"$(pwd -P) $*\" > %s.new\n"
                        "mv %s.new %s\nexec sleep 60\n",
                        args, args, args));
    testrun(0 == fclose(file));
    testrun(0 == chmod(binary, 0700));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_socket_configuration socket = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    Control control = {0};
    testrun(0 == pthread_mutex_init(&control.lock, NULL));
    control.app = ov_app_create(
        (ov_app_config){.loop = loop, .io = io, .name = "control"});
    testrun(control.app);
    testrun(ov_app_register(control.app, OV_KEY_REGISTER, &control,
                            control_register));
    testrun(ov_app_register(control.app, "get_configuration", &control,
                            control_get_configuration));
    testrun(-1 != ov_app_open_listener(
                      control.app, (ov_io_socket_config){.socket = socket}));

    /* A remote binary specified by ov_cc must NEVER be executed */
    char evil_binary[64] = {0};
    char evil_marker[64] = {0};
    snprintf(evil_binary, sizeof(evil_binary), "/tmp/ov_ic_daemon_evil_%i",
             getpid());
    snprintf(evil_marker, sizeof(evil_marker), "%s.ran", evil_binary);
    file = fopen(evil_binary, "w");
    testrun(file);
    testrun(0 < fprintf(file, "#!/bin/sh\ntouch %s\n", evil_marker));
    testrun(0 == fclose(file));
    testrun(0 == chmod(evil_binary, 0700));

    char link_pw[64] = {0};
    snprintf(link_pw, sizeof(link_pw), "/tmp/ov_ic_daemon_pw_link_%i", getpid());
    unlink(link_pw);
    testrun(0 == symlink(test_mixer_password_path(), link_pw));

    // registered, but no interconnect without a config
    ov_interconnect_daemon_config dconf = {
        .loop = loop,
        .io = io,
        .path = "some/config.yaml",
        .control.connection.socket = socket,
        .control.limits.retry_usec = 100000};
    snprintf(dconf.mixer_process.binary, sizeof(dconf.mixer_process.binary),
             "%s", binary);
    ov_interconnect_daemon *self = ov_interconnect_daemon_create(dconf);
    testrun(self);
    testrun(self == ov_interconnect_daemon_cast(self));
    WAIT(1 == control.daemons);
    WAIT(2 < control.asked);
    testrun(NULL == self->interconnect);

    // nor with one which cannot be used, nothing is left of it
    ov_value *config = create_configuration(evil_binary);
    testrun(config);
    ov_value *empty = ov_value_json_decode("{\"interconnect\":{}}");
    testrun(empty);
    testrun(control_assign(&control, empty));
    empty = ov_value_free(empty);
    int asked = control.asked;
    WAIT(asked + 2 < control.asked);
    testrun(NULL == self->interconnect);
    testrun(NULL == self->io);
    testrun(control_assign(&control, NULL));

    // remote password path outside allowed dir or via symlink is refused
    const char *bad_pw[] = {"/etc/passwd", "/tmp/../etc/passwd", link_pw};
    for (size_t i = 0; i < sizeof(bad_pw) / sizeof(bad_pw[0]); i++) {
        ov_value *bad_cfg = create_configuration(evil_binary);
        testrun(bad_cfg);
        testrun(set_text(ov_value_pointer_get(
                             bad_cfg, "/interconnect/mixer_process/password"),
                         "path", bad_pw[i]));
        testrun(control_assign(&control, bad_cfg));
        asked = control.asked;
        testrun(tell_changed(&control));
        WAIT(asked < control.asked);
        run_loop(loop, 100000);
        testrun(NULL == self->interconnect);
        testrun(NULL == self->io);
        testrun(control_assign(&control, NULL));
        ov_value_free(bad_cfg);
    }

    // the same for the password files of a peer and of the cc socket
    for (size_t i = 0; i < 2 * (sizeof(bad_pw) / sizeof(bad_pw[0])); i++) {

        char more[256] = {0};
        snprintf(more, sizeof(more),
                 (0 == i % 2)
                     ? "{\"peers\":{\"alpha\":{\"password\":"
                       "{\"path\":\"%s\"},\"loops\":[]}}}"
                     : "{\"command\":{\"password\":{\"path\":\"%s\"}}}",
                 bad_pw[i / 2]);

        ov_value *bad_cfg = create_configuration(evil_binary);
        ov_value *add = ov_value_json_decode(more);
        testrun(bad_cfg && add);

        const char *key = (0 == i % 2) ? "peers" : "command";
        testrun(ov_value_object_set(
            ov_value_object_get(bad_cfg, "interconnect"), key,
            ov_value_object_remove(add, key)));
        add = ov_value_free(add);

        testrun(control_assign(&control, bad_cfg));
        asked = control.asked;
        testrun(tell_changed(&control));
        WAIT(asked < control.asked);
        run_loop(loop, 100000);
        testrun(NULL == self->interconnect);
        testrun(NULL == self->io);
        testrun(control_assign(&control, NULL));
        ov_value_free(bad_cfg);
    }

    /* plaintext of the control is ignored: no password over TCP at an
     * address which is no loopback one (0.0.0.0 for the mixers) */
    ov_value *plain_cfg = create_configuration(evil_binary);
    testrun(plain_cfg);
    ov_value *ic = ov_value_object_get(plain_cfg, "interconnect");
    testrun(ov_value_object_set(ic, "plaintext", ov_value_true()));
    testrun(set_text(ov_value_pointer_get(ic, "/socket/mixer"), "host",
                     "0.0.0.0"));
    testrun(control_assign(&control, plain_cfg));
    asked = control.asked;
    testrun(tell_changed(&control));
    WAIT(asked < control.asked);
    run_loop(loop, 100000);
    testrun(NULL == self->interconnect);
    testrun(NULL == self->io);
    testrun(control_assign(&control, NULL));
    ov_value_free(plain_cfg);

    // started once it is assigned, with its loops and LOCAL mixer binary
    // (remote evil_binary in config MUST be ignored)
    testrun(control_assign(&control, config));
    WAIT(self->interconnect);
    testrun(self->io);
    testrun(1 == ov_dict_count(self->interconnect->loops));
    testrun(1 == self->interconnect->spawned_mixers.count);
    testrun(!self->interconnect->config.mixer_configure);
    testrun(0 == strcmp(test_resource_dir,
                        self->interconnect->config.tls.domains));
    testrun(0 != access(evil_marker, F_OK));

    // the mixer is started with our config, in our directory
    WAIT(0 == access(args, R_OK));
    char cwd[PATH_MAX] = {0};
    char told[2 * PATH_MAX] = {0};
    testrun(getcwd(cwd, sizeof(cwd)));
    file = fopen(args, "r");
    testrun(file);
    testrun(fgets(told, sizeof(told), file));
    fclose(file);
    testrun(0 == strncmp(told, cwd, strlen(cwd)));
    testrun(strstr(told, " -h 127.0.0.1 -p "));
    testrun(strstr(told, " -l "));
    testrun(strstr(told, " -c some/config.yaml\n"));

    // the same again, none any more, or the control lost: kept
    const ov_interconnect *interconnect = self->interconnect;
    asked = control.asked;
    testrun(tell_changed(&control));
    WAIT(asked < control.asked);
    testrun(control_assign(&control, NULL));
    testrun(tell_changed(&control));
    WAIT(asked + 1 < control.asked);
    testrun(ov_app_close(control.app, control.socket));
    WAIT(2 == control.daemons);
    run_loop(loop, 200000);
    testrun(interconnect == self->interconnect);

    /* One which cannot be used: what runs is kept, with its sessions (it was
     * stopped before the new one was looked at) */
    for (int which = 0; which < 5; which++) {

        ov_value *bad_cfg = NULL;
        testrun(ov_value_copy((void **)&bad_cfg, config));
        ov_value *part = ov_value_object_get(bad_cfg, "interconnect");

        switch (which) {
        case 0:
            testrun(set_text(ov_value_pointer_get(part,
                                                  "/mixer_process/password"),
                             "path", "/etc/passwd"));
            break;
        case 1:
            testrun(set_text(ov_value_pointer_get(part,
                                                  "/mixer_process/password"),
                             "path", "/tmp/ov_ic_daemon_no_such_file"));
            break;
        case 2:
            testrun(ov_value_object_set(
                part, "mixer", ov_value_json_decode("{\"noise\":5}")));
            break;
        case 3:
            testrun(set_text(ov_value_object_get(part, "tls"), "domains",
                             "/tmp/ov_ic_daemon_no_such_dir"));
            break;
        default:
            testrun(ov_value_object_set(part, "peers", ov_value_int(1)));
            break;
        }

        testrun(control_assign(&control, bad_cfg));
        asked = control.asked;
        testrun(tell_changed(&control));
        WAIT(asked < control.asked);
        run_loop(loop, 100000);
        testrun(interconnect == self->interconnect);
        testrun(self->io);
        testrun(control_assign(&control, NULL));
        ov_value_free(bad_cfg);
    }

    /* One whose mistake is seen with the sockets only: the one before is started
     * again */
    {
        ov_value *bad_cfg = NULL;
        testrun(ov_value_copy((void **)&bad_cfg, config));
        testrun(set_text(ov_value_pointer_get(bad_cfg,
                                              "/interconnect/socket/signaling"),
                         "host", "192.0.2.1"));
        testrun(control_assign(&control, bad_cfg));
        asked = control.asked;
        testrun(tell_changed(&control));
        WAIT(asked < control.asked);
        WAIT(self->interconnect);
        testrun(self->io);
        testrun(ov_value_equals(self->configuration, config));
        testrun(1 == ov_dict_count(self->interconnect->loops));
        testrun(control_assign(&control, NULL));
        ov_value_free(bad_cfg);
    }

    // another one at the same sockets, and back
    for (int round = 0; round < 3; round++) {

        pid_t pid = self->interconnect->spawned_mixers.pids[0];
        testrun(set_volume(config, 10 + round));
        testrun(control_assign(&control, config));
        testrun(tell_changed(&control));
        WAIT(self->interconnect &&
             ((uint64_t)(10 + round) == self->interconnect->config.volume));
        testrun(1 == self->interconnect->spawned_mixers.count);

        // the mixer of the former one is stopped
        WAIT(0 != kill(pid, 0) || (pid == waitpid(pid, NULL, WNOHANG)));
    }

    // settings for all mixers
    testrun(ov_value_object_set(ov_value_object_get(config, "interconnect"),
                                "mixer", ov_value_object()));
    testrun(control_assign(&control, config));
    testrun(tell_changed(&control));
    WAIT(self->interconnect && self->interconnect->config.mixer_configure);

    testrun(NULL == ov_interconnect_daemon_free(self));
    testrun(NULL == ov_app_free(control.app));
    testrun(control_assign(&control, NULL));
    pthread_mutex_destroy(&control.lock);
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    ov_value_free(config);
    testrun(0 != access(evil_marker, F_OK));
    unlink(evil_marker);
    unlink(evil_binary);
    unlink(link_pw);
    unlink(binary);
    unlink(args);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(domains_init);
    testrun_test(test_ov_interconnect_daemon_create);
    testrun_test(test_ov_interconnect_daemon_config_from_value);
    testrun_test(test_configuration);
    testrun_test(domains_deinit);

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
