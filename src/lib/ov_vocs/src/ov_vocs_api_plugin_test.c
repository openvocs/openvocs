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
        @file           ov_vocs_api_plugin_test.c
        @author         Markus Töpfer
        @date           2026-12-14

        Unit tests of the plugins, with the one of test_plugin.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_api_internal.h"

#include <ov_app/ov_app_plugins.h>

#include <ov_base/ov_dir.h>
#include <ov_base/ov_time.h>
#include <ov_test/ov_test.h>

// the DB for tests is not part of the library
#include "../../ov_vocs_db/src/ov_vocs_test_db.c"

#include <dlfcn.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

// built by the makefile of ov_vocs as well, see there
#define PLUGINS OPENVOCS_ROOT "/build/test/ov_app/plugins"

#include "../../ov_app/test_plugin/ov_app_test_plugin_trust.h"

#define PLUGIN_LOADABLE()                                                      \
    ov_app_test_plugin_loadable(PLUGINS, "ov_app_test_plugin", __func__)

/* The files of an env: in a directory of its own (mkdtemp), not at fixed
 * names of /tmp another run (or user) has */
static char g_dir[PATH_MAX] = {0};
static char g_password[PATH_MAX] = {0};
static char g_sessions[PATH_MAX] = {0};

#define PASSWORD_FILE g_password
#define SESSIONS g_sessions

static bool temp_dir_create(void) {

    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0]) tmp = "/tmp";

    int n = snprintf(g_dir, sizeof(g_dir), "%s/ov_vocs_api_plugin_test_XXXXXX",
                     tmp);
    if ((n < 0) || ((size_t)n >= sizeof(g_dir)) || !mkdtemp(g_dir)) {
        g_dir[0] = 0;
        return false;
    }

    snprintf(g_password, sizeof(g_password), "%s/password", g_dir);
    snprintf(g_sessions, sizeof(g_sessions), "%s/sessions", g_dir);
    return true;
}

static void temp_dir_remove(void) {

    if (!g_dir[0]) return;
    unlink(g_password);
    ov_dir_tree_remove(g_sessions);
    rmdir(g_dir);
    g_dir[0] = 0;
    g_password[0] = 0;
    g_sessions[0] = 0;
}

typedef struct Env {

    ov_event_loop *loop;
    ov_io *io;
    ov_vocs_db *db;
    ov_vocs_api *api;

    ov_app *client;
    int socket;
    ov_value *answer; // last one

    int *calls; // of the plugin
    atomic_int *told;
    atomic_int db_changes;

} Env;

static void cb_answer(void *userdata, const char *name, int socket,
                      const ov_value *input) {

    UNUSED(name);
    UNUSED(socket);

    Env *env = userdata;
    ov_value_free(env->answer);
    env->answer = ov_value_clone(input);
}

static void cb_db_changed(void *userdata) {

    ((Env *)userdata)->db_changes++;
}

static bool write_password(void) {

    FILE *file = fopen(PASSWORD_FILE, "w");
    if (!file) return false;
    bool ok = (EOF != fputs("some password\n", file));
    ok = (0 == fclose(file)) && ok;
    return ok && (0 == chmod(PASSWORD_FILE, 0600));
}

/* Port 0: the system binds a free port when the listener opens. A port
 * looked up before, closed and bound later, may be taken meanwhile by any
 * other test running in parallel. */
static ov_socket_configuration any_port(void) {

    return (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"};
}

/* plugins as JSON, ' instead of " */
static bool env_open(Env *env, const char *plugins) {

    *env = (Env){.socket = -1};
    temp_dir_remove();
    if (!temp_dir_create() || !write_password()) return false;

    /* Never closed: its counters are read after the API was freed, and ASan
     * takes a library which is loaded again for a second one */
    static void *handle = NULL;
    if (!handle) handle = dlopen(PLUGINS "/ov_app_test_plugin.so", RTLD_NOW);
    if (!handle) return false;

    env->calls = dlsym(handle, "ov_app_test_plugin_calls");
    env->told = dlsym(handle, "ov_app_test_plugin_told");
    if (!env->calls || !env->told) return false;

    memset(env->calls, 0, 3 * sizeof(int));
    atomic_store(env->told, 0);

    env->loop = ov_event_loop_default(ov_event_loop_config_default());
    env->io = ov_io_create((ov_io_config){.loop = env->loop});
    env->db = ov_vocs_test_db_create();

    char json[500] = {0};
    snprintf(json, sizeof(json), "{'plugins':{'path':'/ignored','load':%s}}",
             plugins);
    for (char *c = json; *c; c++)
        if ('\'' == *c) *c = '"';

    ov_value *input = ov_value_json_decode(json);
    if (!input) return false;

    ov_vocs_api_config config = ov_vocs_api_config_from_value(input);
    config.loop = env->loop;
    config.io = env->io;
    config.db = env->db;
    config.callback.userdata = env;
    config.callback.db_changed = cb_db_changed;
    config.frontend.listener.socket = any_port();
    config.backend.listener.socket = any_port();
    snprintf(config.session.path, PATH_MAX, "%s", SESSIONS);
    snprintf(config.frontend.password.path, PATH_MAX, "%s", PASSWORD_FILE);
    snprintf(config.backend.password.path, PATH_MAX, "%s", PASSWORD_FILE);
    snprintf(config.plugins.path, PATH_MAX, "%s", PLUGINS);

    env->api = ov_vocs_api_create(config);
    ov_value_free(input); // not used any more
    if (!env->api) return false;

    ov_io_socket_config socket = {.socket = any_port()};
    int listener = ov_app_open_listener(env->api->app, socket);
    if (-1 == listener) return false;

    ov_socket_data local = {0};
    if (!ov_socket_get_data(listener, &local, NULL) || (0 == local.port))
        return false;
    socket.socket.port = local.port;

    env->client = ov_app_create((ov_app_config){.loop = env->loop,
                                                .io = env->io,
                                                .events_in_loop = true,
                                                .name = "client"});

    const char *names[] = {"login", "test_event", "test_public",
                           "is_module_enabled"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!ov_app_register(env->client, names[i], env, cb_answer))
            return false;

    env->socket = ov_app_open_connection(env->client, socket);
    return -1 != env->socket;
}

static bool env_close(Env *env) {

    bool ok = (NULL == ov_vocs_api_free(env->api));
    ok = (NULL == ov_app_free(env->client)) && ok;
    ok = (NULL == ov_io_free(env->io)) && ok;
    ok = (NULL == ov_vocs_db_free(env->db)) && ok;
    ok = (NULL == ov_event_loop_free(env->loop)) && ok;
    env->answer = ov_value_free(env->answer);
    temp_dir_remove();
    return ok;
}

/* @returns the error code, 0 for success, -1 without answer */
static int64_t ask_with(Env *env, const char *event, const char *user,
                        const char *module) {

    env->answer = ov_value_free(env->answer);

    ov_value *msg = ov_value_api_message_create(event, "1", 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value_object_set(msg, OV_KEY_CLIENT, ov_value_string("client"));

    if (user) {
        ov_value_object_set(par, OV_KEY_USER, ov_value_string(user));
        ov_value_object_set(par, OV_KEY_PASSWORD, ov_value_string(user));
    }

    if (module) ov_value_object_set(par, OV_KEY_NAME, ov_value_string(module));

    ov_app_send(env->client, env->socket, msg);
    ov_value_free(msg);

    uint64_t end = ov_time_get_abs_timeout_usec(10 * 1000 * 1000);
    while (!env->answer && (ov_time_get_abs_timeout_usec(0) < end))
        ov_event_loop_run(env->loop, 2000);

    return env->answer ? (int64_t)ov_value_api_get_error_code(env->answer) : -1;
}

static int64_t ask(Env *env, const char *event, const char *user) {

    return ask_with(env, event, user, NULL);
}

/* Whether the answer tells this of the module */
static bool module_is(Env *env, const char *module, bool enabled) {

    if (0 != ask_with(env, "is_module_enabled", NULL, module)) return false;

    const ov_value *is = ov_value_pointer_get(env->answer, "/response/enabled");
    const char *name = ov_value_get_string(
        ov_value_pointer_get(env->answer, "/response/name"));

    return name && (0 == strcmp(name, module)) &&
           (enabled ? ov_value_is_true(is) : ov_value_is_false(is));
}

/*----------------------------------------------------------------------------*/

int test_events(void) {

    // plugins are refused then, and the tests have no license
    if (ov_license_is_key_embedded()) return testrun_log_success();

    // a build tree others may write to (e.g. umask 002): refused as well
    if (!PLUGIN_LOADABLE()) return testrun_log_success();

    Env env = {0};
    testrun(env_open(&env, "{'ov_app_test_plugin':"
                           "{'event':'test_event','public':'test_public',"
                           "'subscribe':'login'}}"));

    testrun(1 == ov_app_plugins_count(env.api->plugins));
    testrun(1 == env.calls[0]);
    testrun(!env.api->config.plugins.load);

    // not logged in: the public one only
    testrun(OV_ERROR_CODE_AUTH == ask(&env, "test_event", NULL));
    testrun(0 == atomic_load(&env.db_changes));
    testrun(0 == ask(&env, "test_public", NULL));
    testrun(1 == atomic_load(&env.db_changes));
    testrun(OV_ERROR_CODE_AUTH ==
            ask_with(&env, "is_module_enabled", NULL, "ov_app_test_plugin"));

    // the login works as before, and the plugin is told without the password
    testrun(0 == atomic_load(env.told));
    testrun(0 == ask(&env, "login", "user1"));
    uint64_t end = ov_time_get_abs_timeout_usec(10 * 1000 * 1000);
    while ((1 != atomic_load(env.told)) &&
           (ov_time_get_abs_timeout_usec(0) < end))
        ov_event_loop_run(env.loop, 2000);
    testrun(1 == atomic_load(env.told));

    // logged in, without a role
    testrun(module_is(&env, "ov_app_test_plugin", true));
    testrun(module_is(&env, "ov_app_test", false));
    testrun(module_is(&env, "missing", false));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, "is_module_enabled", NULL));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask_with(&env, "is_module_enabled", NULL, ""));

    // nor does the app replace events
    testrun(!ov_app_register(env.api->app, "login", &env, cb_answer));
    testrun(!ov_app_register_public(env.api->app, "db_get", &env, cb_answer));
    testrun(!ov_app_register(env.api->app, "test_event", &env, cb_answer));

    // app and DB are used by the plugin
    testrun(0 == ask(&env, "test_event", NULL));
    testrun(0 == strcmp("user1", ov_value_get_string(ov_value_pointer_get(
                                     env.answer, "/response/user"))));
    testrun(ov_value_pointer_get(env.answer, "/response/roles/role1"));

    testrun(0 == env.calls[1]);
    testrun(0 == env.calls[2]);
    testrun(!ov_vocs_api_free(env.api));
    env.api = NULL;
    testrun(1 == env.calls[1]);
    testrun(1 == env.calls[2]);

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_left_out(void) {

    // plugins are refused then, and the tests have no license
    if (ov_license_is_key_embedded()) return testrun_log_success();

    /* in a build tree others may write to (e.g. umask 002) the plugin is
     * not even opened: nothing to call */
    const bool loadable = PLUGIN_LOADABLE();

    const char *plugins[] = {

        // nothing to be loaded
        "null", "'some'", "{}", "{'ov_app_test_plugin':true}",
        "{'missing':{}}", "{'':{}}", "{'../plugins/ov_app_test_plugin':{}}",

        // an event of the API, of the login, and one of its own twice
        "{'ov_app_test_plugin':{'event':'authorize'}}",
        "{'ov_app_test_plugin':{'event':'login'}}",
        "{'ov_app_test_plugin':{'event':'db_get'}}",
        "{'ov_app_test_plugin':{'event':'test_event','public':'test_event'}}",

        // no name of the event
        "{'ov_app_test_plugin':{}}", "{'ov_app_test_plugin':{'event':''}}",

        // an event to subscribe to which is not there
        "{'ov_app_test_plugin':{'event':'test_event','subscribe':'none'}}",

        // it fails once its events were added
        "{'ov_app_test_plugin':{'event':'test_event','fail':true}}"};

    for (size_t i = 0; i < sizeof(plugins) / sizeof(plugins[0]); i++) {

        Env env = {0};
        testrun(env_open(&env, plugins[i]));
        testrun(0 == ov_app_plugins_count(env.api->plugins));
        testrun(!ov_app_is_registered(env.api->app, "test_event"));
        testrun(((loadable && (7 <= i)) ? 1 : 0) == env.calls[0]);

        // the API works without
        testrun(0 == ask(&env, "login", "user1"));

        // configured is not enabled
        testrun(module_is(&env, "ov_app_test_plugin", false));
        testrun(module_is(&env, "missing", false));
        testrun(env_close(&env));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_events);
    testrun_test(test_left_out);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
