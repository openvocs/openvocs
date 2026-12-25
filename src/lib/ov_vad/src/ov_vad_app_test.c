/***
        ------------------------------------------------------------------------

        Copyright (c) 2025 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_vad_app_test.c
        @author         Markus Töpfer

        @date           2025-01-10


        ------------------------------------------------------------------------
*/
#include "../include/ov_vad_core.h"
#include <ov_app/ov_app.h>
#include <ov_value/ov_value_api.h>
#include <stdbool.h>

/* A core which refuses to be freed, while core_free_refuses
 * (test_free_core_refused) */
static bool core_free_refuses = false;
static ov_vad_core *test_core_free(ov_vad_core *core) {
    return core_free_refuses ? core : ov_vad_core_free(core);
}
#define OV_VAD_APP_CORE_FREE test_core_free

/* The next message of this event cannot be sent */
static const char *event_not_sent = NULL;
static bool test_app_send(ov_app *self, int socket, const ov_value *msg) {

    if (!event_not_sent || !ov_value_api_event_is(msg, event_not_sent))
        return ov_app_send(self, socket, msg);

    event_not_sent = NULL;
    return false;
}

#define ov_app_send test_app_send
#include "ov_vad_app.c"
#undef ov_app_send

#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

static ov_event_loop *g_loop = 0;
static ov_io *g_io = 0;

/* (with the pid: another run on this host has its own) */
static const char *test_password_path(void) {

    static char path[100];
    snprintf(path, sizeof(path), "/tmp/ov_vad_app_test_password_%li", (long)getpid());
    return path;
}
#define TEST_PASSWORD_PATH test_password_path()
/* (with the pid: another run on this host has its own) */
static const char *test_wrong_password_path(void) {

    static char path[100];
    snprintf(path, sizeof(path), "/tmp/ov_vad_app_test_password_wrong_%li", (long)getpid());
    return path;
}
#define TEST_WRONG_PASSWORD_PATH test_wrong_password_path()

static bool write_file(char const *path, char const *content) {

    FILE *fp = fopen(path, "w");
    if (!fp)
        return false;

    fputs(content, fp);
    fclose(fp);
    return true;
}

static ov_vad_app *app_create(void) {

    if (0 == g_loop) {
        g_loop = ov_event_loop_default(ov_event_loop_config_default());
    }

    if (0 == g_io) {
        g_io = ov_io_create((ov_io_config){.loop = g_loop});
    }

    /* Nobody listens there - the app keeps on trying to connect */
    ov_socket_configuration manager = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    ov_vad_app_config config = (ov_vad_app_config){
        .loop = g_loop,
        .io = g_io,
        .manager = manager,
    };

    if (!write_file(TEST_PASSWORD_PATH, "secret\n"))
        return NULL;

    strncpy(config.login.path, TEST_PASSWORD_PATH, PATH_MAX - 1);

    return ov_vad_app_create(config);
}

/*----------------------------------------------------------------------------*/

static ov_value *json_from_string(char const *str) {
    return ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
}

/*----------------------------------------------------------------------------*/

/**
 * What the manager answers if asked for its loops
 */
static ov_value *loops_response(char const *loop1, int port1,
                                     char const *loop2, int port2) {

    char str[1024] = {0};

    snprintf(str, sizeof(str),
             "{\"event\":\"loops\",\"response\":{\"loops\":{"
             "\"%s\":{\"id\":\"%s\",\"multicast\":{\"host\":"
             "\"239.255.255.255\",\"port\":%i}},"
             "\"%s\":{\"id\":\"%s\",\"multicast\":{\"host\":"
             "\"239.255.255.255\",\"port\":%i}}}}}",
             loop1, loop1, port1, loop2, loop2, port2);

    return json_from_string(str);
}

/*----------------------------------------------------------------------------*/

static int dynamic_port(void) {

    return ov_socket_load_dynamic_port(
               (ov_socket_configuration){.type = UDP,
                                         .host = "239.255.255.255"})
        .port;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_vad_app_create(void) {

    testrun(0 == ov_vad_app_create((ov_vad_app_config){0}));

    ov_vad_app *app = app_create();
    testrun(0 != app);

    // No loop, no io
    testrun(0 == ov_vad_app_create((ov_vad_app_config){.io = g_io}));
    testrun(0 == ov_vad_app_create((ov_vad_app_config){.loop = g_loop}));

    testrun(ov_vad_app_cast(app));
    testrun(0 != app->vad);
    testrun(0 != app->app);

    // Not connected to the manager
    testrun(0 > app->socket);

    ov_vad_app_config config = app->config;

    // No manager or no password: it ran, but never told anybody anything

    ov_vad_app_config invalid = config;
    invalid.manager.host[0] = 0;
    testrun(0 == ov_vad_app_create(invalid));

    invalid = config;
    invalid.login.path[0] = 0;
    testrun(0 == ov_vad_app_create(invalid));

    invalid = config;
    strcpy(invalid.login.path, "/nonexistent/password");
    testrun(0 == ov_vad_app_create(invalid));

    testrun(0 == ov_vad_app_free(app));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_app_free(void) {

    testrun(0 == ov_vad_app_free(0));

    uint16_t no_app = 0;
    testrun((void *)&no_app == (void *)ov_vad_app_free((void *)&no_app));

    ov_vad_app *app = app_create();
    testrun(0 != app);
    testrun(0 == ov_vad_app_free(app));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The core refuses to be freed from within its callback (ov_vad_core_free),
 * which the test cannot get into: it is a core which refuses
 * (test_core_free) */

int test_free_core_refused(void) {

    /* The core refused to go (the app was freed from within the callback
     * of its core) and the app was freed anyway: the core leaked, and its
     * callback pointed to the app which was gone. It is refused as a
     * whole. */

    ov_vad_app *app = app_create();
    testrun(0 != app);

    ov_vad_core *vad = app->vad;
    ov_app *event_app = app->app;
    ov_dict *told_on = app->told_on;

    core_free_refuses = true;
    ov_vad_app *returned = ov_vad_app_free(app);
    core_free_refuses = false;

    testrun(app == returned);

    // the app is as it was
    testrun(app == ov_vad_app_cast(app));
    testrun(vad == app->vad);
    testrun(event_app == app->app);
    testrun(told_on == app->told_on);
    testrun(vad == ov_vad_core_cast(app->vad));

    testrun(0 == ov_vad_app_free(app));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_app_cast(void) {

    ov_vad_app *app = app_create();
    testrun(0 != app);

    testrun(0 == ov_vad_app_cast(0));
    testrun(app == ov_vad_app_cast(app));
    testrun(0 == ov_vad_app_cast(app->vad));

    testrun(0 == ov_vad_app_free(app));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_app_config_from_value(void) {

    ov_vad_app_config config = ov_vad_app_config_from_value(0);
    testrun(0 == config.manager.host[0]);
    testrun(0 == config.core.limits.frames_activate);

    char const *str =
        "{\"vad\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":40001,"
        "\"type\":\"TCP\"},"
        "\"vad\":{\"zero_crossings_rate_hertz\":7000,"
        "\"powerlevel_density_dbfs\":-35},"
        "\"limits\":{\"activate\":4,\"deactivate\":30},"
        "\"login\":{\"path\":\"/etc/openvocs/password\"}}}";

    ov_value *json = json_from_string(str);
    testrun(0 != json);

    config = ov_vad_app_config_from_value(json);

    testrun(0 == strcmp("127.0.0.1", config.manager.host));
    testrun(40001 == config.manager.port);
    testrun(TCP == config.manager.type);
    testrun(4 == config.core.limits.frames_activate);
    testrun(30 == config.core.limits.frames_deactivate);
    testrun(7000 == config.core.vad.zero_crossings_rate_threshold_hertz);
    testrun(-35 == config.core.vad.powerlevel_density_threshold_db);
    testrun(0 == strcmp("/etc/openvocs/password", config.login.path));

    // The same without the object around
    config = ov_vad_app_config_from_value(ov_value_pointer_get(json, "/vad"));

    testrun(40001 == config.manager.port);
    testrun(4 == config.core.limits.frames_activate);
    testrun(-35 == config.core.vad.powerlevel_density_threshold_db);

    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cb_loops(void) {

    ov_vad_app *app = app_create();
    testrun(0 != app);

    int port1 = dynamic_port();
    int port2 = dynamic_port();
    int port3 = dynamic_port();

    ov_value *msg = loops_response("loop1", port1, "loop2", port2);
    testrun(0 != msg);

    cb_loops(app, "loops", 1, msg);
    testrun(2 == ov_vad_core_count_loops(app->vad));

    // The manager tells its loops on each connect: They are not added again
    for (size_t i = 0; i < 5; ++i) {
        cb_loops(app, "loops", 1, msg);
    }

    testrun(2 == ov_vad_core_count_loops(app->vad));

    msg = ov_value_free(msg);

    // One loop is gone, another one is new
    msg = loops_response("loop1", port1, "loop3", port3);
    testrun(0 != msg);

    cb_loops(app, "loops", 1, msg);
    testrun(2 == ov_vad_core_count_loops(app->vad));
    testrun(ov_vad_core_remove_loop(app->vad, "loop1"));
    testrun(!ov_vad_core_remove_loop(app->vad, "loop2"));
    testrun(ov_vad_core_remove_loop(app->vad, "loop3"));

    msg = ov_value_free(msg);

    // Not a response: The loops stay as they are
    msg = loops_response("loop1", port1, "loop2", port2);
    cb_loops(app, "loops", 1, msg);
    testrun(2 == ov_vad_core_count_loops(app->vad));
    msg = ov_value_free(msg);

    msg = json_from_string("{\"event\":\"loops\"}");
    cb_loops(app, "loops", 1, msg);
    msg = ov_value_free(msg);

    msg = json_from_string("{\"event\":\"loops\",\"response\":{}}");
    cb_loops(app, "loops", 1, msg);
    msg = ov_value_free(msg);

    cb_loops(app, "loops", 1, 0);
    cb_loops(0, "loops", 1, 0);

    testrun(2 == ov_vad_core_count_loops(app->vad));

    // Told by the manager on its own, once they are changed
    msg = loops_response("loop1", port1, "loop3", port3);
    ov_value *changed = json_from_string("{\"event\":\"loops\"}");
    testrun(ov_value_object_set(changed, "parameter",
                                ov_value_object_remove(msg, "response")));
    cb_loops(app, "loops", 1, changed);
    testrun(2 == ov_vad_core_count_loops(app->vad));
    testrun(!ov_vad_core_remove_loop(app->vad, "loop2"));
    testrun(ov_vad_core_remove_loop(app->vad, "loop3"));
    changed = ov_value_free(changed);
    msg = ov_value_free(msg);

    // A loop without id or socket does not keep us from the others
    msg = json_from_string(
        "{\"event\":\"loops\",\"response\":{\"loops\":{"
        "\"a\":{\"multicast\":{\"host\":\"239.255.255.255\",\"port\":1}},"
        "\"b\":{\"id\":\"b\"},"
        "\"c\":17}}}");

    testrun(0 != msg);
    cb_loops(app, "loops", 1, msg);
    testrun(0 == ov_vad_core_count_loops(app->vad));
    msg = ov_value_free(msg);

    testrun(0 == ov_vad_app_free(app));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A manager telling `count` loops, on a unicast host which is not ours: the
 * VAD keeps such loops, without a socket */
static ov_value *many_loops_named(char const *prefix, size_t count) {

    ov_value *msg = json_from_string(
        "{\"event\":\"loops\",\"response\":{\"loops\":{}}}");
    ov_value *loops = ov_value_pointer_get(msg, "/response/loops");

    for (size_t i = 0; (0 != loops) && (i < count); ++i) {

        char name[32] = {0};
        snprintf(name, sizeof(name), "%s%zu", prefix, i);

        char str[256] = {0};
        snprintf(str, sizeof(str),
                 "{\"id\":\"%s\",\"multicast\":{\"host\":"
                 "\"192.0.2.1\",\"port\":%zu}}",
                 name, 10000 + i);

        if (!ov_value_object_set(loops, name, json_from_string(str))) {
            return ov_value_free(msg);
        }
    }

    return msg;
}

static ov_value *many_loops_response(size_t count) {

    return many_loops_named("loop", count);
}

/*----------------------------------------------------------------------------*/

int test_cb_loops_limit(void) {

    /* The manager could make us open any number of sockets */

    ov_vad_app *app = app_create();
    testrun(0 != app);

    size_t const counts[] = {OV_VAD_APP_MAX_LOOPS - 1, OV_VAD_APP_MAX_LOOPS,
                             OV_VAD_APP_MAX_LOOPS + 1, 3 * OV_VAD_APP_MAX_LOOPS};

    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i) {

        ov_value *msg = many_loops_response(counts[i]);
        testrun(0 != msg);

        cb_loops(app, "loops", 1, msg);
        msg = ov_value_free(msg);

        size_t expected = (counts[i] < OV_VAD_APP_MAX_LOOPS)
                              ? counts[i]
                              : OV_VAD_APP_MAX_LOOPS;
        testrun(expected == ov_vad_core_count_loops(app->vad));
    }

    /* The loops we listen to are kept, whatever the order of the loops of
     * the message: it decided which ones were kept, and the ones we
     * listened to were dropped for new ones. */

    testrun(0 == ov_vad_app_free(app));
    app = app_create();
    testrun(0 != app);

    char const *known[] = {"zknown0", "zknown1", "zknown2"};
    ov_value *msg = many_loops_response(0);
    ov_value *loops = ov_value_pointer_get(msg, "/response/loops");
    testrun(0 != loops);
    for (size_t i = 0; i < 3; ++i) {
        char str[256] = {0};
        snprintf(str, sizeof(str),
                 "{\"id\":\"%s\",\"multicast\":{\"host\":"
                 "\"192.0.2.2\",\"port\":%zu}}",
                 known[i], 20000 + i);
        testrun(ov_value_object_set(loops, known[i], json_from_string(str)));
    }
    cb_loops(app, "loops", 1, msg);
    testrun(3 == ov_vad_core_count_loops(app->vad));
    msg = ov_value_free(msg);

    // the same loops behind 3 * OV_VAD_APP_MAX_LOOPS new ones
    msg = many_loops_response(3 * OV_VAD_APP_MAX_LOOPS);
    loops = ov_value_pointer_get(msg, "/response/loops");
    testrun(0 != loops);
    for (size_t i = 0; i < 3; ++i) {
        char str[256] = {0};
        snprintf(str, sizeof(str),
                 "{\"id\":\"%s\",\"multicast\":{\"host\":"
                 "\"192.0.2.2\",\"port\":%zu}}",
                 known[i], 20000 + i);
        testrun(ov_value_object_set(loops, known[i], json_from_string(str)));
    }
    cb_loops(app, "loops", 1, msg);
    msg = ov_value_free(msg);

    testrun(OV_VAD_APP_MAX_LOOPS == ov_vad_core_count_loops(app->vad));
    for (size_t i = 0; i < 3; ++i) {
        testrun(ov_vad_core_has_loop(app->vad, known[i]));
    }

    /* Other loops instead of the ones before: the ones which are gone do not
     * count, though they are dropped at the end of the update */
    size_t const many = (3 * OV_VAD_APP_MAX_LOOPS) / 4;
    msg = many_loops_named("a", many);
    cb_loops(app, "loops", 1, msg);
    msg = ov_value_free(msg);
    testrun(many == ov_vad_core_count_loops(app->vad));
    msg = many_loops_named("b", many);
    cb_loops(app, "loops", 1, msg);
    msg = ov_value_free(msg);
    testrun(many == ov_vad_core_count_loops(app->vad));
    testrun(ov_vad_core_has_loop(app->vad, "b0"));
    testrun(!ov_vad_core_has_loop(app->vad, "a0"));

    /* The limit at work: what is beyond it is told once */

    testrun(0 == ov_vad_app_free(app));
    app = app_create();
    testrun(0 != app);

    int port = dynamic_port();
    msg = loops_response("loop1", port, "loop2", port + 1);
    testrun(0 != msg);

    ov_value *loop1 = ov_value_pointer_get(msg, "/response/loops/loop1");
    ov_value *loop2 = ov_value_pointer_get(msg, "/response/loops/loop2");

    loops_update update = {.app = app, .max_loops = 1};

    // the walk of the new loops: nothing beyond the limit is counted as kept
    testrun(add_loop_vad("loop1", loop1, &update));
    testrun(1 == update.loops);
    testrun(0 == update.ignored);
    testrun(add_loop_vad("loop2", loop2, &update));
    testrun(1 == update.loops);
    testrun(1 == update.ignored);
    testrun(add_loop_vad("loop2", loop2, &update));
    testrun(1 == update.loops);
    testrun(2 == update.ignored);
    testrun(1 == ov_vad_core_count_loops(app->vad));

    // a loop which is known is not one of the new ones, and the other way
    testrun(add_loop_vad("loop1", loop1, &update));
    testrun(1 == update.loops);
    testrun(2 == update.ignored);
    update = (loops_update){.app = app, .known = true, .max_loops = 1};
    testrun(add_loop_vad("loop2", loop2, &update));
    testrun(0 == update.loops);
    testrun(0 == update.ignored);
    testrun(add_loop_vad("loop1", loop1, &update));
    testrun(1 == update.loops);

    testrun(ov_vad_core_has_loop(app->vad, "loop1"));
    testrun(!ov_vad_core_has_loop(app->vad, "loop2"));
    testrun(!ov_vad_core_has_loop(app->vad, 0));
    testrun(!ov_vad_core_has_loop(0, "loop1"));

    msg = ov_value_free(msg);
    testrun(0 == ov_vad_app_free(app));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cb_register(void) {

    ov_vad_app *app = app_create();
    testrun(0 != app);

    ov_vad_config before = ov_vad_core_get_vad(app->vad);
    testrun(0 != before.zero_crossings_rate_threshold_hertz);

    // The manager tells the thresholds
    ov_value *msg =
        json_from_string("{\"event\":\"register\",\"response\":{\"vad\":{"
                         "\"zero_crossings_rate_hertz\":3000,"
                         "\"powerlevel_density_dbfs\":-25}}}");

    testrun(0 != msg);

    cb_register(app, "register", 1, msg);
    msg = ov_value_free(msg);

    ov_vad_config vad = ov_vad_core_get_vad(app->vad);
    testrun(3000 == vad.zero_crossings_rate_threshold_hertz);
    testrun(-25 == vad.powerlevel_density_threshold_db);

    // A manager which tells none leaves us with ours
    msg = json_from_string("{\"event\":\"register\",\"response\":{}}");
    testrun(0 != msg);

    cb_register(app, "register", 1, msg);
    msg = ov_value_free(msg);

    vad = ov_vad_core_get_vad(app->vad);
    testrun(3000 == vad.zero_crossings_rate_threshold_hertz);
    testrun(-25 == vad.powerlevel_density_threshold_db);

    // Not a response
    msg = json_from_string("{\"event\":\"register\",\"parameter\":{\"vad\":{"
                           "\"zero_crossings_rate_hertz\":1}}}");
    testrun(0 != msg);

    cb_register(app, "register", 1, msg);
    msg = ov_value_free(msg);

    vad = ov_vad_core_get_vad(app->vad);
    testrun(3000 == vad.zero_crossings_rate_threshold_hertz);

    testrun(0 == ov_vad_app_free(app));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_manager_socket(void) {

    ov_vad_app *app = app_create();
    testrun(0 != app);

    // Nobody to tell: Nothing happens
    testrun(0 > app->socket);
    io_vad(app, "loop1", true);
    io_vad(app, 0, true);
    io_vad(0, "loop1", true);

    // Only the socket of the manager makes us forget the manager
    app->socket = 17;

    cb_socket_close(app, 18);
    testrun(17 == app->socket);

    cb_socket_close(app, 17);
    testrun(0 > app->socket);

    cb_socket_close(0, 17);
    cb_socket_connected(0, 17);

    testrun(0 == ov_vad_app_free(app));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A manager the app connects to */

#define MAX_VADS 16

struct manager {

    ov_app *app;

    int socket; // the VAD at the manager
    size_t closed; // connections of VADs closed
    size_t registered;
    size_t loops_asked;
    bool refuse_register;
    bool refuse_loops;
    int loop_port;

    size_t vads;
    char vad_loop[MAX_VADS][32];
    bool vad_on[MAX_VADS];
};

static struct manager g_manager = {0};

static void manager_send(int socket, ov_value *out) {

    if (out) {
        ov_app_send(g_manager.app, socket, out);
    }

    out = ov_value_free(out);
}

static void manager_closed(void *userdata, int socket) {

    UNUSED(userdata);
    UNUSED(socket);
    ++g_manager.closed;
}

static bool closed_at_least(void *arg) {
    return g_manager.closed >= *(size_t *)arg;
}

static void manager_register(void *userdata, const char *name, int socket,
                             const ov_value *input) {

    UNUSED(userdata);
    UNUSED(name);

    g_manager.socket = socket;
    ++g_manager.registered;

    manager_send(socket,
                 g_manager.refuse_register
                     ? ov_value_api_create_error_response(input, 1, "refused")
                     : ov_value_api_create_success_response(input));
}

static void manager_loops(void *userdata, const char *name, int socket,
                          const ov_value *input) {

    UNUSED(userdata);
    UNUSED(name);

    ++g_manager.loops_asked;

    if (g_manager.refuse_loops) {
        manager_send(socket,
                     ov_value_api_create_error_response(input, 1, "refused"));
        return;
    }

    char str[300] = {0};
    snprintf(str, sizeof(str),
             "{\"loop1\":{\"id\":\"loop1\",\"multicast\":{\"host\":"
             "\"239.255.255.255\",\"port\":%i}}}",
             g_manager.loop_port);

    ov_value *out = ov_value_api_create_success_response(input);
    ov_value *loops = json_from_string(str);

    if (!ov_value_object_set(ov_value_api_get_response(out), OV_KEY_LOOPS,
                            loops)) {
        loops = ov_value_free(loops);
    }

    manager_send(socket, out);
}

static void manager_vad(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    UNUSED(userdata);
    UNUSED(name);
    UNUSED(socket);

    if (g_manager.vads >= MAX_VADS) {
        return;
    }

    char const *loop = ov_value_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_LOOP));

    strncpy(g_manager.vad_loop[g_manager.vads], loop ? loop : "",
            sizeof(g_manager.vad_loop[0]) - 1);

    g_manager.vad_on[g_manager.vads] =
        ov_value_is_true(ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_ON));

    ++g_manager.vads;
}

/*----------------------------------------------------------------------------*/

static bool run_until(bool (*done)(void *), void *arg, uint64_t max_usecs) {

    for (uint64_t waited = 0; waited < max_usecs; waited += 10000) {

        if (done(arg)) {
            return true;
        }

        g_loop->run(g_loop, 10000);
    }

    return done(arg);
}

static bool never(void *arg) {
    UNUSED(arg);
    return false;
}

static bool loops_known(void *arg) {
    ov_vad_app *app = arg;
    return 1 == ov_vad_core_count_loops(app->vad);
}

static bool disconnected(void *arg) {
    ov_vad_app *app = arg;
    return 0 > app->socket;
}

static bool vads_at_least(void *arg) {
    return g_manager.vads >= *(size_t *)arg;
}

static bool registered_at_least(void *arg) {
    return g_manager.registered >= *(size_t *)arg;
}

static bool loops_asked_at_least(void *arg) {
    return g_manager.loops_asked >= *(size_t *)arg;
}

/*----------------------------------------------------------------------------*/

int test_manager_misses_nothing(void) {

    if (0 == g_loop) {
        g_loop = ov_event_loop_default(ov_event_loop_config_default());
    }

    ov_io *io = ov_io_create((ov_io_config){
        .loop = g_loop, .limits.reconnect_interval_usec = 300000});
    testrun(0 != io);

    g_manager = (struct manager){.socket = -1, .loop_port = dynamic_port()};

    // The manager only accepts VADs which logged in
    char const *password = TEST_PASSWORD_PATH;
    testrun(write_file(password, "secret\n"));
    testrun(write_file(TEST_WRONG_PASSWORD_PATH, "wrong\n"));

    ov_app_config manager_config = (ov_app_config){
        .loop = g_loop,
        .io = io,
        .events_in_loop = true,
        .callbacks.userdata = &g_manager,
        .callbacks.close = manager_closed,
    };

    strncpy(manager_config.peer.password_path, password, PATH_MAX - 1);

    g_manager.app = ov_app_create(manager_config);

    testrun(0 != g_manager.app);
    testrun(ov_app_register(g_manager.app, OV_KEY_REGISTER, &g_manager,
                                  manager_register));
    testrun(ov_app_register(g_manager.app, OV_KEY_LOOPS, &g_manager,
                                  manager_loops));
    testrun(ov_app_register(g_manager.app, OV_KEY_VAD, &g_manager,
                                  manager_vad));

    ov_socket_configuration manager = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    testrun(0 <= ov_app_open_listener(
                     g_manager.app, (ov_io_socket_config){.socket = manager}));

    ov_vad_app_config app_config = (ov_vad_app_config){
        .loop = g_loop,
        .io = io,
        .manager = manager,
    };

    // A wrong password: Not accepted - the VAD leaves and tries again

    strncpy(app_config.login.path, TEST_WRONG_PASSWORD_PATH, PATH_MAX - 1);
    ov_vad_app *app = ov_vad_app_create(app_config);

    testrun(0 != app);
    size_t closes = 2;
    testrun(run_until(closed_at_least, &closes, 5000000));
    testrun(0 == g_manager.registered);
    testrun(0 == ov_vad_app_free(app));
    run_until(never, 0, 100000);

    strncpy(app_config.login.path, password, PATH_MAX - 1);

    app = ov_vad_app_create(app_config);

    testrun(0 != app);

    // Connected, registered, loops known
    testrun(run_until(loops_known, app, 5000000));
    testrun(1 == g_manager.registered);
    testrun(1 == g_manager.loops_asked);
    testrun(0 <= app->socket);

    // The core tells loop1 is on
    io_vad(app, "loop1", true);
    size_t n = 1;
    testrun(run_until(vads_at_least, &n, 2000000));
    testrun(0 == strcmp("loop1", g_manager.vad_loop[0]));
    testrun(g_manager.vad_on[0]);

    // We lose the manager - and while gone, loop1 goes off
    testrun(ov_app_close(g_manager.app, g_manager.socket));
    testrun(run_until(disconnected, app, 2000000));

    io_vad(app, "loop1", false);
    // Never told to be on: Nothing to tell about
    io_vad(app, "loop2", true);
    io_vad(app, "loop2", false);

    // Once back, the manager learns loop1 is off - and nothing more
    n = 2;
    testrun(run_until(registered_at_least, &n, 5000000));
    testrun(run_until(vads_at_least, &n, 2000000));
    testrun(0 == strcmp("loop1", g_manager.vad_loop[1]));
    testrun(!g_manager.vad_on[1]);

    run_until(never, 0, 300000);
    testrun(2 == g_manager.vads);

    // Told off while connected: Not told again
    io_vad(app, "loop1", true);
    io_vad(app, "loop1", false);
    n = 4;
    testrun(run_until(vads_at_least, &n, 2000000));
    testrun(g_manager.vad_on[2]);
    testrun(!g_manager.vad_on[3]);

    testrun(ov_app_close(g_manager.app, g_manager.socket));

    n = 3;
    testrun(run_until(loops_asked_at_least, &n, 5000000));
    run_until(never, 0, 300000);
    testrun(4 == g_manager.vads);

    // A manager which refuses us is not asked for its loops
    g_manager.refuse_register = true;

    testrun(ov_app_close(g_manager.app, g_manager.socket));

    n = 4;
    testrun(run_until(registered_at_least, &n, 5000000));
    run_until(never, 0, 300000);
    testrun(3 == g_manager.loops_asked);

    // ... it leaves and tries again, once accepted it asks for the loops
    n = 6;
    testrun(run_until(registered_at_least, &n, 5000000));
    g_manager.refuse_register = false;
    n = 4;
    testrun(run_until(loops_asked_at_least, &n, 5000000));

    // The same if it does not tell them: it was never asked again
    g_manager.refuse_loops = true;
    testrun(ov_app_close(g_manager.app, g_manager.socket));
    n = 6;
    testrun(run_until(loops_asked_at_least, &n, 10000000));
    testrun(1 == ov_vad_core_count_loops(app->vad));
    g_manager.refuse_loops = false;
    n = 7;
    testrun(run_until(loops_asked_at_least, &n, 10000000));

    // Nor if it cannot be asked: it connects again
    size_t registered = g_manager.registered;
    event_not_sent = OV_KEY_REGISTER;
    testrun(ov_app_close(g_manager.app, g_manager.socket));
    n = 8;
    testrun(run_until(loops_asked_at_least, &n, 10000000));
    testrun(!event_not_sent);
    testrun(registered + 1 == g_manager.registered);

    event_not_sent = OV_KEY_LOOPS;
    testrun(ov_app_close(g_manager.app, g_manager.socket));
    n = 9;
    testrun(run_until(loops_asked_at_least, &n, 10000000));
    testrun(!event_not_sent);
    testrun(registered + 3 == g_manager.registered);

    g_manager.refuse_register = true;

    // Still knows its loops
    testrun(1 == ov_vad_core_count_loops(app->vad));

    testrun(0 == ov_vad_app_free(app));
    g_manager.app = ov_app_free(g_manager.app);
    io = ov_io_free(io);
    unlink(password);
    unlink(TEST_WRONG_PASSWORD_PATH);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_callbacks_without_manager(void) {

    ov_vad_app *app = app_create();
    testrun(0 != app);

    uint16_t no_app = 0;

    // The set of loops told to be on: Each loop once
    testrun(0 == ov_dict_count(app->told_on));
    told_on_set(app->told_on, "loop1");
    told_on_set(app->told_on, "loop1");
    told_on_set(app->told_on, "loop2");
    testrun(2 == ov_dict_count(app->told_on));
    testrun(ov_dict_is_set(app->told_on, "loop1"));
    testrun(ov_dict_is_set(app->told_on, "loop2"));
    testrun(ov_dict_del(app->told_on, "loop1"));
    testrun(ov_dict_del(app->told_on, "loop2"));

    // Nobody connected: Nothing is sent, nothing is remembered as told
    testrun(0 > app->socket);
    testrun(!send_vad(app, "loop1", true));
    testrun(!send_vad(app, "loop1", false));

    io_vad(app, "loop1", true);
    io_vad(&no_app, "loop1", true);
    testrun(0 == ov_dict_count(app->told_on));

    // A socket nothing can be sent to: still nothing is remembered
    app->socket = 1023;
    io_vad(app, "loop1", true);
    testrun(0 == ov_dict_count(app->told_on));
    io_vad(app, "loop1", false);
    testrun(0 == ov_dict_count(app->told_on));
    app->socket = -1;

    // Telling a loop is off which was told to be on:
    // not if it is on still ...
    told_on_set(app->told_on, "loop1");
    testrun(tell_off_if_not_on("loop1", 0, app));
    testrun(1 == ov_dict_count(app->told_on));

    // ... not without key or app ...
    testrun(tell_off_if_not_on(0, 0, app));
    testrun(tell_off_if_not_on("loop2", 0, 0));
    testrun(tell_off_if_not_on("loop2", 0, &no_app));
    testrun(1 == ov_dict_count(app->told_on));
    testrun(!ov_dict_is_set(app->told_on, "loop2"));

    // ... and if it cannot be told, it is kept for the next connect
    testrun(tell_off_if_not_on("loop2", 0, app));
    testrun(2 == ov_dict_count(app->told_on));
    testrun(ov_dict_is_set(app->told_on, "loop2"));

    // The manager is connected: We remember where
    cb_socket_connected(&no_app, 1022);
    testrun(0 > app->socket);
    cb_socket_connected(app, 1022);
    testrun(1022 == app->socket);
    cb_socket_close(&no_app, 1022);
    testrun(1022 == app->socket);
    cb_socket_close(app, 1022);
    testrun(0 > app->socket);

    // Responses to our registration which are none
    ov_vad_config before = ov_vad_core_get_vad(app->vad);

    ov_value *msg =
        json_from_string("{\"event\":\"register\",\"response\":{\"vad\":{"
                         "\"zero_crossings_rate_hertz\":3111,"
                         "\"powerlevel_density_dbfs\":-21}}}");
    testrun(0 != msg);

    cb_register(0, "register", 1, msg);
    cb_register(&no_app, "register", 1, msg);
    cb_register(app, 0, 1, msg);
    cb_register(app, "register", 1, 0);
    cb_register_response(0, 1, msg);
    cb_register_response(app, 1, 0);

    ov_vad_config vad = ov_vad_core_get_vad(app->vad);
    testrun(before.zero_crossings_rate_threshold_hertz ==
            vad.zero_crossings_rate_threshold_hertz);
    testrun(before.powerlevel_density_threshold_db ==
            vad.powerlevel_density_threshold_db);

    // That is one
    cb_register(app, "register", 1, msg);
    msg = ov_value_free(msg);

    vad = ov_vad_core_get_vad(app->vad);
    testrun(3111 == vad.zero_crossings_rate_threshold_hertz);
    testrun(-21 == vad.powerlevel_density_threshold_db);

    // The manager refuses us: its thresholds - if any - are not taken
    msg = json_from_string(
        "{\"event\":\"register\",\"error\":{\"code\":5000,"
        "\"description\":\"no\"},\"response\":{\"vad\":{"
        "\"zero_crossings_rate_hertz\":4222,"
        "\"powerlevel_density_dbfs\":-33}}}");
    testrun(0 != msg);
    testrun(0 != ov_value_api_get_error(msg));

    cb_register(app, "register", 1, msg);
    msg = ov_value_free(msg);

    msg = json_from_string("{\"event\":\"register\",\"error\":{\"code\":5000,"
                           "\"description\":\"no\"}}");
    testrun(0 != msg);
    cb_register(app, "register", 1, msg);
    msg = ov_value_free(msg);

    vad = ov_vad_core_get_vad(app->vad);
    testrun(3111 == vad.zero_crossings_rate_threshold_hertz);
    testrun(-21 == vad.powerlevel_density_threshold_db);

    // Loops
    int port1 = dynamic_port();
    int port2 = dynamic_port();

    msg = loops_response("loop1", port1, "loop2", port2);
    testrun(0 != msg);

    cb_loops(&no_app, "loops", 1, msg);
    cb_loops(app, 0, 1, msg);
    testrun(0 == ov_vad_core_count_loops(app->vad));

    ov_value *loop1 = ov_value_pointer_get(msg, "/response/loops/loop1");
    testrun(0 != loop1);

    loops_update update = {.app = app, .max_loops = 10};
    loops_update update_no_app = {.app = (void *)&no_app, .max_loops = 10};

    testrun(add_loop_vad(0, loop1, &update));
    testrun(add_loop_vad("loop1", loop1, 0));
    testrun(add_loop_vad("loop1", loop1, &update_no_app));
    testrun(0 == ov_vad_core_count_loops(app->vad));

    testrun(add_loop_vad("loop1", loop1, &update));
    testrun(1 == ov_vad_core_count_loops(app->vad));

    cb_loops(app, "loops", 1, msg);
    testrun(2 == ov_vad_core_count_loops(app->vad));
    msg = ov_value_free(msg);

    // What was not told to be off because nobody was there, is kept still:
    // none of the loops is on
    testrun(2 == ov_dict_count(app->told_on));
    testrun(ov_dict_is_set(app->told_on, "loop1"));
    testrun(ov_dict_is_set(app->told_on, "loop2"));

    // The manager refuses to tell its loops: ours stay as they are
    msg = json_from_string(
        "{\"event\":\"loops\",\"error\":{\"code\":5000,"
        "\"description\":\"no\"},\"response\":{\"loops\":{}}}");
    testrun(0 != msg);

    cb_loops(app, "loops", 1, msg);
    msg = ov_value_free(msg);
    testrun(2 == ov_vad_core_count_loops(app->vad));

    // Loops which are no object
    msg = json_from_string("{\"event\":\"loops\",\"response\":{\"loops\":[]}}");
    testrun(0 != msg);
    cb_loops(app, "loops", 1, msg);
    msg = ov_value_free(msg);
    testrun(2 == ov_vad_core_count_loops(app->vad));

    // An empty object drops them all
    msg = json_from_string("{\"event\":\"loops\",\"response\":{\"loops\":{}}}");
    testrun(0 != msg);
    cb_loops(app, "loops", 1, msg);
    msg = ov_value_free(msg);
    testrun(0 == ov_vad_core_count_loops(app->vad));

    testrun(!register_callbacks(0));

    testrun(0 == ov_vad_app_free(app));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cleanup(void) {

    g_io = ov_io_free(g_io);
    g_loop = ov_event_loop_free(g_loop);
    unlink(TEST_PASSWORD_PATH);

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
    testrun_test(test_ov_vad_app_create);
    testrun_test(test_ov_vad_app_free);
    testrun_test(test_free_core_refused);
    testrun_test(test_ov_vad_app_cast);
    testrun_test(test_ov_vad_app_config_from_value);
    testrun_test(test_cb_loops);
    testrun_test(test_cb_loops_limit);
    testrun_test(test_cb_register);
    testrun_test(test_manager_socket);
    testrun_test(test_manager_misses_nothing);
    testrun_test(test_callbacks_without_manager);
    testrun_test(test_cleanup);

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
