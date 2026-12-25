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
        @file           ov_core_test.c
        @author         Markus Töpfer
        @date           2026-12-07


        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

/* what ov_core_free gives back: the bind password of LDAP is wiped */
static size_t freed_controls = 0;
static bool freed_with_password = false;
static void *capture_control_free(void *self);
#define OV_CORE_FREE capture_control_free

/* who is logged in at the web app (NULL: ask the app), and what it got: a
 * login with MFA needs an authenticator */
#include <ov_app/ov_app.h>
#include <ov_value/ov_value_api.h>

static const char *web_user = NULL;
static ov_value *web_sent = NULL;
static int web_logout_count = 0;
static int web_close_count = 0;
static ov_value *dropped_users = NULL;
static bool fake_is_authenticated(ov_app *app, int socket);
static char *fake_get_user(ov_app *app, int socket);
static bool fake_send(ov_app *app, int socket, const ov_value *msg);
static bool fake_logout(ov_app *app, int socket);
static bool fake_close(ov_app *app, int socket);
static bool fake_drop_user(ov_app *app, const char *user);
static uint64_t fake_connection_id(ov_app *app, int socket);
#define ov_app_get_connection_id fake_connection_id
#define ov_app_is_authenticated fake_is_authenticated
#define ov_app_get_user fake_get_user
#define ov_app_send fake_send
#define ov_app_logout fake_logout
#define ov_app_close fake_close
#define ov_app_drop_user fake_drop_user

/* a copy of the DB which cannot be made */
#include <ov_vocs_db/ov_vocs_db.h>
static bool fail_eject = false;
static ov_value *fake_eject(ov_vocs_db *db, ov_vocs_db_type type) {
    return fail_eject ? NULL : ov_vocs_db_eject(db, type);
}
#define ov_vocs_db_eject fake_eject

/* Whatever sets no path writes to the state directory of the installation as
 * root: accepted.json and the sessions of a real one were overwritten. The
 * defaults of all of this file are within a directory of its own. */
#include <ov_core/ov_core_config_store.h>
static const char installed_path[] = OV_CORE_CONFIG_STORE_PATH;
static char g_state[] = "/tmp/ov_core_test_state_XXXXXX";
#undef OV_CORE_CONFIG_STORE_PATH
#define OV_CORE_CONFIG_STORE_PATH g_state

#include <ov_vocs_db/ov_vocs_db_persistance.h>
static ov_vocs_db_persistance *persistance_create(
    ov_vocs_db_persistance_config config) {

    if (0 == config.path[0])
        snprintf(config.path, sizeof(config.path), "%s/db", g_state);
    return ov_vocs_db_persistance_create(config);
}
#define ov_vocs_db_persistance_create persistance_create

#include "ov_core.c"
#undef ov_vocs_db_eject
#undef ov_app_get_connection_id

#undef ov_app_is_authenticated
#undef ov_app_get_user
#undef ov_app_send
#undef ov_app_logout
#undef ov_app_close
#undef ov_app_drop_user

#include <ov_base/ov_dir.h>
#include <ov_base/ov_file.h>
#include <ov_log/ov_log_forward.h>
#include <ov_worm/ov_worm.h>
#include <ftw.h>
#include <ov_base/ov_string.h>

#include "../../ov_app/test_plugin/ov_app_test_plugin_trust.h"

// the names an LDAP import does not take (ov_vocs_db_set_ldap_reserved_users,
// whose use by the import is tested with ov_vocs_db)
#include "../../ov_vocs_db/src/ov_vocs_db_internal.h"

/* Marks user (of a domain or a project) "ldap" : true or local, as an import
 * of LDAP before its name was reserved left it */
static bool user_of(const char *key, ov_value *val, void *data);

struct user_flag {
    const char *id;
    bool ldap;
    bool done;
};

static bool flag_in(ov_value *container, struct user_flag *f) {

    ov_value *user =
        ov_value_object_get(ov_value_object_get(container, "users"), f->id);

    if (user) {
        f->done = ov_value_object_set(
            user, "ldap", f->ldap ? ov_value_true() : ov_value_false());
        return false;
    }

    ov_value_object_for_each(ov_value_object_get(container, "projects"), f,
                             user_of);
    return !f->done;
}

static bool user_of(const char *key, ov_value *val, void *data) {

    (void)key;
    return flag_in(val, data);
}

static bool set_user_ldap(ov_vocs_db *db, const char *id, bool ldap) {

    struct user_flag f = {.id = id, .ldap = ldap};
    ov_value *all = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    ov_value_object_for_each(all, &f, user_of);

    if (f.done && ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, all))
        return ov_vocs_db_user_is_ldap(db, id) == ldap;

    ov_value_free(all);
    return false;
}

// built by the makefiles of ov_app and ov_vocs
#define TEST_PLUGINS OPENVOCS_ROOT "/build/test/ov_app/plugins"

// the connection of each socket, 0: the one of the app
static uint64_t connection_id = 0;

static uint64_t fake_connection_id(ov_app *app, int socket) {
    return connection_id ? connection_id : ov_app_get_connection_id(app, socket);
}

static bool fake_is_authenticated(ov_app *app, int socket) {
    return web_user ? true : ov_app_is_authenticated(app, socket);
}

static char *fake_get_user(ov_app *app, int socket) {
    return web_user ? ov_string_dup(web_user) : ov_app_get_user(app, socket);
}

static bool fake_logout(ov_app *app, int socket) {
    if (web_user) web_logout_count++;
    return ov_app_logout(app, socket);
}

static bool fake_close(ov_app *app, int socket) {
    if (web_user) web_close_count++;
    return ov_app_close(app, socket);
}

static bool fake_drop_user(ov_app *app, const char *user) {
    if (web_user && user && dropped_users)
        ov_value_object_set(dropped_users, user, ov_value_true());
    return ov_app_drop_user(app, user);
}

static int changed_count = 0;  // events "configuration_changed"
static int changed_socket = 0; // of the last one

static int update_count = 0;      // events "update_configuration"
static ov_value *update = NULL;   // the last one

static bool fail_send = false;

// events of the admins sent to the daemons, each {"socket":..,"msg":..}
static ov_value *admin_sent = NULL;

// the answer of a login is sent by a thread of the app
static pthread_mutex_t sent_lock = PTHREAD_MUTEX_INITIALIZER;

static bool keep_sent(int socket, const ov_value *msg);

static bool fake_send(ov_app *app, int socket, const ov_value *msg) {
    (void)app;

    pthread_mutex_lock(&sent_lock);
    bool sent = keep_sent(socket, msg);
    pthread_mutex_unlock(&sent_lock);
    return sent;
}

static bool keep_sent(int socket, const ov_value *msg) {

    if (fail_send) return false;

    if (ov_value_api_event_is(msg, "update_configuration")) {
        update_count++;
        update = ov_value_free(update);
        return ov_value_copy((void **)&update, msg);
    }

    if (ov_value_api_event_is(msg, "configuration_changed")) {
        changed_count++;
        changed_socket = socket;
        return true;
    }

    if ((ov_value_api_event_is(msg, OV_CORE_ADMIN_BROADCAST) ||
         ov_value_api_event_is(msg, OV_CORE_ADMIN_STATE)) &&
        !ov_value_api_get_response(msg) && !ov_value_api_get_error(msg)) {

        if (!admin_sent) admin_sent = ov_value_array();
        ov_value *item = ov_value_object();
        ov_value_object_set(item, "socket", ov_value_number(socket));
        ov_value_object_set(item, "msg", ov_value_clone(msg));
        return ov_value_array_push(admin_sent, item);
    }

    web_sent = ov_value_free(web_sent);
    return ov_value_copy((void **)&web_sent, msg);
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

static void *capture_control_free(void *self) {

    ov_core *control = self;
    if (!control)
        return NULL;

    freed_controls++;

    for (size_t i = 0; i < sizeof(control->config.ldap.config.pass); i++) {
        if (0 != control->config.ldap.config.pass[i])
            freed_with_password = true;
    }

    free(self);
    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_core_lifecycle(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    /* Missing mandatory fields fail cleanly */
    testrun(NULL == ov_core_create((ov_core_config){0}));
    testrun(NULL ==
            ov_core_create((ov_core_config){.loop = loop}));
    testrun(NULL == ov_core_create(
                        (ov_core_config){.loop = loop, .io = io}));

    ov_core_config cfg = {
        .loop = loop,
        .io = io,
        .socket = {.host = "127.0.0.1", .port = 0, .type = TCP},
    };
    testrun(NULL == ov_core_create(cfg));

    /* Valid config populates defaults */
    cfg.socket = free_socket();
    ov_core *c = ov_core_create(cfg);
    testrun(c);
    testrun(c == ov_core_cast(c));
    testrun(NULL == ov_core_cast(NULL));

    uint16_t bad = 0x1234;
    testrun(NULL == ov_core_cast(&bad));
    testrun(&bad == (uint16_t *)ov_core_free((ov_core *)&bad));

    testrun(500000 == c->config.limits.threadlock_timeout_usec);
    testrun(5000000 == c->config.limits.response_usec);
    testrun(10000 == c->config.limits.message_queue_capacity);
    testrun(3600000000ULL == c->config.limits.max_lifetime_usec);
    testrun(0 == strcmp(OV_CORE_CONFIG_STORE_PATH, c->config.path));
    testrun(0 == strcmp("/var/lib/openvocs/ov_cc", installed_path));

    /* the socket for daemons is open */
    testrun(-1 != c->socket);
    int client = ov_socket_create(cfg.socket, true, NULL);
    testrun(-1 != client);
    close(client);

    /* its port is in use: refused, not created without the socket */
    testrun(NULL == ov_core_create(cfg));

    testrun(NULL == ov_core_free(c));

    /* A path which does not fit was cut, and the directory used was some
     * other one: it is refused. */
    char *json = calloc(1, 2 * PATH_MAX);
    testrun(json);
    strcat(json, "{\"path\":\"/");
    memset(json + strlen(json), 'a', PATH_MAX - 2);
    strcat(json, "\"}");

    ov_value *val = ov_value_json_decode(json);
    testrun(val);
    ov_core_config fits = ov_core_config_from_value(val);
    val = ov_value_free(val);
    testrun(PATH_MAX - 1 == strlen(fits.path));
    fits.loop = loop;
    fits.io = io;
    fits.socket = cfg.socket;
    c = ov_core_create(fits);
    testrun(c);
    testrun(NULL == ov_core_free(c));

    json[strlen(json) - 2] = 0;
    strcat(json, "a\"}");
    val = ov_value_json_decode(json);
    testrun(val);
    ov_core_config longer = ov_core_config_from_value(val);
    val = ov_value_free(val);
    free(json);
    longer.loop = loop;
    longer.io = io;
    longer.socket = cfg.socket;
    testrun(NULL == ov_core_create(longer));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_core_free_wipes_password(void) {

    /* The config of a control holds the bind password of LDAP: it was left
     * in the memory given back by ov_core_free. */

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_core_config cfg = {
        .loop = loop,
        .io = io,
        .socket = free_socket(),
    };
    cfg.ldap.enabled = true;
    snprintf(cfg.ldap.config.pass, sizeof(cfg.ldap.config.pass), "%s",
             "secret");

    ov_core *c = ov_core_create(cfg);
    testrun(c);

    // needed for the import
    testrun(0 == strcmp("secret", c->config.ldap.config.pass));

    freed_controls = 0;
    freed_with_password = false;

    testrun(NULL == ov_core_free(c));
    testrun(1 == freed_controls);
    testrun(!freed_with_password);

    // not kept if there is no import
    cfg.ldap.enabled = false;
    cfg.socket = free_socket();
    c = ov_core_create(cfg);
    testrun(c);
    testrun(0 == c->config.ldap.config.pass[0]);
    testrun(NULL == ov_core_free(c));

    // not created: a wrong time, and one without persistance
    cfg.ldap.enabled = true;
    freed_controls = 0;
    snprintf(cfg.ldap.config.time, sizeof(cfg.ldap.config.time), "3 o'clock");
    testrun(!ov_core_create(cfg));
    snprintf(cfg.ldap.config.time, sizeof(cfg.ldap.config.time), "03:00:00");
    testrun(!ov_core_create(cfg));
    testrun(2 == freed_controls);
    testrun(!freed_with_password);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_core_config_from_value(void) {

    const char *json =
        "{"
        "  \"control\": {"
        "    \"socket\": {\"host\": \"127.0.0.1\", \"port\": 9999, \"type\": \"TCP\"},"
        "    \"ldap\": {\"enabled\": true},"
        "    \"path\": \"/var/lib/openvocs\","
        "    \"limits\": {"
        "      \"threadlock_timeout_usec\": 250000,"
        "      \"max_lifetime_usec\": 7200000,"
        "      \"message_queue_capacity\": 512,"
        "      \"response_usec\": 1000000,"
        "      \"threads\": 4"
        "    }"
        "  }"
        "}";

    ov_value *val =
        ov_value_json_parse(json, strlen(json), ov_value_config_default(), NULL);
    testrun(val);

    ov_core_config cfg = ov_core_config_from_value(val);
    testrun(0 == strcmp("127.0.0.1", cfg.socket.host));
    testrun(9999 == cfg.socket.port);
    testrun(TCP == cfg.socket.type);
    testrun(cfg.ldap.enabled);
    testrun(0 == strcmp("/var/lib/openvocs", cfg.path));
    testrun(250000 == cfg.limits.threadlock_timeout_usec);
    testrun(7200000 == cfg.limits.max_lifetime_usec);
    testrun(512 == cfg.limits.message_queue_capacity);
    testrun(1000000 == cfg.limits.response_usec);
    testrun(4 == cfg.limits.threads);
    testrun(!cfg.webauthn.require_user_verification);

    val = ov_value_free(val);

    /* The bind password of LDAP is wiped from the config read */
    const char *secret_json =
        "{\"control\":{\"ldap\":{\"enabled\":true,\"password\":\"s1\","
        "\"host\":\"h\"}},\"central\":{\"ldap\":{\"password\":\"s2\"}},"
        "\"ldap\":{\"password\":\"s3\"},\"db\":{\"password\":{\"length\":32}}}";
    val = ov_value_json_parse(secret_json, strlen(secret_json),
                              ov_value_config_default(), NULL);
    testrun(val);
    cfg = ov_core_config_from_value(val);
    testrun(0 == strcmp("s1", cfg.ldap.config.pass));
    const char *pass =
        ov_value_get_string(ov_value_pointer_get(val, "/control/ldap/password"));
    testrun(pass);
    testrun(3 == ov_core_config_wipe_secrets(val));
    testrun(!ov_value_pointer_get(val, "/control/ldap/password"));
    testrun(!ov_value_pointer_get(val, "/central/ldap/password"));
    testrun(!ov_value_pointer_get(val, "/ldap/password"));
    // the rest is kept
    testrun(ov_value_pointer_get(val, "/control/ldap/host"));
    testrun(ov_value_pointer_get(val, "/db/password/length"));
    testrun(0 == ov_core_config_wipe_secrets(val));
    testrun(0 == ov_core_config_wipe_secrets(NULL));
    val = ov_value_free(val);

    /* Invalid / negative / out-of-range numbers map safely to 0 */
    const char *bad_json =
        "{\"limits\": {\"threads\": -5, \"response_usec\": 1e30}}";
    val = ov_value_json_parse(bad_json, strlen(bad_json),
                              ov_value_config_default(), NULL);
    testrun(val);

    cfg = ov_core_config_from_value(val);
    testrun(0 == cfg.limits.threads);
    testrun(0 == cfg.limits.response_usec);
    testrun(!cfg.ldap.enabled);

    val = ov_value_free(val);

    /* Users of the daemons, size of the messages */
    testrun(0 == strcmp("ov_services", cfg.daemon_users[0]));
    testrun(0 == cfg.daemon_users[1][0]);
    testrun(0 == cfg.log.max_bytes);

    char users[2000] = {0};
    char name[301] = {0};
    memset(name, 'a', sizeof(name) - 1);
    int used = snprintf(users, sizeof(users),
                        "{\"messages\":{\"max_mb\":2},\"daemon_users\":"
                        "[\"one\",1,\"\",\"%s\"", name);
    for (size_t i = 0; i < OV_CORE_MAX_DAEMON_USERS + 2; i++)
        used += snprintf(users + used, sizeof(users) - (size_t)used,
                         ",\"u%zu\"", i);
    snprintf(users + used, sizeof(users) - (size_t)used, "]}");

    val = ov_value_json_decode(users);
    testrun(val);
    cfg = ov_core_config_from_value(val);
    val = ov_value_free(val);
    testrun(2 * 1024 * 1024 == cfg.log.max_bytes);
    testrun(0 == strcmp("one", cfg.daemon_users[0]));
    testrun(0 == strcmp("u0", cfg.daemon_users[1]));
    testrun(0 == strcmp("u14",
                        cfg.daemon_users[OV_CORE_MAX_DAEMON_USERS - 1]));

    // without "vocs_users": the one of ov_config.sh, not each of daemon_users
    testrun(!cfg.vocs_users_set);
    testrun(0 == strcmp(OV_CORE_DEFAULT_VOCS_USER, cfg.vocs_users[0]));
    testrun(0 == cfg.vocs_users[1][0]);

    // nobody but admins
    val = ov_value_json_decode("{\"daemon_users\":[]}");
    cfg = ov_core_config_from_value(val);
    val = ov_value_free(val);
    testrun(0 == cfg.daemon_users[0][0]);

    val = ov_value_json_decode("{\"vocs_users\":[\"v\",\"w\"]}");
    cfg = ov_core_config_from_value(val);
    val = ov_value_free(val);
    testrun(0 == strcmp("ov_services", cfg.daemon_users[0]));
    testrun(0 == strcmp("v", cfg.vocs_users[0]));
    testrun(0 == strcmp("w", cfg.vocs_users[1]));
    testrun(cfg.vocs_users_set);

    // none of them usable: not each one of daemon_users
    val = ov_value_json_decode("{\"vocs_users\":\"v\"}");
    cfg = ov_core_config_from_value(val);
    val = ov_value_free(val);
    testrun(0 == cfg.vocs_users[0][0]);
    testrun(cfg.vocs_users_set);

    // what a user may register as, any type or name if there is none
    testrun(0 == cfg.daemon_identities[0].user[0]);
    testrun(!cfg.daemon_identities_invalid);

    val = ov_value_json_decode(
        "{\"daemon_identities\":["
        "{\"user\":\"m\",\"type\":\"mixer\",\"name\":\"host1\"},"
        "{\"user\":\"v\",\"type\":\"vocs\"},"
        "{\"user\":\"m\",\"name\":\"host2\"}]}");
    cfg = ov_core_config_from_value(val);
    val = ov_value_free(val);
    testrun(!cfg.daemon_identities_invalid);
    testrun(0 == strcmp("m", cfg.daemon_identities[0].user));
    testrun(0 == strcmp("mixer", cfg.daemon_identities[0].type));
    testrun(0 == strcmp("host1", cfg.daemon_identities[0].name));
    testrun(0 == strcmp("v", cfg.daemon_identities[1].user));
    testrun(0 == strcmp("vocs", cfg.daemon_identities[1].type));
    testrun(0 == cfg.daemon_identities[1].name[0]);
    testrun(0 == strcmp("m", cfg.daemon_identities[2].user));
    testrun(0 == cfg.daemon_identities[2].type[0]);
    testrun(0 == strcmp("host2", cfg.daemon_identities[2].name));
    testrun(0 == cfg.daemon_identities[3].user[0]);

    // an entry which is not usable is not left out: its user was not bound
    const char *unusable[] = {
        "{\"daemon_identities\":{\"user\":\"m\"}}",
        "{\"daemon_identities\":[\"m\"]}",
        "{\"daemon_identities\":[{\"type\":\"mixer\"}]}",
        "{\"daemon_identities\":[{\"user\":\"\",\"type\":\"mixer\"}]}",
        "{\"daemon_identities\":[{\"user\":\"m\",\"type\":1}]}",
        "{\"daemon_identities\":[{\"user\":\"m\",\"type\":\"\"}]}",
        "{\"daemon_identities\":[{\"user\":\"m\",\"name\":\"a b\"}]}",
        "{\"daemon_identities\":[{\"user\":\"m\",\"name\":\"a\\nb\"}]}"};

    for (size_t i = 0; i < sizeof(unusable) / sizeof(unusable[0]); i++) {
        val = ov_value_json_decode(unusable[i]);
        testrun(val);
        cfg = ov_core_config_from_value(val);
        val = ov_value_free(val);
        testrun(cfg.daemon_identities_invalid);
    }

    // a user, type or name which does not fit, and too many of them
    const char *keys[] = {"user", "type", "name"};
    const size_t sizes[] = {256, OV_CORE_DAEMON_TYPE_SIZE,
                            OV_CORE_DAEMON_NAME_SIZE};

    for (size_t i = 0; i < 3; i++) {

        for (size_t fits = 0; fits < 2; fits++) {

            char item[300] = {0};
            memset(item, 'a', sizes[i] - fits);
            snprintf(users, sizeof(users),
                     "{\"daemon_identities\":[{\"%s\":\"m\",\"%s\":\"%s\"}]}",
                     i ? "user" : "other", keys[i], item);
            val = ov_value_json_decode(users);
            testrun(val);
            cfg = ov_core_config_from_value(val);
            val = ov_value_free(val);
            testrun((0 == fits) == cfg.daemon_identities_invalid);
        }
    }

    for (size_t more = 0; more < 2; more++) {

        used = snprintf(users, sizeof(users), "{\"daemon_identities\":[");
        for (size_t i = 0; i < OV_CORE_MAX_DAEMON_IDENTITIES + more; i++)
            used += snprintf(users + used, sizeof(users) - (size_t)used,
                             "%s{\"user\":\"u%zu\"}", i ? "," : "", i);
        snprintf(users + used, sizeof(users) - (size_t)used, "]}");

        val = ov_value_json_decode(users);
        testrun(val);
        cfg = ov_core_config_from_value(val);
        val = ov_value_free(val);
        testrun((1 == more) == cfg.daemon_identities_invalid);
        testrun((1 == more) ||
                (0 == strcmp("u63", cfg.daemon_identities[63].user)));
    }

    /* NULL input returns zeroed struct */
    cfg = ov_core_config_from_value(NULL);
    testrun(0 == cfg.socket.port);
    testrun(0 == cfg.path[0]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_core_config config_from_json(const char *json) {

    ov_core_config cfg = {0};

    ov_value *val = ov_value_json_parse(json, strlen(json),
                                        ov_value_config_default(), NULL);
    if (!val)
        return cfg;

    cfg = ov_core_config_from_value(val);
    val = ov_value_free(val);
    return cfg;
}

/*----------------------------------------------------------------------------*/

int check_config_from_value_keys(void) {

    /* The library was ov_central, and its config was read from "central":
     * a config written for it must still be read. */

    ov_core_config cfg = config_from_json(
        "{\"central\": {"
        "\"socket\": {\"host\": \"127.0.0.1\", \"port\": 1111, \"type\": \"TCP\"},"
        "\"ldap\": {\"enabled\": true},"
        "\"path\": \"/old\","
        "\"limits\": {\"threads\": 3}}}");

    testrun(0 == strcmp("127.0.0.1", cfg.socket.host));
    testrun(1111 == cfg.socket.port);
    testrun(TCP == cfg.socket.type);
    testrun(cfg.ldap.enabled);
    testrun(0 == strcmp("/old", cfg.path));
    testrun(3 == cfg.limits.threads);

    // the new key
    cfg = config_from_json(
        "{\"control\": {"
        "\"socket\": {\"host\": \"127.0.0.1\", \"port\": 2222, \"type\": \"TCP\"},"
        "\"path\": \"/new\","
        "\"limits\": {\"threads\": 4}}}");

    testrun(2222 == cfg.socket.port);
    testrun(0 == strcmp("/new", cfg.path));
    testrun(4 == cfg.limits.threads);
    testrun(!cfg.ldap.enabled);

    // both: "control" is used, and nothing of "central" is mixed in
    const char *both[] = {
        "{\"central\": {\"socket\": {\"host\": \"127.0.0.1\", \"port\": 1111,"
        "\"type\": \"TCP\"}, \"path\": \"/old\", \"ldap\": {\"enabled\": true},"
        "\"limits\": {\"threads\": 3}},"
        "\"control\": {\"socket\": {\"host\": \"127.0.0.1\", \"port\": 2222,"
        "\"type\": \"TCP\"}, \"path\": \"/new\"}}",

        "{\"control\": {\"socket\": {\"host\": \"127.0.0.1\", \"port\": 2222,"
        "\"type\": \"TCP\"}, \"path\": \"/new\"},"
        "\"central\": {\"socket\": {\"host\": \"127.0.0.1\", \"port\": 1111,"
        "\"type\": \"TCP\"}, \"path\": \"/old\", \"ldap\": {\"enabled\": true},"
        "\"limits\": {\"threads\": 3}}}"};

    for (size_t i = 0; i < sizeof(both) / sizeof(both[0]); i++) {

        cfg = config_from_json(both[i]);
        testrun(2222 == cfg.socket.port);
        testrun(0 == strcmp("/new", cfg.path));
        testrun(!cfg.ldap.enabled);
        testrun(0 == cfg.limits.threads);
    }

    // either key wins over the items of the top level
    cfg = config_from_json(
        "{\"path\": \"/root\", \"limits\": {\"threads\": 9},"
        "\"central\": {\"path\": \"/old\"}}");
    testrun(0 == strcmp("/old", cfg.path));
    testrun(0 == cfg.limits.threads);

    cfg = config_from_json(
        "{\"path\": \"/root\", \"limits\": {\"threads\": 9},"
        "\"control\": {\"path\": \"/new\"}}");
    testrun(0 == strcmp("/new", cfg.path));
    testrun(0 == cfg.limits.threads);

    // none of the keys: the object itself is the config
    cfg = config_from_json(
        "{\"socket\": {\"host\": \"127.0.0.1\", \"port\": 3333, \"type\": \"TCP\"},"
        "\"path\": \"/root\", \"limits\": {\"threads\": 9}}");
    testrun(3333 == cfg.socket.port);
    testrun(0 == strcmp("/root", cfg.path));
    testrun(9 == cfg.limits.threads);

    /* webauthn of the control, or at the top level (as for ov_mfa) */
    cfg = config_from_json("{\"control\": {\"webauthn\": "
                           "{\"require_user_verification\": true}}}");
    testrun(cfg.webauthn.require_user_verification);

    cfg = config_from_json("{\"control\": {\"path\": \"/x\"},"
                           "\"webauthn\": "
                           "{\"require_user_verification\": true}}");
    testrun(cfg.webauthn.require_user_verification);

    cfg = config_from_json("{\"control\": {\"webauthn\": "
                           "{\"require_user_verification\": false}},"
                           "\"webauthn\": "
                           "{\"require_user_verification\": true}}");
    testrun(!cfg.webauthn.require_user_verification);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_core_config_kept(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    /* What is configured is kept - defaults only replace what is missing */
    ov_core_config cfg = {
        .loop = loop,
        .io = io,
        .socket = free_socket(),
        .limits.threadlock_timeout_usec = 100000,
        .limits.response_usec = 2,
        .limits.message_queue_capacity = 3,
        .limits.max_lifetime_usec = 4,
        .path = "/tmp/some/where",
    };

    ov_core *c = ov_core_create(cfg);
    testrun(c);
    testrun(100000 == c->config.limits.threadlock_timeout_usec);
    testrun(2 == c->config.limits.response_usec);
    testrun(3 == c->config.limits.message_queue_capacity);
    testrun(4 == c->config.limits.max_lifetime_usec);
    testrun(0 == strcmp("/tmp/some/where", c->config.path));
    testrun(loop == c->config.loop);
    testrun(io == c->config.io);
    testrun(cfg.socket.port == c->config.socket.port);
    testrun(0 == strcmp("127.0.0.1", c->config.socket.host));
    testrun(NULL == ov_core_free(c));

    /* Each mandatory item on its own */
    testrun(!init_config(NULL));

    ov_core_config broken = cfg;
    broken.loop = NULL;
    testrun(NULL == ov_core_create(broken));

    broken = cfg;
    broken.io = NULL;
    testrun(NULL == ov_core_create(broken));

    broken = cfg;
    broken.socket.host[0] = 0;
    testrun(NULL == ov_core_create(broken));

    broken = cfg;
    broken.socket.port = 0;
    testrun(NULL == ov_core_create(broken));

    testrun(NULL == ov_core_free(NULL));

    /* Config without "control" object is read from the top level. A path
     * which is too long is not cut (some other directory was used) and
     * not returned unterminated: it is empty, and create refuses the
     * config (no default path instead). */
    char json[2 * PATH_MAX + 200] = {0};
    char long_path[PATH_MAX + 50] = {0};
    memset(long_path, 'p', sizeof(long_path) - 1);
    long_path[0] = '/';

    snprintf(json, sizeof(json),
             "{\"socket\":{\"host\":\"localhost\",\"port\":77,"
             "\"type\":\"TCP\"},\"ldap\":{\"enabled\":false},"
             "\"path\":\"%s\"}",
             long_path);

    ov_value *val = ov_value_json_parse(json, strlen(json),
                                        ov_value_config_default(), NULL);
    testrun(val);

    cfg = ov_core_config_from_value(val);
    testrun(cfg.path_invalid);
    // nothing of it, no mark within the path either
    for (size_t i = 0; i < PATH_MAX; i++)
        testrun(0 == cfg.path[i]);
    testrun(0 == strcmp("localhost", cfg.socket.host));
    testrun(77 == cfg.socket.port);
    testrun(!cfg.ldap.enabled);
    testrun(0 == cfg.limits.threads);
    testrun(0 == cfg.limits.threadlock_timeout_usec);

    cfg.loop = loop;
    cfg.io = io;
    testrun(NULL == ov_core_create(cfg));

    val = ov_value_free(val);

    // the longest path which fits is taken
    long_path[PATH_MAX - 1] = 0;
    snprintf(json, sizeof(json),
             "{\"socket\":{\"host\":\"localhost\",\"port\":77,"
             "\"type\":\"TCP\"},\"path\":\"%s\"}",
             long_path);
    val = ov_value_json_parse(json, strlen(json), ov_value_config_default(),
                              NULL);
    testrun(val);
    cfg = ov_core_config_from_value(val);
    testrun(0 == strcmp(long_path, cfg.path));
    testrun(!cfg.path_invalid);
    testrun(0 == strcmp("localhost", cfg.socket.host));
    testrun(77 == cfg.socket.port);
    val = ov_value_free(val);

    /* Around the limit: PATH_MAX - 1 characters is the longest path which
     * fits with its end */
    size_t lengths[] = {PATH_MAX - 2, PATH_MAX - 1, PATH_MAX, PATH_MAX + 1};
    bool fits[] = {true, true, false, false};

    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {

        memset(long_path, 'p', sizeof(long_path) - 1);
        long_path[0] = '/';
        long_path[lengths[i]] = 0;

        snprintf(json, sizeof(json),
                 "{\"socket\":{\"host\":\"localhost\",\"port\":77,"
                 "\"type\":\"TCP\"},\"path\":\"%s\"}",
                 long_path);
        val = ov_value_json_parse(json, strlen(json),
                                  ov_value_config_default(), NULL);
        testrun(val);
        cfg = ov_core_config_from_value(val);
        val = ov_value_free(val);

        testrun(fits[i] == !cfg.path_invalid);
        testrun(NULL != memchr(cfg.path, 0, PATH_MAX));
        testrun((fits[i] ? lengths[i] : 0) == strlen(cfg.path));

        cfg.loop = loop;
        cfg.io = io;
        cfg.socket = free_socket();
        ov_core *c = ov_core_create(cfg);
        testrun(fits[i] == (NULL != c));
        if (c) testrun(0 == strcmp(long_path, c->config.path));
        testrun(NULL == ov_core_free(c));
    }

    // an empty path is no path: the default, not refused
    val = ov_value_json_decode("{\"path\":\"\"}");
    testrun(val);
    cfg = ov_core_config_from_value(val);
    testrun(0 == cfg.path[0]);
    testrun(!cfg.path_invalid);
    val = ov_value_free(val);

    // no path at all: the default, not refused
    val = ov_value_json_decode("{}");
    testrun(val);
    cfg = ov_core_config_from_value(val);
    testrun(0 == cfg.path[0]);
    testrun(!cfg.path_invalid);
    val = ov_value_free(val);

    /* Whatever is behind the end of an empty path of a caller says
     * nothing: no path, the default is used (a 1 there was the mark of
     * a refused path once) */
    cfg.loop = loop;
    cfg.io = io;
    cfg.socket = free_socket();
    cfg.path[0] = 0;
    cfg.path[1] = 1;
    ov_core *leftover = ov_core_create(cfg);
    testrun(leftover);
    testrun(0 == strcmp(OV_CORE_CONFIG_STORE_PATH, leftover->config.path));
    testrun(NULL == ov_core_free(leftover));
    cfg.path[1] = 0;

    // a caller which marks its config is refused
    cfg.path_invalid = true;
    testrun(NULL == ov_core_create(cfg));
    cfg.path_invalid = false;

    // an unterminated path (set by a caller) is refused still
    cfg.loop = loop;
    cfg.io = io;
    cfg.socket = free_socket();
    memset(cfg.path, 'p', PATH_MAX);
    testrun(NULL == ov_core_create(cfg));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* user1 is admin of the domain, user2 of the project, user3 of none. The
 * password of each is its name. */
static ov_vocs_db *test_db_create(void) {

    /* A cheap hash: with the one of today, made to be slow, the logins of the
     * tests take longer than they wait for on a host with some load */
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){
        .password.params = {.workfactor = 1024, .blocksize = 8, .parallel = 1}});
    if (!db) return NULL;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "localhost",
                                  OV_VOCS_DB_SCOPE_DOMAIN, NULL) ||
        !ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project",
                                  OV_VOCS_DB_SCOPE_DOMAIN, "localhost"))
        goto error;

    const char *users[] = {"user1", "user2", "user3"};

    for (size_t i = 0; i < 3; i++) {
        if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, users[i],
                                      OV_VOCS_DB_SCOPE_PROJECT, "project") ||
            !ov_vocs_db_set_password(db, users[i], users[i]))
            goto error;
    }

    if (!ov_vocs_db_add_domain_admin(db, "localhost", "user1") ||
        !ov_vocs_db_add_project_admin(db, "project", "user2"))
        goto error;

    return db;
error:
    ov_vocs_db_free(db);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Runs the loop until the client got an answer with the given text */
static bool wait_answer(ov_event_loop *loop, int client, const char *text) {

    char buf[8192] = {0};
    size_t used = 0;

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         ov_time_get_current_time_usecs() - start_ < WAIT_USEC;) {

        ov_event_loop_run(loop, 10000);

        ssize_t r = recv(client, buf + used, sizeof(buf) - 1 - used, 0);
        if (0 == r) return false;
        if (r > 0) used += (size_t)r;
        if (strstr(buf, text)) return true;
    }

    return false;
}

static bool send_text(int client, const char *text) {
    return (ssize_t)strlen(text) == send(client, text, strlen(text), 0);
}

static ssize_t count_daemons(ov_core *control) {

    ov_value *daemons = get_daemons(control);
    ssize_t count = daemons ? (ssize_t)ov_value_array_count(daemons) : -1;
    ov_value_free(daemons);
    return count;
}

static bool wait_daemons(ov_event_loop *loop, ov_core *control,
                         ssize_t count) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         ov_time_get_current_time_usecs() - start_ < WAIT_USEC;) {
        if (count == count_daemons(control)) return true;
        ov_event_loop_run(loop, 10000);
    }

    return false;
}

/* An answer which fake_send got */
static bool wait_sent(ov_event_loop *loop, const char *uuid) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         ov_time_get_current_time_usecs() - start_ < WAIT_USEC;) {

        pthread_mutex_lock(&sent_lock);
        const char *sent = ov_value_api_get_uuid(web_sent);
        bool found = sent && (0 == strcmp(sent, uuid));
        pthread_mutex_unlock(&sent_lock);
        if (found) return true;

        ov_event_loop_run(loop, 10000);
    }

    return false;
}

int test_daemon_register(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                             .daemon_users = {"user3"},
                             .socket = free_socket()};
    ov_core *c = ov_core_create(cfg);
    testrun(c);
    testrun(0 == count_daemons(c));

    int client = ov_socket_create(cfg.socket, true, NULL);
    testrun(-1 != client);
    testrun(ov_socket_ensure_nonblocking(client));

    const char *reg = "{\"event\":\"register\",\"uuid\":\"r-1\",\"parameter\":"
                      "{\"type\":\"mixer\",\"name\":\"host1\"}}";

    /* whoever reached the port was registered */
    testrun(send_text(client, reg));
    testrun(wait_answer(loop, client, "not authenticated"));
    testrun(0 == count_daemons(c));

    /* nor with a wrong password */
    testrun(send_text(client,
                      "{\"event\":\"login\",\"uuid\":\"l-1\",\"client\":\"d\","
                      "\"parameter\":{\"user\":\"user3\",\"password\":\"x\"}}"));
    testrun(wait_answer(loop, client, "l-1"));
    testrun(send_text(client, reg));
    testrun(wait_answer(loop, client, "not authenticated"));
    testrun(0 == count_daemons(c));

    testrun(send_text(
        client, "{\"event\":\"login\",\"uuid\":\"l-2\",\"client\":\"d\","
                "\"parameter\":{\"user\":\"user3\",\"password\":\"user3\"}}"));
    testrun(wait_answer(loop, client, "l-2"));
    testrun(send_text(client, reg));
    testrun(wait_daemons(loop, c, 1));

    /* gone with its connection */
    close(client);
    testrun(wait_daemons(loop, c, 0));

    /* gone with its user: it got configurations as long as it was connected */
    client = ov_socket_create(cfg.socket, true, NULL);
    testrun(-1 != client);
    testrun(ov_socket_ensure_nonblocking(client));
    testrun(send_text(
        client, "{\"event\":\"login\",\"uuid\":\"l-3\",\"client\":\"d\","
                "\"parameter\":{\"user\":\"user3\",\"password\":\"user3\"}}"));
    testrun(wait_answer(loop, client, "l-3"));
    testrun(send_text(client, reg));
    testrun(wait_daemons(loop, c, 1));

    const char *get = "{\"event\":\"get_configuration\",\"uuid\":\"g-1\"}";
    testrun(send_text(client, get));
    testrun(wait_sent(loop, "g-1"));
    testrun(OV_ERROR_CODE_AUTH != ov_value_api_get_error_code(web_sent));

    // a change of somebody else
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "user2"));
    atomic_store(&c->db.changed, true);
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         atomic_load(&c->db.changed) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        loop->run(loop, 10000);
    testrun(!atomic_load(&c->db.changed));
    testrun(1 == count_daemons(c));

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "user3"));
    web_sent = ov_value_free(web_sent);
    testrun(send_text(client, get));
    testrun(wait_sent(loop, "g-1"));
    testrun(OV_ERROR_CODE_AUTH == ov_value_api_get_error_code(web_sent));
    web_sent = ov_value_free(web_sent);

    atomic_store(&c->db.changed, true);
    testrun(wait_daemons(loop, c, 0));
    close(client);

    ov_value *input = ov_value_json_decode(reg);
    testrun(input);

    /* logged in, deleted, and registered afterwards: refused as well */
    web_user = "user3";
    daemon_register(c, "register", 1, input);
    testrun(0 == count_daemons(c));
    web_user = "user1";
    daemon_register(c, "register", 1, input);
    testrun(1 == count_daemons(c));
    testrun(may_stay(c, 1));

    // what is for the control only is not sent
    ov_value *daemons = get_daemons(c);
    testrun(ov_value_pointer_get(daemons, "/0/name"));
    testrun(!ov_value_pointer_get(daemons, "/0/" KEY_CONNECTION));
    daemons = ov_value_free(daemons);

    // what the daemon tells about itself: listed, replaced by "info"
    ov_value *with_info = ov_value_json_decode(
        "{\"event\":\"register\",\"uuid\":\"r-i\",\"parameter\":"
        "{\"type\":\"vocs\",\"name\":\"d\",\"info\":{\"n\":1}}}");
    testrun(with_info);
    // a connection of its own: get_daemon finds it
    connection_id = 7;
    daemon_register(c, "register", 1, with_info);
    testrun(1 == count_daemons(c));
    daemons = get_daemons(c);
    testrun(1 == ov_value_get_int(ov_value_pointer_get(daemons, "/0/info/n")));
    daemons = ov_value_free(daemons);

    ov_value *info = ov_value_json_decode(
        "{\"event\":\"info\",\"uuid\":\"i-1\",\"parameter\":"
        "{\"info\":{\"n\":2}}}");
    testrun(info);
    daemon_info(c, "info", 1, info);
    daemons = get_daemons(c);
    testrun(2 == ov_value_get_int(ov_value_pointer_get(daemons, "/0/info/n")));
    testrun(!ov_value_pointer_get(daemons, "/0/" KEY_CONNECTION));
    daemons = ov_value_free(daemons);
    // still the same connection: the daemon stays
    testrun(may_stay(c, 1));
    testrun(1 == count_daemons(c));
    info = ov_value_free(info);

    // no object: the former one stays
    info = ov_value_json_decode(
        "{\"event\":\"info\",\"parameter\":{\"info\":[1]}}");
    daemon_info(c, "info", 1, info);
    daemon_info(c, "info", 1, NULL);
    daemon_info(NULL, "info", 1, info);
    daemons = get_daemons(c);
    testrun(2 == ov_value_get_int(ov_value_pointer_get(daemons, "/0/info/n")));
    daemons = ov_value_free(daemons);
    info = ov_value_free(info);

    // of a socket without daemon: dropped
    info = ov_value_json_decode(
        "{\"event\":\"info\",\"parameter\":{\"info\":{\"n\":3}}}");
    daemon_info(c, "info", 5, info);
    testrun(1 == count_daemons(c));
    info = ov_value_free(info);

    // info from a revoked daemon drops its registration (and closes its socket)
    web_user = "user2";
    testrun(!may_stay(c, 1));
    info = ov_value_json_decode(
        "{\"event\":\"info\",\"parameter\":{\"info\":{\"n\":4}}}");
    daemon_info(c, "info", 1, info);
    info = ov_value_free(info);
    testrun(0 == count_daemons(c));

    web_user = "user1";
    connection_id = 0;
    daemon_register(c, "register", 1, input);
    daemons = get_daemons(c);
    testrun(!ov_value_pointer_get(daemons, "/0/" KEY_INFO));
    daemons = ov_value_free(daemons);
    with_info = ov_value_free(with_info);

    web_user = "user2";
    testrun(!may_stay(c, 1));
    testrun(wait_daemons(loop, c, 1));
    ov_socket_json_drop(c->daemon.sockets, 1);

    /* a vocs stays as long as its user is one of vocs_users: being one of
     * daemon_users only is not enough (it gets the password hashes) */
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user4",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project"));
    snprintf(c->config.vocs_users[0], sizeof(c->config.vocs_users[0]),
             "user4");
    snprintf(c->config.daemon_users[1], sizeof(c->config.daemon_users[1]),
             "user4");
    web_user = "user4";
    connection_id = 7;
    ov_value *as_vocs = ov_value_json_decode(
        "{\"event\":\"register\",\"uuid\":\"r-v\",\"parameter\":"
        "{\"type\":\"vocs\",\"name\":\"v\"}}");
    testrun(as_vocs);
    daemon_register(c, "register", 1, as_vocs);
    testrun(1 == count_daemons(c));
    testrun(may_stay(c, 1));
    c->config.vocs_users[0][0] = 0;
    testrun(!may_stay(c, 1));
    // a mixer of the same user stays
    ov_socket_json_drop(c->daemon.sockets, 1);
    daemon_register(c, "register", 1, input);
    testrun(1 == count_daemons(c));
    testrun(may_stay(c, 1));
    ov_socket_json_drop(c->daemon.sockets, 1);
    as_vocs = ov_value_free(as_vocs);
    c->config.daemon_users[1][0] = 0;
    connection_id = 0;
    web_user = "user2";

    /* one of LDAP with the name of an admin (imported before the name was
     * reserved, its owner logs in with LDAP) is neither an admin of the
     * control nor a user of the daemons. The DB drops one injected while
     * the names are reserved: without them for the check. */
    web_user = "user1";
    testrun(is_control_admin(c, "user1"));
    testrun(is_daemon_user(c, 1, false));
    testrun(ov_vocs_db_set_ldap_reserved_users(db, NULL));
    testrun(set_user_ldap(db, "user1", true));
    testrun(!is_control_admin(c, "user1"));
    testrun(!is_daemon_user(c, 1, false));
    testrun(!is_daemon_user(c, 1, true));
    testrun(set_user_ldap(db, "user1", false));
    testrun(reserve_config_users(c));
    testrun(is_daemon_user(c, 1, false));

    // injected while reserved: dropped
    ov_value *before = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(before);
    testrun(!set_user_ldap(db, "user1", true));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user1"));
    testrun(!is_control_admin(c, "user1"));
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, before));
    testrun(is_control_admin(c, "user1"));
    web_user = "user2";

    /* without "admins" the admin of a domain is no admin of the control */
    testrun(is_control_admin(c, "user1"));
    testrun(!is_control_admin(c, "user2"));
    c->config.admins[0][0] = 0;
    c->config.admins_set = false;
    testrun(!is_control_admin(c, "user1"));
    snprintf(c->config.admins[0], sizeof(c->config.admins[0]), "user1");

    // non-loopback plain TCP control socket requires plaintext: true
    ov_core_config plain_remote = {
        .loop = loop,
        .io = io,
        .socket = {.host = "10.0.0.1", .port = 9999, .type = TCP},
    };
    testrun(!init_ssl(&plain_remote));
    plain_remote.plaintext = true;
    testrun(init_ssl(&plain_remote));

    /* any other user of the DB is none of a daemon, unless an admin */
    c->config.daemon_users[0][0] = 0;
    web_user = "user3";
    daemon_register(c, "register", 1, input);
    testrun(0 == count_daemons(c));
    web_user = "user1";
    daemon_register(c, "register", 1, input);
    testrun(1 == count_daemons(c));

    /* registered by a worker after the connection was closed */
    testrun(wait_daemons(loop, c, 0));

    /* freed with a daemon registered */
    daemon_register(c, "register", 1, input);
    testrun(1 == count_daemons(c));

    // socket 0 is a socket as any other: stored as well
    daemon_register(c, "register", 0, input);
    testrun(2 == count_daemons(c));
    input = ov_value_free(input);
    web_user = NULL;

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint64_t register_as(ov_core *c, const char *user, const char *type,
                            const char *name) {

    ov_value *input = ov_value_api_message_create("register", NULL, 0);
    ov_value *par = ov_value_api_set_parameter(input);
    if (!par || !ov_value_object_set(par, "type", ov_value_string(type)) ||
        !ov_value_object_set(par, "name", ov_value_string(name)))
        abort();

    web_sent = ov_value_free(web_sent);
    web_user = user;
    daemon_register(c, "register", 1, input);
    web_user = NULL;
    ov_value_free(input);

    if (!web_sent) abort();
    return ov_value_api_get_error_code(web_sent);
}

/* A user of daemon_identities registers as one of its entries only, and no
 * daemon with a type or name which is not to be logged */
int test_daemon_identities(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    ov_vocs_db *db = test_db_create();
    testrun(io && db);

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                          .daemon_users = {"user3", "user2"},
                          .vocs_users = {"user3"},
                          .socket = free_socket()};

    // a config with an entry which was not usable
    cfg.daemon_identities_invalid = true;
    testrun(NULL == ov_core_create(cfg));
    cfg.daemon_identities_invalid = false;

    // a type without its end
    memset(cfg.daemon_identities[5].type, 't',
           sizeof(cfg.daemon_identities[5].type));
    testrun(NULL == ov_core_create(cfg));
    memset(cfg.daemon_identities[5].type, 0,
           sizeof(cfg.daemon_identities[5].type));

    ov_core *c = ov_core_create(cfg);
    testrun(c);

    // nobody is bound: any type and name
    testrun(0 == register_as(c, "user3", "mixer", "m1"));
    testrun(0 == register_as(c, "user3", "vocs", "v1"));
    testrun(0 == register_as(c, "user2", "vad", "v1"));
    testrun(OV_ERROR_CODE_AUTH == register_as(c, "user2", "vocs", "v1"));

    snprintf(c->config.daemon_identities[0].user, 256, "%s", "user3");
    snprintf(c->config.daemon_identities[0].type, OV_CORE_DAEMON_TYPE_SIZE,
             "%s", "mixer");
    snprintf(c->config.daemon_identities[0].name, OV_CORE_DAEMON_NAME_SIZE,
             "%s", "m1");
    snprintf(c->config.daemon_identities[2].user, 256, "%s", "user3");
    snprintf(c->config.daemon_identities[2].type, OV_CORE_DAEMON_TYPE_SIZE,
             "%s", "vad");
    snprintf(c->config.daemon_identities[3].user, 256, "%s", "user3");
    snprintf(c->config.daemon_identities[3].name, OV_CORE_DAEMON_NAME_SIZE,
             "%s", "any");

    // the mixer m1, a vad of any name, any type with the name "any"
    testrun(0 == register_as(c, "user3", "mixer", "m1"));
    testrun(OV_ERROR_CODE_AUTH == register_as(c, "user3", "mixer", "m2"));
    testrun(OV_ERROR_CODE_AUTH == register_as(c, "user3", "mixer", "m"));
    testrun(OV_ERROR_CODE_AUTH == register_as(c, "user3", "ice_proxy", "m1"));
    testrun(0 == register_as(c, "user3", "vad", "m2"));
    testrun(0 == register_as(c, "user3", "ice_proxy", "any"));

    // no vocs any more, even as one of vocs_users
    testrun(OV_ERROR_CODE_AUTH == register_as(c, "user3", "vocs", "v1"));
    testrun(0 == register_as(c, "user3", "vocs", "any"));

    // the ones without entry are not bound: another user, an admin
    testrun(0 == register_as(c, "user2", "mixer", "m2"));
    testrun(0 == register_as(c, "user1", "vocs", "v1"));

    // an entry does not make a user one of a daemon
    snprintf(c->config.daemon_identities[4].user, 256, "%s", "user4");
    snprintf(c->config.daemon_identities[5].user, 256, "%s", "user2");
    snprintf(c->config.daemon_identities[5].type, OV_CORE_DAEMON_TYPE_SIZE,
             "%s", "vocs");
    testrun(OV_ERROR_CODE_AUTH == register_as(c, "user4", "mixer", "m1"));
    testrun(OV_ERROR_CODE_AUTH == register_as(c, "user2", "vocs", "v1"));

    // type and name: printable ASCII without spaces, which fits
    const char *bad[] = {"", "a b", " a", "a\nb", "a\tb", "a\x7f", "\xc3\xa4"};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
                register_as(c, "user1", "mixer", bad[i]));
        testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
                register_as(c, "user1", bad[i], "m1"));
    }

    testrun(0 == register_as(c, "user1", "ice_proxy", "host-1.example:5_a~!"));

    char name[OV_CORE_DAEMON_NAME_SIZE + 1] = {0};
    memset(name, 'n', OV_CORE_DAEMON_NAME_SIZE);
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            register_as(c, "user1", "mixer", name));
    name[OV_CORE_DAEMON_NAME_SIZE - 1] = 0;
    testrun(0 == register_as(c, "user1", "mixer", name));

    char type[OV_CORE_DAEMON_TYPE_SIZE + 1] = {0};
    memset(type, 't', OV_CORE_DAEMON_TYPE_SIZE);
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            register_as(c, "user1", type, "m1"));
    type[OV_CORE_DAEMON_TYPE_SIZE - 1] = 0;
    testrun(0 == register_as(c, "user1", type, "m1"));

    ov_socket_json_drop(c->daemon.sockets, 1);
    web_sent = ov_value_free(web_sent);

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define CERT(name) OV_TEST_CERT_DIR "/" name

typedef struct {
    ov_io *io;
    int socket;
    bool closed;
    const char *first; // message once connected, NULL: the login
} tls_daemon;

static void daemon_connected(void *userdata, int socket) {

    tls_daemon *daemon = userdata;
    daemon->socket = socket;

    const char *login = daemon->first ? daemon->first :
        "{\"event\":\"login\",\"uuid\":\"l\",\"parameter\":"
        "{\"user\":\"user3\",\"password\":\"user3\"}}";
    ov_io_send(daemon->io, socket,
               (ov_memory_pointer){.start = (const uint8_t *)login,
                                   .length = strlen(login)});
}

static bool daemon_io(void *userdata, int socket, const char *domain,
                      const ov_memory_pointer data) {

    (void)domain;
    (void)data;

    // the answer to the login
    tls_daemon *daemon = userdata;
    const char *reg = "{\"event\":\"register\",\"uuid\":\"r\",\"parameter\":"
                      "{\"type\":\"vocs\",\"name\":\"host1\"}}";
    return ov_io_send(daemon->io, socket,
                      (ov_memory_pointer){.start = (const uint8_t *)reg,
                                          .length = strlen(reg)});
}

static void daemon_close(void *userdata, int socket) {

    (void)socket;
    tls_daemon *daemon = userdata;
    daemon->closed = true;
}

/* A daemon with the certificate name (none if NULL) */
static void daemon_connect(tls_daemon *daemon, ov_io *io,
                           ov_socket_configuration socket, const char *name) {

    *daemon = (tls_daemon){.io = io, .socket = -1};

    ov_io_socket_config config = {.socket = socket,
                                  .callbacks.userdata = daemon,
                                  .callbacks.connected = daemon_connected,
                                  .callbacks.io = daemon_io,
                                  .callbacks.close = daemon_close};
    strcpy(config.ssl.domain, "localhost");
    strcpy(config.ssl.ca.file, CERT("openvocs.test.crt"));
    if (name) {
        snprintf(config.ssl.certificate.cert, PATH_MAX, CERT("%s.crt"), name);
        snprintf(config.ssl.certificate.key, PATH_MAX, CERT("%s.key"), name);
    }

    ov_io_open_connection(io, config);
}

static bool fake_socket_daemon(ov_core *c, int socket, const char *name);
static uint64_t daemon_change(ov_core *c, const char *user, int socket,
                              const char *changes);

int test_daemon_certificate(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);

    ov_value *val = ov_value_json_decode(
        "{\"control\":{\"domain\":\"localhost\",\"certificate\":{"
        "\"certificate\":\"" CERT("openvocs.test.crt") "\","
        "\"key\":\"" CERT("openvocs.test.key") "\","
        "\"ca\":{\"file\":\"" CERT("two.crt") "\","
        "\"client_ca\":\"" CERT("one.crt") "\"}}}}");
    testrun(val);
    ov_core_config cfg = ov_core_config_from_value(val);
    val = ov_value_free(val);

    testrun(0 == strcmp("localhost", cfg.ssl.domain));
    testrun(0 == strcmp(CERT("openvocs.test.crt"), cfg.ssl.certificate.cert));
    testrun(0 == strcmp(CERT("openvocs.test.key"), cfg.ssl.certificate.key));
    testrun(0 == strcmp(CERT("one.crt"), cfg.ssl.ca.client_ca));

    cfg.loop = loop;
    cfg.io = io;
    cfg.db = db;
    snprintf(cfg.admins[0], sizeof(cfg.admins[0]), "user1");
    cfg.socket = free_socket();
    snprintf(cfg.daemon_users[0], sizeof(cfg.daemon_users[0]), "%s", "user3");
    snprintf(cfg.vocs_users[0], sizeof(cfg.vocs_users[0]), "%s", "user3");

    // certificates which would not be used
    testrun(TCP == cfg.socket.type);
    testrun(NULL == ov_core_create(cfg));

    cfg.socket.type = TLS;

    // TLS without one of them
    ov_core_config bad = cfg;
    bad.ssl.certificate.cert[0] = 0;
    testrun(NULL == ov_core_create(bad));
    bad = cfg;
    bad.ssl.certificate.key[0] = 0;
    testrun(NULL == ov_core_create(bad));
    bad = cfg;
    bad.ssl.ca.client_ca[0] = 0;
    testrun(NULL == ov_core_create(bad));
    bad = cfg;
    strcpy(bad.ssl.ca.client_ca, "/nonexistent");
    testrun(NULL == ov_core_create(bad));

    ov_core *c = ov_core_create(cfg);
    testrun(c);

    /* Without certificate, and with one of some other CA (the one of
     * ca.file): closed, with the right password */
    const char *refused[] = {NULL, "two"};
    tls_daemon daemon = {0};

    for (size_t i = 0; i < 2; i++) {
        daemon_connect(&daemon, io, cfg.socket, refused[i]);
        for (uint64_t start_ = ov_time_get_current_time_usecs();
             !daemon.closed &&
             (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
            ov_event_loop_run(loop, 10000);
        testrun(daemon.closed);
        testrun(0 == count_daemons(c));
        ov_io_close_userdata(io, &daemon);
    }

    daemon_connect(&daemon, io, cfg.socket, "one");
    testrun(wait_daemons(loop, c, 1));
    testrun(!daemon.closed);

    /* changes of the DB by a registered vocs need no user rights under mTLS,
     * but its user must still be one of vocs_users (it may have been deleted
     * or have lost the right since the register). An unregistered daemon or
     * non-vocs daemon is refused */
    const char *change = "[{'path':['localhost','loops'],"
                         "'value':{'tls':{'id':'tls'}}}]";
    testrun(fake_socket_daemon(c, 101, "one"));
    testrun(OV_ERROR_CODE_AUTH == daemon_change(c, NULL, 101, change));
    testrun(!ov_vocs_db_check_id_exists(db, "tls"));
    testrun(OV_ERROR_CODE_AUTH == daemon_change(c, "user4", 101, change));
    testrun(!ov_vocs_db_check_id_exists(db, "tls"));
    testrun(0 == daemon_change(c, "user3", 101, change));
    testrun(ov_vocs_db_check_id_exists(db, "tls"));
    testrun(OV_ERROR_CODE_AUTH ==
            daemon_change(c, "user3", 102, change)); // not registered

    /* What a vocs changes without the rights of its user: users, roles and
     * loops, but neither the admins, nor the users who log in at the control
     * with rights of their own (user1 is the admin of the domain, user2 of
     * the project, user3 the one of the vocs) */
#define PROJECT "'localhost','projects','project'"

    testrun(0 == daemon_change(c, "user3", 101,
                               "[{'path':[" PROJECT ",'users','user5'],"
                               "'value':{'id':'user5','password':{'h':1}}}]"));
    testrun(ov_vocs_db_check_id_exists(db, "user5"));
    testrun(0 == daemon_change(c, "user3", 101,
                               "[{'path':[" PROJECT ",'users','user5',"
                               "'password'],'value':{'h':2}}]"));
    testrun(0 == daemon_change(c, "user3", 101,
                               "[{'path':[" PROJECT ",'roles','r'],"
                               "'value':{'id':'r','users':{'user5':null}}}]"));
    testrun(ov_vocs_db_check_id_exists(db, "r"));

    ov_value *before = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(before);

    const char *kept[] = {
        // the password of an admin, of the user of the vocs
        "[{'path':[" PROJECT ",'users','user1','password'],'value':{'h':1}}]",
        "[{'path':[" PROJECT ",'users','user2','password'],'value':{'h':1}}]",
        "[{'path':[" PROJECT ",'users','user3','password'],'value':{'h':1}}]",
        "[{'path':[" PROJECT ",'users','user3','name'],'value':'other'}]",
        // deleted, alone or with whatever they are within
        "[{'path':[" PROJECT ",'users','user1']}]",
        "[{'path':[" PROJECT ",'users','user3']}]",
        "[{'path':[" PROJECT ",'users']}]",
        "[{'path':[" PROJECT "]}]",
        "[{'path':['localhost']}]",
        // a new admin of the domain, of the project
        "[{'path':['localhost','roles','admin','users','user5'],"
        "'value':null}]",
        "[{'path':[" PROJECT ",'roles','admin','users','user5'],"
        "'value':null}]",
        "[{'path':[" PROJECT ",'roles','admin'],"
        "'value':{'id':'admin','users':{'user5':null}}}]",
        // no admin any more
        "[{'path':['localhost','roles','admin','users','user1']}]",
        "[{'path':['localhost','roles']}]",
        "[{'path':[" PROJECT ",'roles','admin']}]",
        // a domain, or project, with an admin of its own
        "[{'path':['other'],'value':{'id':'other','roles':{'admin':"
        "{'id':'admin','users':{'user5':null}}}}}]",
        "[{'path':['localhost','projects','p2'],'value':{'id':'p2','roles':"
        "{'admin':{'id':'admin','users':{'user5':null}}}}}]",
        // one of them among changes which are allowed
        "[{'path':['localhost','loops','l2'],'value':{'id':'l2'}},"
        "{'path':[" PROJECT ",'users','user1','password'],'value':{'h':1}}]"};

    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++) {

        testrun(OV_ERROR_CODE_AUTH == daemon_change(c, "user3", 101, kept[i]));

        ov_value *after = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
        testrun(ov_value_equals(before, after));
        ov_value_free(after);
    }

    // a user of the config who is not there yet: not created by a vocs
    const char *created = "[{'path':[" PROJECT ",'users','user6'],"
                          "'value':{'id':'user6','password':{'h':1}}}]";

    char (*lists[])[256] = {c->config.admins, c->config.daemon_users,
                            c->config.vocs_users};

    for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); i++) {
        snprintf(lists[i][1], sizeof(lists[i][1]), "%s", "user6");
        testrun(OV_ERROR_CODE_AUTH ==
                daemon_change(c, "user3", 101, created));
        testrun(!ov_vocs_db_check_id_exists(db, "user6"));
        lists[i][1][0] = 0;
    }

    testrun(0 == daemon_change(c, "user3", 101, created));
    testrun(ov_vocs_db_check_id_exists(db, "user6"));

    // any other user is removed, a domain without admin created
    testrun(0 == daemon_change(c, "user3", 101,
                               "[{'path':[" PROJECT ",'users','user5']},"
                               "{'path':['other'],'value':{'id':'other'}}]"));
    testrun(!ov_vocs_db_check_id_exists(db, "user5"));
    testrun(ov_vocs_db_check_id_exists(db, "other"));

    // a copy of the DB which cannot be made: to be sent again
    fail_eject = true;
    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            daemon_change(c, "user3", 101, change));
    fail_eject = false;

    before = ov_value_free(before);
#undef PROJECT

    // but not of a mixer
    ov_value *mixer = ov_value_json_decode(
        "{\"type\":\"mixer\",\"name\":\"one\"}");
    ov_value_object_set(mixer, KEY_CONNECTION, ov_value_int(7));
    testrun(ov_socket_json_set(c->daemon.sockets, 103, &mixer));
    testrun(OV_ERROR_CODE_AUTH == daemon_change(c, "user1", 103, change));
    for (int i = 101; i < 104; i++) ov_socket_json_drop(c->daemon.sockets, i);
    connection_id = 0;
    web_sent = ov_value_free(web_sent);

    // an unregistered TLS connection (even with a valid client cert) cannot
    // push db_changed before registering as vocs
    ov_io_close_userdata(io, &daemon);
    testrun(wait_daemons(loop, c, 0));
    daemon_connect(&daemon, io, cfg.socket, "one");
    daemon.first = "{\"event\":\"db_changed\",\"uuid\":\"t\",\"parameter\":{"
                   "\"changes\":[{\"path\":[\"localhost\",\"name\"],"
                   "\"value\":\"by certificate\"}]}}";
    testrun(wait_sent(loop, "t"));
    testrun(OV_ERROR_CODE_AUTH == ov_value_api_get_error_code(web_sent));
    testrun(0 == count_daemons(c));
    web_sent = ov_value_free(web_sent);

    ov_io_close_userdata(io, &daemon);
    testrun(wait_daemons(loop, c, 0));

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool fake_socket_daemon(ov_core *c, int socket, const char *name) {

    char buffer[200] = {0};
    snprintf(buffer, sizeof(buffer),
             "{\"type\":\"vocs\",\"name\":\"%s\"}", name);

    // the registration is the one of this connection
    connection_id = 7;

    ov_value *data = ov_value_json_decode(buffer);
    ov_value_object_set(data, KEY_CONNECTION, ov_value_int(7));
    if (ov_socket_json_set(c->daemon.sockets, socket, &data)) return true;

    ov_value_free(data);
    return false;
}

/* Each daemon gets the config stored for its type and name */
int test_daemon_get_configuration(void) {

    char dir[] = "/tmp/ov_core_test_XXXXXX";
    testrun(mkdtemp(dir));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_core_config cfg = {.loop = loop, .io = io, .socket = free_socket(),
                             .daemon_users = {"user1"},
                             .vocs_users = {"user1"}};
    snprintf(cfg.path, sizeof(cfg.path), "%s", dir);

    ov_core *c = ov_core_create(cfg);
    testrun(c);

    ov_value *val = ov_value_json_decode("{\"frontend\":{\"a\":1}}");
    testrun(ov_core_config_store_set(c->config_store, "vocs", "host1", val));
    val = ov_value_free(val);

    // kept within the directory of the control
    testrun(NULL == ov_core_free(c));
    cfg.socket = free_socket();
    c = ov_core_create(cfg);
    testrun(c);

    testrun(fake_socket_daemon(c, 1, "host1"));
    testrun(fake_socket_daemon(c, 2, "host2"));

    ov_value *input = ov_value_json_decode(
        "{\"event\":\"get_configuration\",\"uuid\":\"g\"}");

    // (web_sent is set instead of sending)
    web_user = "user1";

    daemon_get_configuration(c, "get_configuration", 1, input);
    testrun(0 == ov_value_api_get_error_code(web_sent));
    testrun(ov_value_pointer_get(web_sent, "/response/frontend/a"));

    // nothing stored
    daemon_get_configuration(c, "get_configuration", 2, input);
    testrun(0 == ov_value_api_get_error_code(web_sent));
    testrun(ov_value_is_object(ov_value_pointer_get(web_sent, "/response")));
    testrun(!ov_value_pointer_get(web_sent, "/response/frontend"));

    // not registered
    daemon_get_configuration(c, "get_configuration", 3, input);
    testrun(0 != ov_value_api_get_error_code(web_sent));

    web_user = NULL;
    web_sent = ov_value_free(web_sent);
    input = ov_value_free(input);

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Users, roles and loops are for a vocs which may register only */
int test_daemon_update_configuration(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                             .daemon_users = {"user4"},
                             .socket = free_socket()};
    ov_core *c = ov_core_create(cfg);
    testrun(c);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user4",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));

    const struct {
        const char *user;
        const char *type;
        int updates;
    } cases[] = {{"user1", "mixer", 0},
                 {"user1", "ice_proxy", 0},
                 {"user3", "vocs", 0}, // no admin
                 {NULL, "vocs", 0},    // not logged in
                 {"user4", "mixer", 0},
                 {"user4", "vocs", 0}, // one of daemon_users only
                 {"user2", "vocs", 0}, // admin of the project only
                 {"user1", "vocs", 1}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        ov_value *input = ov_value_json_decode(
            "{\"event\":\"register\",\"uuid\":\"r\",\"parameter\":"
            "{\"name\":\"host1\"}}");
        testrun(ov_value_object_set(
            ov_value_object_get(input, "parameter"), "type",
            ov_value_string(cases[i].type)));

        update_count = 0;
        web_user = cases[i].user;
        daemon_register(c, "register", 1, input);
        input = ov_value_free(input);

        // not by the worker: it would be queued, and overtaken by a newer one
        testrun(0 == update_count);
        send_changes(c);
        testrun(cases[i].updates == update_count);
        send_changes(c);
        testrun(cases[i].updates == update_count);
    }

    /* With users for the vocs: the others of daemon_users, e.g. the one of a
     * mixer, may be anything but a vocs */
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user5",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));

    const struct {
        const char *user;
        const char *type;
        bool listed;
        bool ok;
    } vocs[] = {{"user4", "vocs", true, false},  {"user4", "mixer", true, true},
                {"user5", "vocs", true, true},   {"user5", "mixer", true, true},
                {"user1", "vocs", true, true},   {"user3", "vocs", true, false},
                {"user4", "vocs", false, false}, {"user5", "vocs", false, false},
                {"user1", "vocs", false, true}};

    c->config.vocs_users_set = true;

    for (size_t i = 0; i < sizeof(vocs) / sizeof(vocs[0]); i++) {

        char json[200] = {0};
        snprintf(json, sizeof(json),
                 "{\"event\":\"register\",\"uuid\":\"r\",\"parameter\":"
                 "{\"name\":\"host1\",\"type\":\"%s\"}}", vocs[i].type);
        ov_value *input = ov_value_json_decode(json);
        testrun(input);

        snprintf(c->config.vocs_users[0], sizeof(c->config.vocs_users[0]), "%s",
                 vocs[i].listed ? "user5" : "");

        web_user = vocs[i].user;
        daemon_register(c, "register", 1, input);
        input = ov_value_free(input);
        testrun((vocs[i].ok ? 0 : OV_ERROR_CODE_AUTH) ==
                ov_value_api_get_error_code(web_sent));

        // whoever is a vocs already, and whose right is gone
        update_count = 0;
        send_auth(c, &(int){1}, 1);
        testrun((vocs[i].ok && (0 == strcmp("vocs", vocs[i].type))) ||
                        (0 == strcmp("user5", vocs[i].user) && vocs[i].ok)
                    ? (1 == update_count)
                    : (0 == update_count));
    }

    c->config.vocs_users_set = false;
    c->config.vocs_users[0][0] = 0;
    web_user = "user1";

    // a change meanwhile: once, with the change
    ov_value *again = ov_value_json_decode(
        "{\"event\":\"register\",\"uuid\":\"r\",\"parameter\":"
        "{\"name\":\"host1\",\"type\":\"vocs\"}}");
    update_count = 0;
    daemon_register(c, "register", 1, again);
    atomic_store(&c->db.changed, true);
    send_changes(c);
    testrun(1 == update_count);
    testrun(!c->db.waiting);

    // freed while one waits
    daemon_register(c, "register", 1, again);
    testrun(1 == ov_value_array_count(c->db.waiting));
    again = ov_value_free(again);

    // all of it, as it is in the DB
    ov_value *auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(auth);
    testrun(ov_value_equals(auth, ov_value_pointer_get(update,
                                                       "/parameter/auth")));
    testrun(1 == ov_value_object_count(ov_value_object_get(update,
                                                           "parameter")));
    auth = ov_value_free(auth);

    /* More than a vocs takes: not sent, nor tried again each second. It would
     * close the connection, register, and be sent it once more */
    const size_t max = update_max;
    char *json = ov_value_json_encode(update);
    testrun(json);
    update_max = strlen(json);
    free(json);
    update_count = 0;
    testrun(send_auth(c, &(int){1}, 1));
    testrun(1 == update_count);
    update_max--;
    testrun(send_auth(c, &(int){1}, 1));
    testrun(1 == update_count);
    update_max = max;

    /* Of other versions: fields which are not known are ignored, none is
     * refused for its version */
    const char *versions[] = {"1.0", "1.7", "2.0", "x"};
    for (size_t i = 0; i < 4; i++) {
        char text[300] = {0};
        snprintf(text, sizeof(text),
                 "{\"event\":\"register\",\"uuid\":\"r\",\"later\":[1],"
                 "\"parameter\":{\"name\":\"host1\",\"type\":\"vocs\","
                 "\"protocol_version\":\"%s\",\"later\":{\"x\":1}}}",
                 versions[i]);
        ov_value *input = ov_value_json_decode(text);
        testrun(input);
        web_sent = ov_value_free(web_sent);
        daemon_register(c, "register", 1, input);
        testrun(web_sent);
        testrun(0 == ov_value_api_get_error_code(web_sent));
        input = ov_value_free(input);
    }

    web_user = NULL;
    web_sent = ov_value_free(web_sent);
    update = ov_value_free(update);

    testrun(NULL == ov_core_free(c));

    // without DB
    cfg.db = NULL;
    cfg.socket = free_socket();
    c = ov_core_create(cfg);
    testrun(c);
    update_count = 0;
    send_auth(c, &(int){1}, 1);
    testrun(0 == update_count);

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An event of the DB, ' instead of " */
static uint64_t db_event(ov_core *c, const char *user, const char *name,
                         const char *parameter) {

    char buffer[500] = {0};
    snprintf(buffer, sizeof(buffer),
             "{'event':'%s','uuid':'d','parameter':%s}", name, parameter);
    for (char *ptr = buffer; *ptr; ptr++)
        if ('\'' == *ptr) *ptr = '"';

    ov_value *input = ov_value_json_decode(buffer);
    if (!input) abort();

    web_user = user;
    web_db_event(c, name, 7, input);
    web_user = NULL;
    ov_value_free(input);

    if (!web_sent || !ov_value_api_get_response(web_sent)) abort();
    return ov_value_api_get_error_code(web_sent);
}

/* Changes by web clients are saved, and sent to each vocs */
int test_web_db_events(void) {

    char dir[] = "/tmp/ov_core_test_XXXXXX";
    testrun(mkdtemp(dir));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);

    ov_vocs_db_persistance_config store = {.loop = loop, .db = db};
    snprintf(store.path, sizeof(store.path), "%s", dir);
    ov_vocs_db_persistance *persistance = ov_vocs_db_persistance_create(store);
    testrun(persistance);

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                             .persistance = persistance,
                             .socket = free_socket()};
    snprintf(cfg.path, sizeof(cfg.path), "%s", dir);
    ov_core *c = ov_core_create(cfg);
    testrun(c);

    testrun(fake_socket_daemon(c, 1, "host1"));
    testrun(fake_socket_daemon(c, 2, "host2"));

    const char *loop1 = "{'type':'loop','id':'loop1','scope':"
                        "{'type':'project','id':'project'}}";

    // the rights are the ones of the user
    update_count = 0;
    testrun(OV_ERROR_CODE_AUTH == db_event(c, NULL, "db_create", loop1));
    testrun(OV_ERROR_CODE_AUTH == db_event(c, "user3", "db_create", loop1));
    testrun(OV_ERROR_CODE_AUTH == db_event(c, "user2", "db_delete",
                                           "{'type':'project','id':'project'}"));
    testrun(0 < db_event(c, "user1", "db_create", "{}"));

    // nothing changed by reading
    testrun(0 == db_event(c, "user2", "db_get",
                          "{'type':'project','id':'project'}"));
    testrun(ov_value_pointer_get(web_sent, "/response/data/users/user3"));
    testrun(0 == db_event(c, "user2", "db_verify",
                          "{'type':'project','id':'project','data':{}}"));
    testrun(!atomic_load(&c->db.changed));

    // several changes are one update for each vocs (which is an admin)
    testrun(0 == db_event(c, "user2", "db_create", loop1));
    testrun(0 == db_event(c, "user2", "db_update_key",
                          "{'type':'loop','id':'loop1','key':'name',"
                          "'data':'a loop'}"));
    testrun(0 == db_event(c, "user2", "db_update_password",
                          "{'user':'user3','password':'changed password'}"));
    testrun(!ov_value_pointer_get(web_sent, "/request/parameter/password"));
    testrun(0 == update_count);

    web_user = "user1";
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (2 > update_count) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(loop, 10000);
    testrun(2 == update_count);

    const char *path =
        "/parameter/auth/localhost/projects/project/loops/loop1/name";
    testrun(0 == ov_string_compare("a loop", ov_value_get_string(
                                       ov_value_pointer_get(update, path))));

    // once only
    for (size_t i = 0; i < 60; i++) ov_event_loop_run(loop, 10000);
    testrun(2 == update_count);
    web_user = NULL;

    // deleting another user does not close the caller's own connection
    web_logout_count = 0;
    web_close_count = 0;
    testrun(0 == db_event(c, "user1", "db_create",
                          "{'type':'user','id':'temp_admin','scope':"
                          "{'type':'project','id':'project'}}"));
    testrun(ov_vocs_db_add_domain_admin(db, "localhost", "temp_admin"));
    testrun(0 == db_event(c, "user1", "db_create",
                          "{'type':'user','id':'temp_user','scope':"
                          "{'type':'project','id':'project'}}"));
    testrun(0 == db_event(c, "temp_admin", "db_delete",
                          "{'type':'user','id':'temp_user'}"));
    testrun(0 == web_logout_count);
    testrun(0 == web_close_count);

    // deleting own user logs out and closes the caller's connection after reply
    testrun(0 == db_event(c, "temp_admin", "db_delete",
                          "{'type':'user','id':'temp_admin'}"));
    testrun(1 == web_logout_count);
    testrun(1 == web_close_count);

    // deleting users via db_update / db_update_key / db_delete_key / project
    // db_delete drops their active sessions too
    testrun(0 == db_event(c, "user1", "db_create",
                          "{'type':'project','id':'pdrop','scope':"
                          "{'type':'domain','id':'localhost'}}"));
    testrun(0 == db_event(c, "user1", "db_create",
                          "{'type':'user','id':'du1','scope':"
                          "{'type':'project','id':'pdrop'}}"));
    testrun(0 == db_event(c, "user1", "db_create",
                          "{'type':'user','id':'du2','scope':"
                          "{'type':'project','id':'pdrop'}}"));
    testrun(0 == db_event(c, "user1", "db_create",
                          "{'type':'user','id':'du3','scope':"
                          "{'type':'project','id':'pdrop'}}"));
    testrun(0 == db_event(c, "user1", "db_create",
                          "{'type':'user','id':'du4','scope':"
                          "{'type':'project','id':'pdrop'}}"));
    testrun(ov_vocs_db_add_domain_admin(db, "localhost", "du4"));

    // 1. db_update removing du1 drops du1 (not du2/du3/du4)
    dropped_users = ov_value_object();
    web_logout_count = 0;
    web_close_count = 0;
    testrun(0 == db_event(c, "user1", "db_update",
                          "{'type':'project','id':'pdrop','data':{'users':{"
                          "'du2':{'id':'du2'},'du3':{'id':'du3'},"
                          "'du4':{'id':'du4'}}}}"));
    testrun(ov_value_object_get(dropped_users, "du1"));
    testrun(!ov_value_object_get(dropped_users, "du2"));
    testrun(0 == web_logout_count);
    testrun(0 == web_close_count);
    dropped_users = ov_value_free(dropped_users);

    // 2. db_update_key removing du2 drops du2
    dropped_users = ov_value_object();
    testrun(0 == db_event(c, "user1", "db_update_key",
                          "{'type':'project','id':'pdrop','key':'users',"
                          "'data':{'du3':{'id':'du3'},'du4':{'id':'du4'}}}"));
    testrun(ov_value_object_get(dropped_users, "du2"));
    testrun(!ov_value_object_get(dropped_users, "du3"));
    dropped_users = ov_value_free(dropped_users);

    // 3. self-delete via db_update drops caller and closes their connection
    dropped_users = ov_value_object();
    web_logout_count = 0;
    web_close_count = 0;
    testrun(0 == db_event(c, "du4", "db_update",
                          "{'type':'project','id':'pdrop','data':{'users':{"
                          "'du3':{'id':'du3'}}}}"));
    testrun(ov_value_object_get(dropped_users, "du4"));
    testrun(!ov_value_object_get(dropped_users, "du3"));
    testrun(1 == web_logout_count);
    testrun(1 == web_close_count);
    dropped_users = ov_value_free(dropped_users);

    // 4. db_delete_key deleting project users drops du3
    dropped_users = ov_value_object();
    testrun(0 == db_event(c, "user1", "db_delete_key",
                          "{'type':'project','id':'pdrop','key':'users'}"));
    testrun(ov_value_object_get(dropped_users, "du3"));
    dropped_users = ov_value_free(dropped_users);

    // 5. db_delete of a project drops all users inside it
    testrun(0 == db_event(c, "user1", "db_create",
                          "{'type':'user','id':'du5','scope':"
                          "{'type':'project','id':'pdrop'}}"));
    dropped_users = ov_value_object();
    testrun(0 == db_event(c, "user1", "db_delete",
                          "{'type':'project','id':'pdrop'}"));
    testrun(ov_value_object_get(dropped_users, "du5"));
    dropped_users = ov_value_free(dropped_users);

    // 6. own password change drops other sessions without closing current socket
    dropped_users = ov_value_object();
    web_logout_count = 0;
    web_close_count = 0;
    testrun(0 == db_event(c, "user3", "db_update_password",
                          "{'user':'user3','current_password':'changed password',"
                          "'password':'changed password 2'}"));
    testrun(ov_value_object_get(dropped_users, "user3"));
    testrun(0 == web_logout_count);
    testrun(0 == web_close_count);
    dropped_users = ov_value_free(dropped_users);
    // restore password for the persistence assertion below
    testrun(0 == db_event(c, "user2", "db_update_password",
                          "{'user':'user3','password':'changed password'}"));

    // saved, the loop created as well
    ov_vocs_db *copy = ov_vocs_db_create((ov_vocs_db_config){
        .password.params = {.workfactor = 1024, .blocksize = 8, .parallel = 1}});
    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    store.db = copy;
    persistance = ov_vocs_db_persistance_create(store);
    testrun(persistance);
    testrun(OV_VOCS_DB_LOAD_OK == ov_vocs_db_persistance_load(persistance));
    testrun(ov_vocs_db_check_id_exists(copy, "loop1"));
    testrun(ov_vocs_db_authenticate(copy, "user3", "changed password"));

    web_sent = ov_value_free(web_sent);
    update = ov_value_free(update);
    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    testrun(NULL == ov_vocs_db_free(copy));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static time_t local(int day, int hour, int minute, int second) {

    struct tm tm = {.tm_year = 126, .tm_mon = 0, .tm_mday = day,
                    .tm_hour = hour, .tm_min = minute, .tm_sec = second,
                    .tm_isdst = -1};
    return mktime(&tm);
}

int test_ldap_import(void) {

    testrun(local(5, 3, 0, 0) == next_time("03:00:00", local(5, 2, 59, 59)));
    testrun(local(6, 3, 0, 0) == next_time("03:00:00", local(5, 3, 0, 0)));
    testrun(local(6, 0, 0, 0) == next_time("00:00:00", local(5, 23, 59, 59)));
    // (January has 31 days)
    testrun(local(32, 3, 0, 0) == next_time("03:00:00", local(31, 4, 0, 0)));

    const char *wrong[] = {"",         "3",        "24:00:00", "03:60:00",
                           "03:00:60", "-1:00:00", "03:00",    "03:00:00 "};
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++)
        testrun(0 == next_time(wrong[i], local(5, 0, 0, 0)));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    ov_vocs_db *db = test_db_create();
    testrun(io && db);

    ov_vocs_db_persistance *persistance = ov_vocs_db_persistance_create(
        (ov_vocs_db_persistance_config){.loop = loop, .db = db});
    testrun(persistance);

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                             .persistance = persistance,
                             .socket = free_socket(), .ldap.enabled = true};
    ov_ldap_config *ldap = &cfg.ldap.config;
    snprintf(ldap->time, sizeof(ldap->time), "03:00:00");
    snprintf(ldap->host, sizeof(ldap->host), "127.0.0.1:1");
    snprintf(ldap->domain, sizeof(ldap->domain), "localhost");
    snprintf(ldap->user_dn_tree, sizeof(ldap->user_dn_tree), "ou=people");
    snprintf(ldap->user, sizeof(ldap->user), "cn=import");
    snprintf(ldap->pass, sizeof(ldap->pass), "secret");
    ov_core *c = ov_core_create(cfg);
    testrun(c);

    time_t next = c->db.next_import;
    testrun(next > time(NULL));

    import_if_due(c, next - 1);
    testrun(next == c->db.next_import);

    // due: the next one is a day later, and the result is awaited
    import_if_due(c, next);
    testrun(next < c->db.next_import);
    testrun(!atomic_load(&c->db.changed));

    // no server there: told to the control, the users are kept
    update_count = 0;
    c->config.loop->timer.unset(loop, c->db.timer, NULL);
    c->db.timer = OV_TIMER_INVALID;
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         !atomic_load(&c->db.changed) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(loop, 10000);
    testrun(atomic_load(&c->db.changed));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user3"));

    // passwords are the ones of LDAP, and another domain is not imported
    testrun(OV_ERROR_CODE_AUTH_LDAP_USED ==
            db_event(c, "user1", "db_update_password",
                     "{'user':'user3','password':'changed'}"));
    testrun(OV_ERROR_CODE_AUTH ==
            db_event(c, "user3", "db_ldap_import", "{'domain':'localhost'}"));

    /* By an admin: refused is no change. If it failed it may be done but not
     * saved, each vocs is told then as well. */
    atomic_store(&c->db.changed, false);
    testrun(OV_ERROR_CODE_AUTH ==
            db_event(c, "user1", "db_ldap_import", "{'domain':'other'}"));
    testrun(!atomic_load(&c->db.changed));
    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            db_event(c, "user1", "db_ldap_import", "{'domain':'localhost'}"));
    testrun(atomic_load(&c->db.changed));

    /* It failed: tried again in an hour, not with the next day only */
    time_t failed = next + 60;
    testrun(atomic_load(&c->db.import_failed));
    atomic_store(&c->db.changed, false);
    next = c->db.next_import;
    import_if_due(c, failed);
    testrun(failed + IMPORT_FAILED_SECS == c->db.retry_import);
    import_if_due(c, failed + IMPORT_FAILED_SECS - 1);
    testrun(!atomic_load(&c->db.changed));
    import_if_due(c, failed + IMPORT_FAILED_SECS);
    testrun(0 == c->db.retry_import);
    testrun(next == c->db.next_import);
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         !atomic_load(&c->db.changed) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(loop, 10000);
    testrun(atomic_load(&c->db.changed));

    /* The clock was ahead by a year when the time was found: found again, no
     * import before it is due */
    atomic_store(&c->db.import_failed, false);
    atomic_store(&c->db.changed, false);
    time_t right = local(5, 12, 0, 0);
    import_if_due(c, right);
    testrun(local(6, 3, 0, 0) == c->db.next_import);
    testrun(0 == c->db.retry_import);
    c->db.retry_import = right + 100 * IMPORT_FAILED_SECS;
    import_if_due(c, right);
    testrun(right + IMPORT_FAILED_SECS == c->db.retry_import);
    c->db.retry_import = 0;

    /* No next time found: tried again in a day, the import is not off */
    snprintf(c->config.ldap.config.time, sizeof(c->config.ldap.config.time),
             "%s", "99:99:99");
    atomic_store(&c->db.changed, false);
    time_t due = c->db.next_import;
    import_if_due(c, due);
    testrun(due + IMPORT_RETRY_SECS == c->db.next_import);
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         !atomic_load(&c->db.changed) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(loop, 10000);
    testrun(atomic_load(&c->db.changed));

    web_sent = ov_value_free(web_sent);
    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint64_t set_configuration(ov_core *c, const char *user,
                                  const char *parameter) {

    char buffer[500] = {0};
    snprintf(buffer, sizeof(buffer),
             "{\"event\":\"set_configuration\",\"uuid\":\"s\","
             "\"parameter\":%s}", parameter);

    ov_value *input = ov_value_json_decode(buffer);
    if (!input) abort();

    web_user = user;
    web_set_configuration(c, "set_configuration", 7, input);
    web_user = NULL;
    ov_value_free(input);

    // the request is answered in any case
    if (!web_sent || !ov_value_api_get_response(web_sent)) abort();
    return ov_value_api_get_error_code(web_sent);
}

int test_web_set_configuration(void) {

    char dir[] = "/tmp/ov_core_test_XXXXXX";
    testrun(mkdtemp(dir));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                             .socket = free_socket()};
    snprintf(cfg.path, sizeof(cfg.path), "%s", dir);
    ov_core *c = ov_core_create(cfg);
    testrun(c);

    testrun(fake_socket_daemon(c, 1, "host1"));
    testrun(fake_socket_daemon(c, 2, "host2"));
    changed_count = 0;

    const char *valid = "{\"type\":\"vocs\",\"name\":\"host2\","
                        "\"configuration\":{\"a\":1}}";

    // admins only
    testrun(OV_ERROR_CODE_AUTH == set_configuration(c, NULL, valid));
    testrun(OV_ERROR_CODE_AUTH == set_configuration(c, "unknown", valid));
    testrun(OV_ERROR_CODE_AUTH == set_configuration(c, "user3", valid));

    const char *invalid[] = {
        "{}",
        "{\"type\":\"vocs\",\"name\":\"host2\"}",
        "{\"type\":\"vocs\",\"name\":\"host2\",\"configuration\":[]}",
        "{\"type\":\"vocs\",\"name\":\"\",\"configuration\":{}}",
        "{\"type\":\"\",\"name\":\"host2\",\"configuration\":{}}",
        "{\"type\":\"vocs\",\"name\":1,\"configuration\":{}}",
        "{\"name\":\"host2\",\"configuration\":{}}"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        testrun(OV_ERROR_CODE_INPUT_ERROR ==
                set_configuration(c, "user1", invalid[i]));

    testrun(0 == changed_count);

    ov_value *val = ov_core_config_store_get(c->config_store, "vocs", "host2");
    testrun(0 == ov_value_object_count(val));
    val = ov_value_free(val);

    // the daemon it is for is told, no other one, and configuration secrets
    // are not echoed back in the response
    testrun(0 == set_configuration(c, "user1", valid));
    testrun(!ov_value_pointer_get(web_sent, "/request/parameter/configuration"));
    testrun(1 == changed_count);
    testrun(2 == changed_socket);

    val = ov_core_config_store_get(c->config_store, "vocs", "host2");
    testrun(ov_value_object_get(val, "a"));
    val = ov_value_free(val);

    // not registered: stored for later
    testrun(0 == set_configuration(c, "user1",
                                   "{\"type\":\"vocs\",\"name\":\"host3\","
                                   "\"configuration\":{\"b\":1}}"));
    testrun(1 == changed_count);
    val = ov_core_config_store_get(c->config_store, "vocs", "host3");
    testrun(ov_value_object_get(val, "b"));
    val = ov_value_free(val);

    // all of them, for admins only
    ov_value *get =
        ov_value_json_decode("{\"event\":\"get_configurations\",\"uuid\":\"a\"}");
    const char *refused[] = {NULL, "unknown", "user3"};
    for (size_t i = 0; i < 3; i++) {
        web_user = refused[i];
        web_get_configurations(c, "get_configurations", 7, get);
        testrun(OV_ERROR_CODE_AUTH == ov_value_api_get_error_code(web_sent));
        testrun(!ov_value_pointer_get(web_sent, "/response/vocs"));
    }
    web_user = "user1";
    web_get_configurations(c, "get_configurations", 7, get);
    web_user = NULL;
    get = ov_value_free(get);
    testrun(0 == ov_value_api_get_error_code(web_sent));
    testrun(ov_value_pointer_get(web_sent, "/response/vocs/host2/a"));
    testrun(ov_value_pointer_get(web_sent, "/response/vocs/host3/b"));

    // not stored: an error, and nobody is told
    testrun(ov_dir_tree_remove(dir));
    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            set_configuration(c, "user1", valid));
    testrun(1 == changed_count);

    web_sent = ov_value_free(web_sent);
    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_web_get_daemons(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                             .socket = free_socket()};
    ov_core *c = ov_core_create(cfg);
    testrun(c);

    ov_value *input = ov_value_json_decode(
        "{\"event\":\"register\",\"uuid\":\"r-1\",\"parameter\":"
        "{\"type\":\"mixer\",\"name\":\"host1\"}}");
    testrun(input);
    web_user = "user1";
    daemon_register(c, "register", 1, input);
    web_user = NULL;
    input = ov_value_free(input);

    input = ov_value_json_decode("{\"event\":\"get_daemons\",\"uuid\":\"g\"}");
    testrun(input);

    /* user1 is admin of the domain, user2 of the project, user3 of none */
    const char *users[] = {NULL, "user3", "unknown", "user1", "user2"};
    bool granted[] = {false, false, false, true, false};

    for (size_t i = 0; i < sizeof(users) / sizeof(users[0]); i++) {

        web_user = users[i];
        web_get_daemons(c, "get_daemons", 7, input);
        testrun(web_sent);

        if (granted[i]) {
            testrun(0 == ov_value_api_get_error_code(web_sent));
            testrun(0 == ov_string_compare(
                             "host1", ov_value_get_string(ov_value_pointer_get(
                                          web_sent, "/response/0/name"))));
        } else {
            testrun(OV_ERROR_CODE_AUTH == ov_value_api_get_error_code(web_sent));
            testrun(!ov_value_pointer_get(web_sent, "/response/0"));
        }
    }

    /* without a DB nobody is admin */
    web_user = "user1";
    c->config.db = NULL;
    testrun(!is_authorized_admin(c, 7));
    c->config.db = db;
    testrun(is_authorized_admin(c, 7));

    /* with "admins" these only, as long as they exist */
    c->config.admins[0][0] = 0;
    c->config.admins_set = true;
    testrun(!is_authorized_admin(c, 7));
    snprintf(c->config.admins[0], sizeof(c->config.admins[0]), "user3");
    snprintf(c->config.admins[1], sizeof(c->config.admins[1]), "gone");
    testrun(!is_authorized_admin(c, 7));
    web_user = "user3";
    testrun(is_authorized_admin(c, 7));
    web_user = "gone";
    testrun(!is_authorized_admin(c, 7));
    web_user = NULL;

    web_sent = ov_value_free(web_sent);
    input = ov_value_free(input);

    testrun(NULL == ov_core_get_close_callback(NULL));
    testrun(cb_websocket_close == ov_core_get_close_callback(c));
    testrun(!ov_core_enable_websocket_events(NULL, "localhost", "/"));
    testrun(!ov_core_enable_websocket_events(c, NULL, "/"));
    testrun(!ov_core_enable_websocket_events(c, "localhost", NULL));

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool set_authenticator(ov_vocs_db *db, const char *user) {

    ov_value *data = ov_value_json_decode("{\"auth\":{\"id\":{\"x\":1}}}");
    bool ok = ov_vocs_db_set_user_data(db, user, data);
    ov_value_free(data);
    return ok;
}

static bool has_authenticator(ov_vocs_db *db, const char *user) {

    ov_value *data = ov_vocs_db_get_user_data(db, user);
    bool has = NULL != ov_value_object_get(data, "auth");
    ov_value_free(data);
    return has;
}

/* current: the password of the user, sent along with the own reset */
static uint64_t reset_mfa_with(ov_core *c, const char *user,
                               const char *other, const char *current) {

    ov_value *input = ov_value_api_message_create("reset_mfa", "r", 0);
    ov_value *par = ov_value_api_set_parameter(input);
    if (other) ov_value_object_set(par, "user", ov_value_string(other));
    if (current)
        ov_value_object_set(par, "current_password", ov_value_string(current));

    web_user = user;
    web_reset_mfa(c, "reset_mfa", 7, input);
    web_user = NULL;

    ov_value_free(input);
    return ov_value_api_get_error_code(web_sent);
}

static uint64_t reset_mfa(ov_core *c, const char *user, const char *other) {

    return reset_mfa_with(c, user, other, NULL);
}

int test_reset_mfa_by_file(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);

    const char *users[] = {"user1", "user2", "user3"};
    for (size_t i = 0; i < 3; i++) testrun(set_authenticator(db, users[i]));

    char dir[] = "/tmp/ov_core_reset_mfa_XXXXXX";
    testrun(mkdtemp(dir));
    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/reset_mfa", dir);

    const char *text = "user1\r\n\nunknown\nuser3";
    testrun(OV_FILE_SUCCESS ==
            ov_file_write(path, (const uint8_t *)text, strlen(text), "w"));

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                          .socket = free_socket()};
    snprintf(cfg.path, sizeof(cfg.path), "%s", dir);

    ov_core *c = ov_core_create(cfg);
    testrun(c);

    testrun(!has_authenticator(db, "user1"));
    testrun(has_authenticator(db, "user2"));
    testrun(!has_authenticator(db, "user3"));

    // once only
    testrun(0 != access(path, F_OK));

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_web_reset_mfa(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);
    testrun(set_authenticator(db, "user1"));
    testrun(set_authenticator(db, "user3"));

    ov_core_config cfg = {.loop = loop, .io = io, .db = db,
                             .socket = free_socket()};
    ov_core *c = ov_core_create(cfg);
    testrun(c);

    /* user1 is admin of the domain, user2 of the project, user3 of none */
    const struct {
        const char *user;
        const char *other;
        uint64_t code;
    } refused[] = {{NULL, "user3", OV_ERROR_CODE_AUTH},
                   {"user3", "user1", OV_ERROR_CODE_AUTH},
                   {"unknown", "user3", OV_ERROR_CODE_AUTH},
                   // the admin of a project, for one of the domain
                   {"user2", "user1", OV_ERROR_CODE_AUTH},
                   {"user1", "unknown", OV_ERROR_CODE_AUTH},
                   {"user1", NULL, OV_ERROR_CODE_PARAMETER_ERROR}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        testrun(refused[i].code ==
                reset_mfa(c, refused[i].user, refused[i].other));
        testrun(has_authenticator(db, "user1"));
        testrun(has_authenticator(db, "user3"));
    }

    testrun(0 == reset_mfa(c, "user2", "user3"));
    testrun(!has_authenticator(db, "user3"));
    testrun(has_authenticator(db, "user1"));

    /* with "admins": each user, and nobody else who is no admin of the user.
     * The names count, admins_set is not consulted (as by an API user which
     * fills admins only) */
    c->config.admins_set = false;
    snprintf(c->config.admins[0], sizeof(c->config.admins[0]), "user3");
    testrun(OV_ERROR_CODE_AUTH == reset_mfa(c, "user2", "user1"));
    testrun(0 == reset_mfa(c, "user3", "user1"));
    testrun(!has_authenticator(db, "user1"));

    web_sent = ov_value_free(web_sent);

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The own authenticator is removed with the password only: whoever got hold of
 * an open connection does not register an authenticator of its own */
int test_web_reset_own_mfa(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);
    testrun(set_authenticator(db, "user3"));

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                          .socket = free_socket()};
    ov_core *c = ov_core_create(cfg);
    testrun(c);

    testrun(OV_ERROR_CODE_PARAMETER_ERROR == reset_mfa(c, "user3", "user3"));
    testrun(ov_value_pointer_get(web_sent, "/response/errors/current_password"));
    testrun(OV_ERROR_CODE_AUTH ==
            reset_mfa_with(c, "user3", "user3", "user1"));
    testrun(!ov_value_pointer_get(web_sent,
                                  "/request/parameter/current_password"));
    testrun(has_authenticator(db, "user3"));

    testrun(0 == reset_mfa_with(c, "user3", "user3", "user3"));
    testrun(!ov_value_pointer_get(web_sent,
                                  "/request/parameter/current_password"));
    testrun(!has_authenticator(db, "user3"));

    // a control admin as well
    testrun(set_authenticator(db, "user1"));
    c->config.admins_set = true;
    snprintf(c->config.admins[0], sizeof(c->config.admins[0]), "user1");
    testrun(OV_ERROR_CODE_AUTH ==
            reset_mfa_with(c, "user1", "user1", "user3"));
    testrun(has_authenticator(db, "user1"));
    testrun(0 == reset_mfa_with(c, "user1", "user1", "user1"));
    testrun(!has_authenticator(db, "user1"));

    // the one of somebody else needs none
    testrun(set_authenticator(db, "user3"));
    testrun(0 == reset_mfa(c, "user1", "user3"));
    testrun(!has_authenticator(db, "user3"));

    web_sent = ov_value_free(web_sent);

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The users of the config log in with rights of the control: at the web only
 * an admin of the control changes, creates or deletes them, not the admin of
 * their domain or project */
int test_web_config_users(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);
    testrun(set_authenticator(db, "user2"));
    testrun(set_authenticator(db, "user3"));

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                          .socket = free_socket()};
    ov_core *c = ov_core_create(cfg);
    testrun(c);

    // user1 is admin of the domain, user2 of the project and of the control
    c->config.admins_set = true;
    snprintf(c->config.admins[0], sizeof(c->config.admins[0]), "user2");
    snprintf(c->config.daemon_users[0], sizeof(c->config.daemon_users[0]),
             "user3");
    snprintf(c->config.vocs_users[0], sizeof(c->config.vocs_users[0]),
             "vocs1");

    const char *refused[][2] = {
        {"db_update_password", "{'user':'user2','password':'by the admin 1'}"},
        {"db_update_password", "{'user':'user3','password':'by the admin 1'}"},
        {"db_delete", "{'type':'user','id':'user2'}"},
        {"db_delete", "{'type':'user','id':'user3'}"},
        {"db_create", "{'type':'user','id':'vocs1','scope':"
                      "{'type':'project','id':'project'}}"}};

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++)
        testrun(OV_ERROR_CODE_AUTH ==
                db_event(c, "user1", refused[i][0], refused[i][1]));

    testrun(OV_ERROR_CODE_AUTH == reset_mfa(c, "user1", "user2"));
    testrun(OV_ERROR_CODE_AUTH == reset_mfa(c, "user1", "user3"));
    testrun(ov_vocs_db_authenticate(db, "user2", "user2"));
    testrun(ov_vocs_db_authenticate(db, "user3", "user3"));
    testrun(ov_vocs_db_check_id_exists(db, "user3"));
    testrun(!ov_vocs_db_check_id_exists(db, "vocs1"));
    testrun(has_authenticator(db, "user2"));
    testrun(has_authenticator(db, "user3"));

    // any other user as before
    testrun(0 == db_event(c, "user1", "db_create",
                          "{'type':'user','id':'other','scope':"
                          "{'type':'project','id':'project'}}"));
    testrun(0 == db_event(c, "user1", "db_update_password",
                          "{'user':'other','password':'by the admin 1'}"));

    // by the admin of the control
    testrun(0 == db_event(c, "user2", "db_update_password",
                          "{'user':'user3','password':'by the admin 2'}"));
    testrun(ov_vocs_db_authenticate(db, "user3", "by the admin 2"));
    testrun(0 == reset_mfa(c, "user2", "user3"));
    testrun(!has_authenticator(db, "user3"));
    testrun(0 == db_event(c, "user2", "db_create",
                          "{'type':'user','id':'vocs1','scope':"
                          "{'type':'project','id':'project'}}"));
    testrun(0 == db_event(c, "user2", "db_delete",
                          "{'type':'user','id':'vocs1'}"));

    // the own password of each
    testrun(0 == db_event(c, "user3", "db_update_password",
                          "{'user':'user3','password':'by the user 3',"
                          "'current_password':'by the admin 2'}"));
    testrun(ov_vocs_db_authenticate(db, "user3", "by the user 3"));

    web_sent = ov_value_free(web_sent);

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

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

/* Set once, before a thread waits for a timer: it reads loop->timer.set */
static atomic_bool no_timers = false;
static uint32_t (*timer_set_of_loop)(ov_event_loop *, uint64_t, void *,
                                     bool (*)(uint32_t, void *)) = NULL;

static uint32_t timer_or_none(ov_event_loop *self, uint64_t usec, void *data,
                              bool (*callback)(uint32_t id, void *data)) {

    if (atomic_load(&no_timers)) return OV_TIMER_INVALID;
    return timer_set_of_loop(self, usec, data, callback);
}

static uint32_t refuse_timer(ov_event_loop *self, uint64_t relative_usec,
                             void *data,
                             bool (*callback)(uint32_t id, void *data)) {
    (void)self;
    (void)relative_usec;
    (void)data;
    (void)callback;
    return OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

/* Whatever fails while changes are distributed: the others get theirs, and the
 * next change is distributed again */
int test_distribute_fails(void) {

    char dir[] = "/tmp/ov_core_test_XXXXXX";
    testrun(mkdtemp(dir));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    ov_vocs_db *db = test_db_create();
    testrun(io && db);

    ov_vocs_db_persistance_config store = {.loop = loop, .db = db};
    snprintf(store.path, sizeof(store.path), "%s", dir);
    ov_vocs_db_persistance *persistance = ov_vocs_db_persistance_create(store);
    testrun(persistance);

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                             .persistance = persistance,
                             .socket = free_socket()};
    snprintf(cfg.path, sizeof(cfg.path), "%s", dir);
    ov_core *c = ov_core_create(cfg);
    testrun(c);

    testrun(fake_socket_daemon(c, 1, "host1"));
    testrun(fake_socket_daemon(c, 2, "host2"));

    // not saved: each vocs gets the changes anyway
    testrun(ov_dir_tree_remove(dir));
    web_user = "user1";
    update_count = 0;
    distribute(c);
    testrun(2 == update_count);

    // not sent, neither a configuration which is told to be changed
    fail_send = true;
    distribute(c);
    testrun(2 == update_count);
    struct changed changed = {.self = c, .type = "vocs", .name = "host1"};
    testrun(ov_socket_json_for_each(c->daemon.sockets, &changed, tell_changed));
    fail_send = false;

    // no copy of the DB: tried again, until there is one
    fail_eject = true;
    update_count = 0;
    atomic_store(&c->db.changed, true);
    send_changes(c);
    testrun(atomic_load(&c->db.changed));
    send_auth_later(c, 1);
    atomic_store(&c->db.changed, false);
    send_changes(c);
    testrun(atomic_load(&c->db.changed));
    testrun(0 == update_count);
    fail_eject = false;
    send_changes(c);
    testrun(2 == update_count);
    testrun(!atomic_load(&c->db.changed));

    // no admin, no users
    web_user = "user3";
    distribute(c);
    testrun(2 == update_count);

    // others than vocs get none
    ov_value *data = ov_value_json_decode("{\"type\":\"mixer\"}");
    testrun(ov_socket_json_set(c->daemon.sockets, 3, &data));
    web_user = "user1";
    distribute(c);
    testrun(4 == update_count);

    cb_daemon_app_close(c, 1);
    cb_daemon_app_close(NULL, 2);
    distribute(c);
    testrun(5 == update_count);
    web_user = NULL;

    // the result of the import is distributed, whatever it is
    cb_imported(NULL, "daily", (ov_result){0});
    testrun(!atomic_load(&c->db.changed));
    cb_imported(c, "daily", (ov_result){.error_code = OV_ERROR_NOERROR});
    testrun(atomic_exchange(&c->db.changed, false));
    cb_imported(c, "daily", (ov_result){.error_code = 1});
    testrun(atomic_exchange(&c->db.changed, false));

    // without timer nothing is left which refers to the control
    testrun(loop->timer.unset(loop, c->db.timer, NULL));
    timer_set_of_loop = loop->timer.set;
    loop->timer.set = timer_or_none;
    atomic_store(&no_timers, true);
    testrun(cb_check(1, c));
    testrun(!cb_check(1, NULL));
    testrun(OV_TIMER_INVALID == c->db.timer);
    atomic_store(&no_timers, false);

    update = ov_value_free(update);
    web_sent = ov_value_free(web_sent);
    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool change_again = false; // the same message as before

static uint64_t daemon_change(ov_core *c, const char *user, int socket,
                              const char *changes) {

    static int count = 0;
    if (!change_again) count++;

    /* With the pid: the uuids accepted are saved in the path of the control,
     * which may hold the ones of an earlier run */
    char buffer[500] = {0};
    snprintf(buffer, sizeof(buffer),
             "{'event':'db_changed','uuid':'c%i-%ld',"
             "'parameter':{'changes':%s}}",
             count, (long)getpid(), changes);
    for (char *ptr = buffer; *ptr; ptr++)
        if ('\'' == *ptr) *ptr = '"';

    ov_value *input = ov_value_json_decode(buffer);
    if (!input) abort();

    web_user = user;
    daemon_db_changed(c, "db_changed", socket, input);
    web_user = NULL;
    ov_value_free(input);

    // the password hashes are not sent back
    if (!web_sent || ov_value_pointer_get(web_sent, "/request/parameter/changes"))
        abort();
    return ov_value_api_get_error_code(web_sent);
}

struct same_change {

    ov_core *control;
    const char *uuid;
};

static void *send_same_change(void *data) {

    struct same_change *self = data;

    ov_value *input = ov_value_json_decode(
        "{\"event\":\"db_changed\",\"parameter\":{\"changes\":["
        "{\"path\":[\"localhost\",\"loops\",\"same\"],"
        "\"value\":{\"id\":\"same\"}}]}}");
    if (!input || !ov_value_api_set_uuid(input, self->uuid)) abort();

    daemon_db_changed(self->control, "db_changed", 1, input);
    ov_value_free(input);
    return NULL;
}

/* Sent again while the first one is still worked on: accepted once, each other
 * one is known, after which the vocs gets the DB */
int test_db_changed_at_once(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    ov_vocs_db *db = test_db_create();
    testrun(io && db);

    ov_core *c = ov_core_create((ov_core_config){
        .loop = loop, .io = io, .db = db, .admins = {"user1"},
        .socket = free_socket()});
    testrun(c);
    testrun(fake_socket_daemon(c, 1, "one"));
    web_user = "user1";

    for (size_t n = 0; n < 20; n++) {

        // with the pid, see daemon_change
        char uuid[36] = {0};
        snprintf(uuid, sizeof(uuid), "same-%ld-%zu", (long)getpid(), n);
        struct same_change same = {.control = c, .uuid = uuid};
        pthread_t threads[4];

        for (size_t i = 0; i < 4; i++)
            testrun(0 == pthread_create(&threads[i], NULL, send_same_change,
                                        &same));
        for (size_t i = 0; i < 4; i++)
            testrun(0 == pthread_join(threads[i], NULL));

        testrun(3 == ov_value_array_count(c->db.waiting));
        c->db.waiting = ov_value_free(c->db.waiting);
    }

    testrun(ov_vocs_db_check_id_exists(db, "same"));

    web_user = NULL;
    web_sent = ov_value_free(web_sent);
    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The change of a vocs is saved, and sent to each vocs */
int test_daemon_db_changed(void) {

    char dir[] = "/tmp/ov_core_test_XXXXXX";
    testrun(mkdtemp(dir));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    ov_vocs_db *db = test_db_create();
    testrun(io && db);

    ov_vocs_db_persistance_config store = {.loop = loop, .db = db};
    snprintf(store.path, sizeof(store.path), "%s", dir);
    ov_vocs_db_persistance *persistance = ov_vocs_db_persistance_create(store);
    testrun(persistance);

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                             .persistance = persistance,
                             .socket = free_socket()};
    snprintf(cfg.path, sizeof(cfg.path), "%s", dir);
    ov_core *c = ov_core_create(cfg);
    testrun(c);
    testrun(loop->timer.unset(loop, c->db.timer, NULL));
    c->db.timer = OV_TIMER_INVALID;

    const char *change = "[{'path':['localhost','loops'],"
                         "'value':{'new':{'id':'new'}}}]";

    // not registered, no admin, not the admin of the domain
    testrun(OV_ERROR_CODE_AUTH == daemon_change(c, "user1", 100, change));
    testrun(fake_socket_daemon(c, 101, "one"));
    testrun(fake_socket_daemon(c, 102, "two"));
    testrun(OV_ERROR_CODE_AUTH == daemon_change(c, NULL, 101, change));
    testrun(OV_ERROR_CODE_AUTH == daemon_change(c, "user3", 101, change));
    testrun(OV_ERROR_CODE_AUTH == daemon_change(c, "user2", 101, change));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            daemon_change(c, "user1", 101, "1"));

    // refused by the DB: with its reason
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            daemon_change(c, "user1", 101,
                          "[{'path':['localhost','projects',"
                          "'PROJECT'],'value':{}}]"));
    testrun(strstr(ov_value_api_get_error_desc(web_sent), "only in case"));
    testrun(!atomic_load(&c->db.changed));
    testrun(!ov_vocs_db_check_id_exists(db, "new"));
    daemon_db_changed(c, "db_changed", 101, NULL);

    testrun(0 == daemon_change(c, "user1", 101, change));
    testrun(ov_vocs_db_check_id_exists(db, "new"));
    testrun(atomic_load(&c->db.changed));
    testrun(!c->db.users);

    // sent again, as the answer was lost: not applied once more
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "new"));
    change_again = true;
    testrun(0 == daemon_change(c, "user1", 101, change));
    testrun(OV_ERROR_CODE_AUTH == daemon_change(c, "user1", 100, change));

    /* but it gets the DB: it has made the change on top of the one it got
     * meanwhile, what was deleted here would stay there */
    testrun(1 == ov_value_array_count(c->db.waiting));
    testrun(101 == ov_value_get_number(ov_value_array_get(c->db.waiting, 0)));
    atomic_store(&c->db.changed, false);
    update_count = 0;
    web_user = "user1";
    send_changes(c);
    web_user = NULL;
    testrun(1 == update_count);
    testrun(!c->db.waiting);

    /* The same uuid of another vocs is a message of its own: applied, not
     * answered as if it had been */
    testrun(0 == daemon_change(c, "user1", 102, change));
    testrun(ov_vocs_db_check_id_exists(db, "new"));
    testrun(!c->db.waiting);
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "new"));
    testrun(0 == daemon_change(c, "user1", 102, change));
    testrun(!ov_vocs_db_check_id_exists(db, "new"));
    testrun(1 == ov_value_array_count(c->db.waiting));
    testrun(102 == ov_value_get_number(ov_value_array_get(c->db.waiting, 0)));
    c->db.waiting = ov_value_free(c->db.waiting);

    // known by uuid, user and name of the vocs
    testrun(0 == check_accepted(c, "u-1", "user1", "one", true));
    testrun(1 == check_accepted(c, "u-1", "user1", "one", false));
    testrun(1 == check_accepted(c, "u-1", "user1", "one", true));
    testrun(0 == check_accepted(c, "u-1", "user2", "one", false));
    testrun(0 == check_accepted(c, "u-1", "user1", "two", false));
    testrun(0 == check_accepted(c, "u-2", "user1", "one", false));
    testrun(0 == check_accepted(c, "u-1", NULL, "one", false));
    testrun(0 == check_accepted(c, "u-1", "user1", NULL, false));
    testrun(0 == check_accepted(c, "", "", "", false));

    change_again = false;
    testrun(!ov_vocs_db_check_id_exists(db, "new"));
    testrun(0 == daemon_change(c, "user1", 101, change));
    testrun(ov_vocs_db_check_id_exists(db, "new"));

    /* With the rights of its user (user1 is the admin of the domain) a vocs
     * changes neither the admins nor a user who is one */
    testrun(OV_ERROR_CODE_AUTH ==
            daemon_change(c, "user1", 101,
                          "[{'path':['localhost','roles','admin','users',"
                          "'user3'],'value':null}]"));
    testrun(OV_ERROR_CODE_AUTH ==
            daemon_change(c, "user1", 101,
                          "[{'path':['localhost','projects','project',"
                          "'users','user2','password'],'value':{'h':1}}]"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user3", "localhost"));

    // users to be logged out
    testrun(0 == daemon_change(c, "user1", 101,
                               "[{'path':['localhost','projects','project',"
                               "'users','user3','password'],"
                               "'value':{'h':1}}]"));
    testrun(0 == daemon_change(c, "user1", 102,
                               "[{'path':['localhost','projects','project',"
                               "'users','user3']}]"));
    testrun(2 == ov_value_array_count(c->db.users));
    drop_users(c);
    testrun(!c->db.users);

    update_count = 0;
    web_user = "user1";
    send_changes(c);
    web_user = NULL;
    testrun(2 == update_count);
    testrun(ov_value_pointer_get(update,
                                 "/parameter/auth/localhost/loops/new"));

    char path[200] = {0};
    snprintf(path, sizeof(path), "%s/auth/localhost/config.json", dir);
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 != access(path, F_OK)) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(loop, 10000);
    testrun(0 == access(path, F_OK));

    // changed just before the end, cb_check is not called any more
    testrun(0 == daemon_change(c, "user1", 101,
                               "[{'path':['localhost','loops','last'],"
                               "'value':{'id':'last'}}]"));
    testrun(atomic_load(&c->db.changed));

    // the same change after a restart, as its answer was lost
    testrun(NULL == ov_core_free(c));
    c = ov_core_create(cfg);
    testrun(c);
    testrun(fake_socket_daemon(c, 101, "one"));
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "new"));
    change_again = true;
    testrun(0 == daemon_change(c, "user1", 101, change));
    change_again = false;
    testrun(!ov_vocs_db_check_id_exists(db, "new"));
    testrun(!atomic_load(&c->db.changed));

    // kept with its vocs
    testrun(1 == check_accepted(c, "u-1", "user1", "one", false));
    testrun(0 == check_accepted(c, "u-1", "user1", "two", false));

    /* An uuid stored without the vocs it is of is none: nobody is known to
     * have sent it */
    testrun(NULL == ov_core_free(c));
    char accepted[PATH_MAX] = {0};
    snprintf(accepted, sizeof(accepted), "%s/%s", dir, ACCEPTED_FILE);
    testrun(0 == access(accepted, F_OK));
    testrun(write_private_atomic(dir, accepted, "[\"u-3\",{\"uuid\":\"u-4\"},"
                                 "{\"uuid\":\"u-5\",\"user\":\"user1\","
                                 "\"name\":\"one\"}]"));

    /* With files of a later version there the control does not start: nothing
     * of them is removed, they were gone for the later version as well */
    char format[PATH_MAX] = {0};
    char reset[PATH_MAX] = {0};
    snprintf(format, sizeof(format), "%s/" OV_DISK_FORMAT_FILE, dir);
    snprintf(reset, sizeof(reset), "%s/" RESET_MFA_FILE, dir);
    testrun(write_private_atomic(dir, reset, "nobody\n"));
    testrun(write_private_atomic(dir, format, "{\"format\":2}"));
    testrun(!ov_core_create(cfg));
    testrun(0 == access(accepted, F_OK));
    testrun(0 == access(reset, F_OK));
    testrun(0 == unlink(format));
    testrun(0 == unlink(reset));

    c = ov_core_create(cfg);
    testrun(c);
    testrun(0 != access(accepted, F_OK));
    testrun(0 == check_accepted(c, "u-3", "user1", "one", false));
    testrun(0 == check_accepted(c, "u-3", "", "", false));
    testrun(0 == check_accepted(c, "u-4", "user1", "one", false));
    testrun(0 == check_accepted(c, "u-4", "", "", false));
    testrun(1 == check_accepted(c, "u-5", "user1", "one", false));

    /* A domain is created by an admin of the control only, as at the web:
     * not by the admin of some domain who is the user of the vocs */
    testrun(NULL == ov_core_free(c));
    ov_core_config with_vocs = cfg;
    snprintf(with_vocs.vocs_users[0], sizeof(with_vocs.vocs_users[0]), "%s",
             "user2");
    c = ov_core_create(with_vocs);
    testrun(c);
    testrun(fake_socket_daemon(c, 101, "one"));
    testrun(ov_vocs_db_add_domain_admin(db, "localhost", "user2"));
    testrun(ov_vocs_db_authorize_domain_admin(db, "user2", "localhost"));
    testrun(OV_ERROR_CODE_AUTH ==
            daemon_change(c, "user2", 101,
                          "[{'path':['tenant'],'value':{'id':'tenant'}}]"));
    testrun(!ov_vocs_db_check_id_exists(db, "tenant"));
    // within its domain it changes what it may
    testrun(0 == daemon_change(c, "user2", 101,
                               "[{'path':['localhost','loops','of2'],"
                               "'value':{'id':'of2'}}]"));
    testrun(ov_vocs_db_check_id_exists(db, "of2"));
    testrun(0 == daemon_change(c, "user1", 101,
                               "[{'path':['tenant'],"
                               "'value':{'id':'tenant'}}]"));
    testrun(ov_vocs_db_check_id_exists(db, "tenant"));

    connection_id = 0;
    update = ov_value_free(update);
    web_sent = ov_value_free(web_sent);
    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    testrun(NULL == ov_vocs_db_free(db));

    store.db = ov_vocs_db_create((ov_vocs_db_config){
        .password.params = {.workfactor = 1024, .blocksize = 8, .parallel = 1}});
    persistance = ov_vocs_db_persistance_create(store);
    testrun(OV_VOCS_DB_LOAD_FAILED != ov_vocs_db_persistance_load(persistance));
    testrun(ov_vocs_db_check_id_exists(store.db, "last"));
    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    testrun(NULL == ov_vocs_db_free(store.db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The users of the config are never taken by an LDAP import: the owner of
 * a uid of the directory with such a name got their rights otherwise */
int test_ldap_reserved_users(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    ov_vocs_db *db = test_db_create();
    testrun(loop && io && db);

    ov_value *input = ov_value_json_decode(
        "{\"control\":{\"path\":\"/tmp/ov_core_test_reserved\","
        "\"admins\":[\"ctl_admin\"],\"daemon_users\":[\"svc\"],"
        "\"vocs_users\":[\"vx\"]}}");
    testrun(input);
    ov_core_config cfg = ov_core_config_from_value(input);
    input = ov_value_free(input);
    cfg.loop = loop;
    cfg.io = io;
    cfg.db = db;
    cfg.socket = free_socket();

    ov_core *c = ov_core_create(cfg);
    testrun(c);

    testrun(ov_vocs_db_lock(db));
    char *reserved = ov_value_json_encode(db->ldap_reserved);
    ov_vocs_db_unlock(db);
    testrun(reserved);
    testrun(0 == strcmp("[\"ctl_admin\",\"svc\",\"vx\"]", reserved));
    reserved = ov_data_pointer_free(reserved);

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    ov_dir_tree_remove("/tmp/ov_core_test_reserved");
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A plugin adds events for the web clients, and tells of changes of the DB */
int test_plugins(void) {

    // plugins are refused then, and the tests have no license
    if (ov_license_is_key_embedded()) return testrun_log_success();

    // a build tree others may write to (e.g. umask 002): refused as well
    if (!ov_app_test_plugin_loadable(TEST_PLUGINS, "ov_app_test_plugin",
                                     __func__))
        return testrun_log_success();

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    ov_vocs_db *db = test_db_create();
    testrun(io && db);

    ov_value *input = ov_value_json_decode(
        "{\"control\":{\"path\":\"/tmp/ov_core_test_plugins\",\"plugins\":{"
        "\"path\":\"" OPENVOCS_ROOT "/build/test/ov_app/plugins\",\"load\":{"
        "\"ov_app_test_plugin\":{\"event\":\"test_event\","
        "\"public\":\"test_public\",\"subscribe\":\"db_get\"},"
        "\"missing\":{}}}}}");
    testrun(input);

    ov_core_config cfg = ov_core_config_from_value(input);
    cfg.loop = loop;
    cfg.io = io;
    cfg.db = db;
    snprintf(cfg.admins[0], sizeof(cfg.admins[0]), "user1");
    cfg.socket = free_socket();
    ov_core *c = ov_core_create(cfg);
    input = ov_value_free(input);
    testrun(c);
    testrun(!c->config.plugins.load);
    testrun(1 == ov_app_plugins_count(c->web.plugins));

    // for the web clients, not for the daemons
    testrun(ov_app_is_registered(c->web.app, "test_event"));
    testrun(!ov_app_is_registered(c->daemon.app, "test_event"));
    testrun(!ov_app_register(c->web.app, "set_configuration", c, web_db_event));

    // cb_check would take the change away otherwise
    testrun(loop->timer.unset(loop, c->db.timer, NULL));
    c->db.timer = OV_TIMER_INVALID;
    testrun(!atomic_load(&c->db.changed));

    ov_io_socket_config web = {.socket = free_socket()};
    testrun(-1 != ov_app_open_listener(c->web.app, web));
    int client = ov_socket_create(web.socket, true, NULL);
    testrun(-1 != client);
    testrun(ov_socket_ensure_nonblocking(client));

    testrun(send_text(client, "{\"event\":\"test_event\",\"uuid\":\"1\"}"));
    testrun(wait_answer(loop, client, "not authenticated"));
    testrun(!atomic_load(&c->db.changed));

    testrun(send_text(client, "{\"event\":\"test_public\",\"uuid\":\"2\"}"));
    testrun(wait_answer(loop, client, "response"));
    testrun(atomic_load(&c->db.changed));

    // to each vocs
    testrun(fake_socket_daemon(c, 101, "one"));
    testrun(fake_socket_daemon(c, 102, "two"));
    update_count = 0;
    web_user = "user1";
    send_changes(c);
    testrun(2 == update_count);
    web_user = NULL;
    connection_id = 0;

    close(client);
    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    ov_dir_tree_remove("/tmp/ov_core_test_plugins");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Nothing is started in part: no listener is left open */
int test_create_fails(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    ov_vocs_db *db = test_db_create();
    testrun(io && db);

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                             .path = "/tmp/ov_core_test_create",
                             .socket = free_socket()};

    // the port is in use
    ov_core *c = ov_core_create(cfg);
    testrun(c);
    ov_core_config second = cfg;
    snprintf(second.path, sizeof(second.path), "/tmp/ov_core_test_create2");
    testrun(!ov_core_create(second));
    testrun(NULL == ov_core_free(c));
    cfg.socket = free_socket();

    ov_core_config bad = cfg;
    bad.ldap.enabled = true;
    snprintf(bad.ldap.config.time, sizeof(bad.ldap.config.time), "03:00:00");
    testrun(!ov_core_create(bad)); // import without persistance

    ov_vocs_db_persistance *persistance = ov_vocs_db_persistance_create(
        (ov_vocs_db_persistance_config){.loop = loop, .db = db});
    testrun(persistance);
    bad.persistance = persistance;
    snprintf(bad.ldap.config.time, sizeof(bad.ldap.config.time), "3 am");
    testrun(!ov_core_create(bad));

    bad = cfg;
    bad.path_invalid = true;
    testrun(!ov_core_create(bad));
    bad = cfg;
    memset(bad.path, 'a', sizeof(bad.path));
    testrun(!ov_core_create(bad));
    bad = cfg;
    bad.socket.port = 0;
    testrun(!ov_core_create(bad));
    bad = cfg;
    bad.socket.host[0] = 0;
    testrun(!ov_core_create(bad));
    bad = cfg;
    bad.io = NULL;
    testrun(!ov_core_create(bad));

    // the listener is opened before the timer is set
    uint32_t (*timer)(ov_event_loop *, uint64_t, void *,
                      bool (*)(uint32_t, void *)) = loop->timer.set;
    loop->timer.set = refuse_timer;
    testrun(!ov_core_create(cfg));
    loop->timer.set = timer;

    // the port is free again after each of them
    c = ov_core_create(cfg);
    testrun(c);

    // events without input, and of clients gone, are ignored
    ov_value *input = ov_value_json_decode(
        "{\"event\":\"register\",\"uuid\":\"1\",\"parameter\":{}}");
    testrun(input);
    web_sent = ov_value_free(web_sent);
    daemon_register(c, "register", 1, NULL);
    testrun(!web_sent);
    daemon_register(c, "register", 1, input); // neither type nor name
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ov_value_api_get_error_code(web_sent));
    web_sent = ov_value_free(web_sent);
    daemon_get_configuration(c, "get_configuration", 1, NULL);
    web_get_daemons(c, "get_daemons", 1, NULL);
    web_set_configuration(c, "set_configuration", 1, NULL);
    web_get_configurations(c, "get_configurations", 1, NULL);
    web_reset_mfa(c, "reset_mfa", 1, NULL);
    web_db_event(c, "db_get", 1, NULL);
    testrun(!web_sent);
    testrun(0 == count_daemons(c));
    cb_websocket_close(c, 1);
    cb_websocket_close(NULL, 1);
    input = ov_value_free(input);

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    ov_dir_tree_remove("/tmp/ov_core_test_create");
    ov_dir_tree_remove("/tmp/ov_core_test_create2");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The messages of a daemon, and the ones of the control itself */
/* As root the files of ov_worm are append-only on Linux (FS_APPEND_FL): they
 * are removed by ov_worm_remove_file only, a tree with them was not removed */
static int remove_tree_entry(const char *path, const struct stat *st, int type,
                             struct FTW *ftw) {

    (void)type;
    (void)ftw;
    if (S_ISREG(st->st_mode))
        return ov_worm_remove_file(path) ? 0 : -1;
    return remove(path);
}

static bool remove_tree(const char *path) {

    return 0 == nftw(path, remove_tree_entry, 16, FTW_DEPTH | FTW_PHYS);
}

int test_daemon_log(void) {

    char dir[] = "/tmp/ov_core_test_XXXXXX";
    testrun(mkdtemp(dir));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_core_config cfg = {.loop = loop, .io = io, .socket = free_socket(),
                             .daemon_users = {"user1"},
                             .vocs_users = {"user1"}};
    snprintf(cfg.path, sizeof(cfg.path), "%s", dir);

    testrun(ov_log_forward_start("control"));
    ov_core *c = ov_core_create(cfg);
    testrun(c);
    testrun(fake_socket_daemon(c, 1, "host1"));

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/log", dir);
    testrun(0 == strcmp(path, c->config.log.path));
    snprintf(path, sizeof(path), "%s/log.key", dir);
    testrun(0 == strcmp(path, c->config.log.key));
    snprintf(path, sizeof(path), "%s/log/h/1", dir);

    char *text = NULL;
    size_t size = 0;

    ov_log_info("own message");

    ov_value *input = ov_value_json_decode(
        "{\"event\":\"log\",\"uuid\":\"u-1\",\"parameter\":{\"messages\":[{"
        "\"uuid\":\"0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11\",\"time\":\"t\","
        "\"host\":\"h\",\"application\":\"a\",\"pid\":1,"
        "\"level\":\"info\",\"file\":\"f\",\"function\":\"g\","
        "\"line\":2,\"message\":\"of the daemon\"}]}}");
    testrun(input);

    // (web_sent is set instead of sending)
    web_user = "user1";

    daemon_log(c, "log", 1, input);
    testrun(0 == ov_value_api_get_error_code(web_sent));
    testrun(0 == strcmp("u-1", ov_value_api_get_uuid(web_sent)));
    testrun(!ov_value_pointer_get(web_sent, "/request/parameter/messages"));

    char key[100] = {0};
    char *ptr = key;
    size = sizeof(key) - 1;
    testrun(OV_FILE_SUCCESS ==
            ov_file_read(c->config.log.key, (uint8_t **)&ptr, &size));

    testrun(ov_worm_read(path, (ov_time){0}, (uint8_t **)&text, &size, key));
    testrun(strstr(text, "of the daemon"));
    testrun(strstr(text, "\"daemon\":{\"type\":\"vocs\",\"name\":\"host1\"}"));
    text = ov_data_pointer_free(text);

    // not registered
    daemon_log(c, "log", 2, input);
    testrun(OV_ERROR_CODE_AUTH == ov_value_api_get_error_code(web_sent));

    // the socket is the one of some other connection meanwhile
    connection_id = 8;
    daemon_log(c, "log", 1, input);
    testrun(OV_ERROR_CODE_AUTH == ov_value_api_get_error_code(web_sent));
    connection_id = 7;

    // without messages
    ov_value_object_del(ov_value_object_get(input, "parameter"), "messages");
    daemon_log(c, "log", 1, input);
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ov_value_api_get_error_code(web_sent));

    web_user = NULL;
    web_sent = ov_value_free(web_sent);
    input = ov_value_free(input);

    // written at the latest by free
    testrun(NULL == ov_core_free(c));
    ov_log_forward_stop();

    char host[256] = {0};
    testrun(0 == gethostname(host, sizeof(host) - 1));
    snprintf(path, sizeof(path), "%s/log/%s/%ld", dir, host, (long)getpid());
    size = 0;
    testrun(ov_worm_read(path, (ov_time){0}, (uint8_t **)&text, &size, key));
    testrun(strstr(text, "own message"));
    testrun(strstr(text, "\"application\":\"control\""));
    testrun(!strstr(text, "\"daemon\":"));
    text = ov_data_pointer_free(text);

    // read from the config
    cfg = config_from_json("{\"control\":{\"messages\":{\"path\":\"/some/dir\","
                           "\"key\":\"/some/key\",\"days\":3}}}");
    testrun(0 == strcmp("/some/dir", cfg.log.path));
    testrun(0 == strcmp("/some/key", cfg.log.key));
    testrun(3 == cfg.log.days);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(remove_tree(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_licensing(void) {

    // the key of the test is not used then
    if (ov_license_is_key_embedded()) return testrun_log_success();

    char dir[] = "/tmp/ov_core_test_lic_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char priv_path[PATH_MAX] = {0}, pub_path[PATH_MAX] = {0};
    snprintf(priv_path, sizeof(priv_path), "%s/priv.pem", dir);
    snprintf(pub_path, sizeof(pub_path), "%s/pub.pem", dir);
    testrun(ov_license_keygen_files(priv_path, pub_path));

    FILE *fp = fopen(priv_path, "r");
    testrun(fp);
    char priv_pem[4096] = {0};
    size_t n = fread(priv_pem, 1, sizeof(priv_pem) - 1, fp);
    fclose(fp);
    testrun(n > 0);

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    ov_vocs_db *db = test_db_create();
    testrun(io && db);

    char cfg_json[4096] = {0};
    snprintf(cfg_json, sizeof(cfg_json),
             "{\"control\":{\"path\":\"%s/core\","
             "\"license\":{\"path\":\"%s/store\",\"public_key\":\"%s\"},"
             "\"plugins\":{\"path\":\"" OPENVOCS_ROOT "/build/test/ov_app/plugins\","
             "\"load\":{\"ov_app_test_plugin\":{\"event\":\"lic_plugin_ev\","
             "\"public\":\"lic_plugin_pub\",\"subscribe\":\"db_get\"}}}}}",
             dir, dir, pub_path);

    ov_value *input = ov_value_json_decode(cfg_json);
    testrun(input);

    ov_core_config cfg = ov_core_config_from_value(input);
    cfg.loop = loop;
    cfg.io = io;
    cfg.db = db;
    snprintf(cfg.admins[0], sizeof(cfg.admins[0]), "user1");
    cfg.socket = free_socket();
    ov_core *c = ov_core_create(cfg);
    input = ov_value_free(input);
    testrun(c);
    testrun(NULL != c->license.store);
    testrun(12 == next_reload(5, 7));
    testrun(UINT64_MAX == next_reload(5, UINT64_MAX - 5));
    testrun(UINT64_MAX == next_reload(5, UINT64_MAX - 4));

    // 1. Unlicensed plugin blocked before dlopen!
    testrun(0 == ov_app_plugins_count(c->web.plugins));
    testrun(!ov_app_is_registered(c->web.app, "lic_plugin_ev"));

    // 2. All core modules of ov_core are FREE even with NO license installed
    char reason[256] = {0};
    testrun(daemon_license_allowed(c, "vocs", reason, sizeof(reason)));
    testrun(daemon_license_allowed(c, "mixer", reason, sizeof(reason)));
    testrun(daemon_license_allowed(c, "ice_proxy", reason, sizeof(reason)));
    testrun(daemon_license_allowed(c, "vad", reason, sizeof(reason)));
    testrun(daemon_license_allowed(c, "interconnect", reason, sizeof(reason)));

    // 3. Non-core services are REJECTED without a license
    testrun(!daemon_license_allowed(c, "sip_gateway", reason, sizeof(reason)));
    testrun(!daemon_license_allowed(c, "ed137", reason, sizeof(reason)));
    testrun(!daemon_license_allowed(c, "pbx", reason, sizeof(reason)));
    testrun(!daemon_license_allowed(c, "recorder", reason, sizeof(reason)));

    // 4. Test built-in Admin WebSocket API (status, verify, install, reject, unreject)
    web_user = "user1"; // admin in test_db_create
    connection_id = 42;

    ov_value *req = ov_value_json_decode(
        "{\"event\":\"license_status\",\"uuid\":\"ls-1\"}");
    web_sent = ov_value_free(web_sent);
    web_license_status(c, OV_CORE_EVENT_LICENSE_STATUS, 7, req);
    ov_value_free(req);
    testrun(web_sent);
    testrun(0 == strcmp("missing", ov_value_get_string(
        ov_value_pointer_get(web_sent, "/response/status"))));

    // Create signed license granting sip_gateway + ov_app_test_plugin
    ov_license lic = {0};
    lic.version = OV_LICENSE_FORMAT_VERSION;
    snprintf(lic.id, sizeof(lic.id), "LIC-CORE-1");
    snprintf(lic.customer, sizeof(lic.customer), "Core Test Org");
    lic.issued_at = (int64_t)time(NULL);
    lic.not_before = lic.issued_at - 60;
    lic.expires_at = lic.issued_at + 3600;
    snprintf(lic.features[0], OV_LICENSE_FEATURE_MAX, "sip_gateway");
    snprintf(lic.features[1], OV_LICENSE_FEATURE_MAX, "ov_app_test_plugin");
    lic.feature_count = 2;

    char *signed_lic = NULL;
    testrun(ov_license_sign(&lic, priv_pem, &signed_lic));

    // Install via Admin API
    req = ov_value_object();
    ov_value *param = ov_value_object();
    ov_value_object_set(req, "event", ov_value_string("license_install"));
    ov_value_object_set(req, "uuid", ov_value_string("li-1"));
    ov_value_object_set(param, "license", ov_value_string(signed_lic));
    ov_value_object_set(req, "parameter", param);
    web_sent = ov_value_free(web_sent);
    web_license_install(c, OV_CORE_EVENT_LICENSE_INSTALL, 7, req);
    ov_value_free(req);
    testrun(web_sent);
    testrun(0 == strcmp("ok", ov_value_get_string(
        ov_value_pointer_get(web_sent, "/response/status"))));

    // Now sip_gateway allowed, ed137 still denied
    testrun(daemon_license_allowed(c, "sip_gateway", reason, sizeof(reason)));
    testrun(!daemon_license_allowed(c, "ed137", reason, sizeof(reason)));

    // Reject via Admin API -> sip_gateway denied again, core vocs still FREE!
    req = ov_value_json_decode(
        "{\"event\":\"license_reject\",\"uuid\":\"lr-1\","
        "\"parameter\":{\"id\":\"LIC-CORE-1\",\"reason\":\"revoked\"}}");
    web_sent = ov_value_free(web_sent);
    web_license_reject(c, OV_CORE_EVENT_LICENSE_REJECT, 7, req);
    ov_value_free(req);
    testrun(web_sent);
    testrun(0 == strcmp("revoked", ov_value_get_string(
        ov_value_pointer_get(web_sent, "/response/status"))));
    testrun(!daemon_license_allowed(c, "sip_gateway", reason, sizeof(reason)));
    testrun(daemon_license_allowed(c, "vocs", reason, sizeof(reason)));

    // Unreject via Admin API -> sip_gateway allowed again
    req = ov_value_json_decode(
        "{\"event\":\"license_unreject\",\"uuid\":\"lu-1\","
        "\"parameter\":{\"id\":\"LIC-CORE-1\"}}");
    web_sent = ov_value_free(web_sent);
    web_license_unreject(c, OV_CORE_EVENT_LICENSE_UNREJECT, 7, req);
    ov_value_free(req);
    testrun(web_sent);
    testrun(0 == strcmp("ok", ov_value_get_string(
        ov_value_pointer_get(web_sent, "/response/status"))));
    testrun(daemon_license_allowed(c, "sip_gateway", reason, sizeof(reason)));

    // Restart ov_core with the installed license on disk -> plugin now loads!
    web_user = NULL;
    connection_id = 0;
    web_sent = ov_value_free(web_sent);
    testrun(NULL == ov_core_free(c));

    input = ov_value_json_decode(cfg_json);
    cfg = ov_core_config_from_value(input);
    cfg.loop = loop;
    cfg.io = io;
    cfg.db = db;
    snprintf(cfg.admins[0], sizeof(cfg.admins[0]), "user1");
    cfg.socket = free_socket();
    c = ov_core_create(cfg);
    input = ov_value_free(input);

    /* (a build tree others may write to, e.g. umask 002: the plugin is
     * refused for that, the license is not what is tested then) */
    const bool loadable = ov_app_test_plugin_loadable(
        TEST_PLUGINS, "ov_app_test_plugin", __func__);
    const bool loaded = c && (1 == ov_app_plugins_count(c->web.plugins)) &&
                        ov_app_is_registered(c->web.app, "lic_plugin_ev");

    free(signed_lic);
    const bool created = (NULL != c);
    c = ov_core_free(c);
    testrun(created);
    testrun(loaded || !loadable);

    testrun(NULL == c);
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(dir));

    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

/* A vocs registered at socket, with the version of the events of the admins
 * it takes, 0: none (an older one) */
static bool fake_admin_daemon(ov_core *c, int socket, const char *name,
                              int version) {

    char buffer[300] = {0};
    snprintf(buffer, sizeof(buffer), "{\"type\":\"vocs\",\"name\":\"%s\"}",
             name);

    connection_id = 7;

    ov_value *data = ov_value_json_decode(buffer);
    ov_value_object_set(data, KEY_CONNECTION, ov_value_int(7));
    if (version)
        ov_value_object_set(data, OV_CORE_ADMIN_KEY_CAPABILITY,
                            ov_value_number(version));

    if (ov_socket_json_set(c->daemon.sockets, socket, &data)) return true;

    ov_value_free(data);
    return false;
}

/* ' instead of " */
static ov_value *quoted_json(const char *text) {

    char *buffer = strdup(text);
    for (char *ptr = buffer; *ptr; ptr++)
        if ('\'' == *ptr) *ptr = '"';

    ov_value *out = ov_value_json_decode(buffer);
    free(buffer);
    return out;
}

/* An event of an admin of the web page. @returns its error code, 0 for
 * success, -1 if it was not answered (yet) */
static int64_t web_admin(ov_core *c, const char *user, const char *name,
                         const char *parameter) {

    char buffer[OV_CORE_ADMIN_MESSAGE_MAX + 500] = {0};
    snprintf(buffer, sizeof(buffer), "{'event':'%s','uuid':'w','parameter':%s}",
             name, parameter);

    ov_value *input = quoted_json(buffer);
    if (!input) abort();

    web_sent = ov_value_free(web_sent);
    web_user = user;
    web_admin_event(c, name, 7, input);
    web_user = NULL;
    ov_value_free(input);

    if (!web_sent) return -1;
    return (int64_t)ov_value_api_get_error_code(web_sent);
}

/* The last event of the admins sent to a daemon */
static const ov_value *last_admin_sent(void) {

    size_t count = ov_value_array_count(admin_sent);
    return count ? ov_value_object_get(ov_value_array_get(admin_sent, count - 1),
                                       "msg")
                 : NULL;
}

/* The answer of the vocs at socket to the last event, response: JSON or
 * NULL for an error */
static void vocs_answer(ov_core *c, int socket, const char *response) {

    const ov_value *msg = last_admin_sent();
    if (!msg) abort();

    ov_value *request = ov_value_api_message_create(
        ov_value_api_get_event(msg), ov_value_api_get_uuid(msg), 0);

    ov_value *out = NULL;

    if (response) {
        out = ov_value_api_create_success_response(request);
        ov_value_object_set(out, OV_KEY_RESPONSE, quoted_json(response));
    } else {
        out = ov_value_api_create_error_response(request, OV_ERROR_CODE_AUTH,
                                                 "no admin here");
    }

    daemon_admin_answer(c, ov_value_api_get_event(msg), socket, out);
    ov_value_free(out);
    ov_value_free(request);
}

/* What the web client was told of the vocs name */
static const ov_value *told_of(const char *name) {

    const ov_value *list = ov_value_pointer_get(web_sent, "/response/vocs");

    for (size_t i = 0; i < ov_value_array_count(list); i++) {
        const ov_value *item = ov_value_array_get(list, i);
        const char *is = ov_value_get_string(ov_value_object_get(item, "name"));
        if (is && (0 == strcmp(is, name))) return item;
    }

    return NULL;
}

static const char *status_of(const char *name) {

    const char *out =
        ov_value_get_string(ov_value_object_get(told_of(name), "status"));
    return out ? out : "";
}

/* The next request of an admin is not refused as too early */
static void admin_forget(ov_core *c) {

    for (size_t i = 0; i < ADMIN_LAST_MAX; i++) c->admin.last[i].usec = 0;
}

#define STATE_ANSWER                                                           \
    "{'version':1,'mixer':{'mixer':2,'used':1},'proxies':1,'truncated':false," \
    "'clients':{'5':{'user':'user1','role':null},"                            \
    "'6':{'user':'user4','role':'role4'}}}"

/* Broadcast and state of the clients of each vocs, for an admin of the web
 * page: the vocs of the version only, within the domains of the admin, in
 * time, and not too large */
int test_web_admin(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);

    // user4 is admin of the domain other, user1 of localhost
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "other",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user4",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "other"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role4",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "other"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop1",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project"));
    testrun(ov_vocs_db_add_domain_admin(db, "other", "user4"));

    ov_core_config cfg = {.loop = loop, .io = io, .db = db,
                          .socket = free_socket()};
    ov_core *c = ov_core_create(cfg);
    testrun(c);

    testrun(fake_admin_daemon(c, 1, "v1", OV_CORE_ADMIN_VERSION));
    testrun(fake_admin_daemon(c, 2, "v2", 0));
    testrun(fake_admin_daemon(c, 3, "v3", OV_CORE_ADMIN_VERSION + 1));

    // no admin, not logged in
    testrun(OV_ERROR_CODE_AUTH == web_admin(c, "user3", "admin_state", "{}"));
    testrun(OV_ERROR_CODE_AUTH == web_admin(c, NULL, "admin_state", "{}"));
    testrun(OV_ERROR_CODE_AUTH == web_admin(c, "user2", "admin_state", "{}"));
    testrun(0 == ov_value_array_count(admin_sent));

    /* State: to the vocs which know the events only, answered once each
     * answered */
    testrun(-1 == web_admin(c, "user1", "admin_state", "{}"));
    testrun(1 == ov_value_array_count(admin_sent));
    testrun(1 == ov_value_get_number(ov_value_pointer_get(admin_sent, "/0/socket")));

    const ov_value *msg = last_admin_sent();
    testrun(0 == strcmp("user1", ov_value_get_string(ov_value_pointer_get(
                                     msg, "/parameter/admin"))));
    testrun(ov_value_is_false(ov_value_pointer_get(msg, "/parameter/all")));
    testrun(1 == ov_value_get_number(ov_value_pointer_get(msg, "/parameter/version")));

    // an answer of somebody else, or of another connection, is none
    vocs_answer(c, 2, STATE_ANSWER);
    connection_id = 8;
    vocs_answer(c, 1, STATE_ANSWER);
    connection_id = 7;
    admin_finish(c, ov_time_get_current_time_usecs());
    testrun(!web_sent);

    vocs_answer(c, 1, STATE_ANSWER);
    admin_finish(c, ov_time_get_current_time_usecs());
    testrun(web_sent);
    testrun(0 == ov_value_api_get_error_code(web_sent));
    testrun(0 == strcmp("w", ov_value_api_get_uuid(web_sent)));
    testrun(0 == strcmp(OV_CORE_ADMIN_OK, status_of("v1")));
    testrun(0 == strcmp(OV_CORE_ADMIN_NOT_SUPPORTED, status_of("v2")));
    testrun(0 == strcmp(OV_CORE_ADMIN_NOT_SUPPORTED, status_of("v3")));
    testrun(2 == ov_value_get_number(ov_value_pointer_get(
                     told_of("v1"), "/mixer/mixer")));

    // the client of the other domain is not told, though the vocs did
    testrun(ov_value_pointer_get(told_of("v1"), "/clients/5"));
    testrun(!ov_value_pointer_get(told_of("v1"), "/clients/6"));

    // not that often
    testrun(OV_ERROR_CODE_MAX_ERROR == web_admin(c, "user1", "admin_state", "{}"));
    testrun(1 == ov_value_array_count(admin_sent));

    // one at a time: a timeout, the others are not concerned
    admin_forget(c);
    testrun(-1 == web_admin(c, "user1", "admin_state", "{}"));
    admin_forget(c);
    testrun(OV_ERROR_CODE_MAX_ERROR == web_admin(c, "user1", "admin_state", "{}"));
    testrun(-1 == web_admin(c, "user4", "admin_state", "{}"));
    testrun(3 == ov_value_array_count(admin_sent));

    web_sent = ov_value_free(web_sent);
    admin_finish(c, ov_time_get_current_time_usecs());
    testrun(!web_sent);
    admin_finish(c, ov_time_get_current_time_usecs() + OV_CORE_ADMIN_TIMEOUT_USEC);
    testrun(web_sent);
    testrun(0 == strcmp(OV_CORE_ADMIN_TIMEOUT, status_of("v1")));

    // the one of user4 is answered as well, the other domain is told only
    for (size_t i = 0; i < ADMIN_OPEN_MAX; i++) testrun(!c->admin.open[i].used);

    /* Broadcast */
    admin_forget(c);
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            web_admin(c, "user1", "admin_broadcast", "{}"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            web_admin(c, "user1", "admin_broadcast", "{'message':'text'}"));

    char big[OV_CORE_ADMIN_MESSAGE_MAX + 200] = {0};
    char text[OV_CORE_ADMIN_MESSAGE_MAX + 1] = {0};
    memset(text, 'x', OV_CORE_ADMIN_MESSAGE_MAX);
    snprintf(big, sizeof(big), "{'message':{'message':'%s'}}", text);
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            web_admin(c, "user1", "admin_broadcast", big));

    const struct {
        const char *user;
        const char *target;
        int64_t code;
    } targets[] = {
        {"user1", "{'type':'domain','id':'other'}", OV_ERROR_CODE_AUTH},
        {"user4", "{'type':'project','id':'project'}", OV_ERROR_CODE_AUTH},
        {"user4", "{'type':'loop','id':'loop1'}", OV_ERROR_CODE_AUTH},
        {"user4", "{'type':'role','id':'admin'}", OV_ERROR_CODE_PARAMETER_ERROR},
        {"user1", "{'type':'user','id':'user1'}", OV_ERROR_CODE_PARAMETER_ERROR},
        {"user1", "{'type':'domain','id':'unknown'}", OV_ERROR_CODE_PARAMETER_ERROR},
        {"user1", "{'type':'domain'}", OV_ERROR_CODE_PARAMETER_ERROR},
        {"user1", "{'type':'domain','id':'localhost'}", -1},
        {"user4", "{'type':'role','id':'role4'}", -1},
        {"user2", "{'type':'project','id':'project'}", OV_ERROR_CODE_AUTH}};

    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {

        char par[300] = {0};
        snprintf(par, sizeof(par), "{'message':{'message':'hi'},'target':%s}",
                 targets[i].target);

        admin_forget(c);
        size_t sent = ov_value_array_count(admin_sent);
        testrun(targets[i].code == web_admin(c, targets[i].user,
                                             "admin_broadcast", par));
        testrun((-1 == targets[i].code ? sent + 1 : sent) ==
                ov_value_array_count(admin_sent));
    }

    // as checked, and with the message as it is
    msg = last_admin_sent();
    testrun(0 == strcmp("role4", ov_value_get_string(ov_value_pointer_get(
                                     msg, "/parameter/target/id"))));
    testrun(0 == strcmp("hi", ov_value_get_string(ov_value_pointer_get(
                                  msg, "/parameter/message/message"))));

    vocs_answer(c, 1, "{'reached':3}");
    admin_finish(c, ov_time_get_current_time_usecs() + OV_CORE_ADMIN_TIMEOUT_USEC);
    testrun(0 == strcmp(OV_CORE_ADMIN_OK, status_of("v1")));
    testrun(3 == ov_value_get_number(ov_value_object_get(told_of("v1"), "reached")));

    // an error of the vocs, and an answer which is too large
    admin_forget(c);
    testrun(-1 == web_admin(c, "user1", "admin_broadcast",
                            "{'message':{'message':'hi'}}"));
    vocs_answer(c, 1, NULL);
    admin_finish(c, ov_time_get_current_time_usecs());
    testrun(0 == strcmp(OV_CORE_ADMIN_ERROR, status_of("v1")));
    testrun(0 == strcmp("no admin here", ov_value_get_string(ov_value_object_get(
                                             told_of("v1"), "error"))));

    admin_forget(c);
    testrun(-1 == web_admin(c, "user1", "admin_state", "{}"));
    char *large = calloc(1, OV_CORE_ADMIN_RESPONSE_MAX + 100);
    testrun(large);
    memset(large, 'x', OV_CORE_ADMIN_RESPONSE_MAX + 10);
    ov_value *huge = ov_value_object();
    ov_value_object_set(huge, "x", ov_value_string(large));
    free(large);
    char *json = ov_value_json_encode(huge);
    huge = ov_value_free(huge);
    vocs_answer(c, 1, json);
    free(json);
    admin_finish(c, ov_time_get_current_time_usecs());
    testrun(0 == strcmp(OV_CORE_ADMIN_TOO_LARGE, status_of("v1")));

    // the web client is gone meanwhile: nobody is answered
    admin_forget(c);
    testrun(-1 == web_admin(c, "user1", "admin_state", "{}"));
    vocs_answer(c, 1, STATE_ANSWER);
    connection_id = 9;
    admin_finish(c, ov_time_get_current_time_usecs());
    testrun(!web_sent);
    connection_id = 7;

    // a vocs whose socket is another connection by now is not asked
    admin_forget(c);
    size_t sent = ov_value_array_count(admin_sent);
    connection_id = 8;
    testrun(-1 == web_admin(c, "user1", "admin_state", "{}"));
    testrun(sent == ov_value_array_count(admin_sent));
    admin_finish(c, ov_time_get_current_time_usecs());
    testrun(web_sent);
    testrun(0 == strcmp(OV_CORE_ADMIN_ERROR, status_of("v1")));
    testrun(0 == strcmp(OV_CORE_ADMIN_NOT_SUPPORTED, status_of("v2")));
    connection_id = 7;

    /* An admin of control/admins reaches each client, of each domain: the
     * names count, admins_set is not consulted */
    c->config.admins_set = false;
    snprintf(c->config.admins[0], sizeof(c->config.admins[0]), "user3");
    admin_forget(c);
    testrun(-1 == web_admin(c, "user3", "admin_broadcast",
                            "{'message':{'message':'hi'},"
                            "'target':{'type':'domain','id':'other'}}"));
    testrun(ov_value_is_true(ov_value_pointer_get(last_admin_sent(),
                                                  "/parameter/all")));
    admin_forget(c);
    admin_finish(c, ov_time_get_current_time_usecs() + OV_CORE_ADMIN_TIMEOUT_USEC);
    testrun(-1 == web_admin(c, "user3", "admin_state", "{}"));
    vocs_answer(c, 1, STATE_ANSWER);
    admin_finish(c, ov_time_get_current_time_usecs());
    testrun(ov_value_pointer_get(told_of("v1"), "/clients/6"));

    // with "admins" the admin of a domain stays one of its domain
    admin_forget(c);
    testrun(-1 == web_admin(c, "user1", "admin_state", "{}"));
    testrun(ov_value_is_false(ov_value_pointer_get(last_admin_sent(),
                                                   "/parameter/all")));

    // still open when freed
    web_sent = ov_value_free(web_sent);
    admin_sent = ov_value_free(admin_sent);

    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    connection_id = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A daemon tells which version of the events of the admins it takes, and
 * sends none of them itself */
int test_daemon_admin_version(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    ov_vocs_db *db = test_db_create();
    testrun(db);

    ov_core_config cfg = {.loop = loop, .io = io, .db = db, .admins = {"user1"},
                          .socket = free_socket()};
    ov_core *c = ov_core_create(cfg);
    testrun(c);

    const char *registers[] = {
        "{'event':'register','uuid':'r','parameter':{'type':'vocs',"
        "'name':'new','admin_version':1}}",
        "{'event':'register','uuid':'r','parameter':{'type':'vocs',"
        "'name':'old'}}",
        "{'event':'register','uuid':'r','parameter':{'type':'vocs',"
        "'name':'odd','admin_version':'one'}}"};

    web_user = "user1";

    for (int i = 0; i < 3; i++) {
        ov_value *input = quoted_json(registers[i]);
        daemon_register(c, "register", 10 + i, input);
        ov_value_free(input);
        testrun(0 == ov_value_api_get_error_code(web_sent));
    }

    ov_value *data = ov_socket_json_get(c->daemon.sockets, 10);
    testrun(1 == ov_value_get_number(
                     ov_value_object_get(data, OV_CORE_ADMIN_KEY_CAPABILITY)));
    data = ov_value_free(data);

    for (int i = 11; i < 13; i++) {
        data = ov_socket_json_get(c->daemon.sockets, i);
        testrun(data);
        testrun(!ov_value_object_get(data, OV_CORE_ADMIN_KEY_CAPABILITY));
        data = ov_value_free(data);
    }

    // the events are sent by the control, a daemon is not answered
    web_sent = ov_value_free(web_sent);
    ov_value *input =
        quoted_json("{'event':'admin_state','uuid':'x','parameter':{}}");
    daemon_admin_answer(c, "admin_state", 10, input);
    ov_value_free(input);
    testrun(!web_sent);

    web_user = NULL;
    testrun(NULL == ov_core_free(c));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

/* A file which is there but not read is told as such, whatever failed before:
 * it was taken for a missing one, without any message */
int test_read_regular_file_errno(void) {

    char dir[] = "/tmp/ov_core_test_XXXXXX";
    testrun(mkdtemp(dir));
    char path[sizeof(dir) + 10] = {0};
    snprintf(path, sizeof(path), "%s/file", dir);

    uint8_t *text = NULL;
    size_t length = 0;

    errno = 0;
    testrun(!read_regular_file_limited(path, 3, &text, &length));
    testrun(ENOENT == errno);

    // no regular file
    testrun(!read_regular_file_limited(dir, 3, &text, &length));
    testrun(EINVAL == errno);

    FILE *file = fopen(path, "w");
    testrun(file);
    testrun(0 <= fputs("1234", file));
    testrun(0 == fclose(file));

    // too large
    errno = ENOENT;
    testrun(!read_regular_file_limited(path, 3, &text, &length));
    testrun(EINVAL == errno);

    testrun(read_regular_file_limited(path, 4, &text, &length));
    testrun(4 == length);
    free(text);

    testrun(0 == unlink(path));
    testrun(0 == rmdir(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool cb_queue_accept(void *userdata, int listener, int connection) {

    UNUSED(listener);
    *(int *)userdata = connection;
    return true;
}

static bool cb_queue_io(void *userdata, int connection,
                        const char *domain, const ov_memory_pointer data) {

    UNUSED(userdata);
    UNUSED(connection);
    UNUSED(domain);
    UNUSED(data);
    return true;
}

/* Whether two updates of size bytes can wait for a vocs which does not read */
static bool two_updates_wait(ov_io_config config, size_t size) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    config.loop = loop;
    ov_io *io = ov_io_create(config);

    int vocs = -1;
    ov_socket_configuration local = free_socket();
    ov_io_socket_config listener = {.socket = local,
                                    .callbacks.userdata = &vocs,
                                    .callbacks.accept = cb_queue_accept,
                                    .callbacks.io = cb_queue_io};
    char *update = calloc(1, size);
    if (!io || !update || (-1 == ov_io_open_listener(io, listener))) abort();

    int client = ov_socket_create(local, true, NULL);
    if (-1 == client) abort();

    // the connection is of the io with its first input
    if (1 != send(client, "x", 1, 0)) abort();

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (-1 == vocs) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(loop, 10000);
    if (-1 == vocs) abort();

    const ov_memory_pointer data = {.start = (uint8_t *)update, .length = size};
    if (!ov_io_send(io, vocs, data)) abort();
    const bool ok = ov_io_send(io, vocs, data);

    close(client);
    free(update);
    ov_io_free(io);
    ov_event_loop_free(loop);
    return ok;
}

/* A second update closed the connection to the vocs if both were more than the
 * default of ov_io */
int test_ov_core_io_config(void) {

    const size_t size = OV_IO_DEFAULT_MAX_SEND_QUEUE_BYTES + 1000;

    ov_io_config config = ov_core_io_config((ov_io_config){0});
    testrun(OV_CORE_CLIENT_MESSAGE_MAX + OV_IO_DEFAULT_MAX_SEND_QUEUE_BYTES ==
            config.limits.max_send_queue_bytes);

    testrun(!two_updates_wait((ov_io_config){0}, size));
    testrun(two_updates_wait(config, size));

    // as configured
    config = ov_core_io_config((ov_io_config){
        .limits.max_send_queue_bytes = 1000, .limits.max_connections = 7});
    testrun(1000 == config.limits.max_send_queue_bytes);
    testrun(7 == config.limits.max_connections);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun(mkdtemp(g_state));
    testrun_test(test_read_regular_file_errno);
    testrun_test(test_ov_core_lifecycle);
    testrun_test(test_ov_core_io_config);
    testrun_test(test_ov_core_free_wipes_password);
    testrun_test(test_ov_core_config_from_value);
    testrun_test(check_config_from_value_keys);
    testrun_test(test_ov_core_config_kept);
    testrun_test(test_daemon_register);
    testrun_test(test_daemon_identities);
    testrun_test(test_daemon_certificate);
    testrun_test(test_daemon_get_configuration);
    testrun_test(test_daemon_update_configuration);
    testrun_test(test_daemon_log);
    testrun_test(test_web_db_events);
    testrun_test(test_ldap_import);
    testrun_test(test_web_set_configuration);
    testrun_test(test_web_get_daemons);
    testrun_test(test_web_reset_mfa);
    testrun_test(test_web_reset_own_mfa);
    testrun_test(test_web_config_users);
    testrun_test(test_web_admin);
    testrun_test(test_daemon_admin_version);
    testrun_test(test_reset_mfa_by_file);
    testrun_test(test_distribute_fails);
    testrun_test(test_db_changed_at_once);
    testrun_test(test_daemon_db_changed);
    testrun_test(test_ldap_reserved_users);
    testrun_test(test_plugins);
    testrun_test(test_licensing);
    testrun_test(test_create_fails);

    testrun(ov_dir_tree_remove(g_state));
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
