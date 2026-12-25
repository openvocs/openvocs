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
        @file           ov_core_client_test.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>

/* a sanitizer needs several 100 ms for each of the events of test_last_log, and
 * some seconds on a processor shared with others */
#define LONG_LAST_LOG_USEC (60 * 1000ULL * 1000)
#define LAST_LOG_USEC g_last_log_usec

#include <stdint.h>
static uint64_t g_last_log_usec = LONG_LAST_LOG_USEC;

#include "ov_core_client.c"

#include <ov_base/ov_time.h>
#include <ov_test/ov_test.h>
#include <ov_vocs_db/ov_vocs_db.h>

#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CONTROL (accepts what ov_core accepts)
 *
 *      ------------------------------------------------------------------------
 */

#define RETRY_USEC 200000

/* Where a second try is wrong: later than whatever the control answers on a
 * machine under load */
#define LATE_RETRY_USEC (3000ULL * 1000)

#define CERT(name) OV_TEST_CERT_DIR "/" name

typedef struct Control {

    ov_app *app;
    _Atomic int registered; // valid registers received
    _Atomic int invalid;    // any others
    _Atomic int socket;     // of the last register

    _Atomic int asked;             // for the configuration
    _Atomic(const char *) config;  // JSON of it, NULL for an empty one

    _Atomic int info;        // "n" of the last info of a register, 0: none
    _Atomic int info_events; // events "info" received
    _Atomic int info_event;  // "n" of the last one

    _Atomic int admin_version; // of the last register, 0: none
    _Atomic int answers;       // to events of the admins
    _Atomic int answer_code;   // of the last one, 0: success
    _Atomic double reached;    // within the last one

} Control;

/* "n" of the info { "n" : <number> }, -1 for anything else */
static int info_number(const ov_value *info) {

    if (!ov_value_is_object(info) || (1 != ov_value_object_count(info)))
        return -1;

    const ov_value *n = ov_value_object_get(info, "n");
    return ov_value_is_number(n) ? (int)ov_value_get_number(n) : -1;
}

static void control_register(void *userdata, const char *name, int socket,
                             const ov_value *input) {

    Control *control = userdata;
    char *host = ov_get_hostname();

    const ov_value *par = ov_value_api_get_parameter(input);
    const char *type = ov_value_get_string(ov_value_object_get(par, "type"));
    const char *from = ov_value_get_string(ov_value_object_get(par, "name"));

    control->socket = socket;

    const ov_value *info = ov_value_object_get(par, "info");
    control->info = info ? info_number(info) : 0;

    const ov_value *admin = ov_value_object_get(par, "admin_version");
    control->admin_version = admin ? (int)ov_value_get_number(admin) : 0;

    if (host && type && from && (0 == strcmp(name, "register")) &&
        (0 == strcmp(type, "vocs")) && (0 == strcmp(from, host)) &&
        (OV_APP_PROTOCOL_SAME == ov_app_protocol_check(input, type, socket)) &&
        ((size_t)((info ? 4 : 3) + (admin ? 1 : 0)) ==
         ov_value_object_count(par)) &&
        (-1 != control->info))
        control->registered++;
    else
        control->invalid++;

    ov_data_pointer_free(host);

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

static void control_info(void *userdata, const char *name, int socket,
                         const ov_value *input) {

    UNUSED(name);
    UNUSED(socket);

    Control *control = userdata;
    control->info_event = info_number(
        ov_value_object_get(ov_value_api_get_parameter(input), "info"));
    control->info_events++;
}

/* Answer of the daemon to an event of the admins */
static void control_admin(void *userdata, const char *name, int socket,
                          const ov_value *input) {

    UNUSED(name);
    UNUSED(socket);

    Control *control = userdata;
    if (!ov_value_api_get_response(input) && !ov_value_api_get_error(input))
        return;

    control->answer_code = (int)ov_value_api_get_error_code(input);
    control->reached = ov_value_get_number(
        ov_value_pointer_get(input, "/response/reached"));
    control->answers++;
}

static bool control_open(Control *control, ov_event_loop *loop, ov_io *io,
                         ov_vocs_db *db, ov_socket_configuration socket) {

    *control = (Control){0};
    control->app = ov_app_create((ov_app_config){
        .loop = loop, .io = io, .db = db, .name = "control"});

    return control->app && (!db || ov_app_enable_login(control->app)) &&
           ov_app_register(control->app, "register", control,
                           control_register) &&
           ov_app_register(control->app, "get_configuration", control,
                           control_get_configuration) &&
           ov_app_register(control->app, "info", control, control_info) &&
           ov_app_register(control->app, OV_CORE_ADMIN_BROADCAST, control,
                           control_admin) &&
           ov_app_register(control->app, OV_CORE_ADMIN_STATE, control,
                           control_admin) &&
           (-1 != ov_app_open_listener(
                      control->app, (ov_io_socket_config){.socket = socket}));
}

/* TLS with the certificate name (one, two), which verifies with ca */
static void set_ssl(ov_io_ssl_config *ssl, const char *name, const char *ca) {

    *ssl = (ov_io_ssl_config){0};
    snprintf(ssl->domain, PATH_MAX, "localhost");
    snprintf(ssl->certificate.cert, PATH_MAX, CERT("%s.crt"), name);
    snprintf(ssl->certificate.key, PATH_MAX, CERT("%s.key"), name);
    snprintf(ssl->ca.file, PATH_MAX, CERT("%s.crt"), ca);
}

/* Configurations received */
typedef struct Received {

    _Atomic int count;
    ov_value *last;
    bool configured; // to be returned

    int updates;
    ov_value *update; // the last one

} Received;

static bool cb_configuration(void *userdata, const ov_value *config) {

    Received *received = userdata;
    received->count++;
    received->last = ov_value_free(received->last);
    ov_value_copy((void **)&received->last, config);
    return received->configured;
}

static void cb_update(void *userdata, const ov_value *parameter) {

    Received *received = userdata;
    received->updates++;
    received->update = ov_value_free(received->update);
    ov_value_copy((void **)&received->update, parameter);
}

static Received received = {0};

/* Runs the loop until condition, 10 s at most: the turns of the loop are no
 * time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

#define RUN_UNTIL(condition)                                                   \
    do {                                                                       \
        const uint64_t wait_start = ov_time_get_current_time_usecs();          \
        while (!(condition) &&                                                 \
               (ov_time_get_current_time_usecs() - wait_start < WAIT_USEC))    \
            ov_event_loop_run(loop, 10000);                                    \
    } while (0)

#define WAIT(condition)                                                        \
    do {                                                                       \
        RUN_UNTIL(condition);                                                  \
        testrun(condition);                                                    \
    } while (0)

static bool wait_registered(ov_event_loop *loop, Control *control, int count) {

    RUN_UNTIL(count <= control->registered);
    return count == control->registered;
}

static void run_msec(ov_event_loop *loop, size_t msec) {

    uint64_t end = ov_time_get_current_time_usecs() + msec * 1000;
    while (ov_time_get_current_time_usecs() < end)
        ov_event_loop_run(loop, 10000);
}

/* Runs the loop until number did not change for msec, 10 s at most: what was
 * on its way may come late on a machine under load
 *
 * @returns false if it goes on */
static bool quiet(ov_event_loop *loop, const _Atomic int *number,
                  size_t msec) {

    const uint64_t start = ov_time_get_current_time_usecs();

    while (ov_time_get_current_time_usecs() - start < WAIT_USEC) {
        const int before = *number;
        run_msec(loop, msec);
        if (before == *number) return true;
    }

    return false;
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

static ov_vocs_db *db_create(void) {

    /* A cheap hash: with the one of today, made to be slow, the logins of the
     * tests take longer than they wait for on a host with some load */
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){
        .password.params = {.workfactor = 1024, .blocksize = 8, .parallel = 1}});

    if (ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "localhost",
                                 OV_VOCS_DB_SCOPE_DOMAIN, NULL) &&
        ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "daemon",
                                 OV_VOCS_DB_SCOPE_DOMAIN, "localhost") &&
        ov_vocs_db_set_password(db, "daemon", "secret"))
        return db;

    return ov_vocs_db_free(db);
}

static bool write_file(const char *path, const char *text) {

    FILE *file = fopen(path, "w");
    if (!file) return false;
    bool ok = (EOF != fputs(text, file));
    return (0 == fclose(file)) && ok;
}

/* Path of a new file with text */
static bool temp_file(char path[PATH_MAX], const char *text) {

    snprintf(path, PATH_MAX, "%s", "/tmp/ov_core_client_test_XXXXXX");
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

int test_ov_core_client_create(void) {

    char path[PATH_MAX] = {0};
    testrun(temp_file(path, "secret\n"));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_core_client_config config = {.loop = loop,
                             .io = io,
                             .type = "vocs",
                             .callback.userdata = &received,
                             .callback.configuration = cb_configuration,
                             .connection.socket = free_socket(),
                             .login.user = "daemon"};
    snprintf(config.login.path, sizeof(config.login.path), "%s", path);

    // nobody listens there yet
    ov_core_client *client = ov_core_client_create(config);
    testrun(client);
    testrun(client == ov_core_client_cast(client));
    testrun(-1 == client->socket);
    testrun(60000000 == client->config.limits.retry_usec);

    // not all clients at the same time
    uint64_t least = UINT64_MAX;
    uint64_t most = 0;
    for (size_t i = 0; i < 200; i++) {
        const uint64_t usec = retry_usec(client);
        testrun((30000000 <= usec) && (90000000 >= usec));
        if (usec < least) least = usec;
        if (usec > most) most = usec;
    }
    testrun(most - least > 10000000);
    testrun(NULL == ov_core_client_free(client));

    ov_core_client_config bad = config;
    bad.loop = NULL;
    testrun(NULL == ov_core_client_create(bad));

    bad = config;
    bad.io = NULL;
    testrun(NULL == ov_core_client_create(bad));

    bad = config;
    bad.type[0] = 0;
    testrun(NULL == ov_core_client_create(bad));

    bad = config;
    bad.callback.configuration = NULL;
    testrun(NULL == ov_core_client_create(bad));

    bad = config;
    bad.connection.socket.host[0] = 0;
    testrun(NULL == ov_core_client_create(bad));

    bad = config;
    bad.connection.socket.port = 0;
    testrun(NULL == ov_core_client_create(bad));

    // a user without password
    bad = config;
    bad.login.path[0] = 0;
    testrun(NULL == ov_core_client_create(bad));

    testrun(write_file(path, "\n"));
    testrun(NULL == ov_core_client_create(config));

    testrun(0 == unlink(path));
    testrun(NULL == ov_core_client_create(config));

    uint16_t other = 0x1234;
    testrun(NULL == ov_core_client_cast(NULL));
    testrun(NULL == ov_core_client_cast(&other));
    testrun(NULL == ov_core_client_free(NULL));
    testrun((ov_core_client *)&other == ov_core_client_free((ov_core_client *)&other));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_core_client_config_from_value(void) {

    const char *str =
        "{\"name\":\"some name\",\"socket\":{\"host\":\"127.0.0.1\","
        "\"port\":10020,\"type\":\"TLS\"},\"domain\":\"openvocs.test\","
        "\"login\":{\"user\":\"daemon\",\"path\":\"/some/file\"},"
        "\"limits\":{\"retry_usec\":5,\"threads\":2}}";

    ov_value *val = ov_value_json_decode(str);
    testrun(val);

    ov_core_client_config config = ov_core_client_config_from_value(val);
    testrun(0 == strcmp("some name", config.name));
    testrun(0 == strcmp("127.0.0.1", config.connection.socket.host));
    testrun(10020 == config.connection.socket.port);
    testrun(TLS == config.connection.socket.type);
    testrun(0 == strcmp("openvocs.test", config.connection.ssl.domain));
    testrun(0 == strcmp("daemon", config.login.user));
    testrun(0 == strcmp("/some/file", config.login.path));
    testrun(5 == config.limits.retry_usec);
    testrun(2 == config.limits.threads);

    val = ov_value_free(val);

    config = ov_core_client_config_from_value(NULL);
    testrun(0 == config.connection.socket.host[0]);
    testrun(0 == config.login.user[0]);
    testrun(0 == config.login.path[0]);

    // too long: not cut
    char name[2 * OV_HOST_NAME_MAX] = {0};
    memset(name, 'a', sizeof(name) - 1);

    val = ov_value_object();
    ov_value *login = ov_value_object();
    testrun(ov_value_object_set(val, "login", login));
    testrun(set_string(login, "user", name));
    config = ov_core_client_config_from_value(val);
    testrun(0 == config.login.user[0]);
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_register(void) {

    char path[PATH_MAX] = {0};
    testrun(temp_file(path, "secret\n"));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_vocs_db *db = db_create();
    testrun(db);

    ov_core_client_config config = {.loop = loop,
                             .io = io,
                             .type = "vocs",
                             .callback.userdata = &received,
                             .callback.configuration = cb_configuration,
                             .connection.socket = free_socket(),
                             .login.user = "daemon",
                             .limits.retry_usec = LATE_RETRY_USEC,
                             .limits.threads = 2};
    snprintf(config.login.path, sizeof(config.login.path), "%s", path);

    // started before the control
    ov_core_client *client = ov_core_client_create(config);
    testrun(client);
    run_msec(loop, 200);
    testrun(-1 == client->socket);

    Control control = {0};
    testrun(control_open(&control, loop, io, db, config.connection.socket));
    testrun(wait_registered(loop, &control, 1));
    testrun(-1 != client->socket);

    // once for each connection
    run_msec(loop, LATE_RETRY_USEC / 1000 + 1000);
    testrun(1 == control.registered);

    // the connection is lost
    testrun(ov_app_close(control.app, control.socket));
    testrun(wait_registered(loop, &control, 2));

    // the control is gone, and started again
    testrun(NULL == ov_app_free(control.app));
    WAIT(-1 == client->socket);
    testrun(OV_TIMER_INVALID == client->timer);
    testrun(control_open(&control, loop, io, db, config.connection.socket));
    testrun(wait_registered(loop, &control, 1));
    testrun(0 == control.invalid);

    // freed while connected
    testrun(NULL == ov_core_client_free(client));
    run_msec(loop, 300);
    testrun(1 == control.registered);

    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(0 == unlink(path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool wait_info_events(ov_event_loop *loop, Control *control,
                             int count) {

    RUN_UNTIL(count <= control->info_events);
    return count == control->info_events;
}

int test_ov_core_client_set_info(void) {

    char path[PATH_MAX] = {0};
    testrun(temp_file(path, "secret\n"));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_vocs_db *db = db_create();
    testrun(db);

    ov_core_client_config config = {.loop = loop,
                                    .io = io,
                                    .type = "vocs",
                                    .callback.userdata = &received,
                                    .callback.configuration = cb_configuration,
                                    .connection.socket = free_socket(),
                                    .login.user = "daemon",
                                    .limits.retry_usec = LATE_RETRY_USEC,
                                    .limits.threads = 2};
    snprintf(config.login.path, sizeof(config.login.path), "%s", path);

    ov_core_client *client = ov_core_client_create(config);
    testrun(client);

    ov_value *one = ov_value_json_decode("{\"n\":1}");
    ov_value *two = ov_value_json_decode("{\"n\":2}");
    ov_value *array = ov_value_json_decode("[1]");
    testrun(one && two && array);

    testrun(!ov_core_client_set_info(NULL, one));
    testrun(!ov_core_client_set_info(client, NULL));
    testrun(!ov_core_client_set_info(client, array));

    // too large
    ov_value *large = ov_value_object();
    char key[32] = {0};
    for (size_t i = 0; i < 10000; i++) {
        snprintf(key, sizeof(key), "key_%zu", i);
        testrun(ov_value_object_set(large, key, ov_value_string("0123456")));
    }
    testrun(!ov_core_client_set_info(client, large));
    large = ov_value_free(large);

    // before the connection: sent with the register
    testrun(ov_core_client_set_info(client, one));

    Control control = {0};
    testrun(control_open(&control, loop, io, db, config.connection.socket));
    testrun(wait_registered(loop, &control, 1));
    testrun(1 == control.info);
    testrun(0 == control.invalid);

    // registered: sent at once, and with the next register
    WAIT(is_set(client, client->socket, KEY_ACCEPTED));
    testrun(ov_core_client_set_info(client, two));
    testrun(wait_info_events(loop, &control, 1));
    testrun(2 == control.info_event);

    testrun(ov_app_close(control.app, control.socket));
    testrun(wait_registered(loop, &control, 2));
    testrun(2 == control.info);
    testrun(0 == control.invalid);

    testrun(NULL == ov_core_client_free(client));
    one = ov_value_free(one);
    two = ov_value_free(two);
    array = ov_value_free(array);

    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(0 == unlink(path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_register_login_refused(void) {

    char path[PATH_MAX] = {0};
    testrun(temp_file(path, "wrong"));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = db_create();
    testrun(db);

    ov_core_client_config config = {.loop = loop,
                             .io = io,
                             .type = "vocs",
                             .callback.userdata = &received,
                             .callback.configuration = cb_configuration,
                             .connection.socket = free_socket(),
                             .login.user = "daemon",
                             .limits.retry_usec = RETRY_USEC};
    snprintf(config.login.path, sizeof(config.login.path), "%s", path);

    Control control = {0};
    testrun(control_open(&control, loop, io, db, config.connection.socket));

    ov_core_client *client = ov_core_client_create(config);
    testrun(client);

    // not registered, the connection is kept
    WAIT(-1 != client->socket);
    int socket = client->socket;
    run_msec(loop, RETRY_USEC / 1000 / 2);
    testrun(socket == client->socket);
    testrun(0 == control.registered);
    testrun(0 == control.invalid);

    // the password is corrected: no restart required
    testrun(write_file(path, "secret\r\n"));
    // (tried again before the answer arrived: more than once)
    WAIT(1 <= control.registered);
    testrun(socket == client->socket);

    testrun(NULL == ov_core_client_free(client));
    testrun(NULL == ov_app_free(control.app));

    // without user: refused by a control which wants a login
    config.login.user[0] = 0;
    testrun(control_open(&control, loop, io, db, config.connection.socket));
    client = ov_core_client_create(config);
    testrun(client);
    WAIT(-1 != client->socket);
    run_msec(loop, 3 * RETRY_USEC / 1000);
    testrun(0 == control.registered);
    testrun(-1 != client->socket);
    testrun(NULL == ov_core_client_free(client));
    testrun(NULL == ov_app_free(control.app));

    // and accepted at once by one which does not
    testrun(control_open(&control, loop, io, NULL, config.connection.socket));
    client = ov_core_client_create(config);
    testrun(client);
    WAIT(1 <= control.registered);

    // the io is freed first
    testrun(NULL == ov_io_free(io));
    testrun(-1 == client->socket);
    testrun(NULL == ov_core_client_free(client));
    testrun(NULL == ov_app_free(control.app));

    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(0 == unlink(path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* All services of a host start together, with one user: none of them waits
 * for the time of a login refused */
int test_login_together(void) {

    enum { CLIENTS = 12 };

    char path[PATH_MAX] = {0};
    testrun(temp_file(path, "secret"));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    ov_vocs_db *db = db_create();
    testrun(io && db);

    ov_core_client_config config = {.loop = loop,
                             .io = io,
                             .type = "vocs",
                             .callback.userdata = &received,
                             .callback.configuration = cb_configuration,
                             .connection.socket = free_socket(),
                             .login.user = "daemon",
                             .limits.threads = 1,
                             .limits.retry_usec = 600ULL * 1000 * 1000};
    snprintf(config.login.path, sizeof(config.login.path), "%s", path);

    Control control = {0};
    testrun(control_open(&control, loop, io, db, config.connection.socket));

    ov_core_client *client[CLIENTS] = {0};
    for (size_t i = 0; i < CLIENTS; i++) {
        client[i] = ov_core_client_create(config);
        testrun(client[i]);
    }

    uint64_t end = ov_time_get_current_time_usecs() + 60ULL * 1000 * 1000;
    while ((CLIENTS > control.registered) &&
           (ov_time_get_current_time_usecs() < end))
        ov_event_loop_run(loop, 10000);

    testrun(CLIENTS == control.registered);

    for (size_t i = 0; i < CLIENTS; i++)
        testrun(NULL == ov_core_client_free(client[i]));

    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(0 == unlink(path));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_register_tls(void) {

    char path[PATH_MAX] = {0};
    testrun(temp_file(path, "secret"));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_vocs_db *db = db_create();
    testrun(db);

    ov_core_client_config config = {.loop = loop,
                             .io = io,
                             .type = "vocs",
                             .callback.userdata = &received,
                             .callback.configuration = cb_configuration,
                             .connection.socket = free_socket(),
                             .login.user = "daemon",
                             .limits.retry_usec = LATE_RETRY_USEC,
                             .limits.threads = 2};
    snprintf(config.login.path, sizeof(config.login.path), "%s", path);
    config.connection.socket.type = TLS;

    // TLS without certificates
    testrun(NULL == ov_core_client_create(config));

    set_ssl(&config.connection.ssl, "one", "openvocs.test");

    // some of them missing, or not usable
    ov_core_client_config bad = config;
    bad.connection.ssl.certificate.cert[0] = 0;
    testrun(NULL == ov_core_client_create(bad));
    bad = config;
    bad.connection.ssl.certificate.key[0] = 0;
    testrun(NULL == ov_core_client_create(bad));
    bad = config;
    bad.connection.ssl.ca.file[0] = 0;
    testrun(NULL == ov_core_client_create(bad));
    bad = config;
    strcpy(bad.connection.ssl.certificate.cert, path);
    testrun(NULL == ov_core_client_create(bad));
    bad = config;
    strcpy(bad.connection.ssl.certificate.key, CERT("two.key"));
    testrun(NULL == ov_core_client_create(bad));
    bad = config;
    strcpy(bad.connection.ssl.ca.file, "/nonexistent");
    testrun(NULL == ov_core_client_create(bad));

    // certificates which would not be used
    bad = config;
    bad.connection.socket.type = TCP;
    testrun(NULL == ov_core_client_create(bad));

    // non-loopback plain TCP requires plaintext: true
    bad = config;
    memset(&bad.connection.ssl, 0, sizeof(bad.connection.ssl));
    bad.connection.socket.type = TCP;
    strcpy(bad.connection.socket.host, "10.0.0.1");
    testrun(NULL == ov_core_client_create(bad));
    bad.plaintext = true;
    testrun(check_ssl(&bad.connection, bad.plaintext));

    // a control which wants certificates of "one"
    Control control = {0};
    control.app = ov_app_create((ov_app_config){
        .loop = loop, .io = io, .db = db, .name = "control"});
    testrun(control.app);
    testrun(ov_app_enable_login(control.app));
    testrun(ov_app_register(control.app, "register", &control,
                            control_register));

    ov_io_socket_config listener = {.socket = config.connection.socket};
    set_ssl(&listener.ssl, "openvocs.test", "one");
    strcpy(listener.ssl.ca.client_ca, CERT("one.crt"));
    testrun(-1 != ov_app_open_listener(control.app, listener));

    ov_core_client *client = ov_core_client_create(config);
    testrun(client);
    testrun(wait_registered(loop, &control, 1));
    testrun(NULL == ov_core_client_free(client));

    // the right password, but the certificate of somebody else
    bad = config;
    set_ssl(&bad.connection.ssl, "two", "openvocs.test");
    client = ov_core_client_create(bad);
    testrun(client);
    run_msec(loop, 1000);
    testrun(1 == control.registered);
    testrun(NULL == ov_core_client_free(client));

    /* A control of some other CA, and one of some other name: the login,
     * which the control would accept, is not sent */
    for (size_t i = 0; i < 2; i++) {

        bad = config;
        if (0 == i)
            set_ssl(&bad.connection.ssl, "one", "two");
        else
            strcpy(bad.connection.ssl.domain, "other.test");

        client = ov_core_client_create(bad);
        testrun(client);
        run_msec(loop, 500);
        testrun(1 == control.registered);
        testrun(NULL == ov_core_client_free(client));
    }

    testrun(1 == control.registered);
    testrun(0 == control.invalid);

    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(0 == unlink(path));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int test_configuration(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_value_free(received.last);
    received = (Received){0};

    ov_core_client_config config = {.loop = loop,
                             .io = io,
                             .type = "vocs",
                             .callback.userdata = &received,
                             .callback.configuration = cb_configuration,
                             .connection.socket = free_socket(),
                             .limits.retry_usec = RETRY_USEC};

    Control control = {0};
    testrun(control_open(&control, loop, io, NULL, config.connection.socket));

    // none set: told, and asked for again
    ov_core_client *client = ov_core_client_create(config);
    testrun(client);
    WAIT(2 < received.count);
    testrun(ov_value_is_object(received.last));
    testrun(0 == ov_value_object_count(received.last));

    control.config = "{\"a\":1}";
    WAIT(ov_value_object_get(received.last, "a"));

    // in use: not asked for any more
    received.configured = true;
    int count = received.count;
    WAIT(count < received.count);
    testrun(quiet(loop, &received.count, 3 * RETRY_USEC / 1000));
    count = received.count;

    // until the control tells that it changed
    control.config = "{\"b\":1}";
    ov_value *msg = ov_value_api_message_create("configuration_changed", NULL, 0);
    testrun(ov_app_send(control.app, control.socket, msg));
    msg = ov_value_free(msg);
    WAIT(ov_value_object_get(received.last, "b"));
    testrun(count < received.count);

    // or with the next connection (once more if it is not answered in time)
    count = received.count;
    testrun(ov_app_close(control.app, control.socket));
    WAIT(count < received.count);

    // a name of its own (which the test control does not accept)
    testrun(NULL == ov_core_client_free(client));
    testrun(0 == control.invalid);
    strcpy(config.name, "other");
    client = ov_core_client_create(config);
    testrun(client);
    WAIT(1 == control.invalid);

    testrun(NULL == ov_core_client_free(client));
    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    received.last = ov_value_free(received.last);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool send_update(Control *control, const char *parameter) {

    ov_value *msg = ov_value_api_message_create("update_configuration", NULL, 0);
    ov_value *par = ov_value_json_decode(parameter);
    if (!ov_value_object_set(msg, OV_KEY_PARAMETER, par)) ov_value_free(par);

    bool ok = ov_app_send(control->app, control->socket, msg);
    ov_value_free(msg);
    return ok;
}

/* Data the control sends on its own */
int test_update(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_value_free(received.last);
    received = (Received){.configured = true};

    ov_core_client_config config = {.loop = loop,
                             .io = io,
                             .type = "vocs",
                             .callback.userdata = &received,
                             .callback.configuration = cb_configuration,
                             .callback.update = cb_update,
                             .connection.socket = free_socket()};

    Control control = {0};
    testrun(control_open(&control, loop, io, NULL, config.connection.socket));

    ov_core_client *client = ov_core_client_create(config);
    testrun(client);
    WAIT(1 == received.count);
    testrun(0 == received.updates);

    testrun(send_update(&control, "{\"auth\":{\"a\":1}}"));
    WAIT(1 == received.updates);
    testrun(ov_value_pointer_get(received.update, "/auth/a"));

    // no object
    testrun(send_update(&control, "[1]"));

    /* Larger than what is read at once, and than the 1 MB a connection may
     * have waiting */
    ov_value *big = ov_value_object();
    char key[50] = {0};
    char text[200] = {0};
    memset(text, 'x', sizeof(text) - 1);

    for (size_t i = 0; i < 20000; i++) {
        snprintf(key, sizeof(key), "user%zu", i);
        testrun(ov_value_object_set(big, key, ov_value_string(text)));
    }

    char *str = ov_value_json_encode(big);
    testrun(str);
    testrun(4000000 < strlen(str));
    testrun(send_update(&control, str));
    WAIT(2 == received.updates);
    testrun(ov_value_equals(big, received.update));
    str = ov_data_pointer_free(str);
    big = ov_value_free(big);

    // the configuration was not told again, the connection is the same
    testrun(1 == received.count);
    testrun(1 == control.registered);
    testrun(NULL == ov_core_client_free(client));

    // not wanted by the daemon
    received.updates = 0;
    config.callback.update = NULL;
    client = ov_core_client_create(config);
    testrun(client);
    WAIT(2 == received.count);
    testrun(send_update(&control, "{\"auth\":{\"a\":1}}"));
    run_msec(loop, 100);
    testrun(0 == received.updates);
    testrun(2 == control.registered);

    testrun(NULL == ov_core_client_free(client));
    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    received.last = ov_value_free(received.last);
    received.update = ov_value_free(received.update);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* "u" for an update, "+" and "-" for changes accepted or refused */
static char order[10] = {0};

static void note(char c) {

    const size_t len = strlen(order);
    if (len < sizeof(order) - 1) order[len] = c;
}

static void note_update(void *userdata, const ov_value *parameter) {

    UNUSED(userdata);
    UNUSED(parameter);
    note('u');
}

static void note_changes(void *userdata, const char *uuid, bool accepted) {

    UNUSED(userdata);
    if (0 == strcmp(uuid, "one")) note(accepted ? '+' : '-');
}

static bool answer_changes(ov_core_client *client, const char *uuid,
                           bool error) {

    ov_value *msg = ov_value_api_message_create("db_changed", uuid, 0);
    ov_value *out = error ? ov_value_api_create_error_response(msg, 1, "x")
                          : ov_value_api_create_success_response(msg);
    cb_db_changed(client, "db_changed", 1, out);
    ov_value_free(msg);
    ov_value_free(out);
    return client->received.changes_answered;
}

/* What could not be taken is sent again: with a new connection */
int test_update_lost(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    received.last = ov_value_free(received.last);
    received.update = ov_value_free(received.update);
    received = (Received){.configured = true};

    ov_core_client_config config = {.loop = loop,
                                    .io = io,
                                    .type = "vocs",
                                    .callback.userdata = &received,
                                    .callback.configuration = cb_configuration,
                                    .callback.update = cb_update,
                                    .connection.socket = free_socket()};

    Control control = {0};
    testrun(control_open(&control, loop, io, NULL, config.connection.socket));
    ov_core_client *client = ov_core_client_create(config);
    testrun(client);
    WAIT(1 == received.count);
    testrun(1 == control.registered);

    ov_value *msg = ov_value_api_message_create("update_configuration", "u", 0);
    testrun(ov_value_object_set(ov_value_api_set_parameter(msg), "x",
                                ov_value_true()));

    // taken: nothing happens
    cb_update_configuration(client, "update_configuration", client->socket,
                            msg);
    WAIT(1 == received.updates);
    testrun(1 == control.registered);

    // not taken: the lock is held for longer than it is waited for
    testrun(ov_thread_lock_lock(&client->received.lock));
    cb_update_configuration(client, "update_configuration", client->socket,
                            msg);
    testrun(ov_thread_lock_unlock(&client->received.lock));
    WAIT(2 == control.registered);
    WAIT(2 == received.count);
    testrun(1 == received.updates);
    testrun(!atomic_load(&client->lost));

    // the connection could not be closed at once
    atomic_store(&client->lost, true);
    timer_set(client, 1);
    WAIT(3 == control.registered);
    WAIT(3 == received.count);
    testrun(!atomic_load(&client->lost));

    msg = ov_value_free(msg);
    received.last = ov_value_free(received.last);
    received.update = ov_value_free(received.update);
    testrun(NULL == ov_core_client_free(client));
    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_changes_and_update(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_core_client *client = ov_core_client_create(
        (ov_core_client_config){.loop = loop,
                                   .io = io,
                                   .type = "vocs",
                                   .callback.userdata = &received,
                                   .callback.configuration = cb_configuration,
                                   .callback.update = note_update,
                                   .callback.changes = note_changes,
                                   .connection.socket = free_socket()});
    testrun(client);

    ov_value *par = ov_value_json_decode("{\"parameter\":{\"auth\":{}}}");
    testrun(par);

    for (int i = 0; i < 2; i++) {

        memset(order, 0, sizeof(order));
        snprintf(client->received.changes, sizeof(client->received.changes),
                 "one");

        testrun(!answer_changes(client, "other", false));
        testrun(answer_changes(client, "one", 1 == i));
        testrun(OV_TIMER_INVALID != client->received.timer);
        cb_update_configuration(client, "update_configuration", 1, par);
        WAIT(2 == strlen(order));
        testrun(0 == strcmp((0 == i) ? "u+" : "-u", order));
        testrun(0 == client->received.changes[0]);
    }

    // not able to take them now is no refusal: they are sent again
    snprintf(client->received.changes, sizeof(client->received.changes), "one");
    ov_value *msg = ov_value_api_message_create("db_changed", "one", 0);
    ov_value *busy = ov_value_api_create_error_response(
        msg, OV_ERROR_CODE_PROCESSING_ERROR, "busy");
    cb_db_changed(client, "db_changed", 1, busy);
    testrun(!client->received.changes_answered);
    testrun(0 == strcmp("one", client->received.changes));
    ov_value_free(busy);
    ov_value_free(msg);

    /* Regression: even on TLS connections, db_changed MUST NOT be sent before
     * register acceptance (KEY_ACCEPTED) completes (mTLS reconnect race). */
    ov_value *changes = ov_value_array();
    testrun(changes);
    client->config.connection.socket.type = TLS;
    client->socket = 1;
    // Before KEY_ACCEPTED is set (even with KEY_REGISTERED set): refused
    set_registered(client, 1, false);
    testrun(!ov_core_client_send_changes(client, changes, "tls-race-1"));
    // Once KEY_ACCEPTED is set: allowed past the acceptance gate
    set_registered(client, 1, true);
    testrun(is_set(client, 1, KEY_ACCEPTED));
    client->socket = -1;
    ov_value_free(changes);

    ov_value_free(par);
    testrun(NULL == ov_core_client_free(client));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

/* What the daemon answers to the events of the admins */
typedef struct Admin {

    int calls;
    uint64_t code;  // to be returned
    bool large;     // a response longer than allowed
    char event[50]; // of the last call
    char admin[50]; // of its parameter

} Admin;

static Admin admin_got = {0};

static uint64_t cb_admin_event(void *userdata, const char *event,
                               const ov_value *parameter, ov_value **out) {

    Admin *admin = userdata == &received ? &admin_got : NULL;
    if (!admin) abort();

    admin->calls++;
    snprintf(admin->event, sizeof(admin->event), "%s", event);
    snprintf(admin->admin, sizeof(admin->admin), "%s",
             ov_value_get_string(ov_value_object_get(parameter, "admin")));

    if (admin->code) return admin->code;

    *out = ov_value_object();

    if (admin->large) {
        char *text = calloc(1, OV_CORE_ADMIN_RESPONSE_MAX + 10);
        memset(text, 'x', OV_CORE_ADMIN_RESPONSE_MAX + 1);
        ov_value_object_set(*out, "x", ov_value_string(text));
        free(text);
    } else {
        ov_value_object_set(*out, "reached", ov_value_number(admin->calls));
    }

    return 0;
}

static ov_value *admin_event(const char *event, const char *uuid) {

    ov_value *msg = ov_value_api_message_create(event, uuid, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value_object_set(par, "admin", ov_value_string("alice"));
    ov_value_object_set(par, "version", ov_value_number(OV_CORE_ADMIN_VERSION));
    return msg;
}

static bool send_admin(Control *control, const char *event) {

    ov_value *msg = admin_event(event, "a");
    bool ok = ov_app_send(control->app, control->socket, msg);
    ov_value_free(msg);
    return ok;
}

/* Set once, before a thread waits for a timer: it reads loop->timer.set */
static atomic_bool no_timers = false;
static uint32_t (*timer_set_of_loop)(ov_event_loop *, uint64_t, void *,
                                     bool (*)(uint32_t, void *)) = NULL;

static uint32_t timer_or_none(ov_event_loop *self, uint64_t usec, void *data,
                         bool (*callback)(uint32_t id, void *data)) {

    if (atomic_load(&no_timers)) return OV_TIMER_INVALID;
    return timer_set_of_loop(self, usec, data, callback);
}

/* Events of the admins of the control: from the control only, answered by the
 * event loop, the size limited */
int test_admin(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_value_free(received.last);
    received = (Received){.configured = true};
    admin_got = (Admin){0};

    ov_core_client_config config = {.loop = loop,
                                    .io = io,
                                    .type = "vocs",
                                    .callback.userdata = &received,
                                    .callback.configuration = cb_configuration,
                                    .callback.admin = cb_admin_event,
                                    .connection.socket = free_socket()};

    Control control = {0};
    testrun(control_open(&control, loop, io, NULL, config.connection.socket));

    // told with the register
    ov_core_client *client = ov_core_client_create(config);
    testrun(client);
    WAIT(1 == received.count);
    testrun(OV_CORE_ADMIN_VERSION == control.admin_version);
    testrun(0 == control.invalid);

    testrun(send_admin(&control, OV_CORE_ADMIN_STATE));
    WAIT(1 == control.answers);
    testrun(0 == control.answer_code);
    testrun(1 == control.reached);
    testrun(0 == strcmp(OV_CORE_ADMIN_STATE, admin_got.event));
    testrun(0 == strcmp("alice", admin_got.admin));

    testrun(send_admin(&control, OV_CORE_ADMIN_BROADCAST));
    WAIT(2 == control.answers);
    testrun(0 == strcmp(OV_CORE_ADMIN_BROADCAST, admin_got.event));

    // refused by the daemon
    admin_got.code = OV_ERROR_CODE_AUTH;
    testrun(send_admin(&control, OV_CORE_ADMIN_STATE));
    WAIT(3 == control.answers);
    testrun(OV_ERROR_CODE_AUTH == control.answer_code);
    admin_got.code = 0;

    // too large: not sent, the control gets an error
    admin_got.large = true;
    testrun(send_admin(&control, OV_CORE_ADMIN_STATE));
    WAIT(4 == control.answers);
    testrun(OV_ERROR_CODE_PROCESSING_ERROR == control.answer_code);
    admin_got.large = false;

    // an answer is not answered
    int calls = admin_got.calls;
    ov_value *msg = admin_event(OV_CORE_ADMIN_STATE, "r");
    ov_value *answer = ov_value_api_create_success_response(msg);
    cb_admin(client, OV_CORE_ADMIN_STATE, client->socket, answer);
    answer = ov_value_free(answer);
    run_msec(loop, 50);
    testrun(calls == admin_got.calls);

    /* Not from a connection whose register the control did not accept: e.g.
     * one to the control which is not registered (yet) */
    set_registered(client, client->socket, false);
    cb_admin(client, OV_CORE_ADMIN_STATE, client->socket, msg);
    testrun(!client->received.admin);
    WAIT(5 == control.answers);
    testrun(OV_ERROR_CODE_AUTH == control.answer_code);
    testrun(calls == admin_got.calls);
    set_registered(client, client->socket, true);

    // a limited number at once, the others are refused
    for (size_t i = 0; i < OV_CORE_CLIENT_ADMIN_QUEUE_MAX + 3; i++)
        cb_admin(client, OV_CORE_ADMIN_STATE, client->socket, msg);
    testrun(OV_CORE_CLIENT_ADMIN_QUEUE_MAX ==
            ov_value_array_count(client->received.admin));
    WAIT(calls + OV_CORE_CLIENT_ADMIN_QUEUE_MAX == admin_got.calls);
    // (and the one refused before)
    WAIT(5 + OV_CORE_CLIENT_ADMIN_QUEUE_MAX + 3 == control.answers);

    /* No timer: done as soon as the loop has one again. It was refused, and the
     * configurations received meanwhile waited for the next event */
    calls = admin_got.calls;
    int answered = control.answers;
    testrun(OV_TIMER_INVALID == client->received.timer);
    timer_set_of_loop = loop->timer.set;
    loop->timer.set = timer_or_none;
    atomic_store(&no_timers, true);
    cb_admin(client, OV_CORE_ADMIN_STATE, client->socket, msg);
    run_msec(loop, 100);
    testrun(1 == ov_value_array_count(client->received.admin));
    testrun(calls == admin_got.calls);
    atomic_store(&no_timers, false);
    WAIT(answered + 1 == control.answers);
    testrun(0 == control.answer_code);
    testrun(calls + 1 == admin_got.calls);
    testrun(send_admin(&control, OV_CORE_ADMIN_STATE));
    WAIT(answered + 2 == control.answers);
    testrun(0 == control.answer_code);
    testrun(calls + 2 == admin_got.calls);

    // of a connection which is gone meanwhile: dropped
    calls = admin_got.calls;
    char json[300] = {0};
    snprintf(json, sizeof(json), "[{\"socket\":%i,\"input\":{\"event\":"
             "\"admin_state\",\"uuid\":\"g\"}}]", client->socket + 1000);
    ov_value *gone = ov_value_json_decode(json);
    testrun(gone);
    answer_admin(client, gone);
    gone = ov_value_free(gone);
    testrun(calls == admin_got.calls);
    msg = ov_value_free(msg);

    testrun(NULL == ov_core_client_free(client));

    // a daemon without: neither told nor answered
    int answers = control.answers;
    config.callback.admin = NULL;
    client = ov_core_client_create(config);
    testrun(client);
    WAIT(2 == control.registered);
    testrun(0 == control.admin_version);
    testrun(send_admin(&control, OV_CORE_ADMIN_STATE));
    run_msec(loop, 200);
    testrun(answers == control.answers);

    testrun(NULL == ov_core_client_free(client));
    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    received.last = ov_value_free(received.last);

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

/* Log messages the control received */
typedef struct Logged {

    _Atomic int events;
    _Atomic int messages;
    _Atomic bool refuse;
    _Atomic bool silent;
    char first[2][37]; // uuid of the first message, of the first two events
    ov_app *app;
    _Atomic int marked; // messages with "marked" within

} Logged;

static void control_log(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    UNUSED(name);

    Logged *logged = userdata;
    const ov_value *messages = ov_value_pointer_get(input, "/parameter/messages");
    const char *uuid = ov_value_get_string(
        ov_value_object_get(ov_value_array_get(messages, 0), "uuid"));

    if (uuid && (2 > logged->events))
        snprintf(logged->first[logged->events], 37, "%s", uuid);

    for (size_t i = 0; i < ov_value_array_count(messages); i++) {

        ov_value *message = ov_log_value_check(ov_value_array_get(messages, i));
        const char *text =
            ov_value_get_string(ov_value_object_get(message, "message"));

        if (text) logged->messages++;
        if (text && strstr(text, "marked")) logged->marked++;
        ov_value_free(message);
    }

    if (!logged->silent) {

        ov_value *out = logged->refuse
            ? ov_value_api_create_error_response(input, 1, "some reason")
            : ov_value_api_create_success_response(input);
        ov_app_send(logged->app, socket, out);
        ov_value_free(out);
    }

    logged->events++;
}

int test_log(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){
        .loop = loop, .limits.reconnect_interval_usec = 100000});
    testrun(io);

    ov_value_free(received.last);
    received = (Received){.configured = true};

    ov_core_client_config config = {.loop = loop,
                             .io = io,
                             .type = "vocs",
                             .callback.userdata = &received,
                             .callback.configuration = cb_configuration,
                             .limits.retry_usec = LATE_RETRY_USEC,
                             .connection.socket = free_socket()};

    testrun(ov_log_forward_start("test"));

    // logged before there is a control
    for (int i = 0; i < 1500; i++) ov_log_debug("marked %i", i);

    ov_core_client *client = ov_core_client_create(config);
    testrun(client);
    run_msec(loop, 200);

    Control control = {0};
    Logged logged = {.silent = true};
    testrun(control_open(&control, loop, io, NULL, config.connection.socket));
    logged.app = control.app;
    testrun(ov_app_register(control.app, "log", &logged, control_log));

    // not confirmed: nothing else is sent meanwhile
    WAIT(1 == logged.events);
    run_msec(loop, 250);
    testrun(1 == logged.events);

    // the ones of the first event, which arrive twice
    int first = logged.marked;

    // the same ones at the next connection
    logged.silent = false;
    testrun(ov_app_close(control.app, control.socket));
    // (the next ones follow at once with its confirmation)
    WAIT(2 <= logged.events);
    testrun(0 == strcmp(logged.first[0], logged.first[1]));

    // and the others, in several events (the limit is 64 kB)
    WAIT(1500 + first == logged.marked);
    testrun(2 < logged.events);

    // nothing is sent because something was sent
    testrun(quiet(loop, &logged.events, 500));

    // refused: sent again, later
    logged.refuse = true;
    logged.marked = 0;
    ov_log_info("marked");
    WAIT(1 == logged.marked);
    run_msec(loop, 200);
    testrun(1 == logged.marked);
    logged.refuse = false;
    WAIT(2 == logged.marked);

    // freed without an answer: it ends nevertheless
    logged.silent = true;
    run_msec(loop, 300);
    ov_log_info("marked");
    g_last_log_usec = 1000 * 1000;
    testrun(NULL == ov_core_client_free(client));
    g_last_log_usec = LONG_LAST_LOG_USEC;

    // not started: not sent, and no answer is expected
    ov_log_forward_stop();
    client = ov_core_client_create(config);
    testrun(client);
    testrun(OV_TIMER_INVALID == client->log.timer);
    testrun(NULL == ov_core_client_free(client));

    testrun(NULL == ov_app_free(control.app));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    received.last = ov_value_free(received.last);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A control with a loop of its own */
typedef struct Remote {

    ov_socket_configuration socket;
    Logged logged;
    _Atomic bool ready;
    _Atomic bool failed;
    _Atomic bool stop;

} Remote;

static void *run_remote(void *data) {

    Remote *remote = data;

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});

    Control control = {0};
    remote->failed =
        !control_open(&control, loop, io, NULL, remote->socket) ||
        !ov_app_register(control.app, "log", &remote->logged, control_log);
    remote->logged.app = control.app;
    remote->ready = true;

    while (!remote->stop) ov_event_loop_run(loop, 10000);

    ov_app_free(control.app);
    ov_io_free(io);
    ov_event_loop_free(loop);
    return NULL;
}

/* What is logged at last arrives, the loop does not run any more */
int test_last_log(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    received = (Received){.configured = true};

    Remote remote = {.socket = free_socket()};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, run_remote, &remote));
    while (!remote.ready) usleep(1000);
    testrun(!remote.failed);

    ov_core_client_config config = {.loop = loop,
                             .io = io,
                             .type = "vocs",
                             .callback.userdata = &received,
                             .callback.configuration = cb_configuration,
                             .connection.socket = remote.socket};

    testrun(ov_log_forward_start("test"));
    ov_core_client *client = ov_core_client_create(config);
    testrun(client);
    WAIT(0 < remote.logged.events);
    WAIT(1 == received.count);

    // more than one event
    for (int i = 0; i < 2500; i++) ov_log_debug("marked %i", i);

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(NULL == ov_core_client_free(client));
    testrun(ov_time_get_current_time_usecs() - start < LAST_LOG_USEC);
    testrun(2500 == remote.logged.marked);

    ov_log_forward_stop();
    remote.stop = true;
    testrun(0 == pthread_join(thread, NULL));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    received.last = ov_value_free(received.last);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_core_client_create);
    testrun_test(test_ov_core_client_config_from_value);
    testrun_test(test_register);
    testrun_test(test_ov_core_client_set_info);
    testrun_test(test_register_login_refused);
    testrun_test(test_login_together);
    testrun_test(test_register_tls);
    testrun_test(test_configuration);
    testrun_test(test_update);
    testrun_test(test_update_lost);
    testrun_test(test_changes_and_update);
    testrun_test(test_admin);
    testrun_test(test_log);
    testrun_test(test_last_log);

    received.last = ov_value_free(received.last);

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
