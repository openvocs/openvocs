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
        @file           ov_vocs_test.c
        @author         Markus Töpfer
        @date           2026-12-07


        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>
#include <errno.h>
#include <ov_vocs/ov_vocs_api.h>
#include <ov_vocs_db/ov_vocs_db_changes.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

static void count_drop_sessions(ov_vocs_api *self, const char *user);
#define ov_vocs_api_drop_user count_drop_sessions
#define ANSWER_USEC 500000
#define TELL_USEC 1500000

/* No memory for the copy of a value, that many times */
static int fail_clones = 0;
static ov_value *test_clone(const ov_value *value) {

    if (0 == fail_clones) return ov_value_clone(value);
    fail_clones--;
    return NULL;
}
#define ov_value_clone test_clone

/* The same for the ones of the DB */
static int fail_inject = 0;
static int injected = 0; // calls
static int fail_eject = 0;
static int skip_eject = 0; // the ones before
static int fail_create = 0;

static bool test_inject(ov_vocs_db *db, ov_vocs_db_type type, ov_value *data) {

    injected++;
    if (0 == fail_inject) return ov_vocs_db_inject(db, type, data);
    fail_inject--;
    return false;
}

static ov_value *test_eject(ov_vocs_db *db, ov_vocs_db_type type) {

    if ((0 == fail_eject) || (0 < skip_eject)) {
        if (0 < skip_eject) skip_eject--;
        return ov_vocs_db_eject(db, type);
    }

    fail_eject--;
    errno = ENOMEM;
    return NULL;
}

static ov_value *test_create(const ov_value *old, const ov_value *now) {

    if (0 == fail_create) return ov_vocs_db_changes_create(old, now);
    fail_create--;
    return NULL;
}

#define APPLY_USEC 1000ULL
#define ov_vocs_db_inject test_inject
#define ov_vocs_db_eject test_eject
#define ov_vocs_db_changes_create test_create

#include "ov_vocs.c"

#undef ov_value_clone
#undef ov_vocs_db_inject
#undef ov_vocs_db_eject
#undef ov_vocs_db_changes_create

#undef ov_vocs_api_drop_user
#undef CHECK_USEC
#include "ov_vocs_api_internal.h"

#include <ov_app/ov_app.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_time.h>
#include <ov_value/ov_value_api.h>
#include <ov_vocs_db/ov_vocs_db_api.h>
#include <ov_ice_proxy/ov_ice_proxy_vocs_app.h>
#include <ov_mixer/ov_mixer_app.h>
#include <ov_test/ov_test.h>

#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CONTROL (accepts what ov_core accepts)
 *
 *      ------------------------------------------------------------------------
 */

#define RETRY_USEC 200000

typedef struct Control {

    ov_app *app;
    _Atomic int registered;
    _Atomic int socket; // of the last register
    _Atomic int admin_version; // told with the last register

    _Atomic int asked;             // for the configuration
    _Atomic(const char *) config;  // JSON of it, NULL for an empty one

    ov_vocs_db *db;                // changed by "db_changed"
    _Atomic int changed;           // number of them
    _Atomic int answer; // 0: refused, 1: accepted, 2: none, 3: lost
    char lost[37];      // uuid of the one accepted, whose answer was lost

} Control;

static void control_register(void *userdata, const char *name, int socket,
                             const ov_value *input) {

    UNUSED(name);

    Control *control = userdata;
    const char *type = ov_value_get_string(
        ov_value_object_get(ov_value_api_get_parameter(input), "type"));

    control->socket = socket;
    control->admin_version = (int)ov_value_get_number(ov_value_object_get(
        ov_value_api_get_parameter(input), OV_CORE_ADMIN_KEY_CAPABILITY));
    if (type && (0 == strcmp(type, "vocs"))) control->registered++;

    ov_value *out = ov_value_api_create_success_response(input);
    ov_app_send(control->app, socket, out);
    ov_value_free(out);
}

static void control_get_configuration(void *userdata, const char *name,
                                      int socket, const ov_value *input) {

    UNUSED(name);

    Control *control = userdata;
    const char *config = control->config;

    ov_value *out = ov_value_api_create_success_response(input);
    ov_value *val = ov_value_json_decode(config ? config : "{}");
    if (!ov_value_object_set(out, OV_KEY_RESPONSE, val)) ov_value_free(val);
    ov_app_send(control->app, socket, out);
    ov_value_free(out);

    control->asked++;
}

static bool send_update(Control *control, const char *key, ov_value *auth);

static void control_db_changed(void *userdata, const char *name, int socket,
                               const ov_value *input) {

    UNUSED(name);

    Control *control = userdata;
    const int answer = control->answer;

    ov_value *out = NULL;

    if (0 == answer)
        out = ov_value_api_create_error_response(input, 1, "refused");

    const char *uuid = ov_value_api_get_uuid(input);
    const bool again = uuid && (0 == strcmp(uuid, control->lost));

    if ((3 == answer) && !again && uuid &&
        (0 == ov_vocs_db_api_apply_changes(
                  control->db, false, "alice",
                  ov_value_pointer_get(input, "/parameter/changes"), NULL)))
        snprintf(control->lost, sizeof(control->lost), "%s", uuid);

    if ((1 == answer) && again)
        out = ov_value_api_create_success_response(input);

    // as the control does, see ov_core.c
    const bool send_db = out && again && (1 == answer);

    if ((1 == answer) && !again &&
        (0 == ov_vocs_db_api_apply_changes(
                  control->db, false, "alice",
                  ov_value_pointer_get(input, "/parameter/changes"), NULL)))
        out = ov_value_api_create_success_response(input);

    if (out) ov_app_send(control->app, socket, out);
    ov_value_free(out);
    if (send_db)
        send_update(control, "auth",
                    ov_vocs_db_eject(control->db, OV_VOCS_DB_TYPE_AUTH));
    control->changed++;
}

static bool control_open(Control *control, ov_event_loop *loop, ov_io *io,
                         ov_socket_configuration socket) {

    *control = (Control){0};
    control->app = ov_app_create((ov_app_config){
        .loop = loop, .io = io, .name = "control"});

    return control->app &&
           ov_app_register(control->app, "register", control,
                           control_register) &&
           ov_app_register(control->app, "get_configuration", control,
                           control_get_configuration) &&
           ov_app_register(control->app, "db_changed", control,
                           control_db_changed) &&
           (-1 != ov_app_open_listener(
                      control->app, (ov_io_socket_config){.socket = socket}));
}

static void run_msec(ov_event_loop *loop, size_t msec) {

    uint64_t end = ov_time_get_current_time_usecs() + msec * 1000;
    while (ov_time_get_current_time_usecs() < end)
        ov_event_loop_run(loop, 10000);
}

/* A port which is free, and none of the last ones: they may not be in use yet,
 * and the listeners of one test got the same one now and then */
static ov_socket_configuration free_socket(void) {

    static uint16_t last[8] = {0};
    static size_t pos = 0;

    ov_socket_configuration out = {0};
    bool again = true;

    while (again) {

        out = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

        again = false;
        for (size_t i = 0; (0 != out.port) && (i < 8); i++)
            again = again || (out.port == last[i]);
    }

    last[pos++ % 8] = out.port;
    return out;
}

static bool write_file(const char *path, const char *text) {

    FILE *file = fopen(path, "w");
    if (!file) return false;
    bool ok = (EOF != fputs(text, file));
    return (0 == fclose(file)) && ok;
}

/* Path of a new file with text */
static bool temp_file(char path[PATH_MAX], const char *text) {

    snprintf(path, PATH_MAX, "%s", "/tmp/ov_vocs_test_XXXXXX");
    int fd = mkstemp(path);
    if (-1 == fd) return false;
    close(fd);
    return write_file(path, text);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_vocs_create(void) {

    char path[PATH_MAX] = {0};
    testrun(temp_file(path, "secret\n"));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_config config = {.loop = loop,
                             .io = io,
                             .connection.socket = free_socket(),
                             .login.user = "daemon"};
    snprintf(config.login.path, sizeof(config.login.path), "%s", path);

    // nobody listens there yet
    ov_vocs *vocs = ov_vocs_create(config);
    testrun(vocs);
    testrun(vocs == ov_vocs_cast(vocs));
    testrun(NULL == ov_vocs_free(vocs));

    ov_vocs_config bad = config;
    bad.loop = NULL;
    testrun(NULL == ov_vocs_create(bad));

    bad = config;
    bad.io = NULL;
    testrun(NULL == ov_vocs_create(bad));

    bad = config;
    bad.connection.socket.host[0] = 0;
    testrun(NULL == ov_vocs_create(bad));

    bad = config;
    bad.connection.socket.port = 0;
    testrun(NULL == ov_vocs_create(bad));

    // a user without password
    bad = config;
    bad.login.path[0] = 0;
    testrun(NULL == ov_vocs_create(bad));

    testrun(write_file(path, "\n"));
    testrun(NULL == ov_vocs_create(config));

    testrun(0 == unlink(path));
    testrun(NULL == ov_vocs_create(config));

    uint16_t other = 0x1234;
    testrun(NULL == ov_vocs_cast(NULL));
    testrun(NULL == ov_vocs_cast(&other));
    testrun(NULL == ov_vocs_free(NULL));
    testrun((ov_vocs *)&other == ov_vocs_free((ov_vocs *)&other));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_config_from_value(void) {

    const char *str =
        "{\"control\":{\"name\":\"some name\",\"socket\":{\"host\":\"127.0.0.1\",\"port\":10020,"
        "\"type\":\"TLS\"},\"domain\":\"openvocs.test\","
        "\"login\":{\"user\":\"daemon\",\"path\":\"/some/file\"},"
        "\"limits\":{\"retry_usec\":5,\"threads\":2},\"plaintext\":true,"
        "\"plugins\":{\"path\":\"/some/plugins\"}}}";

    ov_value *val = ov_value_json_decode(str);
    testrun(val);

    for (size_t i = 0; i < 2; i++) {

        // the top level is read if there is no "control"
        ov_vocs_config config = ov_vocs_config_from_value(
            (0 == i) ? val : ov_value_object_get(val, "control"));

        testrun(0 == strcmp("127.0.0.1", config.connection.socket.host));
        testrun(10020 == config.connection.socket.port);
        testrun(0 == strcmp("some name", config.name));
        testrun(TLS == config.connection.socket.type);
        testrun(0 == strcmp("openvocs.test", config.connection.ssl.domain));
        testrun(0 == strcmp("daemon", config.login.user));
        testrun(0 == strcmp("/some/file", config.login.path));
        testrun(5 == config.limits.retry_usec);
        testrun(2 == config.limits.threads);
        testrun(config.plaintext);
        testrun(0 == strcmp("/some/plugins", config.plugins.path));
    }

    // a login of its own, the others are the ones of "login"
    testrun(ov_value_object_set(
        ov_value_object_get(val, "control"), "login_vocs",
        ov_value_json_decode("{\"user\":\"v\",\"path\":\"/own\"}")));
    ov_vocs_config own = ov_vocs_config_from_value(val);
    testrun(0 == strcmp("v", own.login.user));
    testrun(0 == strcmp("/own", own.login.path));
    testrun(0 == strcmp("some name", own.name));
    testrun(5 == own.limits.retry_usec);
    testrun(10020 == own.connection.socket.port);

    val = ov_value_free(val);

    ov_vocs_config config = ov_vocs_config_from_value(NULL);
    testrun(0 == config.connection.socket.host[0]);
    testrun(0 == config.login.user[0]);
    testrun(0 == config.login.path[0]);
    testrun(0 == config.plugins.path[0]);
    testrun(!config.plaintext);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

#define CONFIG_MAX 4000

typedef struct Sockets {

    ov_socket_configuration web;
    ov_socket_configuration proxies;
    ov_socket_configuration mixers;

} Sockets;

/* The configuration as response of the control. All files are within dir. */
static void set_config(char out[CONFIG_MAX], const char *dir, Sockets sockets,
                       int usec) {

    snprintf(out, CONFIG_MAX,
             "{\"domain\":\"openvocs.test\","
             "\"io\":{\"domain\":{\"path\":\"%s/domains\"}},"
             "\"webserver\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":%i,"
             "\"type\":\"TCP\"}},"
             "\"db\":{\"path\":\"%s/db\"},"
             "\"session\":{\"path\":\"%s/sessions\"},"
             "\"frontend\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":%i,"
             "\"type\":\"TCP\"},\"password\":{\"path\":\"%s/password\"},"
             "\"limits\":{\"request_usec\":%i}},"
             "\"backend\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":%i,"
             "\"type\":\"TCP\"},\"password\":{\"path\":\"%s/password\"}}}",
             dir, sockets.web.port, dir, dir, sockets.proxies.port, dir, usec,
             sockets.mixers.port, dir);
}

/* Directory with all files of the configuration */
static bool temp_dir(char path[100]) {

    char file[200] = {0};
    char domain[2 * PATH_MAX + 200] = {0};

    snprintf(path, 100, "%s", "/tmp/ov_vocs_test_XXXXXX");
    if (!mkdtemp(path)) return false;

    snprintf(file, sizeof(file), "%s/domains", path);
    if (0 != mkdir(file, 0700)) return false;

    snprintf(domain, sizeof(domain),
             "{\"name\":\"openvocs.test\",\"path\":\"%s\",\"certificate\":"
             "{\"file\":\"%s\",\"key\":\"%s\"}}",
             path, OV_TEST_CERT, OV_TEST_CERT_KEY);
    snprintf(file, sizeof(file), "%s/domains/domain.json", path);
    if (!write_file(file, domain)) return false;

    snprintf(file, sizeof(file), "%s/password", path);
    return write_file(file, "secret\n") && (0 == chmod(file, 0600));
}

static bool web_is_open(const Sockets *sockets) {

    ov_socket_configuration socket = sockets->web;
    int fd = ov_socket_create(socket, true, NULL);
    if (-1 == fd) return false;
    close(fd);
    return true;
}

#define WAIT(condition)                                                        \
    do {                                                                       \
        for (uint64_t start_ = ov_time_get_current_time_usecs();               \
             !(condition) && \
             (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)         \
            ov_event_loop_run(loop, 10000);                                    \
        testrun(condition);                                                    \
    } while (0)

#define PROXIES(vocs) ov_vocs_api_count_proxies((vocs)->api)
#define MIXERS(vocs) ov_vocs_api_count_mixers((vocs)->api).mixers

int test_configuration(void) {

    char dir[100] = {0};
    testrun(temp_dir(dir));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_vocs_config config = {.loop = loop,
                             .io = io,
                             .connection.socket = free_socket(),
                             .limits.retry_usec = RETRY_USEC};

    // not started without the control
    ov_vocs *vocs = ov_vocs_create(config);
    testrun(vocs);
    run_msec(loop, 2 * RETRY_USEC / 1000);
    testrun(NULL == vocs->api);

    // nor without a config assigned: asked for again
    Control control = {0};
    testrun(control_open(&control, loop, io, config.connection.socket));
    WAIT(2 < control.asked);
    testrun(NULL == vocs->api);

    // events of the admins of the control: taken, but not before it is started
    testrun(OV_CORE_ADMIN_VERSION == control.admin_version);
    ov_value *admin = ov_value_object();
    testrun(ov_value_object_set(admin, "admin", ov_value_string("user1")));
    ov_value *out = NULL;
    testrun(OV_ERROR_CODE_NOT_ENABLED_ERROR ==
            cb_admin(vocs, OV_CORE_ADMIN_STATE, admin, &out));
    testrun(!out);

    // nor with one which is incomplete
    control.config = "{\"frontend\":{\"socket\":{\"host\":\"127.0.0.1\"}}}";
    int asked = control.asked;
    WAIT(asked + 2 < control.asked);
    testrun(NULL == vocs->api);

    // nor with one which cannot be used: the port of the control
    Sockets sockets = {.web = config.connection.socket,
                       .proxies = free_socket(),
                       .mixers = free_socket()};
    char wrong[CONFIG_MAX] = {0};
    set_config(wrong, dir, sockets, 0);
    control.config = wrong;
    asked = control.asked;
    WAIT(asked + 3 < control.asked);
    testrun(NULL == vocs->api);
    testrun(NULL == vocs->io);
    testrun(NULL == vocs->db);
    testrun(NULL == vocs->persistance);

    // started once it is assigned
    sockets.web = free_socket();
    char one[CONFIG_MAX] = {0};
    set_config(one, dir, sockets, 0);
    control.config = one;
    WAIT(vocs->api);
    testrun(web_is_open(&sockets));

    // then they are the ones of the API: user1 is no admin of the vocs
    testrun(OV_ERROR_CODE_AUTH ==
            cb_admin(vocs, OV_CORE_ADMIN_STATE, admin, &out));
    testrun(!out);
    admin = ov_value_free(admin);

    // not asked any more
    run_msec(loop, 50);
    asked = control.asked;
    run_msec(loop, 3 * RETRY_USEC / 1000);
    testrun(asked == control.asked);

    ov_ice_proxy_vocs_app_config proxy_config = {
        .loop = loop,
        .io = io,
        .manager = sockets.proxies,
        .proxy.socket.internal = {.host = "127.0.0.1", .type = UDP},
        .proxy.proxy.external = {.host = "127.0.0.1", .type = UDP}};
    ov_mixer_app_config mixer_config = {
        .loop = loop, .io = io, .manager = sockets.mixers};
    snprintf(proxy_config.login.path, PATH_MAX, "%s/password", dir);
    snprintf(mixer_config.login.path, PATH_MAX, "%s/password", dir);
    strcpy(proxy_config.proxy.proxy.config.dtls.cert, OV_TEST_CERT);
    strcpy(proxy_config.proxy.proxy.config.dtls.key, OV_TEST_CERT_KEY);

    ov_ice_proxy_vocs_app *proxy = ov_ice_proxy_vocs_app_create(proxy_config);
    ov_mixer_app *mixer = ov_mixer_app_create(mixer_config);
    testrun(proxy);
    testrun(mixer);
    WAIT((1 == PROXIES(vocs)) && (1 == MIXERS(vocs)));

    // the control is gone and back with the same config: nothing changes
    ov_vocs_api *api = vocs->api;
    testrun(NULL == ov_app_free(control.app));
    run_msec(loop, 200);
    testrun(1 == PROXIES(vocs));
    testrun(control_open(&control, loop, io, config.connection.socket));
    control.config = one;
    WAIT(0 < control.asked);
    run_msec(loop, 100);
    testrun(api == vocs->api);
    testrun(1 == PROXIES(vocs));

    // back without a config, or an incomplete one: kept
    const char *none[] = {NULL, "{\"domain\":\"openvocs.test\"}"};
    for (size_t k = 0; k < 2; k++) {
        testrun(ov_app_close(control.app, control.socket));
        control.config = none[k];
        asked = control.asked;
        WAIT(asked < control.asked);
        run_msec(loop, 100);
        testrun(api == vocs->api);
        testrun(1 == PROXIES(vocs));
        testrun(1 == MIXERS(vocs));
    }

    // not saved yet
    testrun(ov_vocs_db_create_entity(vocs->db, OV_VOCS_DB_DOMAIN, "some",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    // another one, at the same sockets: proxy and mixer register again
    char two[CONFIG_MAX] = {0};
    set_config(two, dir, sockets, 1234567);
    control.config = two;
    testrun(ov_app_close(control.app, control.socket));
    WAIT(vocs->api && (1234567 == ov_value_get_number(ov_value_pointer_get(
                                      vocs->configuration,
                                      "/frontend/limits/request_usec"))));
    testrun(web_is_open(&sockets));
    testrun(ov_vocs_db_check_id_exists(vocs->db, "some"));
    WAIT((1 == PROXIES(vocs)) && (1 == MIXERS(vocs)));

    // changed while connected: not asked for before the control tells it
    asked = control.asked;
    control.config = one;
    ov_value *msg = ov_value_api_message_create("configuration_changed", NULL, 0);
    testrun(ov_app_send(control.app, control.socket, msg));
    msg = ov_value_free(msg);
    WAIT(vocs->api && (0 == ov_value_get_number(ov_value_pointer_get(
                                vocs->configuration,
                                "/frontend/limits/request_usec"))));
    testrun(asked + 1 == control.asked);
    WAIT((1 == PROXIES(vocs)) && (1 == MIXERS(vocs)));

    testrun(0 < control.registered);

    // freed while proxy and mixer are connected
    testrun(NULL == ov_vocs_free(vocs));
    testrun(!web_is_open(&sockets));
    run_msec(loop, 50);

    testrun(NULL == ov_mixer_app_free(mixer));
    testrun(NULL == ov_ice_proxy_vocs_app_free(proxy));
    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int dropped = 0;
static char dropped_user[100] = {0}; // the last one

static void count_drop_sessions(ov_vocs_api *self, const char *user) {

    dropped++;
    snprintf(dropped_user, sizeof(dropped_user), "%s", user);
    ov_vocs_api_drop_user(self, user);
}

#define USER_OF_PROJECT "/domain/projects/project/users/"

/* Set the password hash of a user of the project, hash is taken */
static bool set_hash(ov_vocs_db *db, const char *user, ov_value *hash) {

    char path[200] = {0};
    snprintf(path, sizeof(path), USER_OF_PROJECT "%s", user);

    ov_value *auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    ov_value *data = (ov_value *)ov_value_pointer_get(auth, path);

    if (hash && data && ov_value_object_set(data, "password", hash)) {
        hash = NULL;
        if (ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, auth)) return true;
    }

    ov_value_free(hash);
    ov_value_free(auth);
    return false;
}

/* Users, roles and loops as the DB of the control has them */
static ov_vocs_db *control_db(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    if (ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain",
                                 OV_VOCS_DB_SCOPE_DOMAIN, NULL) &&
        ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project",
                                 OV_VOCS_DB_SCOPE_DOMAIN, "domain") &&
        ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "alice",
                                 OV_VOCS_DB_SCOPE_DOMAIN, "domain") &&
        ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "bob",
                                 OV_VOCS_DB_SCOPE_PROJECT, "project") &&
        ov_vocs_db_set_password(db, "alice", "alice") &&
        ov_vocs_db_set_password(db, "bob", "bob"))
        return db;

    return ov_vocs_db_free(db);
}

static bool send_update(Control *control, const char *key, ov_value *auth) {

    ov_value *msg = ov_value_api_message_create("update_configuration", NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    if (!ov_value_object_set(par, key, auth)) ov_value_free(auth);

    bool ok = ov_app_send(control->app, control->socket, msg);
    ov_value_free(msg);
    return ok;
}

#define AUTH(db) ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH)
#define EXISTS(vocs, id) ov_vocs_db_check_id_exists((vocs)->db, id)

int test_update(void) {

    char dir[100] = {0};
    testrun(temp_dir(dir));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_vocs_config config = {.loop = loop,
                             .io = io,
                             .connection.socket = free_socket(),
                             .limits.retry_usec = RETRY_USEC};

    Control control = {0};
    testrun(control_open(&control, loop, io, config.connection.socket));
    ov_vocs_db *db = control_db();
    testrun(db);

    ov_vocs *vocs = ov_vocs_create(config);
    testrun(vocs);
    WAIT(0 < control.registered);

    // received without a configuration: kept for the start
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(vocs->auth);
    testrun(NULL == vocs->db);

    Sockets sockets = {.web = free_socket(),
                       .proxies = free_socket(),
                       .mixers = free_socket()};
    char one[CONFIG_MAX] = {0};
    set_config(one, dir, sockets, 0);
    control.config = one;
    WAIT(vocs->api);
    testrun(ov_vocs_db_authenticate(vocs->db, "alice", "alice"));
    testrun(ov_vocs_db_authenticate(vocs->db, "bob", "bob"));

    // stored at once
    char path[200] = {0};
    snprintf(path, sizeof(path), "%s/db/auth/domain/project/config.json", dir);
    testrun(0 == access(path, F_OK));

    // the state is the one of the vocs, without the one of users who are gone
    ov_value *data = ov_value_json_decode(
        "{\"alice\":{\"data\":{\"a\":1}},\"bob\":{\"data\":{\"b\":1}}}");
    testrun(data);
    testrun(ov_vocs_db_inject(vocs->db, OV_VOCS_DB_TYPE_STATE, data));

    // changed at the vocs only: lost
    testrun(ov_vocs_db_create_entity(vocs->db, OV_VOCS_DB_USER, "local",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain"));

    // changed at the control, while running
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "bob"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "carol",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project"));
    ov_vocs_api *api = vocs->api;
    dropped = 0;
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(EXISTS(vocs, "carol"));
    testrun(!EXISTS(vocs, "bob"));
    testrun(!EXISTS(vocs, "local"));
    testrun(api == vocs->api);

    data = ov_vocs_db_eject(vocs->db, OV_VOCS_DB_TYPE_STATE);
    testrun(ov_value_pointer_get(data, "/alice/data/a"));
    testrun(!ov_value_object_get(data, "bob"));
    data = ov_value_free(data);

    // whoever is gone, or has another password
    testrun(2 == dropped); // bob, and local without one
    dropped = 0;
    testrun(ov_vocs_db_set_password(db, "alice", "other"));
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(0 < dropped);
    testrun(1 == dropped);
    testrun(0 == strcmp("alice", dropped_user));
    testrun(ov_vocs_db_authenticate(vocs->db, "alice", "other"));

    /* Whatever the control sends is the DB from then on, as it is: hashes
     * of former versions (no workfactor), hashes weaker than the ones created
     * here, and passwords nobody may choose any more (the id of the user).
     * None of the rules for new passwords is one for these. */
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "dave",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "erin",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project"));
    testrun(ov_vocs_db_set_password(db, "erin", "erin"));
    testrun(OV_VOCS_DB_PASSWORD_OK !=
            ov_vocs_db_check_password(vocs->db, "erin", "erin"));

    ov_value *hash = ov_password_hash(
        "carol",
        (ov_password_hash_parameter){.workfactor =
                                         OV_PASSWORD_WORKFACTOR_LEGACY},
        0);
    testrun(ov_value_object_del(hash, OV_AUTH_KEY_WORKFACTOR));
    testrun(set_hash(db, "carol", hash));
    testrun(set_hash(
        db, "dave",
        ov_password_hash("dave", (ov_password_hash_parameter){.workfactor = 1},
                         16)));

    ov_value *sent = AUTH(db);
    testrun(1 == ov_value_get_number(ov_value_pointer_get(
                     sent, USER_OF_PROJECT "dave/password/workfactor")));
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(EXISTS(vocs, "erin"));

    data = AUTH(vocs->db);
    testrun(ov_value_equals(sent, data));
    data = ov_value_free(data);

    // used as they are, and not replaced by a login as at the control
    testrun(ov_vocs_db_authenticate(vocs->db, "carol", "carol"));
    testrun(ov_vocs_db_authenticate(vocs->db, "dave", "dave"));
    testrun(ov_vocs_db_authenticate(vocs->db, "erin", "erin"));
    testrun(ov_vocs_db_authenticate(vocs->db, "alice", "other"));
    testrun(!ov_vocs_db_authenticate(vocs->db, "dave", "erin"));

    data = AUTH(vocs->db);
    testrun(ov_value_equals(sent, data));
    data = ov_value_free(data);
    sent = ov_value_free(sent);

    /* Another hash for the same password is another password: the user is
     * dropped (see ov_vocs_api_drop_user, the connections are closed), no
     * other one. That is what a login at the control does to the hash of a
     * former version. */
    dropped = 0;
    testrun(ov_vocs_db_authenticate(db, "carol", "carol"));
    sent = AUTH(db);
    testrun(600000 == ov_value_get_number(ov_value_pointer_get(
                          sent, USER_OF_PROJECT "carol/password/workfactor")));
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(0 < dropped);
    testrun(1 == dropped);
    testrun(0 == strcmp("carol", dropped_user));

    data = AUTH(vocs->db);
    testrun(ov_value_equals(sent, data));
    data = ov_value_free(data);
    sent = ov_value_free(sent);
    testrun(ov_vocs_db_authenticate(vocs->db, "carol", "carol"));

    // not used: no users, not the key, and a user twice
    testrun(send_update(&control, "auth", ov_value_object()));
    testrun(send_update(&control, "other", AUTH(db)));
    run_msec(loop, 100);
    testrun(EXISTS(vocs, "carol"));

    ov_value *wrong = ov_value_json_decode(
        "{\"x\":{\"id\":\"x\",\"users\":{\"u\":{\"id\":\"u\"}},"
        "\"projects\":{\"p\":{\"id\":\"p\",\"users\":{\"u\":{\"id\":\"u\"}}}}}}");
    testrun(wrong);
    testrun(send_update(&control, "auth", wrong));
    WAIT(ov_value_object_get(vocs->auth, "x"));
    testrun(EXISTS(vocs, "carol"));
    testrun(!EXISTS(vocs, "x"));

    // started again without the control sending it: the stored ones
    testrun(NULL == ov_vocs_free(vocs));
    vocs = ov_vocs_create(config);
    testrun(vocs);
    WAIT(vocs->api);
    testrun(NULL == vocs->auth);
    testrun(EXISTS(vocs, "carol"));
    testrun(ov_vocs_db_authenticate(vocs->db, "alice", "other"));

    testrun(NULL == ov_vocs_free(vocs));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool create_user(ov_vocs_db *db, const char *id) {

    return ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, id,
                                    OV_VOCS_DB_SCOPE_DOMAIN, "domain");
}

static bool same_db(ov_vocs *vocs, ov_vocs_db *db) {

    ov_value *one = AUTH(vocs->db);
    ov_value *two = AUTH(db);
    bool same = ov_value_equals(one, two);
    ov_value_free(one);
    ov_value_free(two);
    return same;
}

/* What a plugin changes is sent to the control */
int test_db_changed(void) {

    char dir[100] = {0};
    testrun(temp_dir(dir));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_vocs_config config = {.loop = loop,
                             .io = io,
                             .connection.socket = free_socket(),
                             .limits.retry_usec = RETRY_USEC};

    Sockets sockets = {.web = free_socket(),
                       .proxies = free_socket(),
                       .mixers = free_socket()};
    char one[CONFIG_MAX] = {0};
    set_config(one, dir, sockets, 0);

    Control control = {0};
    testrun(control_open(&control, loop, io, config.connection.socket));
    control.config = one;
    control.db = control_db();
    control.answer = 1;
    testrun(control.db);
    testrun(ov_vocs_db_add_domain_admin(control.db, "domain", "alice"));

    ov_vocs *vocs = ov_vocs_create(config);
    testrun(vocs);
    WAIT(vocs->api);
    testrun(send_update(&control, "auth", AUTH(control.db)));
    WAIT(same_db(vocs, control.db));

    // nothing changed: nothing sent
    cb_db_changed(vocs);
    run_msec(loop, 600);
    testrun(0 == control.changed);

    // accepted, and what was changed at the control meanwhile is kept
    testrun(create_user(control.db, "there"));
    testrun(create_user(vocs->db, "here"));
    testrun(ov_vocs_db_set_password(vocs->db, "bob", "other"));
    dropped = 0;
    cb_db_changed(vocs);
    WAIT(1 == control.changed);
    WAIT(!vocs->changes.list);
    testrun(1 == dropped);
    testrun(0 == strcmp("bob", dropped_user));
    testrun(ov_vocs_db_check_id_exists(control.db, "here"));
    testrun(ov_vocs_db_check_id_exists(control.db, "there"));
    testrun(ov_vocs_db_authenticate(control.db, "bob", "other"));
    testrun(ov_value_pointer_get(vocs->auth, "/domain/users/here"));
    testrun(send_update(&control, "auth", AUTH(control.db)));
    WAIT(EXISTS(vocs, "there"));
    testrun(EXISTS(vocs, "here"));
    testrun(same_db(vocs, control.db));
    testrun(1 == dropped);

    // refused: undone
    control.answer = 0;
    testrun(create_user(vocs->db, "refused"));
    testrun(ov_vocs_db_delete_entity(vocs->db, OV_VOCS_DB_USER, "here"));
    cb_db_changed(vocs);
    WAIT(2 == control.changed);
    WAIT(!vocs->changes.list);
    testrun(!EXISTS(vocs, "refused"));
    testrun(same_db(vocs, control.db));

    // not answered: kept, also with an update of the control, and sent again
    control.answer = 2;
    testrun(create_user(vocs->db, "late"));
    cb_db_changed(vocs);
    WAIT(3 == control.changed);
    testrun(create_user(control.db, "there2"));
    testrun(send_update(&control, "auth", AUTH(control.db)));
    WAIT(EXISTS(vocs, "there2"));
    testrun(EXISTS(vocs, "late"));
    testrun(vocs->changes.list);
    WAIT(4 <= control.changed);

    // without connection: sent once it is there again
    testrun(NULL == ov_app_free(control.app));
    testrun(create_user(vocs->db, "offline"));
    cb_db_changed(vocs);
    run_msec(loop, 600);
    testrun(EXISTS(vocs, "offline"));
    testrun(vocs->changes.list);

    ov_vocs_db *db = control.db;
    testrun(control_open(&control, loop, io, config.connection.socket));
    control.config = one;
    control.db = db;
    control.answer = 1;
    WAIT(0 < control.registered);
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(!vocs->changes.list);
    testrun(ov_vocs_db_check_id_exists(db, "offline"));
    testrun(ov_vocs_db_check_id_exists(db, "late"));
    WAIT(same_db(vocs, db));

    /* The answer is lost, and more is changed before it is sent again: what was
     * accepted is not made once more */
    control.answer = 3;
    testrun(create_user(vocs->db, "first"));
    cb_db_changed(vocs);
    WAIT(ov_vocs_db_check_id_exists(db, "first"));
    testrun(vocs->changes.list);
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "first"));
    testrun(create_user(vocs->db, "second"));
    cb_db_changed(vocs);
    WAIT(vocs->changes.next);
    control.answer = 1;
    WAIT(!vocs->changes.list);
    testrun(!vocs->changes.next);
    testrun(ov_vocs_db_check_id_exists(db, "second"));
    testrun(!ov_vocs_db_check_id_exists(db, "first"));
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(same_db(vocs, db));

    // refused: the ones after it are sent
    control.answer = 2;
    const int before = control.changed;
    testrun(create_user(vocs->db, "refused"));
    cb_db_changed(vocs);
    WAIT(before < control.changed);
    testrun(create_user(vocs->db, "third"));
    cb_db_changed(vocs);
    WAIT(vocs->changes.next);
    char sent[37] = {0};
    memcpy(sent, vocs->changes.uuid, sizeof(sent));
    control.answer = 1;
    cb_changes(vocs, sent, false);
    testrun(!EXISTS(vocs, "refused"));
    testrun(EXISTS(vocs, "third"));
    WAIT(!vocs->changes.list);
    testrun(ov_vocs_db_check_id_exists(db, "third"));
    testrun(!ov_vocs_db_check_id_exists(db, "refused"));

    // an update before it is told: it waits for that
    testrun(create_user(db, "there3"));
    testrun(create_user(vocs->db, "soon"));
    ov_value *auth = AUTH(db);
    ov_value *parameter = ov_value_object();
    testrun(ov_value_object_set(parameter, "auth", auth));
    cb_update(vocs, parameter);
    testrun(vocs->changes.waiting);
    run_msec(loop, 700);
    testrun(vocs->changes.waiting);
    testrun(!EXISTS(vocs, "there3"));
    cb_db_changed(vocs);
    WAIT(EXISTS(vocs, "there3"));
    WAIT(ov_vocs_db_check_id_exists(db, "soon"));
    WAIT(!vocs->changes.list);
    testrun(EXISTS(vocs, "soon"));

    // never told: replaced after a while
    testrun(create_user(vocs->db, "secret"));
    ov_value_free(parameter);
    parameter = ov_value_object();
    testrun(ov_value_object_set(parameter, "auth", AUTH(db)));
    cb_update(vocs, parameter);
    testrun(vocs->changes.waiting);
    WAIT(!EXISTS(vocs, "secret"));
    testrun(!vocs->changes.waiting);
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(same_db(vocs, db));

    /* A user who was deleted at the control, and no memory to take that: tried
     * again, the update is sent once only */
    testrun(create_user(db, "removed"));
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(EXISTS(vocs, "removed"));
    WAIT(same_db(vocs, db));
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "removed"));
    fail_clones = 2;
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(0 == fail_clones);
    WAIT(!EXISTS(vocs, "removed"));
    testrun(same_db(vocs, db));
    testrun(!vocs->changes.waiting);

    // the same if it cannot be put into the DB
    testrun(create_user(db, "removed"));
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(EXISTS(vocs, "removed"));
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "removed"));
    fail_inject = 3;
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(0 == fail_inject);
    WAIT(!EXISTS(vocs, "removed"));
    testrun(same_db(vocs, db));
    testrun(!vocs->changes.waiting);
    testrun(0 == vocs->changes.tries);

    // not for ever, and the next one is used
    testrun(create_user(db, "after"));
    fail_inject = 1000;
    injected = 0;
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(1 + RETRIES == injected);
    WAIT(!vocs->changes.waiting);
    run_msec(loop, 1000);
    testrun(1 + RETRIES == injected);
    testrun(!EXISTS(vocs, "after"));
    fail_inject = 0;
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(EXISTS(vocs, "after"));
    testrun(same_db(vocs, db));

    // changes of a plugin are not dropped if there is no memory for a moment
    control.answer = 2;
    testrun(create_user(vocs->db, "kept"));
    cb_db_changed(vocs);
    WAIT(vocs->changes.uuid[0]);
    testrun(create_user(db, "after2"));
    fail_inject = 1;
    testrun(send_update(&control, "auth", AUTH(db)));
    WAIT(EXISTS(vocs, "after2"));
    testrun(0 == fail_inject);
    testrun(EXISTS(vocs, "kept"));
    testrun(vocs->changes.list);
    control.answer = 1;
    WAIT(!vocs->changes.list);
    testrun(ov_vocs_db_check_id_exists(db, "kept"));
    WAIT(same_db(vocs, db));

    // no memory for the copy of the DB: nothing is told to be deleted
    int count = control.changed;
    fail_eject = 2;
    cb_db_changed(vocs);
    WAIT(0 == fail_eject);
    run_msec(loop, 600);
    testrun(count == control.changed);
    testrun(!vocs->changes.list);
    testrun(same_db(vocs, db));

    // nor lost: neither by the copy, nor by what is compared with it
    fail_eject = 1;
    fail_create = 1;
    testrun(create_user(vocs->db, "told"));
    cb_db_changed(vocs);
    WAIT(ov_vocs_db_check_id_exists(db, "told"));
    testrun(0 == fail_eject);
    testrun(0 == fail_create);
    WAIT(!vocs->changes.list);
    WAIT(same_db(vocs, db));

    // the same if an update of the control comes with it
    fail_create = 1;
    testrun(create_user(vocs->db, "told2"));
    testrun(create_user(db, "after3"));
    atomic_store(&vocs->changes.told, true);
    ov_value_free(parameter);
    parameter = ov_value_object();
    testrun(ov_value_object_set(parameter, "auth", AUTH(db)));
    cb_update(vocs, parameter);
    testrun(0 == fail_create);
    testrun(EXISTS(vocs, "told2"));
    WAIT(EXISTS(vocs, "after3"));
    testrun(EXISTS(vocs, "told2"));
    WAIT(ov_vocs_db_check_id_exists(db, "told2"));
    WAIT(!vocs->changes.list);
    WAIT(same_db(vocs, db));

    /* Without a copy of the DB after the update (the first one is of the DB
     * before): what is within is known nevertheless */
    testrun(create_user(db, "after4"));
    ov_value_free(parameter);
    parameter = ov_value_object();
    testrun(ov_value_object_set(parameter, "auth", AUTH(db)));
    count = control.changed;
    testrun(vocs->auth);
    vocs->auth = ov_value_free(vocs->auth);
    vocs->auth = ov_value_object_remove(parameter, "auth");
    skip_eject = 1;
    fail_eject = 1;
    apply_auth(vocs, true);
    testrun(0 == fail_eject);
    testrun(same_db(vocs, db));
    testrun(ov_value_equals(vocs->changes.base, vocs->auth));
    cb_db_changed(vocs);
    run_msec(loop, 600);
    testrun(count == control.changed);

    // at the end nothing is told to be deleted either
    atomic_store(&vocs->changes.told, true);
    fail_eject = 1;
    ov_value *again = ov_value_json_decode(one);
    ov_value *changed_config = ov_value_json_decode(one);
    testrun(ov_value_object_set(changed_config, "other", ov_value_number(1)));
    testrun(cb_configuration(vocs, changed_config));
    testrun(0 == fail_eject);
    testrun(!vocs->changes.list);
    testrun(same_db(vocs, db));

    // not started without the copy: all of the DB seemed to be new later on
    fail_eject = 1;
    testrun(!cb_configuration(vocs, again));
    testrun(cb_configuration(vocs, again));
    testrun(same_db(vocs, db));
    ov_value_free(again);
    ov_value_free(changed_config);

    // the same id at both: the control counts
    control.answer = 2;
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "twice",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project"));
    testrun(create_user(vocs->db, "twice"));
    cb_db_changed(vocs);
    ov_value_free(parameter);
    parameter = ov_value_object();
    testrun(ov_value_object_set(parameter, "auth", AUTH(db)));
    cb_update(vocs, parameter);
    ov_value_free(parameter);
    testrun(!vocs->changes.list);
    testrun(same_db(vocs, db));

    // more than the control takes
    char *name = calloc(1, OV_CORE_CLIENT_CHANGES_MAX + 1);
    testrun(name);
    memset(name, 'a', OV_CORE_CLIENT_CHANGES_MAX);
    ov_value *val = ov_value_string(name);
    free(name);
    const int changed = control.changed;
    testrun(ov_vocs_db_update_entity_key(vocs->db, OV_VOCS_DB_USER, "bob",
                                         "name", val));
    ov_value_free(val);
    testrun(!same_db(vocs, db));
    cb_db_changed(vocs);
    WAIT(same_db(vocs, db));
    testrun(!vocs->changes.list);
    testrun(changed == control.changed);

    // started again with another configuration: still sent
    testrun(create_user(vocs->db, "restart"));
    cb_db_changed(vocs);
    char two[CONFIG_MAX] = {0};
    set_config(two, dir, sockets, 1234567);
    ov_value *input = ov_value_json_decode(two);
    testrun(cb_configuration(vocs, input));
    ov_value_free(input);
    testrun(EXISTS(vocs, "restart"));
    testrun(vocs->changes.list);
    control.answer = 1;
    WAIT(!vocs->changes.list);
    testrun(ov_vocs_db_check_id_exists(db, "restart"));

    testrun(NULL == ov_vocs_free(vocs));
    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void set_at(ov_value *config, const char *key, const char *text) {

    ov_value *val = ov_value_json_decode(text);
    if (!ov_value_object_set(config, key, val)) abort();
}

/* A start which fails leaves nothing open: the next one uses the same sockets */
int test_start_fails(void) {

    char dir[100] = {0};
    testrun(temp_dir(dir));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    // (nobody listens there, the config is given to the callback here)
    ov_vocs *vocs = ov_vocs_create(
        (ov_vocs_config){.loop = loop, .io = io,
                         .connection.socket = free_socket()});
    testrun(vocs);

    Sockets sockets = {.web = free_socket(),
                       .proxies = free_socket(),
                       .mixers = free_socket()};
    char text[CONFIG_MAX] = {0};
    set_config(text, dir, sockets, 0);

    char path[200] = {0};
    char empty[200] = {0};
    snprintf(path, sizeof(path), "%s/db", dir);
    snprintf(empty, sizeof(empty), "{\"domain\":{\"path\":\"%s/none\"}}", dir);

    const struct {
        const char *key;
        const char *value;
    } wrong[] = {{"domain", "1"},             // no name
                 {"domain", "\"other.test\""}, // none of the web server
                 {"io", "true"},
                 {"io", empty},
                 {"backend", "{}"},            // no socket
                 {"frontend", "{}"}};

    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {

        ov_value *config = ov_value_json_decode(text);
        set_at(config, wrong[i].key, wrong[i].value);
        testrun(!cb_configuration(vocs, config));
        testrun(!vocs->api && !vocs->io && !vocs->db && !vocs->persistance);
        ov_value_free(config);
    }

    // a DB which cannot be read is not replaced by an empty one
    char file[300] = {0};
    testrun(ov_dir_tree_remove(path) || true);
    testrun(0 == mkdir(path, 0700));
    snprintf(file, sizeof(file), "%s/auth", path);
    testrun(0 == mkdir(file, 0700));
    snprintf(file, sizeof(file), "%s/auth/domain", path);
    testrun(0 == mkdir(file, 0700));
    snprintf(file, sizeof(file), "%s/auth/domain/config.json", path);
    testrun(write_file(file, "{ no json"));

    ov_value *config = ov_value_json_decode(text);
    testrun(!cb_configuration(vocs, config));
    testrun(!vocs->api && !vocs->db);
    testrun(0 == access(file, F_OK));
    testrun(ov_dir_tree_remove(path));

    // neither nothing at all
    testrun(!cb_configuration(vocs, NULL));
    testrun(!cb_configuration(NULL, config));

    testrun(cb_configuration(vocs, config));
    testrun(web_is_open(&sockets));
    const ov_vocs_api *api = vocs->api;

    // remote "license" from ov_cc is ignored (must come from local config only)
    {
        ov_value *with_lic = ov_value_clone(config);
        testrun(with_lic);
        set_at(with_lic, "license",
               "{\"path\":\"/tmp/remote_lic\",\"public_key\":\"/tmp/remote.pem\"}");
        testrun(cb_configuration(vocs, with_lic));
        testrun(vocs->api);
        testrun(0 == vocs->api->config.license.config.dir[0]);
        testrun(0 == vocs->api->config.license.config.public_key[0]);
        if (!ov_license_is_key_embedded()) testrun(NULL == vocs->api->license);
        api = vocs->api;
        ov_value_free(with_lic);
    }

    // started already: kept with whatever cannot be used at first sight
    ov_value *part = ov_value_json_decode("{\"domain\":\"openvocs.test\"}");
    testrun(cb_configuration(vocs, part));
    testrun(cb_configuration(vocs, NULL));
    testrun(api == vocs->api);
    part = ov_value_free(part);

    // users which cannot be stored are used anyway
    ov_vocs_db *db = control_db();
    ov_value *update = ov_value_object();
    testrun(ov_value_object_set(update, "auth", AUTH(db)));
    testrun(ov_dir_tree_remove(path));
    testrun(write_file(path, "a file instead of the directory"));
    cb_update(NULL, update);
    testrun(!EXISTS(vocs, "alice"));
    cb_update(vocs, NULL);
    testrun(!EXISTS(vocs, "alice"));
    const ov_value *users = ov_value_object_get(update, "auth");
    cb_update(vocs, update);
    testrun(EXISTS(vocs, "alice"));
    testrun(api == vocs->api);

    // taken, a copy could fail and leave the users of before
    testrun(users == vocs->auth);

    update = ov_value_free(update);
    config = ov_value_free(config);
    testrun(NULL == ov_vocs_free(vocs));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_vocs_create);
    testrun_test(test_ov_vocs_config_from_value);
    testrun_test(test_configuration);
    testrun_test(test_update);
    testrun_test(test_db_changed);
    testrun_test(test_start_fails);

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
