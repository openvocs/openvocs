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
        @file           ov_vocs_backend_test.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>
#include "ov_vocs_backend.c"

#include <ov_app/ov_app.h>
#include <ov_mixer/ov_mixer_app.h>
#include <ov_test/ov_test.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#define PASSWORD_FILE "/tmp/ov_vocs_backend_test_password"
#define WRONG_FILE "/tmp/ov_vocs_backend_test_wrong"

/*
 *      ------------------------------------------------------------------------
 *
 *      WHAT THE BACKEND TOLD
 *
 *      ------------------------------------------------------------------------
 */

typedef struct Told {

    int count;
    int errors;
    int lost;
    int answers_at_lost; // count when the last one was lost

    // the last answer
    ov_vocs_backend_request request;
    char uuid[100];
    char user[100];
    char loop[100];
    uint8_t volume;
    uint64_t code;
    bool state;

    char order[1000]; // uuid of each answer
    char last_lost[100];

    // if set, a user who lost its mixer acquires another one at once
    ov_vocs_backend *again;

} Told;

/* Written by the callbacks, which are called by several threads. The tests read
 * a copy (Env.told), see told_update. */
static Told g_told;
static ov_thread_lock g_lock; // see env_open

static ov_mixer_forward forward(void) {

    return (ov_mixer_forward){
        .socket = {.host = "127.0.0.1", .port = 23456, .type = UDP},
        .ssrc = 1234,
        .payload_type = 100};
}

static void on_response(void *userdata,
                        const ov_vocs_backend_response *response) {

    if (userdata != &g_told) abort();

    // a description for an error only
    if ((0 == response->result.error_code) !=
        (NULL == response->result.message))
        abort();

    ov_thread_lock_lock(&g_lock);
    Told *told = &g_told;
    told->count++;
    if (0 != response->result.error_code) told->errors++;
    told->request = response->request;
    told->code = response->result.error_code;
    told->volume = response->volume;
    told->state = ov_value_is_object(response->state);
    snprintf(told->uuid, sizeof(told->uuid), "%s", response->uuid);
    snprintf(told->user, sizeof(told->user), "%s", response->user);
    snprintf(told->loop, sizeof(told->loop), "%s",
             response->loop ? response->loop : "");
    strncat(told->order, response->uuid,
            sizeof(told->order) - strlen(told->order) - 1);
    ov_thread_lock_unlock(&g_lock);
}

static void on_lost(void *userdata, const char *user) {

    if (userdata != &g_told) abort();

    ov_thread_lock_lock(&g_lock);
    g_told.lost++;
    g_told.answers_at_lost = g_told.count;
    snprintf(g_told.last_lost, sizeof(g_told.last_lost), "%s", user);
    ov_vocs_backend *again = g_told.again;
    ov_thread_lock_unlock(&g_lock);

    if (again && !ov_vocs_backend_acquire(again, "again", user, forward()))
        abort();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ENVIRONMENT
 *
 *      ------------------------------------------------------------------------
 */

typedef struct Env {

    ov_event_loop *loop;
    ov_io *io;
    ov_socket_configuration socket;
    ov_vocs_backend *backend;
    Told told; // copy of g_told

} Env;

static void told_update(Env *env) {

    ov_thread_lock_lock(&g_lock);
    env->told = g_told;
    ov_thread_lock_unlock(&g_lock);
}

static bool write_file(const char *path, const char *content) {

    FILE *file = fopen(path, "w");
    if (!file) return false;
    bool ok = (EOF != fputs(content, file));
    ok = (0 == fclose(file)) && ok;
    return ok && (0 == chmod(path, 0600));
}

static ov_vocs_backend_config env_config(Env *env) {

    return (ov_vocs_backend_config){.loop = env->loop,
                                    .io = env->io,
                                    .listener.socket = env->socket,
                                    .password.path = PASSWORD_FILE,
                                    .callback = {.userdata = &g_told,
                                                 .mixer.lost = on_lost,
                                                 .response = on_response}};
}

static bool env_open(Env *env, uint64_t request_usec, bool configure) {

    *env = (Env){0};
    g_told = (Told){0};
    if (!ov_thread_lock_init(&g_lock, LOCK_USEC)) return false;

    if (!write_file(PASSWORD_FILE, "some password\n") ||
        !write_file(WRONG_FILE, "wrong password\n"))
        return false;

    env->loop = ov_event_loop_default(ov_event_loop_config_default());
    env->io = ov_io_create((ov_io_config){
        .loop = env->loop, .limits.reconnect_interval_usec = 50000});
    env->socket = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    ov_vocs_backend_config config = env_config(env);
    config.limits.request_usec = request_usec;
    config.mixer.configure = configure;
    config.mixer.config.normalize_input = true;
    env->backend = ov_vocs_backend_create(config);

    return NULL != env->backend;
}

static bool env_close(Env *env) {

    bool ok = (NULL == ov_vocs_backend_free(env->backend));
    ok = (NULL == ov_io_free(env->io)) && ok;
    ok = (NULL == ov_event_loop_free(env->loop)) && ok;
    ok = ov_thread_lock_clear(&g_lock) && ok;
    unlink(PASSWORD_FILE);
    unlink(WRONG_FILE);
    return ok;
}

static void env_run(Env *env, uint64_t usec) {

    uint64_t end = ov_time_get_abs_timeout_usec(usec);
    while (ov_time_get_abs_timeout_usec(0) < end)
        ov_event_loop_run(env->loop, 5000);

    told_update(env);
}

/* Run the loop until condition is true, for 10 seconds at most */
#define WAIT(env, condition)                                                   \
    do {                                                                       \
        uint64_t end = ov_time_get_abs_timeout_usec(10 * 1000 * 1000);         \
        told_update(env);                                                      \
        while (!(condition) && (ov_time_get_abs_timeout_usec(0) < end)) {      \
            ov_event_loop_run((env)->loop, 5000);                              \
            told_update(env);                                                  \
        }                                                                      \
        testrun(condition);                                                    \
    } while (0)

static size_t mixers(const Env *env) {
    return ov_vocs_backend_count_mixers(env->backend).mixers;
}

static size_t used(const Env *env) {
    return ov_vocs_backend_count_mixers(env->backend).used;
}

static bool has_mixer(const Env *env, const char *user) {
    return 0 == strcmp(user, ov_vocs_backend_get_mixer(env->backend, user).user);
}

static ov_mc_loop_data loop_data(const char *name, uint8_t percent) {

    ov_mc_loop_data data = {
        .socket = {.host = "224.0.0.100", .port = 23457, .type = UDP},
        .volume = percent};
    snprintf(data.name, sizeof(data.name), "%s", name);
    return data;
}

static bool acquire(Env *env, const char *uuid, const char *user) {
    return ov_vocs_backend_acquire(env->backend, uuid, user, forward());
}

/*----------------------------------------------------------------------------*/

/* A mixer which does what the test wants */
typedef struct Fake {

    ov_app *app;
    ov_id id;
    const char *type;
    int socket;

    ov_value *last; // last message received, but broker_login and configure
    int received;
    int configured;
    bool early; // anything else received before the configure
    bool closed;

    // answer everything, as a mixer does
    bool automatic;
    char user[100];
    int wrong; // messages for another user, see fake_automatic

} Fake;

/* The test names the loop as the user who joins it */
static void fake_automatic(Fake *fake, int socket, const ov_value *input) {

    if (ov_value_api_get_response(input)) return;

    const char *event = ov_value_api_get_event(input);
    const char *user = ov_mixer_msg_acquire_get_username(input);
    bool ok = true;

    if (0 == strcmp(event, OV_KEY_ACQUIRE)) {

        if (0 != fake->user[0]) fake->wrong++;
        snprintf(fake->user, sizeof(fake->user), "%s", user);

    } else if (0 == strcmp(event, OV_KEY_RELEASE)) {

        if (0 != strcmp(fake->user, user)) fake->wrong++;
        fake->user[0] = 0;

    } else if (0 == strcmp(event, OV_KEY_JOIN)) {

        if (0 != strcmp(fake->user, user)) fake->wrong++;
    }

    ov_value *out = ov_value_api_create_success_response(input);
    if (!ov_app_send(fake->app, socket, out)) ok = false;
    ov_value_free(out);
    if (!ok) fake->wrong++;
}

static void fake_event(void *userdata, const char *name, int socket,
                       const ov_value *input) {

    Fake *fake = userdata;

    if (0 == strcmp(name, OV_KEY_CONFIGURE)) {
        fake->configured++;
        if (!ov_mixer_msg_configure_from_value(input).normalize_input) abort();
        return;
    }

    if (!fake->configured && (0 != strcmp(name, OV_KEY_REGISTER)))
        fake->early = true;

    if (fake->automatic) fake_automatic(fake, socket, input);

    /* The mixer is used before its register is answered: a request may be
     * here first, and is the last one still */
    if ((0 == strcmp(name, OV_KEY_REGISTER)) && fake->last &&
        !ov_value_api_get_response(fake->last) &&
        !ov_value_api_event_is(fake->last, OV_KEY_REGISTER)) {
        fake->received++;
        return;
    }

    fake->last = ov_value_free(fake->last);
    ov_value_copy((void **)&fake->last, input);
    fake->received++;
}

static void fake_closed(void *userdata, int socket) {

    UNUSED(socket);
    Fake *fake = userdata;
    fake->closed = true;
}

static void fake_connected(void *userdata, int socket) {

    Fake *fake = userdata;
    fake->socket = socket;

    ov_value *msg = ov_mixer_msg_register(fake->id, fake->type);
    ov_app_send(fake->app, socket, msg);
    ov_value_free(msg);
}

static bool fake_open(Fake *fake, Env *env, const char *password,
                      const char *id, const char *type) {

    *fake = (Fake){.socket = -1, .type = type ? type : OV_KEY_AUDIO};

    if (id)
        ov_id_set(fake->id, id);
    else
        ov_id_fill_with_uuid(fake->id);

    ov_app_config config = {.loop = env->loop,
                            .io = env->io,
                            .events_in_loop = true,
                            .name = "fake",
                            .callbacks.userdata = fake,
                            .callbacks.close = fake_closed,
                            .callbacks.connected = fake_connected};

    if (password)
        snprintf(config.peer.login_path, sizeof(config.peer.login_path), "%s", password);

    fake->app = ov_app_create(config);
    if (!fake->app) return false;

    for (size_t i = 0; i < EVENTS; i++)
        if (!ov_app_register(fake->app, events[i], fake, fake_event))
            return false;

    if (!ov_app_register(fake->app, OV_KEY_REGISTER, fake, fake_event) ||
        !ov_app_register(fake->app, OV_KEY_CONFIGURE, fake, fake_event))
        return false;

    ov_app_open_connection(fake->app,
                                 (ov_io_socket_config){.socket = env->socket});
    return true;
}

static void fake_close(Fake *fake) {

    fake->app = ov_app_free(fake->app);
    fake->last = ov_value_free(fake->last);
}

/* Answer the last message, which has to be event */
static bool fake_answer(Fake *fake, const char *event, bool ok) {

    if (!ov_value_api_event_is(fake->last, event)) return false;

    ov_value *out =
        ok ? ov_value_api_create_success_response(fake->last)
           : ov_value_api_create_error_response(fake->last, 4711, "refused");

    bool sent = ov_app_send(fake->app, fake->socket, out);
    ov_value_free(out);
    return sent;
}

/* Wait for the next message, which has to be event, and answer it */
#define ANSWER(env, fake, event, ok)                                           \
    do {                                                                       \
        WAIT(env, ov_value_api_event_is((fake)->last, event) &&                \
                      !ov_value_api_get_response((fake)->last));               \
        testrun(fake_answer(fake, event, ok));                                 \
        (fake)->last = ov_value_free((fake)->last);                            \
    } while (0)

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_vocs_backend_config_from_value(void) {

    ov_value *val = ov_value_json_decode(
        "{\"backend\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":12346,"
        "\"type\":\"TCP\"},\"password\":{\"path\":\"/some/file\"},"
        "\"mixer\":{\"normalize_input\":true,\"agc\":{\"enabled\":true}},"
        "\"limits\":{\"request_usec\":1234,\"threads\":3}}}");
    testrun(val);

    for (size_t i = 0; i < 2; i++) {

        // the top level is read if there is no "backend"
        ov_vocs_backend_config config = ov_vocs_backend_config_from_value(
            i ? ov_value_object_get(val, "backend") : val);
        testrun(0 == strcmp("127.0.0.1", config.listener.socket.host));
        testrun(12346 == config.listener.socket.port);
        testrun(TCP == config.listener.socket.type);
        testrun(0 == strcmp("/some/file", config.password.path));
        testrun(config.mixer.configure);
        testrun(config.mixer.config.agc.enabled);
        testrun(1234 == config.limits.request_usec);
        testrun(3 == config.limits.threads);
    }
    val = ov_value_free(val);

    val = ov_value_json_decode("{\"limits\":{\"request_usec\":-1}}");
    ov_vocs_backend_config config = ov_vocs_backend_config_from_value(val);
    testrun(0 == config.limits.request_usec);
    testrun(0 == config.password.path[0]);
    testrun(!config.mixer.configure);
    val = ov_value_free(val);

    // too long, or no number: the default instead of another file or limit
    char path[2 * PATH_MAX] = {0};
    memset(path, 'a', sizeof(path) - 1);
    ov_value *inner = ov_value_object();
    testrun(ov_value_object_set(inner, "path", ov_value_string(path)));
    val = ov_value_json_decode("{\"limits\":{\"threads\":1.5}}");
    testrun(ov_value_object_set(val, "password", inner));
    config = ov_vocs_backend_config_from_value(val);
    testrun(0 == config.password.path[0]);
    testrun(0 == config.limits.threads);
    val = ov_value_free(val);

    config = ov_vocs_backend_config_from_value(NULL);
    testrun(0 == config.listener.socket.host[0]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Set once, before a thread waits for a timer: it reads loop->timer.set */
static atomic_bool no_timers = false;
static uint32_t (*timer_set_of_loop)(ov_event_loop *, uint64_t, void *,
                                     bool (*)(uint32_t, void *)) = NULL;

static uint32_t timer_or_none(ov_event_loop *self, uint64_t usec, void *data,
                         bool (*callback)(uint32_t id, void *data)) {

    if (atomic_load(&no_timers)) return OV_TIMER_INVALID;
    return timer_set_of_loop(self, usec, data, callback);
}

/* A loop without a timer: the checks (of requests not answered, ...) go on as
 * soon as it has one, they ended for good */
int test_timer(void) {

    Env env = {0};
    testrun(env_open(&env, 0, false));

    timer_set_of_loop = env.loop->timer.set;
    env.loop->timer.set = timer_or_none;
    atomic_store(&no_timers, true);
    timer_set(env.backend, 1000);
    testrun(OV_TIMER_INVALID == env.backend->timer);
    atomic_store(&no_timers, false);

    // (cb_check sets the next one)
    const uint64_t end = ov_time_get_abs_timeout_usec(10 * 1000 * 1000);
    while ((OV_TIMER_INVALID == env.backend->timer) &&
           (ov_time_get_abs_timeout_usec(0) < end))
        ov_event_loop_run(env.loop, 10000);
    testrun(OV_TIMER_INVALID != env.backend->timer);

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_backend_create(void) {

    Env env = {0};
    testrun(env_open(&env, 0, false));
    testrun(env.backend == ov_vocs_backend_cast(env.backend));
    testrun(!ov_vocs_backend_cast(NULL));
    testrun(DEFAULT_REQUEST_USEC == env.backend->config.limits.request_usec);

    testrun(NULL == ov_vocs_backend_create((ov_vocs_backend_config){0}));

    // the socket is in use
    ov_vocs_backend_config config = env_config(&env);
    testrun(NULL == ov_vocs_backend_create(config));

    config.listener.socket = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    ov_vocs_backend_config other = config;
    other.password.path[0] = 0;
    testrun(NULL == ov_vocs_backend_create(other));

    other = config;
    other.listener.socket.host[0] = 0;
    testrun(NULL == ov_vocs_backend_create(other));

    ov_vocs_backend *backend = ov_vocs_backend_create(config);
    testrun(backend);
    testrun(NULL == ov_vocs_backend_free(backend));
    testrun(NULL == ov_vocs_backend_free(NULL));

    // nobody there
    backend = env.backend;
    testrun(!acquire(&env, "1", "a"));
    testrun(!ov_vocs_backend_acquire(NULL, "1", "a", forward()));
    testrun(!ov_vocs_backend_forward(backend, "1", "a", forward()));
    testrun(!ov_vocs_backend_release(backend, "1", "a"));
    testrun(!ov_vocs_backend_join(backend, "1", "a", loop_data("l", 50)));
    testrun(!ov_vocs_backend_leave(backend, "1", "a", "l"));
    testrun(!ov_vocs_backend_volume(backend, "1", "a", "l", 50));
    testrun(!ov_vocs_backend_state(backend, "1", "a"));
    testrun(0 == mixers(&env));
    testrun(0 == ov_vocs_backend_count_mixers(NULL).mixers);
    testrun(0 == ov_vocs_backend_get_mixer(backend, "a").user[0]);
    testrun(0 == ov_vocs_backend_get_mixer(NULL, "a").user[0]);
    testrun(0 == env.told.count);

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_register(void) {

    Env env = {0};
    testrun(env_open(&env, 0, true));

    Fake fake = {0};

    // without login, and with a wrong one
    const char *password[] = {NULL, WRONG_FILE};

    for (size_t i = 0; i < 2; i++) {
        testrun(fake_open(&fake, &env, password[i], NULL, NULL));
        WAIT(&env, 0 < fake.received);
        testrun(OV_ERROR_CODE_AUTH == ov_value_api_get_error_code(fake.last));
        env_run(&env, 2 * CHECK_MAX_USEC);
        testrun(0 == mixers(&env));
        testrun(0 == fake.configured);
        fake_close(&fake);
    }

    // no mixer
    testrun(fake_open(&fake, &env, PASSWORD_FILE, NULL, "video"));
    WAIT(&env, 0 < fake.received);
    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            ov_value_api_get_error_code(fake.last));
    fake_close(&fake);

    testrun(fake_open(&fake, &env, PASSWORD_FILE, "one", NULL));
    WAIT(&env, 1 == mixers(&env));
    WAIT(&env, 1 == fake.configured);
    testrun(1 == fake.received);
    testrun(!ov_value_api_get_error(fake.last));

    // again, and as another one
    fake_connected(&fake, fake.socket);
    WAIT(&env, 2 == fake.received);
    testrun(!ov_value_api_get_error(fake.last));
    ov_id_set(fake.id, "two");
    fake_connected(&fake, fake.socket);
    WAIT(&env, 3 == fake.received);
    testrun(OV_ERROR_CODE_ALREADY_SET ==
            ov_value_api_get_error_code(fake.last));
    env_run(&env, 2 * CHECK_MAX_USEC);
    testrun(1 == mixers(&env));
    testrun(1 == fake.configured);

    // the mixer is back with a new connection: the old one is closed
    testrun(acquire(&env, "1", "a"));
    ANSWER(&env, &fake, OV_KEY_ACQUIRE, true);
    WAIT(&env, 1 == env.told.count);

    Fake back = {0};
    testrun(fake_open(&back, &env, PASSWORD_FILE, "one", NULL));
    WAIT(&env, fake.closed && (1 == mixers(&env)) && (1 == env.told.lost));
    testrun(!back.closed);
    testrun(0 == used(&env));

    fake_close(&fake);
    fake_close(&back);
    WAIT(&env, 0 == mixers(&env));
    testrun(1 == env.told.lost);

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The first login of the mixer is refused, and with it its only register */
int test_login_late(void) {

    Env env = {0};
    testrun(env_open(&env, 0, false));

    Fake fake = {0};
    testrun(fake_open(&fake, &env, WRONG_FILE, NULL, NULL));
    WAIT(&env, 0 < fake.received);
    testrun(OV_ERROR_CODE_AUTH == ov_value_api_get_error_code(fake.last));

    // it logs in again by itself
    testrun(write_file(WRONG_FILE, "some password\n"));
    WAIT(&env, 1 == mixers(&env));

    // the settings of the mixer are kept without config
    testrun(0 == fake.configured);

    fake_close(&fake);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_mixer_app *mixer_open(Env *env) {

    return ov_mixer_app_create((ov_mixer_app_config){.loop = env->loop,
                                                     .io = env->io,
                                                     .manager = env->socket,
                                                     .login.path =
                                                         PASSWORD_FILE});
}

#define ANSWERED(env, n, type, id, name, expect)                               \
    do {                                                                       \
        WAIT(env, n == (env)->told.count);                                     \
        testrun(type == (env)->told.request);                                  \
        testrun(0 == strcmp(id, (env)->told.uuid));                            \
        testrun(0 == strcmp(name, (env)->told.user));                          \
        testrun(expect == (0 == (env)->told.code));                            \
    } while (0)

/* The mixers of ov_mixer */
int test_mixers(void) {

    Env env = {0};
    testrun(env_open(&env, 0, true));
    ov_vocs_backend *backend = env.backend;
    Told *told = &env.told;

    ov_mixer_app *one = mixer_open(&env);
    ov_mixer_app *two = mixer_open(&env);
    testrun(one);
    testrun(two);
    WAIT(&env, 2 == mixers(&env));
    testrun(0 == used(&env));

    testrun(acquire(&env, "1", "a"));
    ANSWERED(&env, 1, OV_VOCS_BACKEND_ACQUIRE, "1", "a", true);
    testrun(has_mixer(&env, "a"));
    testrun(1 == used(&env));

    // has one
    testrun(!acquire(&env, "2", "a"));

    testrun(acquire(&env, "3", "b"));
    ANSWERED(&env, 2, OV_VOCS_BACKEND_ACQUIRE, "3", "b", true);
    testrun(ov_vocs_backend_get_mixer(backend, "a").socket !=
            ov_vocs_backend_get_mixer(backend, "b").socket);

    // none free
    testrun(!acquire(&env, "4", "c"));

    testrun(ov_vocs_backend_join(backend, "5", "a", loop_data("l", 50)));
    ANSWERED(&env, 3, OV_VOCS_BACKEND_JOIN, "5", "a", true);
    testrun(0 == strcmp("l", told->loop));
    testrun(50 == told->volume);

    testrun(ov_vocs_backend_volume(backend, "6", "a", "l", 70));
    ANSWERED(&env, 4, OV_VOCS_BACKEND_VOLUME, "6", "a", true);
    testrun(0 == strcmp("l", told->loop));
    testrun(70 == told->volume);

    testrun(ov_vocs_backend_state(backend, "7", "a"));
    ANSWERED(&env, 5, OV_VOCS_BACKEND_STATE, "7", "a", true);
    testrun(told->state);

    // joined by the other user only
    testrun(ov_vocs_backend_volume(backend, "8", "b", "l", 70));
    ANSWERED(&env, 6, OV_VOCS_BACKEND_VOLUME, "8", "b", false);

    testrun(ov_vocs_backend_leave(backend, "9", "a", "l"));
    ANSWERED(&env, 7, OV_VOCS_BACKEND_LEAVE, "9", "a", true);
    testrun(0 == strcmp("l", told->loop));

    testrun(ov_vocs_backend_forward(backend, "10", "a", forward()));
    ANSWERED(&env, 8, OV_VOCS_BACKEND_FORWARD, "10", "a", true);

    // free for others at once
    testrun(ov_vocs_backend_release(backend, "11", "a"));
    testrun(!has_mixer(&env, "a"));
    testrun(!ov_vocs_backend_release(backend, "12", "a"));
    testrun(acquire(&env, "13", "c"));
    testrun(ov_vocs_backend_join(backend, "14", "c", loop_data("l", 50)));
    WAIT(&env, 11 == told->count);
    testrun(1 == told->errors);
    testrun(strstr(told->order, "111314"));

    // refused without SSRC: the user has no mixer
    ov_mixer_forward invalid = forward();
    invalid.ssrc = 0;
    testrun(ov_vocs_backend_release(backend, "15", "c"));
    testrun(ov_vocs_backend_acquire(backend, "16", "d", invalid));
    ANSWERED(&env, 13, OV_VOCS_BACKEND_ACQUIRE, "16", "d", false);
    testrun(!has_mixer(&env, "d"));
    testrun(1 == used(&env));
    testrun(0 == told->lost);

    // both are gone, one of them without user
    testrun(NULL == ov_mixer_app_free(one));
    testrun(NULL == ov_mixer_app_free(two));
    WAIT(&env, 0 == mixers(&env));
    WAIT(&env, 1 == told->lost);
    testrun(0 == strcmp("b", told->last_lost));

    // freed while a mixer is connected
    one = mixer_open(&env);
    WAIT(&env, 1 == mixers(&env));
    testrun(acquire(&env, "17", "a"));
    env.backend = ov_vocs_backend_free(env.backend);
    testrun(NULL == env.backend);
    env_run(&env, 50000);
    testrun(13 == told->count);
    testrun(1 == told->lost);
    testrun(NULL == ov_mixer_app_free(one));
    testrun(env_close(&env));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* One request at a time, in the order of the calls */
int test_order(void) {

    Env env = {0};
    testrun(env_open(&env, 0, true));
    ov_vocs_backend *backend = env.backend;

    Fake fake = {0};
    testrun(fake_open(&fake, &env, PASSWORD_FILE, NULL, NULL));
    WAIT(&env, 1 == mixers(&env));

    testrun(acquire(&env, "1", "a"));
    testrun(ov_vocs_backend_join(backend, "2", "a", loop_data("a", 100)));
    testrun(ov_vocs_backend_release(backend, "3", "a"));
    testrun(acquire(&env, "4", "a"));
    testrun(ov_vocs_backend_release(backend, "5", "a"));
    testrun(acquire(&env, "6", "b"));
    testrun(ov_vocs_backend_volume(backend, "7", "b", "b", 10));

    WAIT(&env, 2 == fake.received);
    env_run(&env, 100000);
    testrun(2 == fake.received);
    testrun(0 == env.told.count);
    testrun(!fake.early);

    ANSWER(&env, &fake, OV_KEY_ACQUIRE, true);
    WAIT(&env, 3 == fake.received);
    testrun(100 == ov_mixer_msg_join_from_value(fake.last).volume);
    ANSWER(&env, &fake, OV_KEY_JOIN, true);
    ANSWER(&env, &fake, OV_KEY_RELEASE, true);

    // refused, but released meanwhile: the mixer is kept for the other user
    ANSWER(&env, &fake, OV_KEY_ACQUIRE, false);
    ANSWER(&env, &fake, OV_KEY_RELEASE, true);
    testrun(has_mixer(&env, "b"));
    WAIT(&env, ov_value_api_event_is(fake.last, OV_KEY_ACQUIRE));
    testrun(0 ==
            strcmp("b", ov_mixer_msg_acquire_get_username(fake.last)));
    ANSWER(&env, &fake, OV_KEY_ACQUIRE, true);

    // not in percent
    WAIT(&env, ov_value_api_event_is(fake.last, OV_KEY_VOLUME));
    testrun(ov_convert_from_vol_percent(10, 3) ==
            ov_mixer_msg_volume_get_volume(fake.last));
    ANSWER(&env, &fake, OV_KEY_VOLUME, true);

    WAIT(&env, 7 == env.told.count);
    testrun(1 == env.told.errors);
    testrun(has_mixer(&env, "b"));
    testrun(!fake.closed);

    fake_close(&fake);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_refused(void) {

    Env env = {0};
    testrun(env_open(&env, 0, true));
    ov_vocs_backend *backend = env.backend;

    Fake fake = {0};
    testrun(fake_open(&fake, &env, PASSWORD_FILE, NULL, NULL));
    WAIT(&env, 1 == mixers(&env));

    // the mixer stays
    testrun(acquire(&env, "1", "a"));
    ANSWER(&env, &fake, OV_KEY_ACQUIRE, false);
    ANSWERED(&env, 1, OV_VOCS_BACKEND_ACQUIRE, "1", "a", false);
    testrun(4711 == env.told.code);
    testrun(!has_mixer(&env, "a"));
    testrun(1 == mixers(&env));

    testrun(acquire(&env, "2", "a"));
    ANSWER(&env, &fake, OV_KEY_ACQUIRE, true);
    ANSWERED(&env, 2, OV_VOCS_BACKEND_ACQUIRE, "2", "a", true);

    testrun(ov_vocs_backend_join(backend, "3", "a", loop_data("a", 1)));
    ANSWER(&env, &fake, OV_KEY_JOIN, false);
    ANSWERED(&env, 3, OV_VOCS_BACKEND_JOIN, "3", "a", false);
    testrun(has_mixer(&env, "a"));

    // it may still have the user: closed, and lost for the next one
    testrun(ov_vocs_backend_release(backend, "4", "a"));
    testrun(acquire(&env, "5", "b"));
    ANSWER(&env, &fake, OV_KEY_RELEASE, false);
    WAIT(&env, 5 == env.told.count);
    testrun(0 == strcmp("5", env.told.uuid));
    testrun(OV_ERROR_CODE_CONNECTION_LOST == env.told.code);
    WAIT(&env, fake.closed);
    testrun(0 == mixers(&env));
    testrun(0 == env.told.lost);

    fake_close(&fake);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_unexpected(void) {

    Env env = {0};
    testrun(env_open(&env, 0, true));

    Fake fake = {0};
    testrun(fake_open(&fake, &env, PASSWORD_FILE, NULL, NULL));
    WAIT(&env, 1 == mixers(&env));

    testrun(acquire(&env, "1", "a"));
    WAIT(&env, 2 == fake.received);

    // the request itself, some other uuid, and some other event
    testrun(ov_app_send(fake.app, fake.socket, fake.last));

    ov_value *msg = ov_value_api_create_success_response(fake.last);
    testrun(ov_value_api_set_uuid(msg, "1"));
    testrun(ov_app_send(fake.app, fake.socket, msg));
    msg = ov_value_free(msg);

    ov_value *join = ov_mixer_msg_join(loop_data("a", 1));
    testrun(ov_value_api_set_uuid(join, ov_value_api_get_uuid(fake.last)));
    msg = ov_value_api_create_success_response(join);
    testrun(ov_app_send(fake.app, fake.socket, msg));
    msg = ov_value_free(msg);
    join = ov_value_free(join);

    env_run(&env, 100000);
    testrun(0 == env.told.count);
    testrun(2 == fake.received);

    // answered twice
    testrun(fake_answer(&fake, OV_KEY_ACQUIRE, true));
    testrun(fake_answer(&fake, OV_KEY_ACQUIRE, false));
    env_run(&env, 100000);
    testrun(1 == env.told.count);
    testrun(0 == env.told.errors);
    testrun(has_mixer(&env, "a"));

    fake_close(&fake);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What each mixer refuses is refused here: they came and went without end */
int test_mixer_config_refused(void) {

    Env env = {0};
    testrun(env_open(&env, 0, true));

    ov_vocs_backend_config config = env_config(&env);
    config.listener.socket = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});
    config.mixer.configure = true;
    config.mixer.config.comfort_noise_max_amplitude = 5;
    testrun(NULL == ov_vocs_backend_create(config));

    config.mixer.config.comfort_noise_max_amplitude = -50;
    config.mixer.config.agc.enabled = true;
    config.mixer.config.agc.target_level_dbfs = 5;
    testrun(NULL == ov_vocs_backend_create(config));

    config.mixer.config.agc.target_level_dbfs = 0;
    ov_vocs_backend *backend = ov_vocs_backend_create(config);
    testrun(backend);
    testrun(NULL == ov_vocs_backend_free(backend));

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_timeout(void) {

    Env env = {0};
    testrun(env_open(&env, 300000, true));
    ov_vocs_backend *backend = env.backend;

    // not acquired: not lost
    Fake fake = {0};
    testrun(fake_open(&fake, &env, PASSWORD_FILE, NULL, NULL));
    WAIT(&env, 1 == mixers(&env));
    testrun(acquire(&env, "1", "a"));
    ANSWERED(&env, 1, OV_VOCS_BACKEND_ACQUIRE, "1", "a", false);
    testrun(OV_ERROR_TIMEOUT == env.told.code);
    WAIT(&env, fake.closed);
    env_run(&env, 100000);
    testrun(0 == env.told.lost);
    fake_close(&fake);

    // acquired: lost, after all was answered
    testrun(fake_open(&fake, &env, PASSWORD_FILE, NULL, NULL));
    WAIT(&env, 1 == mixers(&env));
    // (in time also on a host busy with other tests, which stands still)
    backend->config.limits.request_usec = 10 * 1000 * 1000;
    testrun(acquire(&env, "2", "a"));
    ANSWER(&env, &fake, OV_KEY_ACQUIRE, true);
    WAIT(&env, 2 == env.told.count);
    backend->config.limits.request_usec = 300 * 1000;
    testrun(ov_vocs_backend_join(backend, "3", "a", loop_data("a", 1)));
    testrun(ov_vocs_backend_leave(backend, "4", "a", "a"));
    WAIT(&env, 1 == env.told.lost);
    testrun(4 == env.told.answers_at_lost);
    testrun(0 == strcmp("1234", env.told.order));
    testrun(OV_ERROR_CODE_CONNECTION_LOST == env.told.code);
    testrun(0 == strcmp("a", env.told.last_lost));
    testrun(0 == mixers(&env));
    fake_close(&fake);

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_lost(void) {

    Env env = {0};
    testrun(env_open(&env, 0, true));
    ov_vocs_backend *backend = env.backend;

    Fake one = {0};
    testrun(fake_open(&one, &env, PASSWORD_FILE, NULL, NULL));
    WAIT(&env, 1 == mixers(&env));

    testrun(acquire(&env, "1", "a"));
    ANSWER(&env, &one, OV_KEY_ACQUIRE, true);
    WAIT(&env, 1 == env.told.count);

    Fake two = {0};
    testrun(fake_open(&two, &env, PASSWORD_FILE, NULL, NULL));
    WAIT(&env, 2 == mixers(&env));

    // the mixer is gone with a request: the user gets the other one
    testrun(ov_vocs_backend_join(backend, "2", "a", loop_data("a", 1)));
    WAIT(&env, ov_value_api_event_is(one.last, OV_KEY_JOIN));

    ov_thread_lock_lock(&g_lock);
    g_told.again = backend;
    ov_thread_lock_unlock(&g_lock);
    fake_close(&one);

    ANSWER(&env, &two, OV_KEY_ACQUIRE, true);
    ANSWERED(&env, 3, OV_VOCS_BACKEND_ACQUIRE, "again", "a", true);
    testrun(1 == env.told.lost);
    testrun(1 == env.told.errors);
    testrun(has_mixer(&env, "a"));

    ov_thread_lock_lock(&g_lock);
    g_told.again = NULL;
    ov_thread_lock_unlock(&g_lock);

    // gone while it releases: that is done
    testrun(ov_vocs_backend_release(backend, "4", "a"));
    WAIT(&env, ov_value_api_event_is(two.last, OV_KEY_RELEASE));
    fake_close(&two);
    ANSWERED(&env, 4, OV_VOCS_BACKEND_RELEASE, "4", "a", true);
    env_run(&env, 100000);
    testrun(1 == env.told.lost);

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The mixer is gone, which the backend finds out while it sends with its lock
 * held: no callback, and no connection closed, before the loop runs again */
int test_send_broken(void) {

    Env env = {0};
    testrun(env_open(&env, 0, true));

    Fake fake = {0};
    testrun(fake_open(&fake, &env, PASSWORD_FILE, NULL, NULL));
    fake.automatic = true;
    WAIT(&env, 1 == mixers(&env));
    testrun(acquire(&env, "1", "a"));
    WAIT(&env, 1 == env.told.count);

    fake_close(&fake);
    usleep(50000);

    int accepted = 1;
    for (size_t i = 0; i < 100; i++)
        if (ov_vocs_backend_join(env.backend, "2", "a", loop_data("a", 1)))
            accepted++;

    told_update(&env);
    testrun(1 == env.told.count);
    testrun(0 == env.told.lost);

    // not before it is told as lost
    testrun(!acquire(&env, "3", "a"));

    WAIT(&env, 1 == env.told.lost);
    testrun(accepted == env.told.count);
    testrun(accepted == env.told.answers_at_lost);
    testrun(0 == mixers(&env));

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Threads and the event loop acquire mixers, join a loop, and release them at
 * once, while a mixer is lost again and again. Whatever was accepted is
 * answered once, and no mixer gets anything of a user it does not serve. */

#define STRESS_THREADS 4
#define STRESS_ROUNDS 300
#define STRESS_MIXERS 3

/* Requests open at most. Each mixer is asked one request after the other, so
 * they wait for each other: without a limit the threads left some 3000 behind
 * on a machine under load, which are answered one by one for longer than any
 * test waits. */
#define STRESS_OPEN 100

typedef struct Stress {

    ov_vocs_backend *backend;
    _Atomic int accepted;
    _Atomic int answered;
    _Atomic int joined;
    _Atomic int threads;
    _Atomic int users;

} Stress;

static void stress_response(void *userdata,
                            const ov_vocs_backend_response *response) {

    Stress *stress = userdata;
    if ((OV_VOCS_BACKEND_JOIN == response->request) &&
        (0 == response->result.error_code))
        stress->joined++;
    stress->answered++;
}

static bool stress_full(const Stress *stress) {

    // (a request answered before it was counted makes it one less, no matter)
    return STRESS_OPEN <= stress->accepted - stress->answered;
}

static void stress_round(Stress *stress) {

    char user[100] = {0};
    snprintf(user, sizeof(user), "%i", stress->users++);

    if (!ov_vocs_backend_acquire(stress->backend, "1", user, forward())) return;

    stress->accepted++;
    if (ov_vocs_backend_join(stress->backend, "2", user, loop_data(user, 1)))
        stress->accepted++;
    if (ov_vocs_backend_release(stress->backend, "3", user))
        stress->accepted++;
}

static void *stress_run(void *data) {

    Stress *stress = data;

    for (int i = 0; i < STRESS_ROUNDS; i++) {
        // (the loop runs until the threads are done)
        while (stress_full(stress)) usleep(500);
        stress_round(stress);
        usleep(200);
    }

    stress->threads--;
    return NULL;
}

int test_threads(void) {

    Env env = {0};
    testrun(env_open(&env, 0, true));
    env.backend = ov_vocs_backend_free(env.backend);

    static Stress stress;
    memset(&stress, 0, sizeof(stress));

    ov_vocs_backend_config config = env_config(&env);
    config.limits.threads = 4;
    config.mixer.configure = true;
    config.mixer.config.normalize_input = true;
    config.callback = (__typeof__(config.callback)){
        .userdata = &stress, .response = stress_response};
    env.backend = ov_vocs_backend_create(config);
    testrun(env.backend);
    stress.backend = env.backend;

    Fake fake[STRESS_MIXERS] = {0};
    for (size_t i = 0; i < STRESS_MIXERS; i++) {
        testrun(fake_open(&fake[i], &env, PASSWORD_FILE, NULL, NULL));
        fake[i].automatic = true;
    }
    WAIT(&env, STRESS_MIXERS == mixers(&env));

    pthread_t threads[STRESS_THREADS];
    stress.threads = STRESS_THREADS;
    for (size_t i = 0; i < STRESS_THREADS; i++)
        testrun(0 == pthread_create(&threads[i], NULL, stress_run, &stress));

    int wrong = 0;

    // one of them is always there
    for (size_t i = 0; 0 < stress.threads; i++) {

        for (size_t k = 0; k < 10; k++) {
            if (!stress_full(&stress)) stress_round(&stress);
            env_run(&env, 1000);
        }

        if (0 != (i % 10)) continue;

        Fake *next = &fake[(i / 10) % 2];
        wrong += next->wrong + next->early;
        fake_close(next);
        testrun(fake_open(next, &env, PASSWORD_FILE, NULL, NULL));
        next->automatic = true;
    }

    for (size_t i = 0; i < STRESS_THREADS; i++)
        testrun(0 == pthread_join(threads[i], NULL));

    // as long as there are answers: none for the time of WAIT is one lost
    while (stress.accepted != stress.answered) {
        const int answered = stress.answered;
        WAIT(&env, answered != stress.answered);
    }
    env_run(&env, 50000);
    testrun(stress.accepted == stress.answered);

    testrun(0 < stress.joined);
    WAIT(&env, STRESS_MIXERS == mixers(&env));
    testrun(0 == used(&env));

    for (size_t i = 0; i < STRESS_MIXERS; i++) {
        wrong += fake[i].wrong + fake[i].early;
        fake_close(&fake[i]);
    }
    testrun(0 == wrong);

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_vocs_backend_config_from_value);
    testrun_test(test_ov_vocs_backend_create);
    testrun_test(test_timer);
    testrun_test(test_register);
    testrun_test(test_login_late);
    testrun_test(test_mixers);
    testrun_test(test_order);
    testrun_test(test_refused);
    testrun_test(test_unexpected);
    testrun_test(test_mixer_config_refused);
    testrun_test(test_timeout);
    testrun_test(test_lost);
    testrun_test(test_send_broken);
    testrun_test(test_threads);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
