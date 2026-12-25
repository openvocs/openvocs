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
        @file           ov_vocs_frontend_test.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>
#include "ov_vocs_frontend.c"

#include <ov_app/ov_app.h>
#include <ov_ice_proxy/ov_ice_proxy_vocs_app.h>
#include <ov_test/ov_test.h>

#include <stdatomic.h>
#include <sys/stat.h>
#include <unistd.h>

#define PASSWORD_FILE "/tmp/ov_vocs_frontend_test_password"
#define WRONG_FILE "/tmp/ov_vocs_frontend_test_wrong"

#define MAX_SESSIONS 16

/*
 *      ------------------------------------------------------------------------
 *
 *      WHAT THE FRONTEND TOLD
 *
 *      ------------------------------------------------------------------------
 */

typedef struct Told {

    int registered;
    int lost;

    int created;        // answers, errors included
    int create_errors;
    int completed;
    int closed[3];      // by reason
    int candidates;     // of a session created before
    int unknown;        // candidates of any other
    int end_of_candidates;
    int responses[5];   // by request
    int errors[5];      // by request

    uint64_t code;      // of the last answer
    char uuid[100];     // of the last answer
    ov_id last_lost;

    ov_id session[MAX_SESSIONS];
    ov_id proxy[MAX_SESSIONS];
    size_t count;
    char sdp[4096];     // of the last session
    uint32_t port;      // of the last session

    // if set, a session lost with its proxy is created again at once
    ov_vocs_frontend *again;

} Told;

static bool told_session(const Told *told, const char *id) {

    for (size_t i = 0; i < told->count; i++)
        if (0 == strcmp(told->session[i], id)) return true;

    return false;
}

static size_t told_at(const Told *told, const char *proxy) {

    size_t count = 0;
    for (size_t i = 0; i < told->count; i++)
        if (0 == strcmp(told->proxy[i], proxy)) count++;

    return count;
}

/* Written by the callbacks, which are called by several threads. The tests read
 * a copy (Env.told), see told_update. */
static Told g_told;
static ov_thread_lock g_lock; // see env_open

static Told *told_begin(void *userdata) {

    if (userdata != &g_told) abort();
    ov_thread_lock_lock(&g_lock);
    return &g_told;
}

static void told_end(void) { ov_thread_lock_unlock(&g_lock); }

static void on_registered(void *userdata, const char *id) {
    Told *told = told_begin(userdata);
    if (ov_id_valid(id)) told->registered++;
    told_end();
}

static void on_lost(void *userdata, const char *id) {
    Told *told = told_begin(userdata);
    told->lost++;
    ov_id_set(told->last_lost, id);
    told_end();
}

static void on_created(void *userdata, const char *uuid,
                       ov_result result,
                       const ov_vocs_frontend_session *session) {

    // a session for a success, a description for an error, never both
    if ((0 == result.error_code) != (NULL != session)) abort();
    if ((0 == result.error_code) != (NULL == result.message)) abort();

    Told *told = told_begin(userdata);
    told->created++;
    told->code = result.error_code;
    snprintf(told->uuid, sizeof(told->uuid), "%s", uuid);

    if (!session) {
        told->create_errors++;
    } else {
        if (told->count >= MAX_SESSIONS) abort();
        ov_id_set(told->session[told->count], session->id);
        ov_id_set(told->proxy[told->count], session->proxy);
        told->count++;
        snprintf(told->sdp, sizeof(told->sdp), "%s", session->sdp);
        told->port = session->stream.socket.port;
    }
    told_end();
}

static void on_completed(void *userdata, const char *id) {
    Told *told = told_begin(userdata);
    if (told_session(told, id)) told->completed++;
    told_end();
}

static void on_closed(void *userdata, const char *id,
                      ov_vocs_frontend_closed reason) {

    Told *told = told_begin(userdata);
    if (!told_session(told, id)) abort();
    told->closed[reason]++;
    ov_vocs_frontend *again = told->again;
    told_end();

    if (again && (OV_VOCS_FRONTEND_CLOSED_PROXY_LOST == reason)) {

        // it is gone for the functions as well
        if (ov_vocs_frontend_drop_session(again, "gone", id)) abort();
        if (!ov_vocs_frontend_create_session(again, id)) abort();
    }
}

static void on_candidate(void *userdata, const char *id,
                         const ov_ice_candidate_info *info) {

    Told *told = told_begin(userdata);
    if (told_session(told, id) && info->candidate && info->ufrag)
        told->candidates++;
    else
        told->unknown++;
    told_end();
}

static void on_end_of_candidates(void *userdata, const char *id) {
    Told *told = told_begin(userdata);
    if (told_session(told, id)) told->end_of_candidates++;
    told_end();
}

static void on_response(void *userdata, ov_vocs_frontend_request request,
                        const char *uuid, const char *id,
                        ov_result result) {

    Told *told = told_begin(userdata);
    if (!told_session(told, id)) abort();

    told->responses[request]++;
    if (0 != result.error_code) told->errors[request]++;
    told->code = result.error_code;
    snprintf(told->uuid, sizeof(told->uuid), "%s", uuid);
    told_end();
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
    ov_vocs_frontend *frontend;
    Told told; // copy of g_told

} Env;

static void told_update(Env *env) {

    ov_thread_lock_lock(&g_lock);
    env->told = g_told;
    ov_thread_lock_unlock(&g_lock);
}

/*----------------------------------------------------------------------------*/

static bool write_file(const char *path, const char *content) {

    FILE *file = fopen(path, "w");
    if (!file) return false;
    bool ok = (EOF != fputs(content, file));
    ok = (0 == fclose(file)) && ok;
    return ok && (0 == chmod(path, 0600));
}

static ov_vocs_frontend_config env_config(Env *env) {

    ov_vocs_frontend_config config = {
        .loop = env->loop,
        .io = env->io,
        .listener.socket = env->socket,
        .password.path = PASSWORD_FILE,
        .callback = {.userdata = &g_told,
                     .proxy.registered = on_registered,
                     .proxy.lost = on_lost,
                     .session.created = on_created,
                     .session.completed = on_completed,
                     .session.closed = on_closed,
                     .candidate = on_candidate,
                     .end_of_candidates = on_end_of_candidates,
                     .response = on_response}};
    return config;
}

static bool env_open(Env *env, uint64_t request_usec) {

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

    ov_vocs_frontend_config config = env_config(env);
    config.limits.request_usec = request_usec;
    env->frontend = ov_vocs_frontend_create(config);

    return NULL != env->frontend;
}

/* A long time for whatever is to be answered in time, a short one for the
 * request which is not: a host busy with other tests may stand still for longer
 * than that. (Read by the thread of the test only) */
static void env_request_usec(Env *env, uint64_t usec) {

    env->frontend->config.limits.request_usec = usec;
}

#define ANSWERED_USEC (10 * 1000 * 1000)
#define NOT_ANSWERED_USEC (200 * 1000)

static bool env_close(Env *env) {

    bool ok = (NULL == ov_vocs_frontend_free(env->frontend));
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

/* The proxy is answered first and used right after that: whoever saw the answer
 * may be faster, "no ICE proxy registered" then */
#define REGISTERED(env, count) WAIT(env, count == (env)->told.registered)

/*----------------------------------------------------------------------------*/

/* A proxy as it is used by the service. With multiplexing the candidates are
 * part of the offer, without they are sent after it. */
static ov_ice_proxy_vocs_app *proxy_open(Env *env, bool multiplexing) {

    ov_ice_proxy_vocs_app_config config = {
        .loop = env->loop,
        .io = env->io,
        .manager = env->socket,
        .login.path = PASSWORD_FILE,
        .proxy.multiplexing = multiplexing,
        .proxy.socket.internal = {.host = "127.0.0.1", .type = UDP},
        .proxy.proxy.external = {.host = "127.0.0.1", .type = UDP}};

    strcpy(config.proxy.proxy.config.dtls.cert, OV_TEST_CERT);
    strcpy(config.proxy.proxy.config.dtls.key, OV_TEST_CERT_KEY);

    return ov_ice_proxy_vocs_app_create(config);
}

/*----------------------------------------------------------------------------*/

/* A proxy which does what the test wants */
typedef struct Fake {

    ov_app *app;
    ov_id id;
    int socket;
    ov_value *last; // last message received, but broker_login
    int received;
    bool automatic; // answer sessions to create and to drop

} Fake;

static void fake_automatic(Fake *fake, int socket, const ov_value *input) {

    char buffer[1024] = {0};
    ov_id id = {0};
    ov_id_fill_with_uuid(id);

    // the answer to a drop needs no content
    if (ov_value_api_event_is(input, OV_KEY_ICE_SESSION_CREATE))
        snprintf(buffer, sizeof(buffer), "{\"session\":\"%s\",\"sdp\":\"v=0\","
                 "\"proxy\":[{\"id\":0,\"ssrc\":1,\"socket\":{\"host\":"
                 "\"127.0.0.1\",\"port\":5000,\"type\":\"UDP\"}}]}", id);
    else if (ov_value_api_event_is(input, OV_KEY_ICE_SESSION_DROP))
        snprintf(buffer, sizeof(buffer), "{}");
    else
        return;

    ov_value *out = ov_value_api_create_success_response(input);
    ov_value *val = ov_value_json_decode(buffer);
    if (!ov_value_object_set(out, OV_KEY_RESPONSE, val)) ov_value_free(val);
    ov_app_send(fake->app, socket, out);
    ov_value_free(out);
}

static void fake_event(void *userdata, const char *name, int socket,
                       const ov_value *input) {

    UNUSED(name);

    Fake *fake = userdata;
    if (fake->automatic) fake_automatic(fake, socket, input);

    fake->last = ov_value_free(fake->last);
    ov_value_copy((void **)&fake->last, input);
    fake->received++;
}

static void fake_connected(void *userdata, int socket) {

    Fake *fake = userdata;
    fake->socket = socket;

    ov_value *msg = ov_ice_proxy_vocs_msg_register(fake->id);
    ov_app_send(fake->app, socket, msg);
    ov_value_free(msg);
}

static bool fake_open(Fake *fake, Env *env, const char *password,
                      const char *id) {

    *fake = (Fake){.socket = -1};

    if (id)
        ov_id_set(fake->id, id);
    else
        ov_id_fill_with_uuid(fake->id);

    ov_app_config config = {.loop = env->loop,
                            .io = env->io,
                            .events_in_loop = true,
                            .name = "fake",
                            .callbacks.userdata = fake,
                            .callbacks.connected = fake_connected};

    if (password)
        snprintf(config.peer.login_path, sizeof(config.peer.login_path), "%s", password);

    fake->app = ov_app_create(config);
    if (!fake->app) return false;

    const char *events[] = {OV_KEY_REGISTER,
                            OV_KEY_ICE_SESSION_CREATE,
                            OV_KEY_ICE_SESSION_DROP,
                            OV_KEY_ICE_SESSION_UPDATE,
                            OV_ICE_STRING_CANDIDATE,
                            OV_ICE_STRING_END_OF_CANDIDATES,
                            OV_KEY_TALK};

    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); i++)
        if (!ov_app_register(fake->app, events[i], fake, fake_event))
            return false;

    ov_app_open_connection(fake->app,
                                 (ov_io_socket_config){.socket = env->socket});
    return true;
}

static void fake_close(Fake *fake) {

    fake->app = ov_app_free(fake->app);
    fake->last = ov_value_free(fake->last);
}

/* Send JSON, %s is replaced by arg */
static bool fake_send(Fake *fake, const char *json, const char *arg) {

    char buffer[2048] = {0};
    const char *pos = strstr(json, "%s");
    if (!pos) return false;

    snprintf(buffer, sizeof(buffer), "%.*s%s%s", (int)(pos - json), json, arg,
             pos + 2);

    ov_value *msg = ov_value_json_decode(buffer);
    bool ok = msg && ov_app_send(fake->app, fake->socket, msg);
    ov_value_free(msg);
    return ok;
}

/* Answer the last message, which has to be event, with the JSON response.
 * An error if response is NULL. */
static bool fake_answer(Fake *fake, const char *event, const char *response) {

    if (!ov_value_api_event_is(fake->last, event)) return false;

    ov_value *out = response
                        ? ov_value_api_create_success_response(fake->last)
                        : ov_value_api_create_error_response(fake->last, 4711,
                                                             "refused");
    if (response) {
        ov_value *val = ov_value_json_decode(response);
        if (!ov_value_object_set(out, OV_KEY_RESPONSE, val))
            val = ov_value_free(val);
    }

    bool ok = ov_app_send(fake->app, fake->socket, out);
    ov_value_free(out);
    return ok;
}

#define SESSION(id)                                                            \
    "{\"session\":\"" id "\",\"type\":\"offer\",\"sdp\":\"v=0\","              \
    "\"proxy\":[{\"id\":0,\"ssrc\":1,\"socket\":{\"host\":\"127.0.0.1\","      \
    "\"port\":5000,\"type\":\"UDP\"}}]}"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_vocs_frontend_config_from_value(void) {

    ov_value *val = ov_value_json_decode(
        "{\"frontend\":{\"socket\":{\"host\":\"127.0.0.1\",\"port\":10030,"
        "\"type\":\"TCP\"},\"password\":{\"path\":\"/some/file\"},"
        "\"limits\":{\"request_usec\":1234,\"threads\":3}}}");
    testrun(val);

    ov_vocs_frontend_config config = ov_vocs_frontend_config_from_value(val);
    testrun(0 == strcmp("127.0.0.1", config.listener.socket.host));
    testrun(10030 == config.listener.socket.port);
    testrun(TCP == config.listener.socket.type);
    testrun(0 == strcmp("/some/file", config.password.path));
    testrun(1234 == config.limits.request_usec);
    testrun(3 == config.limits.threads);

    // without "frontend"
    config = ov_vocs_frontend_config_from_value(
        ov_value_object_get(val, "frontend"));
    testrun(10030 == config.listener.socket.port);
    val = ov_value_free(val);

    val = ov_value_json_decode("{\"limits\":{\"request_usec\":-1}}");
    config = ov_vocs_frontend_config_from_value(val);
    testrun(0 == config.limits.request_usec);
    testrun(0 == config.password.path[0]);
    val = ov_value_free(val);

    // too long, or no number: the default instead of another file or limit
    char path[2 * PATH_MAX] = {0};
    memset(path, 'a', sizeof(path) - 1);
    ov_value *inner = ov_value_object();
    testrun(ov_value_object_set(inner, "path", ov_value_string(path)));
    val = ov_value_json_decode("{\"limits\":{\"threads\":1.5}}");
    testrun(ov_value_object_set(val, "password", inner));
    config = ov_vocs_frontend_config_from_value(val);
    testrun(0 == config.password.path[0]);
    testrun(0 == config.limits.threads);
    val = ov_value_free(val);

    config = ov_vocs_frontend_config_from_value(NULL);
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
    testrun(env_open(&env, 0));

    timer_set_of_loop = env.loop->timer.set;
    env.loop->timer.set = timer_or_none;
    atomic_store(&no_timers, true);
    timer_set(env.frontend, 1000);
    testrun(OV_TIMER_INVALID == env.frontend->timer);
    atomic_store(&no_timers, false);

    // (cb_check sets the next one)
    const uint64_t end = ov_time_get_abs_timeout_usec(10 * 1000 * 1000);
    while ((OV_TIMER_INVALID == env.frontend->timer) &&
           (ov_time_get_abs_timeout_usec(0) < end))
        ov_event_loop_run(env.loop, 10000);
    testrun(OV_TIMER_INVALID != env.frontend->timer);

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_frontend_create(void) {

    Env env = {0};
    testrun(env_open(&env, 0));
    testrun(ov_vocs_frontend_cast(env.frontend));
    testrun(!ov_vocs_frontend_cast(NULL));
    testrun(DEFAULT_REQUEST_USEC == env.frontend->config.limits.request_usec);

    testrun(NULL == ov_vocs_frontend_create((ov_vocs_frontend_config){0}));

    // the socket is in use
    ov_vocs_frontend_config config = env_config(&env);
    testrun(NULL == ov_vocs_frontend_create(config));

    config.listener.socket = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    ov_vocs_frontend_config other = config;
    other.password.path[0] = 0;
    testrun(NULL == ov_vocs_frontend_create(other));

    other = config;
    other.listener.socket.host[0] = 0;
    testrun(NULL == ov_vocs_frontend_create(other));

    ov_vocs_frontend *frontend = ov_vocs_frontend_create(config);
    testrun(frontend);
    testrun(NULL == ov_vocs_frontend_free(frontend));
    testrun(NULL == ov_vocs_frontend_free(NULL));

    // nobody there
    ov_mc_loop_data loop = {.name = "loop"};
    ov_ice_candidate_info info = {.candidate = "c", .ufrag = "u"};

    testrun(!ov_vocs_frontend_create_session(env.frontend, "1"));
    testrun(!ov_vocs_frontend_create_session(env.frontend, NULL));
    testrun(!ov_vocs_frontend_create_session(NULL, "1"));
    testrun(!ov_vocs_frontend_drop_session(env.frontend, "1", "x"));
    testrun(!ov_vocs_frontend_update_answer(env.frontend, "1", "x", "v=0"));
    testrun(!ov_vocs_frontend_candidate_in(env.frontend, "1", "x", &info));
    testrun(!ov_vocs_frontend_end_of_candidates_in(env.frontend, "1", "x"));
    testrun(!ov_vocs_frontend_talk(env.frontend, "1", "x", true, loop));
    testrun(0 == ov_vocs_frontend_count_proxies(env.frontend));
    testrun(0 == ov_vocs_frontend_count_sessions(env.frontend));
    testrun(0 == ov_vocs_frontend_count_proxies(NULL));
    testrun(0 == ov_vocs_frontend_count_sessions(NULL));
    testrun(0 == env.told.created);

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_login_required(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    // without login, the register is refused
    Fake fake = {0};
    testrun(fake_open(&fake, &env, NULL, NULL));
    WAIT(&env, 0 < fake.received);
    testrun(ov_value_api_event_is(fake.last, OV_KEY_REGISTER));
    testrun(OV_ERROR_CODE_AUTH == ov_value_api_get_error_code(fake.last));
    testrun(0 == ov_vocs_frontend_count_proxies(env.frontend));
    fake_close(&fake);

    testrun(fake_open(&fake, &env, WRONG_FILE, NULL));
    WAIT(&env, 0 < fake.received);
    testrun(OV_ERROR_CODE_AUTH == ov_value_api_get_error_code(fake.last));
    testrun(0 == ov_vocs_frontend_count_proxies(env.frontend));
    testrun(!ov_vocs_frontend_create_session(env.frontend, "1"));
    fake_close(&fake);

    testrun(0 == env.told.registered);
    testrun(0 == env.told.lost);

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The first login of the proxy is refused, and with it its only register */
int test_login_late(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Fake fake = {0};
    testrun(fake_open(&fake, &env, WRONG_FILE, "late"));
    WAIT(&env, 0 < fake.received);
    testrun(OV_ERROR_CODE_AUTH == ov_value_api_get_error_code(fake.last));
    testrun(0 == ov_vocs_frontend_count_proxies(env.frontend));

    // it logs in again by itself
    testrun(write_file(WRONG_FILE, "some password\n"));
    WAIT(&env, 1 == env.told.registered);
    testrun(1 == ov_vocs_frontend_count_proxies(env.frontend));

    testrun(ov_vocs_frontend_create_session(env.frontend, "1"));
    WAIT(&env, 2 == fake.received);
    testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_CREATE, SESSION("s1")));
    WAIT(&env, 1 == env.told.created);
    testrun(0 == strcmp("late", env.told.proxy[0]));

    fake_close(&fake);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* To run before any proxy without multiplexing: ov_ice calls srtp_init as
 * well, and the second call within a process fails */
int test_proxies_multiplexing(void) {

    Env env = {0};
    testrun(env_open(&env, 0));
    Told *told = &env.told;

    ov_ice_proxy_vocs_app *one = proxy_open(&env, true);
    ov_ice_proxy_vocs_app *two = proxy_open(&env, true);
    testrun(one);
    testrun(two);
    WAIT(&env, 2 == told->registered);

    testrun(ov_vocs_frontend_create_session(env.frontend, "1"));
    testrun(ov_vocs_frontend_create_session(env.frontend, "2"));
    WAIT(&env, 2 == told->created);
    testrun(0 == told->create_errors);
    testrun(0 != strcmp(told->proxy[0], told->proxy[1]));
    testrun(strstr(told->sdp, "a=candidate:"));

    testrun(ov_vocs_frontend_drop_session(env.frontend, "3",
                                          told->session[0]));
    WAIT(&env, 1 == told->closed[OV_VOCS_FRONTEND_CLOSED_DROPPED]);
    testrun(1 == ov_vocs_frontend_count_sessions(env.frontend));

    testrun(NULL == ov_ice_proxy_vocs_app_free(one));
    testrun(NULL == ov_ice_proxy_vocs_app_free(two));
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_proxies(void) {

    Env env = {0};
    testrun(env_open(&env, 0));
    Told *told = &env.told;

    ov_ice_proxy_vocs_app *app[3] = {0};
    for (size_t i = 0; i < 3; i++) {
        app[i] = proxy_open(&env, false);
        testrun(app[i]);
    }

    WAIT(&env, 3 == told->registered);
    testrun(3 == ov_vocs_frontend_count_proxies(env.frontend));

    // requested at once, and spread nevertheless
    for (size_t i = 0; i < 6; i++)
        testrun(ov_vocs_frontend_create_session(env.frontend, "same uuid"));

    WAIT(&env, 6 == told->created);
    testrun(0 == told->create_errors);
    testrun(0 == strcmp("same uuid", told->uuid));
    testrun(6 == ov_vocs_frontend_count_sessions(env.frontend));
    for (size_t i = 0; i < 6; i++)
        testrun(2 == told_at(told, told->proxy[i]));

    testrun(0 == strncmp("v=0", told->sdp, 3));
    testrun(strstr(told->sdp, "a=fingerprint"));
    testrun(0 != told->port);

    // none came before its session
    WAIT(&env, 6 <= told->candidates);
    WAIT(&env, 6 <= told->end_of_candidates);
    testrun(0 == told->unknown);

    // the answer of a client, which is the offer with another role
    const char *id = told->session[5];
    char *setup = strstr(told->sdp, "a=setup:actpass");
    testrun(setup);
    memcpy(setup, "a=setup:active", 14);
    memmove(setup + 14, setup + 15, strlen(setup + 15) + 1);

    testrun(ov_vocs_frontend_update_answer(env.frontend, "u", id, told->sdp));
    WAIT(&env, 1 == told->responses[OV_VOCS_FRONTEND_UPDATE_ANSWER]);
    testrun(0 == told->errors[OV_VOCS_FRONTEND_UPDATE_ANSWER]);
    testrun(0 == strcmp("u", told->uuid));

    // an error of the proxy
    testrun(ov_vocs_frontend_update_answer(env.frontend, "e", id, "no sdp"));
    WAIT(&env, 2 == told->responses[OV_VOCS_FRONTEND_UPDATE_ANSWER]);
    testrun(1 == told->errors[OV_VOCS_FRONTEND_UPDATE_ANSWER]);
    testrun(0 == strcmp("e", told->uuid));

    // (of the stream of the answer)
    char ufrag[300] = {0};
    const char *start = strstr(told->sdp, "a=ice-ufrag:");
    testrun(start);
    testrun(1 == sscanf(start, "a=ice-ufrag:%255[^\r\n]", ufrag));

    ov_ice_candidate_info info = {
        .candidate = "candidate:1 1 UDP 2130706431 127.0.0.1 9 typ host",
        .ufrag = ufrag};
    testrun(ov_vocs_frontend_candidate_in(env.frontend, "c", id, &info));
    WAIT(&env, 1 == told->responses[OV_VOCS_FRONTEND_CANDIDATE]);
    testrun(0 == told->errors[OV_VOCS_FRONTEND_CANDIDATE]);

    testrun(ov_vocs_frontend_end_of_candidates_in(env.frontend, "n", id));
    WAIT(&env, 1 == told->responses[OV_VOCS_FRONTEND_END_OF_CANDIDATES]);
    testrun(0 == told->errors[OV_VOCS_FRONTEND_END_OF_CANDIDATES]);

    ov_mc_loop_data loop = {
        .name = "loop", .socket = {.host = "224.0.0.1", .port = 12345,
                                   .type = UDP}};
    const char *other = told->session[0];
    testrun(ov_vocs_frontend_talk(env.frontend, "t", other, true, loop));
    WAIT(&env, 1 == told->responses[OV_VOCS_FRONTEND_TALK]);

    // off with the name only
    loop.socket = (ov_socket_configuration){0};
    testrun(!ov_vocs_frontend_talk(env.frontend, "t", other, true, loop));
    testrun(ov_vocs_frontend_talk(env.frontend, "t", other, false, loop));
    WAIT(&env, 2 == told->responses[OV_VOCS_FRONTEND_TALK]);
    testrun(0 == told->errors[OV_VOCS_FRONTEND_TALK]);

    testrun(ov_vocs_frontend_drop_session(env.frontend, "d", other));
    WAIT(&env, 1 == told->responses[OV_VOCS_FRONTEND_DROP_SESSION]);
    testrun(0 == told->errors[OV_VOCS_FRONTEND_DROP_SESSION]);
    testrun(1 == told->closed[OV_VOCS_FRONTEND_CLOSED_DROPPED]);
    testrun(5 == ov_vocs_frontend_count_sessions(env.frontend));
    testrun(!ov_vocs_frontend_drop_session(env.frontend, "d", other));

    // the next one is created where it was
    testrun(ov_vocs_frontend_create_session(env.frontend, "7"));
    WAIT(&env, 7 == told->created);
    testrun(0 == strcmp(told->proxy[0], told->proxy[6]));

    // a proxy is gone, the others are not
    app[1] = ov_ice_proxy_vocs_app_free(app[1]);
    WAIT(&env, 1 == told->lost);

    // (its sessions are told as failed by the proxy itself, if it has time)
    testrun(2 == told->closed[OV_VOCS_FRONTEND_CLOSED_PROXY_LOST] +
                     told->closed[OV_VOCS_FRONTEND_CLOSED_FAILED]);
    testrun(2 == ov_vocs_frontend_count_proxies(env.frontend));
    testrun(4 == ov_vocs_frontend_count_sessions(env.frontend));

    testrun(ov_vocs_frontend_create_session(env.frontend, "8"));
    WAIT(&env, 8 == told->created);
    testrun(0 != strcmp(told->last_lost, told->proxy[7]));

    // and a new one gets the next session
    app[1] = proxy_open(&env, false);
    testrun(app[1]);
    WAIT(&env, 4 == told->registered);
    testrun(ov_vocs_frontend_create_session(env.frontend, "9"));
    WAIT(&env, 9 == told->created);
    testrun(1 == told_at(told, told->proxy[8]));
    testrun(0 == told->create_errors);

    // the frontend starts again: the proxies come back by themselves
    env.frontend = ov_vocs_frontend_free(env.frontend);
    env.frontend = ov_vocs_frontend_create(env_config(&env));
    testrun(env.frontend);
    WAIT(&env, 7 == told->registered);
    testrun(3 == ov_vocs_frontend_count_proxies(env.frontend));
    testrun(0 == ov_vocs_frontend_count_sessions(env.frontend));

    for (size_t i = 0; i < 3; i++)
        testrun(NULL == ov_ice_proxy_vocs_app_free(app[i]));

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_register(void) {

    Env env = {0};
    testrun(env_open(&env, 0));
    Told *told = &env.told;

    Fake fake = {0};
    testrun(fake_open(&fake, &env, PASSWORD_FILE, "proxy-1"));
    WAIT(&env, 1 == fake.received);
    REGISTERED(&env, 1);
    testrun(0 == ov_value_api_get_error_code(fake.last));
    testrun(1 == told->registered);

    // again: accepted, and nothing changes
    const char *msg = "{\"event\":\"register\",\"uuid\":\"1\","
                      "\"parameter\":{\"uuid\":\"%s\"}}";

    testrun(fake_send(&fake, msg, "proxy-1"));
    WAIT(&env, 2 == fake.received);
    testrun(0 == ov_value_api_get_error_code(fake.last));

    // as another one, or as none
    testrun(fake_send(&fake, msg, "proxy-2"));
    WAIT(&env, 3 == fake.received);
    testrun(OV_ERROR_CODE_ALREADY_SET ==
            ov_value_api_get_error_code(fake.last));

    testrun(fake_send(&fake, msg, ""));
    WAIT(&env, 4 == fake.received);
    testrun(OV_ERROR_CODE_INPUT_ERROR ==
            ov_value_api_get_error_code(fake.last));
    testrun(1 == told->registered);
    testrun(1 == ov_vocs_frontend_count_proxies(env.frontend));

    testrun(ov_vocs_frontend_create_session(env.frontend, "1"));
    WAIT(&env, 5 == fake.received);
    testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_CREATE, SESSION("s1")));
    WAIT(&env, 1 == told->created);

    // it connects again, the old connection is still there
    Fake again = {0};
    testrun(fake_open(&again, &env, PASSWORD_FILE, "proxy-1"));
    WAIT(&env, 2 == told->registered);
    testrun(1 == told->lost);
    testrun(1 == told->closed[OV_VOCS_FRONTEND_CLOSED_PROXY_LOST]);
    testrun(1 == ov_vocs_frontend_count_proxies(env.frontend));
    testrun(0 == ov_vocs_frontend_count_sessions(env.frontend));

    // the old connection closed does not take the new one with it
    fake_close(&fake);
    env_run(&env, 50000);
    testrun(1 == told->lost);
    testrun(1 == ov_vocs_frontend_count_proxies(env.frontend));

    fake_close(&again);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool set_replaced(const void *key, void *value, void *data) {

    if (key) ((Proxy *)value)->replaced = *(bool *)data;
    return true;
}

/* A connection which was replaced, and could not be closed then, is closed with
 * a check: until then the new one of the proxy is not announced */
int test_replaced_not_closed(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Fake fake = {0};
    testrun(fake_open(&fake, &env, PASSWORD_FILE, "proxy-1"));
    WAIT(&env, 1 == env.told.registered);
    testrun(0 == env.told.lost);

    bool replaced = true;
    testrun(lock(env.frontend));
    ov_dict_for_each(env.frontend->proxies, &replaced, set_replaced);
    unlock(env.frontend);

    WAIT(&env, 1 <= env.told.lost);

    fake_close(&fake);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Requests for a session which are answered after we gave them up */
int test_answered_late(void) {

    Env env = {0};
    testrun(env_open(&env, ANSWERED_USEC));
    Told *told = &env.told;

    Fake fake = {0};
    testrun(fake_open(&fake, &env, PASSWORD_FILE, NULL));
    WAIT(&env, 1 == fake.received);
    REGISTERED(&env, 1);
    testrun(ov_vocs_frontend_create_session(env.frontend, "1"));
    WAIT(&env, 2 == fake.received);
    testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_CREATE, SESSION("s1")));
    WAIT(&env, 1 == told->created);

    // whoever is told that it does not talk is not to be heard
    ov_mc_loop_data loop = {.name = "loop1",
                            .socket = {.host = "224.0.0.1", .port = 12345,
                                       .type = UDP}};
    env_request_usec(&env, NOT_ANSWERED_USEC);
    testrun(ov_vocs_frontend_talk(env.frontend, "2", "s1", true, loop));
    env_request_usec(&env, ANSWERED_USEC);
    WAIT(&env, 1 == told->errors[OV_VOCS_FRONTEND_TALK]);
    WAIT(&env, 4 == fake.received);
    testrun(ov_value_api_event_is(fake.last, OV_KEY_TALK));
    const ov_value *par = ov_value_api_get_parameter(fake.last);
    testrun(ov_value_is_false(ov_value_object_get(par, OV_KEY_ON)));
    testrun(0 == strcmp("loop1", ov_value_get_string(ov_value_pointer_get(
                                     par, "/" OV_KEY_LOOP "/" OV_KEY_NAME))));
    testrun(0 == count(env.frontend, &env.frontend->requests));

    // not to talk any more: nothing to be taken back
    env_request_usec(&env, NOT_ANSWERED_USEC);
    testrun(ov_vocs_frontend_talk(env.frontend, "3", "s1", false, loop));
    env_request_usec(&env, ANSWERED_USEC);
    WAIT(&env, 2 == told->errors[OV_VOCS_FRONTEND_TALK]);
    env_run(&env, 50000);
    testrun(5 == fake.received);

    // the session does not count for the load of the proxy any more
    env_request_usec(&env, NOT_ANSWERED_USEC);
    testrun(ov_vocs_frontend_drop_session(env.frontend, "4", "s1"));
    env_request_usec(&env, ANSWERED_USEC);
    WAIT(&env, 1 == told->responses[OV_VOCS_FRONTEND_DROP_SESSION]);
    testrun(1 == told->closed[OV_VOCS_FRONTEND_CLOSED_DROPPED]);
    testrun(0 == ov_vocs_frontend_count_sessions(env.frontend));
    testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_DROP, "{}"));
    env_run(&env, 50000);
    testrun(1 == told->closed[OV_VOCS_FRONTEND_CLOSED_DROPPED]);

    fake_close(&fake);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A proxy which hangs, with its connection open, gets no new sessions as long as
 * there is another one */
int test_proxy_silent(void) {

    Env env = {0};
    testrun(env_open(&env, ANSWERED_USEC));
    Told *told = &env.told;

    Fake hung = {0};
    Fake good = {0};
    testrun(fake_open(&hung, &env, PASSWORD_FILE, NULL));
    WAIT(&env, 1 == hung.received);
    REGISTERED(&env, 1);

    // the only one: used, and not answered
    env_request_usec(&env, NOT_ANSWERED_USEC);
    testrun(ov_vocs_frontend_create_session(env.frontend, "1"));
    env_request_usec(&env, ANSWERED_USEC);
    WAIT(&env, 1 == told->created);
    testrun(OV_ERROR_TIMEOUT == told->code);

    // the only one still: tried again
    env_request_usec(&env, NOT_ANSWERED_USEC);
    testrun(ov_vocs_frontend_create_session(env.frontend, "2"));
    env_request_usec(&env, ANSWERED_USEC);
    WAIT(&env, 2 == told->created);
    testrun(3 == hung.received);

    testrun(fake_open(&good, &env, PASSWORD_FILE, NULL));
    WAIT(&env, 1 == good.received);
    REGISTERED(&env, 2);

    // each one to the other, though it has more sessions
    const char *answers[] = {SESSION("g1"), SESSION("g2"), SESSION("g3")};

    for (int i = 0; i < 3; i++) {
        testrun(ov_vocs_frontend_create_session(env.frontend, "3"));
        WAIT(&env, 2 + i == good.received);
        testrun(fake_answer(&good, OV_KEY_ICE_SESSION_CREATE, answers[i]));
        WAIT(&env, 3 + i == told->created);
        testrun(0 == told->code);
    }

    testrun(3 == hung.received);

    // it is back: late, but it answers (its session is dropped), and is used
    testrun(fake_answer(&hung, OV_KEY_ICE_SESSION_CREATE, SESSION("h1")));
    WAIT(&env, 4 == hung.received);
    testrun(ov_value_api_event_is(hung.last, OV_KEY_ICE_SESSION_DROP));
    testrun(ov_vocs_frontend_create_session(env.frontend, "4"));
    WAIT(&env, 5 == hung.received);
    testrun(ov_value_api_event_is(hung.last, OV_KEY_ICE_SESSION_CREATE));

    fake_close(&hung);
    fake_close(&good);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_create_answers(void) {

    Env env = {0};
    testrun(env_open(&env, ANSWERED_USEC));
    Told *told = &env.told;

    Fake fake = {0};
    testrun(fake_open(&fake, &env, PASSWORD_FILE, NULL));
    WAIT(&env, 1 == fake.received);
    REGISTERED(&env, 1);

    // refused by the proxy
    testrun(ov_vocs_frontend_create_session(env.frontend, "1"));
    WAIT(&env, 2 == fake.received);
    testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_CREATE, NULL));
    WAIT(&env, 1 == told->created);
    testrun(4711 == told->code);

    // an answer which is none
    testrun(ov_vocs_frontend_create_session(env.frontend, "2"));
    WAIT(&env, 3 == fake.received);
    testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_CREATE,
                        "{\"session\":\"s1\"}"));
    WAIT(&env, 2 == told->created);
    testrun(OV_ERROR_CODE_COMMS_ERROR == told->code);
    WAIT(&env, 4 == fake.received);
    testrun(ov_value_api_event_is(fake.last, OV_KEY_ICE_SESSION_DROP));

    // not answered in time, and answered late: the session is dropped
    env_request_usec(&env, NOT_ANSWERED_USEC);
    testrun(ov_vocs_frontend_create_session(env.frontend, "3"));
    env_request_usec(&env, ANSWERED_USEC);
    WAIT(&env, 3 == told->created);
    testrun(OV_ERROR_TIMEOUT == told->code);
    testrun(0 == strcmp("3", told->uuid));
    testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_CREATE, SESSION("s3")));
    WAIT(&env, 6 == fake.received);
    testrun(ov_value_api_event_is(fake.last, OV_KEY_ICE_SESSION_DROP));
    testrun(0 == strcmp("s3", ov_ice_proxy_vocs_msg_get_session_id(fake.last)));
    testrun(3 == told->created);
    testrun(0 == ov_vocs_frontend_count_sessions(env.frontend));

    // answered twice: the session stays
    testrun(ov_vocs_frontend_create_session(env.frontend, "4"));
    WAIT(&env, 7 == fake.received);
    testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_CREATE, SESSION("s4")));
    testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_CREATE, SESSION("s4")));
    WAIT(&env, 4 == told->created);
    testrun(0 == told->code);
    testrun(5000 == told->port);
    env_run(&env, 50000);
    testrun(7 == fake.received);
    testrun(4 == told->created);
    testrun(1 == ov_vocs_frontend_count_sessions(env.frontend));

    // the id of a session in use
    testrun(ov_vocs_frontend_create_session(env.frontend, "5"));
    WAIT(&env, 8 == fake.received);
    testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_CREATE, SESSION("s4")));
    WAIT(&env, 5 == told->created);
    testrun(OV_ERROR_CODE_ALREADY_SET == told->code);
    testrun(1 == ov_vocs_frontend_count_sessions(env.frontend));

    // no request counts for the load any more
    lock(env.frontend);
    Session *session = ov_dict_get(env.frontend->sessions, "s4");
    size_t creating = session ? session->proxy->creating : 1;
    unlock(env.frontend);
    testrun(0 == creating);

    // the proxy is lost with requests open, each one is answered
    testrun(ov_vocs_frontend_create_session(env.frontend, "6"));
    testrun(ov_vocs_frontend_drop_session(env.frontend, "7", "s4"));
    fake_close(&fake);
    WAIT(&env, 6 == told->created);
    testrun(OV_ERROR_CODE_CONNECTION_LOST == told->code);
    testrun(1 == told->responses[OV_VOCS_FRONTEND_DROP_SESSION]);
    testrun(1 == told->errors[OV_VOCS_FRONTEND_DROP_SESSION]);
    testrun(1 == told->closed[OV_VOCS_FRONTEND_CLOSED_PROXY_LOST]);
    testrun(0 == count(env.frontend, &env.frontend->requests));

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_events_of_proxy(void) {

    Env env = {0};
    testrun(env_open(&env, 0));
    Told *told = &env.told;

    Fake fake = {0};
    testrun(fake_open(&fake, &env, PASSWORD_FILE, NULL));
    WAIT(&env, 1 == fake.received);
    REGISTERED(&env, 1);

    for (int i = 0; i < 2; i++) {
        testrun(ov_vocs_frontend_create_session(env.frontend, "1"));
        WAIT(&env, 2 + i == fake.received);
        testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_CREATE,
                            i ? SESSION("s2") : SESSION("s1")));
        WAIT(&env, 1 + i == told->created);
    }

    const char *candidate =
        "{\"event\":\"candidate\",\"parameter\":{\"session\":\"%s\","
        "\"candidate\":\"c\",\"ufrag\":\"u\",\"SDPMid\":0,"
        "\"SDPMlineIndex\":0}}";
    const char *end = "{\"event\":\"end_of_candidates\","
                      "\"parameter\":{\"session\":\"%s\"}}";
    const char *completed =
        "{\"event\":\"ice_session_completed\",\"parameter\":{\"session\":"
        "\"%s\",\"state\":\"completed\"}}";
    const char *failed =
        "{\"event\":\"ice_session_completed\",\"parameter\":{\"session\":"
        "\"%s\",\"state\":\"failed\"}}";

    // of another proxy: ignored, as for a session nobody knows
    Fake other = {0};
    testrun(fake_open(&other, &env, PASSWORD_FILE, NULL));
    WAIT(&env, 1 == other.received);
    REGISTERED(&env, 2);

    const char *events[] = {candidate, end, completed, failed};
    for (size_t i = 0; i < 4; i++) {
        testrun(fake_send(&other, events[i], "s1"));
        testrun(fake_send(&fake, events[i], "unknown"));
        testrun(fake_send(&fake, events[i], ""));
    }
    testrun(fake_send(&fake, "{\"event\":\"%s\"}", "candidate"));
    testrun(fake_send(&fake, "{\"event\":\"%s\"}", "talk"));
    testrun(fake_send(&fake, "{\"event\":\"%s\"}", "ice_session_completed"));
    env_run(&env, 50000);
    testrun(0 == told->candidates + told->unknown + told->end_of_candidates);
    testrun(0 == told->completed);
    testrun(2 == ov_vocs_frontend_count_sessions(env.frontend));

    testrun(fake_send(&fake, candidate, "s1"));
    testrun(fake_send(&fake, end, "s1"));
    testrun(fake_send(&fake, completed, "s1"));
    WAIT(&env, 1 == told->completed);
    testrun(1 == told->candidates);
    testrun(1 == told->end_of_candidates);

    // none of them was answered
    testrun(3 == fake.received);
    testrun(1 == other.received);

    // the answer of a proxy which was not asked
    testrun(ov_vocs_frontend_end_of_candidates_in(env.frontend, "x", "s1"));
    WAIT(&env, 4 == fake.received);
    ov_value *own = other.last;
    other.last = fake.last;
    testrun(fake_answer(&other, OV_ICE_STRING_END_OF_CANDIDATES, "{}"));
    other.last = own;
    env_run(&env, 50000);
    testrun(0 == told->responses[OV_VOCS_FRONTEND_END_OF_CANDIDATES]);
    testrun(fake_answer(&fake, OV_ICE_STRING_END_OF_CANDIDATES, "{}"));
    WAIT(&env, 1 == told->responses[OV_VOCS_FRONTEND_END_OF_CANDIDATES]);

    testrun(fake_send(&fake, failed, "s1"));
    WAIT(&env, 1 == told->closed[OV_VOCS_FRONTEND_CLOSED_FAILED]);
    testrun(1 == ov_vocs_frontend_count_sessions(env.frontend));

    // unknown to the proxy: gone nevertheless
    testrun(ov_vocs_frontend_drop_session(env.frontend, "d", "s2"));
    WAIT(&env, 5 == fake.received);
    testrun(fake_answer(&fake, OV_KEY_ICE_SESSION_DROP, NULL));
    WAIT(&env, 1 == told->responses[OV_VOCS_FRONTEND_DROP_SESSION]);
    testrun(0 == told->errors[OV_VOCS_FRONTEND_DROP_SESSION]);
    testrun(1 == told->closed[OV_VOCS_FRONTEND_CLOSED_DROPPED]);
    testrun(0 == ov_vocs_frontend_count_sessions(env.frontend));

    fake_close(&fake);
    fake_close(&other);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_requests_within_callback(void) {

    Env env = {0};
    testrun(env_open(&env, 0));
    Told *told = &env.told;

    Fake one = {0};
    testrun(fake_open(&one, &env, PASSWORD_FILE, NULL));
    WAIT(&env, 1 == one.received);
    REGISTERED(&env, 1);

    for (int i = 0; i < 2; i++) {
        testrun(ov_vocs_frontend_create_session(env.frontend, "1"));
        WAIT(&env, 2 + i == one.received);
        testrun(fake_answer(&one, OV_KEY_ICE_SESSION_CREATE,
                            i ? SESSION("s2") : SESSION("s1")));
        WAIT(&env, 1 + i == told->created);
    }

    Fake two = {0};
    testrun(fake_open(&two, &env, PASSWORD_FILE, NULL));
    WAIT(&env, 1 == two.received);
    REGISTERED(&env, 2);

    ov_thread_lock_lock(&g_lock);
    g_told.again = env.frontend;
    ov_thread_lock_unlock(&g_lock);
    fake_close(&one);

    // both are created again at the other proxy
    WAIT(&env, 3 == two.received);
    testrun(2 == told->closed[OV_VOCS_FRONTEND_CLOSED_PROXY_LOST]);
    testrun(fake_answer(&two, OV_KEY_ICE_SESSION_CREATE, SESSION("s3")));
    WAIT(&env, 3 == told->created);
    testrun(1 == ov_vocs_frontend_count_sessions(env.frontend));
    testrun(0 == strcmp(two.id, told->proxy[2]));

    ov_thread_lock_lock(&g_lock);
    g_told.again = NULL;
    ov_thread_lock_unlock(&g_lock);
    fake_close(&two);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The proxy is gone, which the frontend finds out while it sends with its lock
 * held: the connection must not be closed (cb_close waits for the lock) before
 * the event loop runs again */
int test_send_broken(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Fake fake = {0};
    testrun(fake_open(&fake, &env, PASSWORD_FILE, "broken"));
    WAIT(&env, 1 == env.told.registered);

    fake_close(&fake);

    int accepted = 0;
    bool refused = false;

    for (size_t i = 0; (i < 1000) && !refused; i++) {
        refused = !ov_vocs_frontend_create_session(env.frontend, "1");
        if (!refused) accepted++;
        usleep(1000);
    }

    testrun(refused);
    testrun(0 == ov_list_count(env.frontend->lost));

    // no callback within the functions
    told_update(&env);
    testrun(0 == env.told.lost);
    testrun(0 == env.told.created);

    WAIT(&env, 1 == env.told.lost);
    testrun(accepted == env.told.created);
    testrun(accepted == env.told.create_errors);
    testrun(0 == ov_vocs_frontend_count_proxies(env.frontend));

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Threads create sessions, each one is dropped as soon as it is there, and a
 * proxy is lost again and again meanwhile. Whatever was accepted is answered
 * once, and each session is closed once - after it was created. */

#define STRESS_THREADS 4
#define STRESS_REQUESTS 300
#define STRESS_MAX (STRESS_THREADS * STRESS_REQUESTS)

typedef struct Stress {

    ov_vocs_frontend *frontend;

    _Atomic int accepted;
    _Atomic int answered;
    _Atomic int created;
    _Atomic int closed;
    _Atomic int threads;
    _Atomic int wrong;

    ov_thread_lock lock;
    struct {
        ov_id id;
        bool closed;
    } session[STRESS_MAX];
    size_t count;

} Stress;

static void stress_created(void *userdata, const char *uuid,
                           ov_result result,
                           const ov_vocs_frontend_session *session) {

    UNUSED(uuid);
    UNUSED(result);
    Stress *stress = userdata;

    if (session) {

        ov_thread_lock_lock(&stress->lock);
        ov_id_set(stress->session[stress->count].id, session->id);
        stress->count++;
        ov_thread_lock_unlock(&stress->lock);

        stress->created++;

        // fails if the proxy is gone: closed as well then
        ov_vocs_frontend_drop_session(stress->frontend, "drop", session->id);
    }

    stress->answered++;
}

static void stress_closed(void *userdata, const char *id,
                          ov_vocs_frontend_closed reason) {

    UNUSED(reason);
    Stress *stress = userdata;
    bool ok = false;

    ov_thread_lock_lock(&stress->lock);
    for (size_t i = 0; i < stress->count; i++) {
        if (0 != strcmp(id, stress->session[i].id)) continue;
        ok = !stress->session[i].closed;
        stress->session[i].closed = true;
    }
    ov_thread_lock_unlock(&stress->lock);

    if (!ok) stress->wrong++;
    stress->closed++;
}

static void *stress_run(void *data) {

    Stress *stress = data;

    for (int i = 0; i < STRESS_REQUESTS; i++) {
        if (ov_vocs_frontend_create_session(stress->frontend, "same"))
            stress->accepted++;
        usleep(200);
    }

    stress->threads--;
    return NULL;
}

int test_threads(void) {

    Env env = {0};
    testrun(env_open(&env, 0));
    env.frontend = ov_vocs_frontend_free(env.frontend);

    static Stress stress;
    memset(&stress, 0, sizeof(stress));
    testrun(ov_thread_lock_init(&stress.lock, LOCK_USEC));

    ov_vocs_frontend_config config = env_config(&env);
    config.limits.threads = 4;
    config.callback = (__typeof__(config.callback)){
        .userdata = &stress,
        .session.created = stress_created,
        .session.closed = stress_closed};
    env.frontend = ov_vocs_frontend_create(config);
    testrun(env.frontend);
    stress.frontend = env.frontend;

    Fake fake[3] = {0};
    for (size_t i = 0; i < 3; i++) {
        testrun(fake_open(&fake[i], &env, PASSWORD_FILE, NULL));
        fake[i].automatic = true;
    }
    WAIT(&env, 3 == ov_vocs_frontend_count_proxies(env.frontend));

    pthread_t threads[STRESS_THREADS];
    stress.threads = STRESS_THREADS;
    for (size_t i = 0; i < STRESS_THREADS; i++)
        testrun(0 == pthread_create(&threads[i], NULL, stress_run, &stress));

    // one of them is always there
    for (size_t i = 0; 0 < stress.threads; i++) {
        env_run(&env, 10000);
        fake_close(&fake[i % 2]);
        testrun(fake_open(&fake[i % 2], &env, PASSWORD_FILE, NULL));
        fake[i % 2].automatic = true;
    }

    for (size_t i = 0; i < STRESS_THREADS; i++)
        testrun(0 == pthread_join(threads[i], NULL));

    WAIT(&env, (stress.accepted == stress.answered) &&
                   (stress.created == stress.closed));

    testrun(0 < stress.created);
    testrun(0 == stress.wrong);
    testrun(0 == ov_vocs_frontend_count_sessions(env.frontend));
    WAIT(&env, 0 == count(env.frontend, &env.frontend->requests));

    for (size_t i = 0; i < 3; i++) fake_close(&fake[i]);
    testrun(env_close(&env));
    testrun(ov_thread_lock_clear(&stress.lock));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_vocs_frontend_config_from_value);
    testrun_test(test_ov_vocs_frontend_create);
    testrun_test(test_timer);
    testrun_test(test_login_required);
    testrun_test(test_login_late);
    testrun_test(test_proxies_multiplexing);
    testrun_test(test_proxies);
    testrun_test(test_register);
    testrun_test(test_proxy_silent);
    testrun_test(test_create_answers);
    testrun_test(test_replaced_not_closed);
    testrun_test(test_answered_late);
    testrun_test(test_events_of_proxy);
    testrun_test(test_requests_within_callback);
    testrun_test(test_send_broken);
    testrun_test(test_threads);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
