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
        @file           ov_vocs_api_test.c
        @author         Markus Töpfer
        @date           2026-12-13

        The clients are real connections, proxies and mixers are fakes which
        answer, refuse, or do not answer.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_api.c"

#include <ov_base/ov_dir.h>
#include <ov_base/ov_time.h>
#include <ov_app/ov_app.h>
#include <ov_app/ov_core_admin.h>
#include <ov_loop/ov_mixer_msg.h>
#include <ov_ice_proxy/ov_ice_proxy_vocs_app.h>
#include <ov_ice_proxy/ov_ice_proxy_vocs_msg.h>
#include <ov_log/ov_log_forward.h>
#include <ov_mixer/ov_mixer_app.h>
#include <ov_test/ov_test.h>
#include <ov_value/ov_value_io_json_buffer.h>

// the DB for tests is not part of the library
#include "../../ov_vocs_db/src/ov_vocs_test_db.c"

#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PASSWORD_FILE "/tmp/ov_vocs_api_test_password"
#define SESSIONS "/tmp/ov_vocs_api_test_sessions"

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
    ov_vocs_db *db;
    ov_socket_configuration proxies;
    ov_socket_configuration mixers;
    ov_socket_configuration clients;
    ov_vocs_api *api;

} Env;

/* A port which is free, and none of the last ones: they may not be in use yet,
 * and the listeners of one test got the same one now and then */
static ov_socket_configuration any_port(void) {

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

static bool write_password(void) {

    FILE *file = fopen(PASSWORD_FILE, "w");
    if (!file) return false;
    bool ok = (EOF != fputs("some password\n", file));
    ok = (0 == fclose(file)) && ok;
    return ok && (0 == chmod(PASSWORD_FILE, 0600));
}

static bool set_group(ov_vocs_db *db, const char *loop, const char *host) {

    ov_socket_configuration group = {.port = 23458, .type = UDP};
    snprintf(group.host, sizeof(group.host), "%s", host);

    ov_value *val = NULL;
    bool ok = ov_socket_configuration_to_value(group, &val) &&
              ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, loop,
                                           OV_KEY_MULTICAST, val);
    ov_value_free(val);
    return ok;
}

static bool env_open(Env *env, uint64_t request_usec) {

    *env = (Env){0};
    if (!write_password()) return false;

    env->loop = ov_event_loop_default(ov_event_loop_config_default());
    env->io = ov_io_create((ov_io_config){
        .loop = env->loop, .limits.reconnect_interval_usec = 50000});
    env->db = ov_vocs_test_db_create();

    // loop5 has no group
    const char *loops[][2] = {{"loop1", "224.0.0.101"},
                              {"loop2", "224.0.0.112"},
                              {"loop3", "224.0.0.113"},
                              {"loop4", "224.0.0.114"}};
    for (size_t i = 0; i < 4; i++)
        if (!set_group(env->db, loops[i][0], loops[i][1])) return false;

    env->proxies = any_port();
    env->mixers = any_port();
    env->clients = any_port();

    ov_vocs_api_config config = {
        .loop = env->loop,
        .io = env->io,
        .db = env->db,
        .session.path = SESSIONS,
        .frontend.listener.socket = env->proxies,
        .frontend.password.path = PASSWORD_FILE,
        .frontend.limits.request_usec = request_usec,
        .backend.listener.socket = env->mixers,
        .backend.password.path = PASSWORD_FILE,
        .backend.limits.request_usec = request_usec};

    env->api = ov_vocs_api_create(config);

    return env->api &&
           (-1 != ov_app_open_listener(
                      env->api->app,
                      (ov_io_socket_config){.socket = env->clients}));
}

static bool env_close(Env *env) {

    bool ok = (NULL == ov_vocs_api_free(env->api));
    ok = (NULL == ov_io_free(env->io)) && ok;
    ok = (NULL == ov_vocs_db_free(env->db)) && ok;
    ok = (NULL == ov_event_loop_free(env->loop)) && ok;
    unlink(PASSWORD_FILE);
    ov_dir_tree_remove(SESSIONS);
    return ok;
}

static void env_run(Env *env, uint64_t usec) {

    uint64_t end = ov_time_get_abs_timeout_usec(usec);
    while (ov_time_get_abs_timeout_usec(0) < end)
        ov_event_loop_run(env->loop, 5000);
}

/* Run the loop until condition is true, for 10 seconds at most */
#define WAIT(env, condition)                                                   \
    do {                                                                       \
        uint64_t end = ov_time_get_abs_timeout_usec(10 * 1000 * 1000);         \
        while (!(condition) && (ov_time_get_abs_timeout_usec(0) < end))        \
            ov_event_loop_run((env)->loop, 2000);                              \
        testrun(condition);                                                    \
    } while (0)

/* Number of connections logged in, and of requests not answered */
static int64_t count(Env *env, bool requests) {

    ov_vocs_api_i_lock(env->api);
    int64_t out =
        ov_dict_count(requests ? env->api->requests : env->api->conns);
    ov_vocs_api_i_unlock(env->api);
    return out;
}

/*----------------------------------------------------------------------------*/

/* Proxy or mixer */
typedef struct Peer {

    ov_app *app;
    ov_id id;
    bool proxy;
    int socket;

    int answered;       // registrations accepted, see peer_registered
    const char *refuse; // event to refuse
    const char *hold;   // event not to answer, see peer_answer
    ov_value *held;

    char log[2000]; // whatever was requested, and "!" if it is wrong
    int sessions;
    char session[100]; // last one created

} Peer;

static void peer_log(Peer *peer, const char *event, const ov_value *par) {

    char text[200] = {0};
    const ov_value *loop = ov_value_object_get(par, OV_KEY_LOOP);
    const ov_value *on = ov_value_object_get(par, OV_KEY_ON);
    const char *name = ov_value_get_string(loop);

    // the loop is the parameter of a join
    if (0 == strcmp(OV_KEY_JOIN, event)) loop = par;
    if (!name) name = ov_value_get_string(ov_value_object_get(loop, "name"));

    snprintf(text, sizeof(text), "%s%s%s%s ", event, name ? ":" : "",
             name ? name : "",
             on ? (ov_value_is_true(on) ? ":on" : ":off") : "");
    strncat(peer->log, text, sizeof(peer->log) - strlen(peer->log) - 1);
}

static bool peer_answer(Peer *peer, int socket, const ov_value *input,
                        bool ok) {

    ov_value *out =
        ok ? ov_value_api_create_success_response(input)
           : ov_value_api_create_error_response(input, 4711, "refused");

    if (ok && ov_value_api_event_is(input, OV_KEY_ICE_SESSION_CREATE)) {

        char buffer[500] = {0};
        snprintf(peer->session, sizeof(peer->session), "%.8s-%i", peer->id,
                 ++peer->sessions);
        snprintf(buffer, sizeof(buffer),
                 "{\"session\":\"%s\",\"type\":\"offer\",\"sdp\":\"v=0\","
                 "\"proxy\":[{\"id\":0,\"ssrc\":1,\"socket\":{\"host\":"
                 "\"127.0.0.1\",\"port\":5000,\"type\":\"UDP\"}}]}",
                 peer->session);
        ov_vocs_api_i_set(out, OV_KEY_RESPONSE, ov_value_json_decode(buffer));

    } else if (ok && ov_value_api_event_is(input, OV_KEY_STATE)) {

        ov_vocs_api_i_set(out, OV_KEY_RESPONSE,
                        ov_value_json_decode("{\"some\":\"state\"}"));
    }

    bool sent = ov_app_send(peer->app, socket, out);
    ov_value_free(out);
    return sent;
}

/* Answer what was held */
static bool peer_go_on(Peer *peer, bool ok) {

    ov_value *held = peer->held;
    peer->held = NULL;
    bool sent = held && peer_answer(peer, peer->socket, held, ok);
    ov_value_free(held);
    return sent;
}

/* The API counts a proxy once it is registered, but uses it only after it told
 * so: that is the end of the same event, and a session asked for in between was
 * refused. The events of a connection are processed one after the other, so
 * the proxy registers again (which changes nothing) until the second answer. */
static void peer_registered(Peer *peer, int socket, const ov_value *input) {

    if (!peer->proxy || (2 <= peer->answered) ||
        !ov_value_api_event_is(input, OV_KEY_REGISTER)) return;

    if ((0 == ov_value_api_get_error_code(input)) && (2 == ++peer->answered))
        return;

    ov_value *msg = ov_ice_proxy_vocs_msg_register(peer->id);
    ov_app_send(peer->app, socket, msg);
    ov_value_free(msg);
}

static void peer_event(void *userdata, const char *name, int socket,
                       const ov_value *input) {

    Peer *peer = userdata;

    if (ov_value_api_get_response(input)) {
        peer_registered(peer, socket, input);
        return;
    }

    peer_log(peer, name, ov_value_api_get_parameter(input));

    if (peer->hold && (0 == strcmp(peer->hold, name))) {

        // one after the other only
        if (peer->held) strcat(peer->log, "!");
        ov_value_free(peer->held);
        peer->held = ov_value_clone(input);
        return;
    }

    peer_answer(peer, socket, input,
                !peer->refuse || (0 != strcmp(peer->refuse, name)));
}

static void peer_connected(void *userdata, int socket) {

    Peer *peer = userdata;
    peer->socket = socket;

    ov_value *msg = peer->proxy ? ov_ice_proxy_vocs_msg_register(peer->id)
                                : ov_mixer_msg_register(peer->id, OV_KEY_AUDIO);
    ov_app_send(peer->app, socket, msg);
    ov_value_free(msg);
}

static bool peer_open(Peer *peer, Env *env, bool proxy) {

    *peer = (Peer){.socket = -1, .proxy = proxy};
    ov_id_fill_with_uuid(peer->id);

    ov_app_config config = {.loop = env->loop,
                            .io = env->io,
                            .events_in_loop = true,
                            .name = "peer",
                            .callbacks.userdata = peer,
                            .callbacks.connected = peer_connected};

    snprintf(config.peer.login_path, sizeof(config.peer.login_path), "%s",
             PASSWORD_FILE);

    peer->app = ov_app_create(config);
    if (!peer->app) return false;

    const char *names[] = {OV_KEY_REGISTER,
                           OV_KEY_ICE_SESSION_CREATE,
                           OV_KEY_ICE_SESSION_DROP,
                           OV_KEY_ICE_SESSION_UPDATE,
                           OV_ICE_STRING_CANDIDATE,
                           OV_ICE_STRING_END_OF_CANDIDATES,
                           OV_KEY_TALK,
                           OV_KEY_ACQUIRE,
                           OV_KEY_RELEASE,
                           OV_KEY_JOIN,
                           OV_KEY_LEAVE,
                           OV_KEY_VOLUME,
                           OV_KEY_STATE};

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!ov_app_register(peer->app, names[i], peer, peer_event))
            return false;

    ov_app_open_connection(
        peer->app,
        (ov_io_socket_config){.socket = proxy ? env->proxies : env->mixers});
    return true;
}

static void peer_close(Peer *peer) {

    peer->app = ov_app_free(peer->app);
    peer->held = ov_value_free(peer->held);
}

/* Send an event of the proxy for a session */
static bool proxy_send(Peer *peer, const char *event, const char *session,
                       const char *more) {

    char buffer[1000] = {0};
    snprintf(buffer, sizeof(buffer),
             "{\"event\":\"%s\",\"parameter\":{\"session\":\"%s\"%s}}", event,
             session, more);

    ov_value *msg = ov_value_json_decode(buffer);
    bool ok = msg && ov_app_send(peer->app, peer->socket, msg);
    ov_value_free(msg);
    return ok;
}

static bool proxy_completed(Peer *peer, const char *session,
                            const char *state) {

    char more[100] = {0};
    snprintf(more, sizeof(more), ",\"state\":\"%s\"", state);
    return proxy_send(peer, "ice_session_completed", session, more);
}

/*----------------------------------------------------------------------------*/

#define MAX_MESSAGES 4000

typedef struct Client {

    ov_io *io;
    const char *id;
    int socket;
    int closed;
    int uuid; // of the last request
    ov_value_io_json_buffer *buffer;

    ov_value *msg[MAX_MESSAGES]; // whatever was received
    size_t count;

} Client;

static void client_msg(void *userdata, int socket, ov_value *value) {

    UNUSED(socket);
    Client *client = userdata;
    if (MAX_MESSAGES == client->count) abort();
    client->msg[client->count++] = value;
}

static void client_wrong(void *userdata, int socket) {

    UNUSED(userdata);
    UNUSED(socket);
    abort();
}

static bool client_io(void *userdata, int socket, const char *domain,
                      const ov_memory_pointer data) {

    UNUSED(domain);
    Client *client = userdata;
    return ov_value_io_json_buffer_push(client->buffer, socket, data);
}

static void client_closed(void *userdata, int socket) {

    UNUSED(socket);
    Client *client = userdata;
    client->closed++;
    client->socket = -1;
}

static bool client_open(Client *client, Env *env, const char *id) {

    *client = (Client){.io = env->io, .id = id, .socket = -1};

    client->buffer =
        ov_value_io_json_buffer_create((ov_value_io_json_buffer_config){
            .objects_only = true,
            .callback = {.userdata = client,
                         .success = client_msg,
                         .failure = client_wrong}});

    client->socket = ov_io_open_connection(
        env->io,
        (ov_io_socket_config){.socket = env->clients,
                              .callbacks = {.userdata = client,
                                            .io = client_io,
                                            .close = client_closed}});

    return client->buffer && (-1 != client->socket);
}

static void client_clear(Client *client) {

    for (size_t i = 0; i < client->count; i++) ov_value_free(client->msg[i]);
    client->count = 0;
}

static void client_close(Client *client) {

    if (-1 != client->socket) ov_io_close(client->io, client->socket);
    client_clear(client);
    client->buffer = ov_value_io_json_buffer_free(client->buffer);
}

/* Send a request with the JSON parameter, ' instead of " */
static bool client_send(Client *client, const char *event,
                        const char *parameter) {

    // (a broadcast larger than OV_CORE_ADMIN_MESSAGE_MAX is sent as well)
    char buffer[4 * OV_CORE_ADMIN_MESSAGE_MAX] = {0};
    snprintf(buffer, sizeof(buffer),
             "{'event':'%s','uuid':'%i','client':'%s','parameter':%s}", event,
             ++client->uuid, client->id, parameter ? parameter : "{}");

    for (char *c = buffer; *c; c++)
        if ('\'' == *c) *c = '"';

    return ov_io_send(client->io, client->socket,
                      (ov_memory_pointer){.start = (uint8_t *)buffer,
                                          .length = strlen(buffer)});
}

/* The only answer to a request, NULL if there is none. Two are an error. */
static ov_value *answer_of(const Client *client, int uuid) {

    ov_value *out = NULL;

    for (size_t i = 0; i < client->count; i++) {

        const char *id = ov_value_api_get_uuid(client->msg[i]);
        if (!id || !ov_value_api_get_response(client->msg[i]) ||
            (uuid != atoi(id)))
            continue;

        if (out) abort();
        out = client->msg[i];
    }

    return out;
}

/* Send a request, and wait for its answer */
static ov_value *request(Env *env, Client *client, const char *event,
                         const char *parameter) {

    if (!client_send(client, event, parameter)) return NULL;

    uint64_t end = ov_time_get_abs_timeout_usec(10 * 1000 * 1000);

    while (!answer_of(client, client->uuid) &&
           (ov_time_get_abs_timeout_usec(0) < end))
        ov_event_loop_run(env->loop, 2000);

    return answer_of(client, client->uuid);
}

/* @returns the error code of the answer, 0 for success, -1 without answer */
static int64_t code_of(const ov_value *answer) {

    if (!answer) return -1;
    return (int64_t)ov_value_api_get_error_code(answer);
}

static int64_t ask(Env *env, Client *client, const char *event,
                   const char *parameter) {

    return code_of(request(env, client, event, parameter));
}

/* The window of the broadcasts of user begins right now: the test does not
 * have to get here within its 10 s */
static bool broadcasts_begin(Env *env, const char *user) {

    ov_vocs_api_i_lock(env->api);
    BroadcastWindow *window = ov_dict_get(env->api->broadcasts, user);
    if (window) window->start = ov_time_get_current_time_usecs();
    ov_vocs_api_i_unlock(env->api);
    return NULL != window;
}

/* Number of messages which are no answers, with all the strings (path, value)
 * given, ended by NULL */
static int told(const Client *client, const char *event, ...) {

    int found = 0;

    for (size_t i = 0; i < client->count; i++) {

        const ov_value *msg = client->msg[i];
        if (!ov_value_api_event_is(msg, event) ||
            ov_value_api_get_response(msg))
            continue;

        bool ok = true;
        va_list args;
        va_start(args, event);

        for (const char *path = va_arg(args, const char *); path;
             path = va_arg(args, const char *)) {

            const char *expect = va_arg(args, const char *);
            const char *is =
                ov_value_get_string(ov_value_pointer_get(msg, path));
            ok = ok && is && (0 == strcmp(is, expect));
        }

        va_end(args);
        if (ok) found++;
    }

    return found;
}

static const char *string_of(const ov_value *msg, const char *path) {

    const char *out = ov_value_get_string(ov_value_pointer_get(msg, path));
    return out ? out : "";
}

static size_t count_of(const ov_value *msg, const char *path) {

    return ov_value_array_count(ov_value_pointer_get(msg, path));
}

/*----------------------------------------------------------------------------*/

static int64_t login(Env *env, Client *client, const char *user) {

    char par[200] = {0};
    snprintf(par, sizeof(par), "{'user':'%s','password':'%s'}", user, user);
    return ask(env, client, "login", par);
}

static bool login_as(Env *env, Client *client, const char *id,
                     const char *user, const char *role) {

    char par[200] = {0};
    snprintf(par, sizeof(par), "{'role':'%s'}", role);

    return client_open(client, env, id) && (0 == login(env, client, user)) &&
           (0 == ask(env, client, "authorize", par));
}

/* Get a media session, the proxy is the only one */
static bool media(Env *env, Client *client, Peer *proxy) {

    size_t sessions = (size_t)proxy->sessions;

    if ((0 != ask(env, client, "media", "{'type':'request'}")) ||
        (sessions + 1 != (size_t)proxy->sessions) ||
        !proxy_completed(proxy, proxy->session, "completed"))
        return false;

    uint64_t end = ov_time_get_abs_timeout_usec(10 * 1000 * 1000);
    while (!told(client, "media_ready", NULL) &&
           (ov_time_get_abs_timeout_usec(0) < end))
        ov_event_loop_run(env->loop, 2000);

    return 1 == told(client, "media_ready", "/type", "unicast", NULL);
}

#define STATE(loop, state) "{'loop':'" loop "','state':'" state "'}"
#define SWITCH "client_switch_loop_state"
#define VOLUME "client_switch_loop_volume"
#define TALK "client_talking"

/* Something of the last message like that, not an answer */
static const ov_value *last_of(const Client *client, const char *event,
                               const char *path) {

    for (size_t i = client->count; i > 0; i--)
        if (ov_value_api_event_is(client->msg[i - 1], event) &&
            !ov_value_api_get_response(client->msg[i - 1]))
            return ov_value_pointer_get(client->msg[i - 1], path);

    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_vocs_api_config_from_value(void) {

    ov_vocs_api_config config = ov_vocs_api_config_from_value(NULL);
    testrun(!config.mfa);
    testrun(!config.webauthn.require_user_verification);
    testrun(!config.ldap.enabled);
    testrun(0 == config.session.path[0]);

    ov_value *val = ov_value_json_decode(
        "{\"frontend\":{\"socket\":{\"host\":\"127.0.0.1\","
        "\"port\":1,\"type\":\"TCP\"}},"
        "\"backend\":{\"socket\":{\"host\":\"127.0.0.1\","
        "\"port\":2,\"type\":\"TCP\"}},"
        "\"session\":{\"path\":\"/some/path\"},\"mfa\":true,"
        "\"webauthn\":{\"require_user_verification\":true},"
        "\"ldap\":{\"enabled\":true,\"host\":\"ldap\",\"roles\":true},"
        "\"limits\":{\"threads\":3,\"media_per_user\":2},"
        "\"turn\":{\"secret\":{\"path\":\"/some/secret\"},\"ttl\":600,"
        "\"urls\":[\"turn:192.0.2.1:3478\"]}}");
    testrun(val);

    config = ov_vocs_api_config_from_value(val);
    testrun(1 == config.frontend.listener.socket.port);
    testrun(2 == config.backend.listener.socket.port);
    testrun(0 == strcmp("/some/path", config.session.path));
    testrun(config.mfa);
    testrun(config.webauthn.require_user_verification);
    testrun(config.ldap.enabled);
    testrun(config.ldap.config.roles);
    testrun(0 == strcmp("ldap", config.ldap.config.host));
    testrun(3 == config.limits.threads);
    testrun(2 == config.limits.media_per_user);
    testrun(ov_vocs_turn_enabled(&config.turn));
    testrun(0 == strcmp("/some/secret", config.turn.secret.path));
    testrun(600 == config.turn.ttl);
    testrun(0 == strcmp("turn:192.0.2.1:3478", config.turn.url[0]));

    val = ov_value_free(val);

    // too long, or no number: the default instead of another file or limit
    char path[2 * PATH_MAX] = {0};
    memset(path, 'a', sizeof(path) - 1);
    ov_value *inner = ov_value_object();
    testrun(ov_value_object_set(inner, "path", ov_value_string(path)));
    val = ov_value_json_decode(
        "{\"limits\":{\"threads\":1.5,\"media_per_user\":-1}}");
    testrun(ov_value_object_set(val, "session", inner));
    config = ov_vocs_api_config_from_value(val);
    testrun(0 == config.session.path[0]);
    testrun(0 == config.limits.threads);
    testrun(0 == config.limits.media_per_user);
    testrun(!ov_vocs_turn_enabled(&config.turn));
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_api_create(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    testrun(ov_vocs_api_cast(env.api));
    testrun(!ov_vocs_api_cast(NULL));
    testrun(!ov_vocs_api_cast(env.db));
    testrun(!ov_vocs_api_free(NULL));

    testrun(0 == ov_vocs_api_count_proxies(NULL));
    testrun(0 == ov_vocs_api_count_mixers(NULL).mixers);

    testrun(!ov_vocs_api_enable_websocket_events(NULL, "a", "b"));
    testrun(!ov_vocs_api_enable_websocket_events(env.api, NULL, "b"));
    testrun(!ov_vocs_api_enable_websocket_events(env.api, "a", NULL));

    ov_vocs_api_config config = env.api->config;
    config.frontend.listener.socket = any_port();
    config.backend.listener.socket = any_port();

    ov_vocs_api_config wrong = config;
    wrong.loop = NULL;
    testrun(!ov_vocs_api_create(wrong));
    wrong = config;
    wrong.io = NULL;
    testrun(!ov_vocs_api_create(wrong));
    wrong = config;
    wrong.db = NULL;
    testrun(!ov_vocs_api_create(wrong));

    // in use
    wrong = config;
    wrong.frontend.listener.socket = env.proxies;
    testrun(!ov_vocs_api_create(wrong));
    wrong = config;
    wrong.backend.listener.socket = env.mixers;
    testrun(!ov_vocs_api_create(wrong));

    ov_vocs_api *other = ov_vocs_api_create(config);
    testrun(other);
    testrun(!ov_vocs_api_free(other));

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A request which cannot be stored is not open for ever */
int test_request_not_stored(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    ov_vocs_api *api = env.api;
    ov_value *input = ov_value_api_message_create("some", NULL, 0);
    Conn *conn = calloc(1, sizeof(Conn));
    testrun(input && conn);
    conn->socket = 1000; // none of the environment

    ov_vocs_api_i_lock(api);
    testrun(ov_dict_set(api->conns, ov_vocs_api_i_key_of(1000), conn, NULL));

    ov_dict *requests = api->requests;
    Request *one =
        ov_vocs_api_i_request_create_unlocked(conn, REQUEST_PROXY, input);
    testrun(one);
    testrun(1 == conn->open);

    api->requests = NULL;
    testrun(!ov_vocs_api_i_request_store_unlocked(api, one));
    testrun(0 == conn->open);

    one = ov_vocs_api_i_request_create_unlocked(conn, REQUEST_PROXY, NULL);
    testrun(!ov_vocs_api_i_request_store_unlocked(api, one));
    testrun(0 == conn->open);
    testrun(!ov_vocs_api_i_request_store_unlocked(api, NULL));

    api->requests = requests;
    testrun(ov_dict_del(api->conns, ov_vocs_api_i_key_of(1000)));
    ov_vocs_api_i_unlock(api);

    ov_value_free(input);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_login(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Client c = {0};
    testrun(client_open(&c, &env, "c1"));

    // before the login
    testrun(0 == ask(&env, &c, "is_ldap_enabled", NULL));
    testrun(ov_value_is_false(
        ov_value_pointer_get(c.msg[c.count - 1], "/response/users")));

    for (size_t i = 0; i < ov_vocs_api_i_events_count; i++)
        testrun(0 < ask(&env, &c, ov_vocs_api_i_events[i].name, NULL));

    size_t n = 0;
    const ov_vocs_db_api_event *db = ov_vocs_db_api_events(&n);
    for (size_t i = 0; i < n; i++)
        if (OV_VOCS_DB_API_CHANGE != db[i].kind)
            testrun(0 < ask(&env, &c, db[i].name, NULL));

    testrun(0 == count(&env, false));

    testrun(0 == login(&env, &c, "user3"));
    const char *session = string_of(c.msg[c.count - 1], "/response/session");
    testrun(0 != session[0]);

    // not sent back
    testrun(!ov_value_pointer_get(c.msg[c.count - 1],
                                  "/request/parameter/password"));

    char par[300] = {0};
    snprintf(par, sizeof(par), "{'user':'user3','session':'%s'}", session);
    testrun(0 == ask(&env, &c, "extend_login_session", par));

    // a role is needed
    testrun(OV_ERROR_CODE_AUTH == ask(&env, &c, "db_get_role_loops", NULL));
    testrun(OV_ERROR_CODE_AUTH ==
            ask(&env, &c, SWITCH, STATE("loop1", "recv")));
    testrun(1 == count(&env, false));

    testrun(OV_ERROR_CODE_PARAMETER_ERROR == ask(&env, &c, "authorize", NULL));
    testrun(OV_ERROR_CODE_AUTH ==
            ask(&env, &c, "authorize", "{'role':'role2'}"));
    testrun(OV_ERROR_CODE_AUTH ==
            ask(&env, &c, "authorize", "{'role':'unknown'}"));
    testrun(0 == ask(&env, &c, "authorise", "{'role':'role3'}"));
    testrun(0 ==
            strcmp("role3", string_of(c.msg[c.count - 1], "/response/id")));

    // once
    testrun(OV_ERROR_CODE_NOT_IMPLEMENTED ==
            ask(&env, &c, "authorize", "{'role':'role1'}"));

    ov_value *msg = request(&env, &c, "db_get_role_loops", NULL);
    testrun(0 == code_of(msg));
    testrun(ov_value_pointer_get(msg, "/response/loops/loop1"));
    testrun(!ov_value_pointer_get(msg, "/response/loops/loop4"));

    testrun(0 == ask(&env, &c, "logout", NULL));
    WAIT(&env, 1 == c.closed);
    testrun(0 == count(&env, false));
    client_close(&c);

    // some other user with the connection
    testrun(login_as(&env, &c, "c1", "user3", "role3"));
    testrun(0 == login(&env, &c, "user1"));
    testrun(OV_ERROR_CODE_AUTH == ask(&env, &c, "db_get_role_loops", NULL));
    WAIT(&env, 1 == c.closed);
    testrun(0 == count(&env, false));
    client_close(&c);

    // not logged in
    testrun(client_open(&c, &env, "c1"));
    testrun(0 == ask(&env, &c, "logout", NULL));
    client_close(&c);

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define TURN_SECRET "/tmp/ov_vocs_api_test_turn_secret"

int test_ice_servers(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Client c = {0};
    testrun(client_open(&c, &env, "c1"));

    // not logged in
    testrun(OV_ERROR_CODE_AUTH == ask(&env, &c, "get_ice_servers", NULL));

    // not configured: the client uses its own
    testrun(0 == login(&env, &c, "user3"));
    testrun(OV_ERROR_CODE_NOT_ENABLED_ERROR ==
            ask(&env, &c, "get_ice_servers", NULL));

    // set before the request, read by the worker afterwards
    ov_vocs_api_i_lock(env.api);
    env.api->config.turn = (ov_vocs_turn_config){
        .secret.path = TURN_SECRET, .ttl = 600, .urls = 1,
        .url = {"turn:192.0.2.1:3478"}};
    ov_vocs_api_i_unlock(env.api);

    // no secret
    unlink(TURN_SECRET);
    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            ask(&env, &c, "get_ice_servers", NULL));

    FILE *file = fopen(TURN_SECRET, "w");
    testrun(file);
    testrun(EOF != fputs("north\n", file));
    testrun(0 == fclose(file));
    testrun(0 == chmod(TURN_SECRET, 0600));

    uint64_t before = (uint64_t)time(NULL);
    ov_value *msg = request(&env, &c, "get_ice_servers", NULL);
    uint64_t after = (uint64_t)time(NULL);
    testrun(0 == code_of(msg));

    const char *username = string_of(msg, "/response/ice_servers/0/username");
    const char *credential =
        string_of(msg, "/response/ice_servers/0/credential");
    testrun(0 == strcmp("turn:192.0.2.1:3478",
                        string_of(msg, "/response/ice_servers/0/urls/0")));

    // "<end>:user3", end of now and the ttl
    char *colon = strchr(username, ':');
    testrun(colon && (0 == strcmp(":user3", colon)));
    uint64_t end = strtoull(username, NULL, 10);
    testrun((before + 600 <= end) && (end <= after + 600));

    char expect_user[OV_VOCS_TURN_USERNAME_MAX];
    char expect[OV_VOCS_TURN_CREDENTIAL_MAX];
    testrun(ov_vocs_turn_credential("north", "user3", end, expect_user, expect));
    testrun(0 == strcmp(expect_user, username));
    testrun(0 == strcmp(expect, credential));

    unlink(TURN_SECRET);
    client_close(&c);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Socket of the server the user is logged in at, -1 if none */
static int socket_of(Env *env, const char *user) {

    int out = -1;
    ov_vocs_api_i_lock(env->api);

    for (int s = 0; (-1 == out) && (s < 4096); s++) {
        const Conn *conn =
            ov_dict_get(env->api->conns, ov_vocs_api_i_key_of(s));
        if (conn && (0 == strcmp(conn->user, user))) out = s;
    }

    ov_vocs_api_i_unlock(env->api);
    return out;
}

/* A DB event is run unlocked: meanwhile the socket may be taken by another
 * client, which must not get the answer for the former one. */
int test_db_event_done(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Client c = {0};
    testrun(client_open(&c, &env, "c1"));
    testrun(0 == login(&env, &c, "user3"));

    // the connection is set up with the first event after the login
    testrun(0 == ask(&env, &c, "db_get_user_data", NULL));

    int socket = socket_of(&env, "user3");
    testrun(-1 != socket);

    ov_value *input = ov_value_json_decode(
        "{\"event\":\"db_get_user_data\",\"uuid\":\"77\"}");
    testrun(input);

    // run for another user at the same socket: dropped
    ov_vocs_api_i_lock(env.api);
    ov_vocs_api_i_db_event_done_unlocked(
        env.api, OV_VOCS_DB_SET_USER_DATA, socket, input, "user4", 0,
        ov_value_json_decode("{\"secret\":\"of user4\"}"));
    ov_vocs_api_i_unlock(env.api);

    // closed meanwhile: dropped
    ov_vocs_api_i_lock(env.api);
    ov_vocs_api_i_db_event_done_unlocked(env.api, OV_VOCS_DB_SET_USER_DATA,
                                         socket + 4000, input, "user3", 0,
                                         ov_value_object());
    ov_vocs_api_i_unlock(env.api);

    env_run(&env, 200 * 1000);
    testrun(!answer_of(&c, 77));
    testrun(0 == told(&c, OV_VOCS_DB_SET_USER_DATA, NULL));

    // still the same user: answered
    ov_vocs_api_i_lock(env.api);
    ov_vocs_api_i_db_event_done_unlocked(
        env.api, "db_get_user_data", socket, input, "user3", 0,
        ov_value_json_decode("{\"some\":\"data\"}"));
    ov_vocs_api_i_unlock(env.api);

    WAIT(&env, answer_of(&c, 77));
    testrun(0 == strcmp("data", string_of(answer_of(&c, 77),
                                          "/response/some")));

    ov_value_free(input);
    client_close(&c);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* get_ice_servers runs unlocked: on socket reuse, close, or OOM (!user) the
 * answer is dropped and the (potentially reused) socket is not closed. */
int test_ice_servers_done(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Client c = {0};
    testrun(client_open(&c, &env, "c1"));
    testrun(0 == login(&env, &c, "user3"));
    testrun(OV_ERROR_CODE_NOT_ENABLED_ERROR ==
            ask(&env, &c, "get_ice_servers", NULL));

    int socket = socket_of(&env, "user3");
    testrun(-1 != socket);

    ov_value *input = ov_value_json_decode(
        "{\"event\":\"get_ice_servers\",\"uuid\":\"78\"}");
    testrun(input);

    // another user at the same socket: dropped
    ov_vocs_api_i_lock(env.api);
    ov_vocs_api_i_ice_servers_done_unlocked(
        env.api, socket, input, "user4", 0,
        ov_value_json_decode("{\"secret\":\"of user4\"}"));
    ov_vocs_api_i_unlock(env.api);

    // closed meanwhile: dropped
    ov_vocs_api_i_lock(env.api);
    ov_vocs_api_i_ice_servers_done_unlocked(
        env.api, socket + 4000, input, "user3", 0, ov_value_object());
    ov_vocs_api_i_unlock(env.api);

    // OOM (!user): dropped without closing the socket
    ov_vocs_api_i_lock(env.api);
    ov_vocs_api_i_ice_servers_done_unlocked(
        env.api, socket, input, NULL, OV_ERROR_CODE_PROCESSING_ERROR,
        ov_value_object());
    ov_vocs_api_i_unlock(env.api);

    env_run(&env, 200 * 1000);
    testrun(!answer_of(&c, 78));

    // socket is still open for user3 and receives its own answer
    ov_vocs_api_i_lock(env.api);
    ov_vocs_api_i_ice_servers_done_unlocked(
        env.api, socket, input, "user3", 0,
        ov_value_json_decode("{\"ice_servers\":[]}"));
    ov_vocs_api_i_unlock(env.api);

    WAIT(&env, answer_of(&c, 78));
    testrun(0 == code_of(answer_of(&c, 78)));
    testrun(NULL != ov_value_pointer_get(answer_of(&c, 78),
                                         "/response/ice_servers"));

    ov_value_free(input);
    client_close(&c);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_media(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Client c = {0};
    testrun(login_as(&env, &c, "c1", "user1", "role1"));

    testrun(OV_ERROR_CODE_PARAMETER_ERROR == ask(&env, &c, "media", NULL));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &c, "media", "{'type':'answer'}"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &c, "media", "{'type':'offer','sdp':'v=0'}"));
    testrun(OV_ERROR_CODE_SESSION_UNKNOWN ==
            ask(&env, &c, "media", "{'type':'answer','sdp':'v=0'}"));
    testrun(OV_ERROR_CODE_SESSION_UNKNOWN ==
            ask(&env, &c, "end_of_candidates", NULL));

    // no proxy
    testrun(0 < ask(&env, &c, "media", "{'type':'request'}"));

    Peer proxy = {0};
    testrun(peer_open(&proxy, &env, true));
    WAIT(&env, (2 == proxy.answered) &&
                   (1 == ov_vocs_api_count_proxies(env.api)));

    // no mixer: the session is dropped, and the connection kept
    ov_value *msg = request(&env, &c, "media", "{'type':'request'}");
    testrun(0 < code_of(msg));
    testrun(0 == strcmp("no mixer available",
                        ov_value_api_get_error_desc(msg)));
    WAIT(&env, strstr(proxy.log, OV_KEY_ICE_SESSION_DROP));
    testrun(0 == c.closed);

    Peer mixer = {0};
    testrun(peer_open(&mixer, &env, false));
    WAIT(&env, 1 == ov_vocs_api_count_mixers(env.api).mixers);

    // refused by the proxy
    proxy.refuse = OV_KEY_ICE_SESSION_CREATE;
    testrun(0 < ask(&env, &c, "media", "{'type':'request'}"));
    proxy.refuse = NULL;

    // two at once: the second one is refused
    proxy.hold = OV_KEY_ICE_SESSION_CREATE;
    testrun(client_send(&c, "media", "{'type':'request'}"));
    int first = c.uuid;
    WAIT(&env, proxy.held);
    testrun(OV_ERROR_CODE_ALREADY_SET ==
            ask(&env, &c, "media", "{'type':'request'}"));
    proxy.hold = NULL;
    mixer.hold = OV_KEY_ACQUIRE;
    testrun(peer_go_on(&proxy, true));
    WAIT(&env, answer_of(&c, first));
    msg = answer_of(&c, first);
    testrun(0 == code_of(msg));
    testrun(0 == strcmp("offer", string_of(msg, "/response/type")));
    testrun(0 == strcmp("v=0", string_of(msg, "/response/sdp")));
    testrun(OV_ERROR_CODE_ALREADY_SET ==
            ask(&env, &c, "media", "{'type':'request'}"));

    // input of the client
    testrun(0 == ask(&env, &c, "media", "{'type':'answer','sdp':'v=0'}"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &c, "candidate", "{'candidate':'c'}"));
    testrun(0 == ask(&env, &c, "candidate",
                     "{'candidate':'c','ufrag':'u','sdpMid':0,"
                     "'sdpMLineIndex':0}"));
    testrun(0 == ask(&env, &c, "end_of_candidates", NULL));
    proxy.refuse = OV_KEY_ICE_SESSION_UPDATE;
    testrun(4711 == ask(&env, &c, "media", "{'type':'answer','sdp':'v=0'}"));
    proxy.refuse = NULL;

    // of the proxy
    testrun(proxy_send(&proxy, "candidate", proxy.session,
                       ",\"candidate\":\"x\",\"ufrag\":\"y\",\"SDPMid\":0,"
                       "\"SDPMlineIndex\":0"));
    testrun(proxy_send(&proxy, "end_of_candidates", proxy.session, ""));
    WAIT(&env, 1 == told(&c, "end_of_candidates", "/type", "unicast", NULL));
    testrun(1 == told(&c, "candidate", "/type", "unicast",
                      "/parameter/candidate", "x", NULL));

    // not ready before both are
    testrun(proxy_completed(&proxy, proxy.session, "completed"));
    WAIT(&env, mixer.held);
    testrun(OV_ERROR_CODE_SESSION_UNKNOWN ==
            ask(&env, &c, SWITCH, STATE("loop1", "recv")));
    testrun(0 == told(&c, "media_ready", NULL));
    testrun(peer_go_on(&mixer, true));
    mixer.hold = NULL;
    WAIT(&env, 1 == told(&c, "media_ready", NULL));

    // told once
    testrun(proxy_completed(&proxy, proxy.session, "completed"));
    env_run(&env, 50000);
    testrun(1 == told(&c, "media_ready", NULL));

    // after authorize only, and some sessions of a user at once
    Client other = {0};
    testrun(client_open(&other, &env, "c2"));
    testrun(0 == login(&env, &other, "user1"));
    testrun(OV_ERROR_CODE_AUTH ==
            ask(&env, &other, "media", "{'type':'request'}"));
    testrun(0 == ask(&env, &other, "authorize", "{'role':'role1'}"));
    int sessions = proxy.sessions;
    env.api->config.limits.media_per_user = 1;
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &other, "media", "{'type':'request'}"));
    testrun(sessions == proxy.sessions);
    env.api->config.limits.media_per_user = 0;
    client_close(&other);
    WAIT(&env, 1 == count(&env, false));

    // closed by the client: everything is released
    client_close(&c);
    WAIT(&env, 0 == ov_vocs_api_count_mixers(env.api).used);
    WAIT(&env, 0 == ov_vocs_frontend_count_sessions(env.api->frontend));
    WAIT(&env, 0 == count(&env, true));
    testrun(0 == count(&env, false));
    testrun(0 == ov_dict_count(env.api->sessions));

    // the session is created when the client is gone
    testrun(login_as(&env, &c, "c1", "user1", "role1"));
    proxy.hold = OV_KEY_ICE_SESSION_CREATE;
    testrun(client_send(&c, "media", "{'type':'request'}"));
    WAIT(&env, proxy.held);
    client_close(&c);
    WAIT(&env, 0 == count(&env, false));
    proxy.log[0] = 0;
    proxy.hold = NULL;
    testrun(peer_go_on(&proxy, true));
    WAIT(&env, strstr(proxy.log, OV_KEY_ICE_SESSION_DROP));
    WAIT(&env, 0 == ov_vocs_frontend_count_sessions(env.api->frontend));
    testrun(0 == ov_vocs_api_count_mixers(env.api).used);

    peer_close(&proxy);
    peer_close(&mixer);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Whatever a client needs is gone: it is closed */
int test_media_lost(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    for (int i = 0; i < 4; i++) {

        Peer proxy = {0};
        Peer mixer = {0};
        Client c = {0};
        testrun(peer_open(&proxy, &env, true));
        testrun(peer_open(&mixer, &env, false));
        WAIT(&env, (2 == proxy.answered) &&
                   (1 == ov_vocs_api_count_proxies(env.api)));
        WAIT(&env, 1 == ov_vocs_api_count_mixers(env.api).mixers);
        testrun(login_as(&env, &c, "c1", "user1", "role1"));

        if (3 == i) {

            mixer.refuse = OV_KEY_ACQUIRE;
            testrun(0 == ask(&env, &c, "media", "{'type':'request'}"));

        } else {

            testrun(media(&env, &c, &proxy));
            testrun(0 == ask(&env, &c, SWITCH, STATE("loop1", "send")));

            if (0 == i) proxy.app = ov_app_free(proxy.app);
            if (1 == i) mixer.app = ov_app_free(mixer.app);
            if (2 == i)
                testrun(proxy_completed(&proxy, proxy.session, "failed"));
        }

        WAIT(&env, 1 == c.closed);
        WAIT(&env, 0 == count(&env, false));
        WAIT(&env, 0 == count(&env, true));
        WAIT(&env, 0 == ov_vocs_frontend_count_sessions(env.api->frontend));
        WAIT(&env, 0 == ov_vocs_api_count_mixers(env.api).used);
        testrun(0 == ov_dict_count(env.api->sessions));
        testrun(0 == ov_dict_count(env.api->closing));

        client_close(&c);
        peer_close(&proxy);
        peer_close(&mixer);
        WAIT(&env, 0 == ov_vocs_api_count_proxies(env.api));
        WAIT(&env, 0 == ov_vocs_api_count_mixers(env.api).mixers);
    }

    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool get_socket(const void *key, void *value, void *data) {

    UNUSED(value);
    if (!key) return true;
    *(int *)data = (int)(intptr_t)key;
    return false;
}

#define OPEN_PEERS(env, proxy, mixer, n)                                       \
    do {                                                                       \
        testrun(peer_open(&proxy, env, true));                                 \
        for (size_t i = 0; i < n; i++)                                         \
            testrun(peer_open(&mixer[i], env, false));                         \
        WAIT(env, (2 == proxy.answered) &&                                     \
                      (1 == ov_vocs_frontend_count_proxies(                    \
                                (env)->api->frontend)));                       \
        WAIT(env, n ==                                                         \
                      ov_vocs_backend_count_mixers((env)->api->backend)        \
                          .mixers);                                            \
    } while (0)

int test_loops(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Peer proxy = {0};
    Peer mixer[2] = {0};
    OPEN_PEERS(&env, proxy, mixer, 2);

    Client a = {0};  // user1
    Client b = {0};  // user3, listens to the broadcasts
    Client a2 = {0}; // user1 as well, without loops
    testrun(login_as(&env, &a, "a", "user1", "role1"));
    testrun(login_as(&env, &b, "b", "user3", "role3"));
    testrun(login_as(&env, &a2, "a2", "user1", "role2"));
    testrun(0 == ask(&env, &b, "db_get_role_loops", NULL));
    testrun(media(&env, &a, &proxy));

    // the mixer of a
    Peer *mix = strstr(mixer[0].log, "acquire") ? &mixer[0] : &mixer[1];
    testrun(media(&env, &b, &proxy));

    mixer[0].log[0] = 0;
    mixer[1].log[0] = 0;
    proxy.log[0] = 0;

    // invalid
    testrun(OV_ERROR_CODE_PARAMETER_ERROR == ask(&env, &a, SWITCH, NULL));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &a, SWITCH, "{'loop':'loop1'}"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &a, SWITCH, STATE("loop1", "loud")));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &a, SWITCH, STATE("unknown", "recv")));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &a, SWITCH, STATE("loop5", "recv")));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &b, SWITCH, STATE("loop2", "send")));
    testrun(0 == mix->log[0]);

    // no multicast group
    ov_value *msg = request(&env, &b, SWITCH, STATE("loop5", "recv"));
    testrun(0 < code_of(msg));
    testrun(0 == strcmp("none", string_of(msg, "/response/state")));

    // join and talk with one request
    msg = request(&env, &a, SWITCH, STATE("loop1", "send"));
    testrun(0 == code_of(msg));
    testrun(0 == strcmp("send", string_of(msg, "/response/state")));
    testrun(0 == strcmp("loop1", string_of(msg, "/response/loop")));
    testrun(1 == count_of(msg, "/response/participants"));
    testrun(0 == strcmp("user1",
                        string_of(msg, "/response/participants/0/user")));
    testrun(0 == strcmp("role1",
                        string_of(msg, "/response/participants/0/role")));
    testrun(0 == strcmp("a",
                        string_of(msg, "/response/participants/0/client")));
    testrun(0 == strcmp("join:loop1 ", mix->log));
    testrun(0 == strcmp("talk:loop1:on ", proxy.log));
    testrun(OV_VOCS_SEND ==
            ov_vocs_db_get_state(env.db, "user1", "role1", "loop1"));

    WAIT(&env, 1 == told(&b, SWITCH, "/type", "loop_broadcast",
                         "/parameter/loop", "loop1", "/parameter/client", "a",
                         "/parameter/user", "user1", "/parameter/state",
                         "recv", NULL));
    WAIT(&env, 1 == told(&a2, SWITCH, "/type", "user_broadcast",
                         "/parameter/loop", "loop1", "/parameter/state",
                         "send", NULL));
    testrun(1 == told(&a2, SWITCH, NULL));

    // the same again
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop1", "send")));
    testrun(0 == strcmp("join:loop1 ", mix->log));

    // both
    msg = request(&env, &b, SWITCH, STATE("loop1", "recv"));
    testrun(0 == code_of(msg));
    testrun(2 == count_of(msg, "/response/participants"));

    // just told to the others
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &a, "client_talking", "{'loop':'loop1','state':'on'}"));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &b, "client_talking", "{'loop':'loop2','state':true}"));
    testrun(0 == ask(&env, &a, "client_talking",
                     "{'loop':'loop1','state':true}"));
    WAIT(&env, 1 == told(&b, "client_talking", "/parameter/client", "a",
                         "/parameter/loop", "loop1", NULL));

    // with the permission, but in a loop the connection does not talk in
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &b, "client_talking", "{'loop':'loop1','state':true}"));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &b, "client_talking", "{'loop':'loop1','state':false}"));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &a, "client_talking", "{'loop':'loop3','state':true}"));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &a, "client_talking", "{'loop':'loop3','state':false}"));
    testrun(0 == ask(&env, &a, "client_talking",
                     "{'loop':'loop1','state':false}"));
    testrun(0 == ask(&env, &a, "client_talking",
                     "{'loop':'loop1','state':true}"));

    // the group changed: stopped with the one it was started with
    testrun(set_group(env.db, "loop1", "224.0.0.102"));
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop1", "recv")));
    testrun(0 == strcmp("talk:loop1:on talk:loop1:off ", proxy.log));
    testrun(OV_VOCS_RECV ==
            ov_vocs_db_get_state(env.db, "user1", "role1", "loop1"));

    // the permission is taken away: it may be left, but not joined again
    ov_value *roles = ov_value_json_decode("{\"role3\":true}");
    testrun(ov_vocs_db_update_entity_key(env.db, OV_VOCS_DB_LOOP, "loop1",
                                         OV_KEY_ROLES, roles));
    ov_value_free(roles);
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &a, SWITCH, STATE("loop1", "send")));
    msg = request(&env, &a, SWITCH, STATE("loop1", "none"));
    testrun(0 == code_of(msg));
    testrun(1 == count_of(msg, "/response/participants"));
    testrun(0 == strcmp("join:loop1 leave:loop1 ", mix->log));
    WAIT(&env, 1 == told(&b, SWITCH, "/type", "loop_broadcast",
                         "/parameter/client", "a", "/parameter/state", "none",
                         NULL));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &a, SWITCH, STATE("loop1", "recv")));

    // closed: the others are told, and the state is kept
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop3", "send")));
    client_clear(&b);
    client_close(&a);
    WAIT(&env, 1 == told(&b, SWITCH, "/type", "loop_broadcast",
                         "/parameter/loop", "loop3", "/parameter/client", "a",
                         "/parameter/state", "none", NULL));
    testrun(0 == count_of(b.msg[b.count - 1], "/parameter/participants"));
    testrun(OV_VOCS_SEND ==
            ov_vocs_db_get_state(env.db, "user1", "role1", "loop3"));

    client_close(&b);
    client_close(&a2);
    peer_close(&proxy);
    for (size_t i = 0; i < 2; i++) {
        testrun(!strchr(mixer[i].log, '!'));
        peer_close(&mixer[i]);
    }
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Whatever is taken away while a client uses it */
static bool get_user1(const void *key, void *value, void *data) {

    if (!key) return true;

    Conn *conn = value;
    if (0 == strcmp(conn->user, "user1")) *(Conn **)data = conn;
    return true;
}

/* No request of the loop is open: nobody changes it until the next one */
static bool loop_rests(Env *env, const Loop *loop) {

    ov_vocs_api_i_lock(env->api);
    const bool rests = !loop->busy;
    ov_vocs_api_i_unlock(env->api);
    return rests;
}

/* Whether a message with this text was logged since the last call */
static bool logged(const char *text) {

    bool found = false;
    ov_log_entry *list = ov_log_forward_take(10000, 100 * 1000 * 1000);

    for (const ov_log_entry *e = list; e; e = e->next)
        if (strstr(e->message, text)) found = true;

    ov_log_entry_free(list);
    return found;
}

/* Who talks, as the clients are told: also to who comes later on, and once it
 * is over without a word of the one who talked */
int test_activity(void) {

    Env env = {0};
    testrun(env_open(&env, 0));
    Peer proxy = {0};
    Peer mixer[3] = {0};
    OPEN_PEERS(&env, proxy, mixer, 3);

    Client a = {0};
    Client b = {0};
    testrun(login_as(&env, &a, "a", "user1", "role1"));
    testrun(login_as(&env, &b, "b", "user2", "role1"));
    testrun(0 == ask(&env, &a, "db_get_role_loops", NULL));
    testrun(media(&env, &a, &proxy));
    testrun(media(&env, &b, &proxy));
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop1", "send")));
    testrun(0 == ask(&env, &a, TALK, "{'loop':'loop1','state':true}"));
    ov_vocs_api_i_cb_vad(env.api, "loop1", true);

    // joined while somebody talks
    testrun(0 == ask(&env, &b, SWITCH, STATE("loop1", "recv")));
    WAIT(&env, 1 == told(&b, TALK, "/type", "loop_broadcast",
                         "/parameter/loop", "loop1", "/parameter/client", "a",
                         "/parameter/user", "user1", "/parameter/role",
                         "role1", NULL));
    testrun(ov_value_is_true(last_of(&b, TALK, "/parameter/state")));
    WAIT(&env, 1 == told(&b, "vad", "/type", "loop_broadcast",
                         "/parameter/loop", "loop1", NULL));
    testrun(ov_value_is_true(last_of(&b, "vad", "/parameter/on")));

    // the group changed: told as what it is again, the last step included
    client_clear(&a);
    client_clear(&b);
    testrun(set_group(env.db, "loop1", "224.0.0.102"));
    ov_vocs_api_update_rights(env.api);
    WAIT(&env, 1 == told(&a, SWITCH, "/type", "user_broadcast",
                         "/parameter/loop", "loop1", "/parameter/state",
                         "send", NULL));
    // (nobody asked for it: without a client)
    testrun(0 == told(&a, SWITCH, "/type", "user_broadcast",
                      "/parameter/client", "a", NULL));
    WAIT(&env, 1 == told(&b, TALK, "/parameter/client", "a", NULL));
    testrun(ov_value_is_false(last_of(&b, TALK, "/parameter/state")));

    // the client tells it again
    testrun(0 == ask(&env, &a, TALK, "{'loop':'loop1','state':true}"));
    client_clear(&b);

    // not to talk any more, while it does
    ov_value *roles = ov_value_json_decode("{\"role1\":false}");
    testrun(ov_vocs_db_update_entity_key(env.db, OV_VOCS_DB_LOOP, "loop1",
                                         OV_KEY_ROLES, roles));
    ov_value_free(roles);
    ov_vocs_api_update_rights(env.api);
    WAIT(&env, 1 == told(&b, TALK, "/parameter/client", "a",
                         "/parameter/loop", "loop1", NULL));
    testrun(ov_value_is_false(last_of(&b, TALK, "/parameter/state")));

    // the client may tell the end once as well, which is over already
    testrun(0 == ask(&env, &a, TALK, "{'loop':'loop1','state':false}"));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &a, TALK, "{'loop':'loop1','state':false}"));

    // nobody talks: told as well, it may have missed the end
    ov_vocs_api_i_cb_vad(env.api, "loop1", false);
    testrun(0 == ask(&env, &b, SWITCH, STATE("loop1", "none")));
    env_run(&env, 50000);
    client_clear(&b);
    testrun(0 == ask(&env, &b, SWITCH, STATE("loop1", "recv")));
    WAIT(&env, 1 == told(&b, "vad", NULL));
    testrun(ov_value_is_false(last_of(&b, "vad", "/parameter/on")));
    testrun(0 == told(&b, TALK, NULL));

    // not within the loop, and it does not come: nothing
    testrun(0 == ask(&env, &b, SWITCH, STATE("loop1", "none")));
    env_run(&env, 2 * CHECK_USEC);
    client_clear(&b);
    testrun(0 == ask(&env, &b, SWITCH, STATE("loop1", "none")));
    env_run(&env, 2 * CHECK_USEC);
    testrun(0 == told(&b, "vad", NULL));

    // halfway: the proxy refuses to talk, it listens
    ov_vocs_api_i_cb_vad(env.api, "loop3", true);
    proxy.refuse = OV_KEY_TALK;
    testrun(0 != ask(&env, &b, SWITCH, STATE("loop3", "send")));
    proxy.refuse = NULL;
    WAIT(&env, 1 == told(&b, "vad", "/parameter/loop", "loop3", NULL));
    testrun(0 == ask(&env, &b, SWITCH, STATE("loop3", "none")));

    // the former connection of a client is no one else who talks
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop3", "send")));
    testrun(0 == ask(&env, &a, TALK, "{'loop':'loop3','state':true}"));
    Client again = {0};
    testrun(login_as(&env, &again, "a", "user1", "role1"));
    testrun(media(&env, &again, &proxy));
    testrun(0 == ask(&env, &again, SWITCH, STATE("loop3", "recv")));
    WAIT(&env, 1 == told(&again, "vad", NULL));
    testrun(0 == told(&again, TALK, NULL));

    // which is there still when the other one is gone, but does not talk
    client_clear(&again);
    client_close(&a);
    WAIT(&env, 1 == told(&again, TALK, "/parameter/loop", "loop3",
                         "/parameter/client", "a", NULL));
    testrun(ov_value_is_false(last_of(&again, TALK, "/parameter/state")));
    WAIT(&env, 1 == told(&again, SWITCH, "/type", "loop_broadcast",
                         "/parameter/loop", "loop3", "/parameter/state",
                         "none", "/parameter/client", "a",
                         "/parameter/participants/0/client", "a", NULL));

    // it talks with the one it has by now: not told as ended
    Client third = {0};
    testrun(0 == ask(&env, &again, SWITCH, STATE("loop3", "send")));
    testrun(0 == ask(&env, &again, TALK, "{'loop':'loop3','state':true}"));
    testrun(login_as(&env, &third, "a", "user1", "role1"));
    testrun(media(&env, &third, &proxy));
    testrun(0 == ask(&env, &third, SWITCH, STATE("loop3", "send")));
    testrun(0 == ask(&env, &third, TALK, "{'loop':'loop3','state':true}"));
    client_clear(&third);
    client_close(&again);
    WAIT(&env, 1 == told(&third, SWITCH, "/parameter/state", "none", NULL));
    testrun(0 == told(&third, TALK, NULL));
    client_close(&third);
    client_close(&b);
    peer_close(&proxy);
    for (size_t i = 0; i < 3; i++) peer_close(&mixer[i]);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_rights(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Peer proxy = {0};
    Peer mixer[2] = {0};
    OPEN_PEERS(&env, proxy, mixer, 2);

    Client a = {0};
    Client b = {0};
    testrun(login_as(&env, &a, "a", "user1", "role1"));
    testrun(login_as(&env, &b, "b", "user3", "role3"));
    testrun(media(&env, &a, &proxy));
    Peer *mix = strstr(mixer[0].log, "acquire") ? &mixer[0] : &mixer[1];
    mix->log[0] = 0;
    proxy.log[0] = 0;
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop1", "send")));
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop3", "recv")));

    // nothing changed: nothing is asked for, neither for a loop listened to
    ov_vocs_api_i_lock(env.api);
    Conn *conn = NULL;
    ov_dict_for_each(env.api->conns, &conn, get_user1);
    testrun(conn);
    Loop *listening = ov_dict_get(conn->loops, "loop3");
    testrun(listening && (OV_VOCS_RECV == listening->state));
    struct check_rights check = {.self = env.api, .conn = conn};
    size_t open = conn->open;
    int64_t requests = ov_dict_count(env.api->requests);
    testrun(lower_loop("loop3", listening, &check));
    testrun(open == conn->open);
    testrun(requests == ov_dict_count(env.api->requests));
    ov_vocs_api_i_unlock(env.api);

    ov_vocs_api_update_rights(env.api);
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop1", "send")));
    testrun(0 == strcmp("talk:loop1:on ", proxy.log));

    /* Another multicast group: joined again, and talking as before. Whoever
     * joined later was not heard. */
    mix->log[0] = 0;
    testrun(set_group(env.db, "loop1", "224.0.0.102"));
    ov_vocs_api_update_rights(env.api);
    ov_vocs_api_update_rights(env.api); // (not twice)
    WAIT(&env, 0 == strcmp("talk:loop1:on talk:loop1:off talk:loop1:on ",
                           proxy.log));
    env_run(&env, 50000);
    testrun(0 == strcmp("talk:loop1:on talk:loop1:off talk:loop1:on ",
                        proxy.log));
    testrun(0 == strcmp("leave:loop1 join:loop1 ", mix->log));
    ov_vocs_api_i_lock(env.api);
    const Loop *talking = ov_dict_get(conn->loops, "loop1");
    testrun(OV_VOCS_SEND == talking->state);
    testrun(!talking->busy);
    testrun(0 == strcmp("224.0.0.102", talking->data.socket.host));
    ov_vocs_api_i_unlock(env.api);
    testrun(OV_VOCS_SEND ==
            ov_vocs_db_get_state(env.db, "user1", "role1", "loop1"));
    testrun(0 == strcmp("talk:loop1:on ", proxy.log + strlen(proxy.log) -
                                              strlen("talk:loop1:on ")));

    /* The mixer refuses to leave: nobody asked, so nobody gets an answer. It
     * is logged, and tried again with the next update. */
    testrun(ov_log_forward_start("app"));
    mix->log[0] = 0;
    mix->refuse = OV_KEY_LEAVE;
    testrun(set_group(env.db, "loop3", "224.0.0.103"));
    ov_vocs_api_update_rights(env.api);
    WAIT(&env, 0 == strcmp("leave:loop3 ", mix->log));
    WAIT(&env, loop_rests(&env, listening));
    testrun(OV_VOCS_RECV == listening->state);
    testrun(logged("stays in the former group of loop loop3"));
    mix->refuse = OV_KEY_JOIN;
    ov_vocs_api_update_rights(env.api);
    WAIT(&env, 0 == strcmp("leave:loop3 leave:loop3 join:loop3 ", mix->log));
    WAIT(&env, loop_rests(&env, listening));
    testrun(OV_VOCS_NONE == listening->state);
    testrun(logged("failed to join again the loop loop3"));
    ov_log_forward_stop();
    mix->refuse = NULL;
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop3", "recv")));

    mix->log[0] = 0;
    snprintf(proxy.log, sizeof(proxy.log), "talk:loop1:on ");

    // not to talk any more: told to the client itself as well
    ov_value *roles = ov_value_json_decode("{\"role1\":false}");
    testrun(ov_vocs_db_update_entity_key(env.db, OV_VOCS_DB_LOOP, "loop1",
                                         OV_KEY_ROLES, roles));
    ov_value_free(roles);
    ov_vocs_api_update_rights(env.api);
    WAIT(&env, 1 == told(&a, SWITCH, "/type", "user_broadcast",
                         "/parameter/loop", "loop1", "/parameter/state",
                         "recv", NULL));
    testrun(0 == strcmp("talk:loop1:on talk:loop1:off ", proxy.log));
    testrun(OV_VOCS_RECV ==
            ov_vocs_db_get_state(env.db, "user1", "role1", "loop1"));

    // nor to listen
    roles = ov_value_json_decode("{\"role3\":true}");
    testrun(ov_vocs_db_update_entity_key(env.db, OV_VOCS_DB_LOOP, "loop1",
                                         OV_KEY_ROLES, roles));
    ov_value_free(roles);
    ov_vocs_api_update_rights(env.api);
    WAIT(&env, 1 == told(&a, SWITCH, "/type", "user_broadcast",
                         "/parameter/loop", "loop1", "/parameter/state",
                         "none", NULL));
    WAIT(&env, strstr(mix->log, "leave:loop1 "));
    testrun(!strstr(mix->log, "leave:loop3"));

    // nor to be told who is there
    ov_vocs_api_i_lock(env.api);
    testrun(!ov_dict_is_set(conn->interests, "loop1"));
    testrun(ov_dict_is_set(conn->interests, "loop3"));
    ov_value *data = ov_app_get_socket_data(env.api->app, conn->socket);
    ov_vocs_api_i_unlock(env.api);
    char *string = ov_value_json_encode(data);
    testrun(string);
    testrun(!strstr(string, INTEREST_LOOP "loop1"));
    testrun(strstr(string, INTEREST_LOOP "loop3"));
    free(string);
    ov_value_free(data);

    // the role: not usable from now on, and closed
    ov_value *users = ov_value_json_decode("{\"user2\":null}");
    testrun(ov_vocs_db_update_entity_key(env.db, OV_VOCS_DB_ROLE, "role1",
                                         OV_KEY_USERS, users));
    ov_value_free(users);
    testrun(OV_ERROR_CODE_AUTH ==
            ask(&env, &a, SWITCH, STATE("loop3", "send")));
    ov_vocs_api_update_rights(env.api);
    WAIT(&env, 1 == a.closed);
    WAIT(&env, 1 == ov_dict_count(env.api->conns));
    testrun(0 == b.closed);

    // logged in without any event since: closed with its user
    client_close(&a);
    testrun(client_open(&a, &env, "a"));
    testrun(0 == login(&env, &a, "user2"));
    testrun(1 == ov_dict_count(env.api->conns));
    int closed = a.closed;
    testrun(ov_vocs_db_delete_entity(env.db, OV_VOCS_DB_USER, "user2"));
    ov_vocs_api_drop_user(env.api, "user2");
    WAIT(&env, closed < a.closed);
    testrun(0 == b.closed);

    // a socket is not closed once it is the one of somebody else
    int socket = 0;
    ov_dict_for_each(env.api->conns, &socket, get_socket);
    uint64_t id = ov_app_get_connection_id(env.api->app, socket);
    testrun(0 != id);
    ov_vocs_api_i_lock(env.api);
    testrun(ov_dict_set(env.api->closing, ov_vocs_api_i_key_of(socket),
                        (void *)(uintptr_t)(id + 1), NULL));
    ov_vocs_api_i_unlock(env.api);
    close_connections(env.api);
    env_run(&env, 50000);
    testrun(0 == b.closed);
    testrun(0 == ov_dict_count(env.api->closing));

    client_close(&a);
    client_close(&b);
    peer_close(&proxy);
    for (size_t i = 0; i < 2; i++) peer_close(&mixer[i]);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A right which cannot be taken away: the connection is closed */
int test_right_not_taken(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Peer proxy = {0};
    Peer mixer[1] = {0};
    OPEN_PEERS(&env, proxy, mixer, 1);

    Client a = {0};
    testrun(login_as(&env, &a, "a", "user1", "role1"));
    testrun(media(&env, &a, &proxy));
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop1", "send")));

    // whatever the client asks for itself may fail
    proxy.refuse = OV_KEY_TALK;
    testrun(4711 == ask(&env, &a, SWITCH, STATE("loop1", "recv")));
    env_run(&env, 50000);
    testrun(0 == a.closed);

    ov_value *roles = ov_value_json_decode("{\"role1\":false}");
    testrun(ov_vocs_db_update_entity_key(env.db, OV_VOCS_DB_LOOP, "loop1",
                                         OV_KEY_ROLES, roles));
    ov_value_free(roles);
    ov_vocs_api_update_rights(env.api);
    WAIT(&env, 1 == a.closed);
    WAIT(&env, 0 == ov_dict_count(env.api->conns));

    client_close(&a);
    peer_close(&proxy);
    peer_close(&mixer[0]);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A request of the client queued while a permission is taken away: never more
 * than the role has when it is done */
int test_right_taken_meanwhile(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Peer proxy = {0};
    Peer mixer[1] = {0};
    OPEN_PEERS(&env, proxy, mixer, 1);

    Client a = {0};
    testrun(login_as(&env, &a, "a", "user1", "role1"));
    testrun(media(&env, &a, &proxy));
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop1", "send")));
    mixer[0].log[0] = 0;
    proxy.log[0] = 0;

    // loop1 taken away, held while the client stops talking
    proxy.hold = OV_KEY_TALK;
    ov_value *roles = ov_value_json_decode("{\"role3\":true}");
    testrun(ov_vocs_db_update_entity_key(env.db, OV_VOCS_DB_LOOP, "loop1",
                                         OV_KEY_ROLES, roles));
    ov_value_free(roles);
    ov_vocs_api_update_rights(env.api);
    WAIT(&env, proxy.held);

    // less than talking: accepted, done after the revocation
    testrun(client_send(&a, SWITCH, STATE("loop1", "recv")));
    int uuid = a.uuid;
    env_run(&env, 50000);
    proxy.hold = NULL;
    testrun(peer_go_on(&proxy, true));
    WAIT(&env, answer_of(&a, uuid));
    testrun(0 == strcmp("none", string_of(answer_of(&a, uuid),
                                          "/response/state")));
    env_run(&env, 50000);
    testrun(0 == strcmp("leave:loop1 ", mixer[0].log));
    ov_vocs_api_i_lock(env.api);
    Conn *conn = NULL;
    ov_dict_for_each(env.api->conns, &conn, get_user1);
    testrun(conn);
    const Loop *loop = ov_dict_get(conn->loops, "loop1");
    testrun(loop && (OV_VOCS_NONE == loop->state) && !loop->busy);
    ov_vocs_api_i_unlock(env.api);

    // talking asked for, the right to talk taken away before it is done
    mixer[0].log[0] = 0;
    proxy.log[0] = 0;
    mixer[0].hold = OV_KEY_JOIN;
    testrun(client_send(&a, SWITCH, STATE("loop2", "send")));
    uuid = a.uuid;
    WAIT(&env, mixer[0].held);
    roles = ov_value_json_decode("{\"role1\":false}");
    testrun(ov_vocs_db_update_entity_key(env.db, OV_VOCS_DB_LOOP, "loop2",
                                         OV_KEY_ROLES, roles));
    ov_value_free(roles);
    ov_vocs_api_update_rights(env.api);
    mixer[0].hold = NULL;
    testrun(peer_go_on(&mixer[0], true));
    WAIT(&env, answer_of(&a, uuid));
    testrun(0 == strcmp("recv", string_of(answer_of(&a, uuid),
                                          "/response/state")));
    env_run(&env, 50000);
    testrun(!strstr(proxy.log, "talk:loop2:on"));
    testrun(OV_VOCS_RECV ==
            ov_vocs_db_get_state(env.db, "user1", "role1", "loop2"));

    client_close(&a);
    peer_close(&proxy);
    peer_close(&mixer[0]);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The group of a loop changes, and the server joins it again for a user in talk.
 * The client or the mixer is lost meanwhile: the DB has what the user wanted, and
 * not the step the server had reached. */
int test_joined_again_interrupted(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Peer proxy = {0};
    Peer mixer[2] = {0};
    OPEN_PEERS(&env, proxy, mixer, 2);

    for (int lost = 0; lost < 2; lost++) {

        for (int m = 0; m < 2; m++)
            mixer[m].hold = NULL;

        Client a = {0};
        testrun(login_as(&env, &a, "a", "user1", "role1"));
        testrun(media(&env, &a, &proxy));
        testrun(0 == ask(&env, &a, SWITCH, STATE("loop1", "send")));
        testrun(OV_VOCS_SEND ==
                ov_vocs_db_get_state(env.db, "user1", "role1", "loop1"));

        // left, and the mixer does not answer that it joined
        for (int m = 0; m < 2; m++)
            mixer[m].hold = OV_KEY_JOIN;

        testrun(set_group(env.db, "loop1",
                          (0 == lost) ? "224.0.0.121" : "224.0.0.122"));
        ov_vocs_api_update_rights(env.api);
        WAIT(&env, mixer[0].held || mixer[1].held);

        if (0 == lost) {
            client_close(&a);
        } else {
            Peer *used = mixer[0].held ? &mixer[0] : &mixer[1];
            peer_close(used);
            WAIT(&env, 1 == a.closed);
            used->held = NULL;
        }

        WAIT(&env, 0 == count(&env, false));
        testrun(OV_VOCS_SEND ==
                ov_vocs_db_get_state(env.db, "user1", "role1", "loop1"));

        for (int m = 0; m < 2; m++) {
            if (!mixer[m].held)
                continue;
            mixer[m].hold = NULL;
            testrun(peer_go_on(&mixer[m], true));
        }

        if (0 == lost) {
            WAIT(&env, 0 == count(&env, true));
            WAIT(&env, 0 == ov_vocs_api_count_mixers(env.api).used);
        }
        client_close(&a);
    }

    for (int m = 0; m < 2; m++)
        peer_close(&mixer[m]);
    peer_close(&proxy);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The server joins a loop again, and something else is wanted meanwhile: what it
 * ends with is stored, else the user talked there after the next login */
static int check_joined_again_changed(const char *roles, const char *hold,
                                      bool leave, ov_vocs_permission last) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Peer proxy = {0};
    Peer mixer[1] = {0};
    OPEN_PEERS(&env, proxy, mixer, 1);

    Client a = {0};
    testrun(login_as(&env, &a, "a", "user1", "role1"));
    testrun(media(&env, &a, &proxy));
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop1", "send")));

    mixer[0].hold = hold;
    testrun(set_group(env.db, "loop1", "224.0.0.121"));
    ov_vocs_api_update_rights(env.api);
    WAIT(&env, mixer[0].held);

    if (roles) {
        ov_value *val = ov_value_json_decode(roles);
        testrun(ov_vocs_db_update_entity_key(env.db, OV_VOCS_DB_LOOP, "loop1",
                                             OV_KEY_ROLES, val));
        ov_value_free(val);
        ov_vocs_api_update_rights(env.api);
    }

    if (leave) testrun(client_send(&a, SWITCH, STATE("loop1", "none")));

    // (with the client: the join to the new group fails)
    env_run(&env, 50000);
    mixer[0].hold = NULL;
    testrun(peer_go_on(&mixer[0], !leave));
    if (leave) WAIT(&env, answer_of(&a, a.uuid));

    WAIT(&env, last == ov_vocs_db_get_state(env.db, "user1", "role1", "loop1"));
    env_run(&env, 50000);
    testrun(last == ov_vocs_db_get_state(env.db, "user1", "role1", "loop1"));

    client_close(&a);
    peer_close(&proxy);
    peer_close(&mixer[0]);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_joined_again_changed(void) {

    // to listen only, no right any more, left by the client
    testrun(0 <= check_joined_again_changed("{\"role1\":false}", OV_KEY_JOIN,
                                            false, OV_VOCS_RECV));
    testrun(0 <= check_joined_again_changed("{\"role3\":true}", OV_KEY_LEAVE,
                                            false, OV_VOCS_NONE));
    testrun(0 <= check_joined_again_changed(NULL, OV_KEY_JOIN, true,
                                            OV_VOCS_NONE));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Requests for a loop are done one after the other, and may fail halfway */
int test_loop_order(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Peer proxy = {0};
    Peer mixer[1] = {0};
    OPEN_PEERS(&env, proxy, mixer, 1);

    Client a = {0};
    testrun(login_as(&env, &a, "a", "user1", "role1"));
    testrun(media(&env, &a, &proxy));
    mixer[0].log[0] = 0;
    proxy.log[0] = 0;

    // joined, but must not talk
    proxy.refuse = OV_KEY_TALK;
    ov_value *msg = request(&env, &a, SWITCH, STATE("loop1", "send"));
    testrun(4711 == code_of(msg));
    testrun(0 == strcmp("recv", string_of(msg, "/response/state")));
    testrun(1 == count_of(msg, "/response/participants"));
    testrun(OV_VOCS_RECV ==
            ov_vocs_db_get_state(env.db, "user1", "role1", "loop1"));
    WAIT(&env, 1 == told(&a, SWITCH, "/type", "user_broadcast",
                         "/parameter/state", "recv", NULL));
    proxy.refuse = NULL;

    // not even joined
    mixer[0].refuse = OV_KEY_JOIN;
    msg = request(&env, &a, SWITCH, STATE("loop2", "send"));
    testrun(4711 == code_of(msg));
    testrun(0 == strcmp("none", string_of(msg, "/response/state")));
    testrun(0 == count_of(msg, "/response/participants"));
    mixer[0].refuse = NULL;

    // all at once
    mixer[0].log[0] = 0;
    proxy.log[0] = 0;
    mixer[0].hold = OV_KEY_JOIN;
    testrun(client_send(&a, SWITCH, STATE("loop3", "recv")));
    WAIT(&env, mixer[0].held);
    int first = a.uuid;
    testrun(client_send(&a, SWITCH, STATE("loop3", "recv")));
    testrun(client_send(&a, VOLUME, "{'loop':'loop3','volume':30}"));
    testrun(client_send(&a, SWITCH, STATE("loop3", "send")));
    testrun(client_send(&a, SWITCH, STATE("loop3", "none")));
    testrun(client_send(&a, SWITCH, STATE("loop3", "recv")));
    env_run(&env, 50000);
    testrun(0 == strcmp("join:loop3 ", mixer[0].log));
    for (int i = first; i <= a.uuid; i++) testrun(!answer_of(&a, i));

    mixer[0].hold = NULL;
    testrun(peer_go_on(&mixer[0], true));
    WAIT(&env, answer_of(&a, a.uuid));
    for (int i = first; i <= a.uuid; i++)
        testrun(0 == code_of(answer_of(&a, i)));
    testrun(0 == strcmp("join:loop3 volume:loop3 leave:loop3 join:loop3 ",
                        mixer[0].log));
    testrun(0 == strcmp("talk:loop3:on talk:loop3:off ", proxy.log));

    // too many of them
    mixer[0].hold = OV_KEY_JOIN;
    first = a.uuid + 1;
    for (int i = 0; i < MAX_OPEN + 10; i++)
        testrun(client_send(&a, SWITCH, STATE("loop4", "recv")));
    WAIT(&env, answer_of(&a, a.uuid));
    for (int i = 0; i < MAX_OPEN + 10; i++)
        testrun((i < MAX_OPEN) == !answer_of(&a, first + i));

    // all of them are answered in the end
    mixer[0].hold = NULL;
    testrun(peer_go_on(&mixer[0], true));
    for (int i = 0; i < MAX_OPEN; i++) {
        WAIT(&env, answer_of(&a, first + i));
        testrun(0 == code_of(answer_of(&a, first + i)));
    }
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop4", "none")));
    testrun(0 == count(&env, true));

    // closed with requests open
    mixer[0].hold = OV_KEY_JOIN;
    for (int i = 0; i < 10; i++)
        testrun(client_send(&a, SWITCH, STATE("loop4", "recv")));
    WAIT(&env, mixer[0].held);
    client_close(&a);
    WAIT(&env, 0 == count(&env, false));
    mixer[0].hold = NULL;
    testrun(peer_go_on(&mixer[0], true));
    WAIT(&env, 0 == count(&env, true));
    WAIT(&env, 0 == ov_vocs_api_count_mixers(env.api).used);

    peer_close(&proxy);
    testrun(!strchr(mixer[0].log, '!'));
    peer_close(&mixer[0]);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_volume(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Peer proxy = {0};
    Peer mixer[1] = {0};
    OPEN_PEERS(&env, proxy, mixer, 1);

    Client a = {0};
    testrun(login_as(&env, &a, "a", "user1", "role1"));
    testrun(media(&env, &a, &proxy));
    mixer[0].log[0] = 0;

    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &a, VOLUME, "{'loop':'loop1'}"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &a, VOLUME, "{'loop':'loop1','volume':101}"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &a, VOLUME, "{'loop':'loop1','volume':-1}"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &a, VOLUME, "{'loop':'loop1','volume':'1'}"));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &a, VOLUME, "{'loop':'loop5','volume':10}"));

    // not joined: just stored
    ov_value *msg =
        request(&env, &a, VOLUME, "{'loop':'loop1','volume':30}");
    testrun(0 == code_of(msg));
    testrun(30 == ov_value_get_number(
                      ov_value_pointer_get(msg, "/response/volume")));
    testrun(0 == mixer[0].log[0]);
    testrun(30 ==
            ov_vocs_db_get_volume(env.db, "user1", "role1", "loop1"));
    WAIT(&env, 1 == told(&a, VOLUME, "/type", "user_broadcast",
                         "/parameter/loop", "loop1", NULL));

    testrun(0 == ask(&env, &a, SWITCH, STATE("loop1", "recv")));
    testrun(0 == ask(&env, &a, VOLUME, "{'loop':'loop1','volume':40}"));
    testrun(0 == strcmp("join:loop1 volume:loop1 ", mixer[0].log));
    testrun(40 ==
            ov_vocs_db_get_volume(env.db, "user1", "role1", "loop1"));

    // not stored if refused
    mixer[0].refuse = OV_KEY_VOLUME;
    testrun(4711 == ask(&env, &a, VOLUME, "{'loop':'loop1','volume':50}"));
    testrun(40 ==
            ov_vocs_db_get_volume(env.db, "user1", "role1", "loop1"));

    client_close(&a);
    peer_close(&proxy);
    peer_close(&mixer[0]);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_admin(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Peer proxy = {0};
    Peer mixer[2] = {0};
    OPEN_PEERS(&env, proxy, mixer, 2);

    Client admin = {0};
    Client c = {0};
    testrun(login_as(&env, &admin, "admin", "user1", "role1"));
    testrun(login_as(&env, &c, "c", "user2", "role1"));
    testrun(media(&env, &c, &proxy));

    for (size_t i = 0; i < ov_vocs_api_i_events_count; i++)
        if (ov_vocs_api_i_events[i].admin)
            testrun(OV_ERROR_CODE_AUTH ==
                    ask(&env, &c, ov_vocs_api_i_events[i].name, NULL));

    ov_value *msg = request(&env, &admin, "monitor_state_mixer", NULL);
    testrun(0 == code_of(msg));
    testrun(2 == ov_value_get_number(
                     ov_value_pointer_get(msg, "/response/mixer")));
    testrun(1 == ov_value_get_number(
                     ov_value_pointer_get(msg, "/response/used")));

    char par[200] = {0};
    snprintf(par, sizeof(par), "{'session':'%s'}", proxy.session);
    msg = request(&env, &admin, "monitor_state_session", par);
    testrun(0 == code_of(msg));
    testrun(0 == strcmp("user2", string_of(msg, "/response/frontend/user")));
    testrun(0 == strcmp("state", string_of(msg, "/response/backend/some")));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &admin, "monitor_state_session", NULL));
    testrun(OV_ERROR_CODE_SESSION_UNKNOWN ==
            ask(&env, &admin, "monitor_state_session", "{'session':'x'}"));

    msg = request(&env, &admin, "db_get_clients", NULL);
    testrun(0 == code_of(msg));
    testrun(2 == ov_value_object_count(
                     ov_value_pointer_get(msg, "/response/result")));

    /* A long "client" is refused for a login, and not kept for others */
    char name[300] = {0};
    memset(name, 'x', 256);

    Client named = {0};
    testrun(client_open(&named, &env, name));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR == login(&env, &named, "user3"));
    name[255] = 0;
    testrun(0 == login(&env, &named, "user3"));
    name[255] = 'x';
    testrun(0 == ask(&env, &named, "authorize", "{'role':'role1'}"));

    msg = request(&env, &admin, "db_get_clients", NULL);
    testrun(0 == code_of(msg));
    testrun(3 == ov_value_object_count(
                     ov_value_pointer_get(msg, "/response/result")));
    char *clients = ov_value_json_encode(msg);
    testrun(clients);
    testrun(!strstr(clients, "xxxx"));
    free(clients);

    name[255] = 0;
    testrun(0 == ask(&env, &named, "db_get_user_data", NULL));
    msg = request(&env, &admin, "db_get_clients", NULL);
    clients = ov_value_json_encode(msg);
    testrun(clients);
    testrun(strstr(clients, name));
    free(clients);

    client_close(&named);
    WAIT(&env, 2 == ov_dict_count(env.api->conns));

    // to those who registered
    testrun(0 == ask(&env, &c, "register", NULL));
    testrun(0 == ask(&env, &admin, "broadcast", "{'message':'hello'}"));
    WAIT(&env, 1 == told(&c, "broadcast", "/type", "system_broadcast",
                         "/parameter/message", "hello", NULL));
    testrun(0 == told(&admin, "broadcast", NULL));

    // the admin of another domain knows and reaches its own clients only
    testrun(ov_vocs_db_create_entity(env.db, OV_VOCS_DB_DOMAIN, "other",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(env.db, OV_VOCS_DB_USER, "user4",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "other"));
    testrun(ov_vocs_db_create_entity(env.db, OV_VOCS_DB_ROLE, "role4",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "other"));
    testrun(ov_vocs_db_set_password(env.db, "user4", "user4"));
    ov_value *users = ov_value_json_decode("{\"user4\":null}");
    testrun(ov_vocs_db_update_entity_key(env.db, OV_VOCS_DB_ROLE, "role4",
                                         OV_KEY_USERS, users));
    ov_value_free(users);
    testrun(ov_vocs_db_add_domain_admin(env.db, "other", "user4"));

    Client foreign = {0};
    testrun(login_as(&env, &foreign, "foreign", "user4", "role4"));
    testrun(0 == ask(&env, &foreign, "register", NULL));

    msg = request(&env, &foreign, "db_get_clients", NULL);
    testrun(0 == code_of(msg));
    testrun(1 == ov_value_object_count(
                     ov_value_pointer_get(msg, "/response/result")));
    testrun(OV_ERROR_CODE_SESSION_UNKNOWN ==
            ask(&env, &foreign, "monitor_state_session", par));

    testrun(0 == ask(&env, &foreign, "broadcast", "{'message':'other'}"));
    WAIT(&env, 1 == told(&foreign, "broadcast", "/parameter/message", "other",
                         NULL));
    testrun(broadcasts_begin(&env, "user1"));
    testrun(0 == ask(&env, &admin, "broadcast", "{'message':'again'}"));
    WAIT(&env, 1 == told(&c, "broadcast", "/parameter/message", "again",
                         NULL));
    env_run(&env, 50000);
    testrun(0 == told(&c, "broadcast", "/parameter/message", "other", NULL));
    testrun(0 == told(&foreign, "broadcast", "/parameter/message", "again",
                      NULL));

    msg = request(&env, &admin, "db_get_clients", NULL);
    testrun(2 == ov_value_object_count(
                     ov_value_pointer_get(msg, "/response/result")));
    testrun(ov_value_is_false(ov_value_pointer_get(msg, "/response/truncated")));

    /* A broadcast is an object as large as one of the control at most,
     * and an admin sends OV_VOCS_API_BROADCAST_MAX within the window */
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &admin, "broadcast", "'text'"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &admin, "broadcast", "[1,2]"));

    char *big = calloc(1, OV_CORE_ADMIN_MESSAGE_MAX + 100);
    testrun(big);
    memcpy(big, "{'message':'", 12);
    memset(big + 12, 'x', OV_CORE_ADMIN_MESSAGE_MAX);
    memcpy(big + 12 + OV_CORE_ADMIN_MESSAGE_MAX, "'}", 3);
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &admin, "broadcast", big));
    free(big);

    // hello and again were sent by the admin before
    for (size_t i = 2; i < OV_VOCS_API_BROADCAST_MAX; i++) {
        testrun(broadcasts_begin(&env, "user1"));
        testrun(0 == ask(&env, &admin, "broadcast", "{'message':'more'}"));
    }
    testrun(broadcasts_begin(&env, "user1"));
    testrun(OV_ERROR_CODE_MAX_ERROR ==
            ask(&env, &admin, "broadcast", "{'message':'too many'}"));

    // of the user: the other admin is not limited by it
    testrun(0 == ask(&env, &foreign, "broadcast", "{'message':'mine'}"));

    // nor does a new connection of the same admin get more
    Client again = {0};
    testrun(login_as(&env, &again, "again", "user1", "role1"));
    testrun(broadcasts_begin(&env, "user1"));
    testrun(OV_ERROR_CODE_MAX_ERROR ==
            ask(&env, &again, "broadcast", "{'message':'reconnected'}"));
    client_close(&again);

    // the window is over
    BroadcastWindow *window = ov_dict_get(env.api->broadcasts, "user1");
    testrun(window);
    testrun(OV_VOCS_API_BROADCAST_MAX == window->count);
    window->start -= OV_VOCS_API_BROADCAST_WINDOW_USEC;
    msg = request(&env, &admin, "broadcast", "{'message':'later'}");
    testrun(0 == code_of(msg));
    // the clients it reached: c (registered)
    testrun(1 == ov_value_get_number(
                     ov_value_pointer_get(msg, "/response/reached")));

    /* a client which cannot be sent to does not make it an error for the
     * others (here a connection whose socket is gone) */
    Conn *gone = calloc(1, sizeof(Conn));
    testrun(gone);
    gone->socket = 65000;
    gone->user = ov_string_dup("user3");
    gone->system = true;
    testrun(ov_dict_set(env.api->conns, (void *)(intptr_t)65000, gone, NULL));
    msg = request(&env, &admin, "broadcast", "{'message':'partly'}");
    testrun(0 == code_of(msg));
    testrun(1 == ov_value_get_number(
                     ov_value_pointer_get(msg, "/response/reached")));
    WAIT(&env, 1 == told(&c, "broadcast", "/parameter/message", "partly",
                         NULL));

    // none reached: an error
    testrun(0 == ask(&env, &c, "register", NULL));
    /* each registered connection but the gone one unregistered (by the
     * connections of the api: the numbers of their sockets are in no order
     * of the clients) */
    Conn *unregistered[64] = {0};
    size_t unregistered_count = 0;
    for (int fd = 0; fd < 65000; fd++) {
        Conn *conn = ov_dict_get(env.api->conns, (void *)(intptr_t)fd);
        if (!conn || !conn->system) continue;
        testrun(unregistered_count < 64);
        conn->system = false;
        unregistered[unregistered_count++] = conn;
    }
    testrun(0 < unregistered_count);
    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            ask(&env, &admin, "broadcast", "{'message':'nobody'}"));
    for (size_t i = 0; i < unregistered_count; i++)
        unregistered[i]->system = true;
    testrun(ov_dict_del(env.api->conns, (void *)(intptr_t)65000));

    /* windows over are forgotten once there are many users */
    window = ov_dict_get(env.api->broadcasts, "user4");
    testrun(window);
    window->start -= OV_VOCS_API_BROADCAST_WINDOW_USEC;
    ov_vocs_api_i_broadcasts_forget(env.api, ov_time_get_current_time_usecs());
    testrun(!ov_dict_get(env.api->broadcasts, "user4"));
    testrun(ov_dict_get(env.api->broadcasts, "user1"));

    client_close(&foreign);
    client_close(&admin);
    client_close(&c);
    peer_close(&proxy);
    for (size_t i = 0; i < 2; i++) peer_close(&mixer[i]);
    testrun(env_close(&env));
    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

/* An event of the admins of the control, ' instead of " */
static int64_t control_admin(Env *env, const char *event,
                             const char *parameter, ov_value **out) {

    char buffer[OV_CORE_ADMIN_MESSAGE_MAX + 500] = {0};
    snprintf(buffer, sizeof(buffer), "%s", parameter);
    for (char *c = buffer; *c; c++)
        if ('\'' == *c) *c = '"';

    ov_value *par = ov_value_json_decode(buffer);
    if (!par) abort();

    ov_value *response = NULL;
    uint64_t code =
        ov_vocs_api_control_admin(env->api, event, par, &response);
    ov_value_free(par);

    if (out)
        *out = response;
    else
        ov_value_free(response);

    return (int64_t)code;
}

static double reached(Env *env, const char *parameter) {

    ov_value *out = NULL;
    if (0 != control_admin(env, OV_CORE_ADMIN_BROADCAST, parameter, &out))
        return -1;

    double n = ov_value_get_number(ov_value_object_get(out, "reached"));
    ov_value_free(out);
    return n;
}

static size_t clients_of(Env *env, const char *parameter) {

    ov_value *out = NULL;
    if (0 != control_admin(env, OV_CORE_ADMIN_STATE, parameter, &out))
        return SIZE_MAX;

    size_t n = ov_value_object_count(ov_value_object_get(out, "clients"));
    ov_value_free(out);
    return n;
}

#define MSG(text) "'message':{'message':'" text "'}"

/* The events of the admins of ov_cc: the same clients as for an admin here,
 * all of them for one of the control, never from a client */
int test_control_admin(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Peer proxy = {0};
    Peer mixer[2] = {0};
    OPEN_PEERS(&env, proxy, mixer, 2);

    testrun(ov_vocs_db_create_entity(env.db, OV_VOCS_DB_DOMAIN, "other",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(env.db, OV_VOCS_DB_USER, "user4",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "other"));
    testrun(ov_vocs_db_create_entity(env.db, OV_VOCS_DB_ROLE, "role4",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "other"));
    testrun(ov_vocs_db_set_password(env.db, "user4", "user4"));
    ov_value *users = ov_value_json_decode("{\"user4\":null}");
    testrun(ov_vocs_db_update_entity_key(env.db, OV_VOCS_DB_ROLE, "role4",
                                         OV_KEY_USERS, users));
    ov_value_free(users);
    testrun(ov_vocs_db_add_domain_admin(env.db, "other", "user4"));

    // user1 is admin of localhost, user4 of other
    Client admin = {0};
    Client c = {0};
    Client foreign = {0};
    testrun(login_as(&env, &admin, "admin", "user1", "role1"));
    testrun(login_as(&env, &c, "c", "user2", "role1"));
    testrun(login_as(&env, &foreign, "foreign", "user4", "role4"));
    testrun(media(&env, &c, &proxy));
    testrun(0 == ask(&env, &c, "register", NULL));
    testrun(0 == ask(&env, &foreign, "register", NULL));

    // who the admin is, is checked here as well
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            control_admin(&env, OV_CORE_ADMIN_STATE, "{}", NULL));
    testrun(OV_ERROR_CODE_AUTH ==
            control_admin(&env, OV_CORE_ADMIN_STATE, "{'admin':'user3'}", NULL));
    testrun(OV_ERROR_CODE_AUTH ==
            control_admin(&env, OV_CORE_ADMIN_BROADCAST,
                          "{'admin':'user2'," MSG("x") "}", NULL));
    testrun(OV_ERROR_CODE_UNKNOWN_EVENT_ERROR ==
            control_admin(&env, "db_update", "{'admin':'user1'}", NULL));

    // the same as the broadcast of the admin here
    testrun(1 == reached(&env, "{'admin':'user1'," MSG("one") "}"));
    WAIT(&env, 1 == told(&c, "broadcast", "/type", "system_broadcast",
                         "/parameter/message", "one", NULL));

    // within the domains of the admin only, but for one of the control
    testrun(0 == reached(&env, "{'admin':'user1'," MSG("two")
                               ",'target':{'type':'domain','id':'other'}}"));
    testrun(1 == reached(&env, "{'admin':'user4'," MSG("three")
                               ",'target':{'type':'domain','id':'other'}}"));
    testrun(2 == reached(&env, "{'admin':'user3','all':true," MSG("four") "}"));
    WAIT(&env, 1 == told(&foreign, "broadcast", "/parameter/message", "three",
                         NULL));
    WAIT(&env, 1 == told(&foreign, "broadcast", "/parameter/message", "four",
                         NULL));
    WAIT(&env, 1 == told(&c, "broadcast", "/parameter/message", "four", NULL));

    const struct {
        const char *target;
        double reached;
    } targets[] = {
        {"{'type':'domain','id':'localhost'}", 1},
        {"{'type':'project','id':'project@localhost'}", 1},
        {"{'type':'project','id':'unknown'}", 0},
        {"{'type':'role','id':'role4'}", 1},
        {"{'type':'role','id':'role2'}", 0},
        {"{'type':'loop','id':'loop1'}", 1},
        {"{'type':'user','id':'user2'}", -1},
        {"{'type':'loop'}", -1},
        {"'loop1'", -1}};

    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {

        char par[300] = {0};
        snprintf(par, sizeof(par), "{'admin':'user3','all':true," MSG("t")
                 ",'target':%s}", targets[i].target);
        testrun(targets[i].reached == reached(&env, par));
    }

    // the message is an object, and not too long
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            control_admin(&env, OV_CORE_ADMIN_BROADCAST,
                          "{'admin':'user1','message':'text'}", NULL));

    char text[OV_CORE_ADMIN_MESSAGE_MAX + 1] = {0};
    char big[OV_CORE_ADMIN_MESSAGE_MAX + 100] = {0};
    memset(text, 'x', OV_CORE_ADMIN_MESSAGE_MAX);
    snprintf(big, sizeof(big), "{'admin':'user1','message':{'m':'%s'}}", text);
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            control_admin(&env, OV_CORE_ADMIN_BROADCAST, big, NULL));

    // state: the clients of the domains of the admin, all for the control
    ov_value *out = NULL;
    testrun(0 == control_admin(&env, OV_CORE_ADMIN_STATE, "{'admin':'user1'}",
                               &out));
    testrun(OV_CORE_ADMIN_VERSION ==
            ov_value_get_number(ov_value_object_get(out, "version")));
    testrun(2 == ov_value_get_number(ov_value_pointer_get(out, "/mixer/mixer")));
    testrun(1 == ov_value_get_number(ov_value_pointer_get(out, "/mixer/used")));
    testrun(1 == ov_value_get_number(ov_value_object_get(out, "proxies")));
    testrun(ov_value_is_false(ov_value_object_get(out, "truncated")));
    testrun(2 == ov_value_object_count(ov_value_object_get(out, "clients")));

    char *json = ov_value_json_encode(out);
    testrun(json);
    testrun(strstr(json, proxy.session));
    testrun(!strstr(json, "user4"));
    free(json);
    out = ov_value_free(out);

    testrun(1 == clients_of(&env, "{'admin':'user4'}"));
    testrun(3 == clients_of(&env, "{'admin':'user3','all':true}"));

    /* Never from a client, not even from an admin: these are no events of the
     * clients */
    testrun(client_send(&admin, OV_CORE_ADMIN_BROADCAST,
                        "{'admin':'user3','all':true," MSG("client") "}"));
    testrun(client_send(&admin, OV_CORE_ADMIN_STATE,
                        "{'admin':'user3','all':true}"));
    env_run(&env, 200000);
    testrun(!answer_of(&admin, admin.uuid));
    testrun(!answer_of(&admin, admin.uuid - 1));
    testrun(0 == told(&c, "broadcast", "/parameter/message", "client", NULL));

    client_close(&foreign);
    client_close(&admin);
    client_close(&c);
    peer_close(&proxy);
    for (size_t i = 0; i < 2; i++) peer_close(&mixer[i]);
    testrun(env_close(&env));
    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

/* The DB events are tested with ov_vocs_db_api_test.c */
int test_db(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Client a = {0};
    Client b = {0};
    testrun(login_as(&env, &a, "a", "user3", "role1"));
    testrun(login_as(&env, &b, "b", "user3", "role1"));

    testrun(0 == ask(&env, &a, "db_set_user_data", "{'colour':'red'}"));
    WAIT(&env, 1 == told(&b, "db_set_user_data", "/type", "user_broadcast",
                         "/parameter/data/colour", "red", NULL));

    ov_value *msg = request(&env, &b, "db_get_user_data", NULL);
    testrun(0 == strcmp("red", string_of(msg, "/response/data/colour")));

    // changes are up to the control: nobody listens, not even for admins
    size_t count = 0;
    const ov_vocs_db_api_event *list = ov_vocs_db_api_events(&count);
    Client admin = {0};
    testrun(login_as(&env, &admin, "c", "user1", "role1"));
    size_t answers = admin.count;

    for (size_t i = 0; i < count; i++)
        if (OV_VOCS_DB_API_CHANGE == list[i].kind)
            testrun(client_send(&admin, list[i].name,
                                "{'type':'loop','id':'loop1','user':'user3',"
                                "'password':'new password'}"));

    // (the events of a connection are processed in order)
    testrun(0 == ask(&env, &admin, "db_get_user_data", NULL));
    testrun(answers + 1 == admin.count);
    testrun(ov_vocs_db_check_id_exists(env.db, "loop1"));
    testrun(ov_vocs_db_authenticate(env.db, "user3", "user3"));

    /* Another password: all connections of the user are closed, with their
     * media, no other one. The former password does not log in any more. */
    Peer proxy = {0};
    Peer mixer = {0};
    testrun(peer_open(&proxy, &env, true));
    testrun(peer_open(&mixer, &env, false));
    WAIT(&env, (2 == proxy.answered) &&
                   (1 == ov_vocs_api_count_proxies(env.api)));
    WAIT(&env, 1 == ov_vocs_api_count_mixers(env.api).mixers);
    testrun(media(&env, &a, &proxy));
    testrun(0 == ask(&env, &a, SWITCH, STATE("loop1", "send")));
    testrun(1 == ov_vocs_frontend_count_sessions(env.api->frontend));
    testrun(1 == ov_vocs_api_count_mixers(env.api).used);

    testrun(ov_vocs_db_set_password(env.db, "user3", "another one"));
    ov_vocs_api_drop_user(env.api, "user3");
    WAIT(&env, (1 == a.closed) && (1 == b.closed));
    WAIT(&env, 1 == ov_dict_count(env.api->conns));
    WAIT(&env, 0 == ov_vocs_frontend_count_sessions(env.api->frontend));
    WAIT(&env, 0 == ov_vocs_api_count_mixers(env.api).used);
    testrun(0 == ov_dict_count(env.api->sessions));
    testrun(0 == admin.closed);
    testrun(0 == ask(&env, &admin, "db_get_user_data", NULL));

    client_close(&a);
    client_close(&b);
    testrun(client_open(&a, &env, "a"));
    testrun(client_open(&b, &env, "b"));
    testrun(OV_ERROR_CODE_AUTH == login(&env, &a, "user3"));
    testrun(0 == ask(&env, &a, "login",
                     "{'user':'user3','password':'another one'}"));
    testrun(0 == ask(&env, &b, "login",
                     "{'user':'user3','password':'another one'}"));
    testrun(0 == ask(&env, &a, "db_get_user_data", NULL));
    testrun(0 == ask(&env, &b, "db_get_user_data", NULL));

    // gone: all connections of the user are closed, no other one
    testrun(ov_vocs_db_delete_entity(env.db, OV_VOCS_DB_USER, "user3"));
    ov_vocs_api_drop_user(env.api, "user3");
    WAIT(&env, 1 == ov_dict_count(env.api->conns));
    WAIT(&env, (1 == a.closed) && (1 == b.closed));
    testrun(0 == ask(&env, &admin, "db_get_user_data", NULL));

    ov_vocs_api_drop_user(NULL, "user3");
    ov_vocs_api_drop_user(env.api, NULL);

    client_close(&admin);
    client_close(&a);
    client_close(&b);
    peer_close(&proxy);
    peer_close(&mixer);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define MAX_LOG_TEXT 8192 // see ov_vocs_api_log.c

static bool get_key(const void *key, void *value, void *data) {

    if (key && value) *(const void **)data = key;
    return true;
}

static const void *first_key(ov_dict *dict) {

    const void *key = NULL;
    ov_dict_for_each(dict, &key, get_key);
    return key;
}

/* A log event with count messages of host and pid, which is sent as it is */
static int64_t ask_log(Env *env, Client *client, size_t count,
                       const char *host, const char *pid, size_t text) {

    ov_value *par = ov_value_object();
    ov_value *list = ov_value_array();
    char *message = calloc(1, text + 1);
    memset(message, 'm', text);

    for (size_t i = 0; i < count; i++) {

        char json[500] = {0};
        snprintf(json, sizeof(json),
                 "{\"uuid\":\"0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11\","
                 "\"time\":\"2026-12-13T10:11:12.123Z\","
                 "\"application\":\"client\",%s%s\"level\":\"warning\","
                 "\"file\":\"a.js\",\"function\":\"f\",\"line\":%zu,"
                 "\"origin\":\"claimed\"}",
                 host, pid, i + 1);

        ov_value *value = ov_value_json_decode(json);
        ov_value_object_set(value, "message", ov_value_string(message));
        ov_value_array_push(list, value);
    }

    ov_value_object_set(par, "messages", list);

    // longer than the buffer of client_send
    ov_value *msg = ov_value_api_message_create("log", NULL, 0);
    char uuid[20] = {0};
    snprintf(uuid, sizeof(uuid), "%i", ++client->uuid);
    ov_value_object_set(msg, OV_VALUE_API_KEY_UUID, ov_value_string(uuid));
    ov_value_object_set(msg, OV_VALUE_API_KEY_PARAMETER, par);

    char *out = ov_value_json_encode(msg);
    bool sent = ov_io_send(client->io, client->socket,
                           (ov_memory_pointer){.start = (uint8_t *)out,
                                               .length = strlen(out)});
    free(out);
    free(message);
    ov_value_free(msg);
    if (!sent) return -1;

    uint64_t end = ov_time_get_abs_timeout_usec(10 * 1000 * 1000);

    while (!answer_of(client, client->uuid) &&
           (ov_time_get_abs_timeout_usec(0) < end))
        ov_event_loop_run(env->loop, 2000);

    return code_of(answer_of(client, client->uuid));
}

/* Messages of the clients in the queue to ov_cc */
static size_t count_logs(const char *user) {

    size_t count = 0;
    ov_log_entry *list = ov_log_forward_take(10000, 100 * 1000 * 1000);

    for (const ov_log_entry *e = list; e; e = e->next) {

        if (0 == e->origin[0]) continue;

        if ((0 != strncmp(e->origin, user, strlen(user))) ||
            ('@' != e->origin[strlen(user)]) ||
            (0 != strcmp("desk", e->host)) || (12 != e->pid) ||
            (0 != strcmp("client", e->application)) ||
            (OV_LOG_WARNING != e->level) || (0 != strcmp("a.js", e->file)) ||
            (0 != strcmp("2026-12-13T10:11:12.123Z", e->time)))
            abort();

        count++;
    }

    ov_log_entry_free(list);
    return count;
}

#define HOST "\"host\":\"desk\","
#define PID "\"pid\":12,"

/* The window of the limits of conn begins right now: the test does not have to
 * get here within its 10 s */
static int64_t ask_log_now(Env *env, Client *client, Conn *conn, size_t count,
                           size_t length) {

    ov_vocs_api_i_lock(env->api);
    conn->log.start = ov_time_get_current_time_usecs();
    ov_vocs_api_i_unlock(env->api);

    return ask_log(env, client, count, HOST, PID, length);
}

int test_log(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Client c = {0};
    testrun(client_open(&c, &env, "c"));
    testrun(0 == login(&env, &c, "user3"));

    // nobody forwards them
    testrun(OV_ERROR_CODE_NOT_ENABLED_ERROR ==
            ask_log(&env, &c, 1, HOST, PID, 1));

    testrun(ov_log_forward_start("app"));

    // a role is not needed
    testrun(0 == ask_log(&env, &c, 2, HOST, PID, 10));
    testrun(2 == count_logs("user3"));
    testrun(0 == ask_log(&env, &c, 0, HOST, PID, 1));

    // host and pid have to be set
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask_log(&env, &c, 1, "", PID, 1));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask_log(&env, &c, 1, HOST, "", 1));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask_log(&env, &c, 1, "\"host\":\"\",", PID, 1));

    // and are the ones of the connection
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask_log(&env, &c, 1, "\"host\":\"other\",", PID, 1));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask_log(&env, &c, 1, HOST, "\"pid\":13,", 1));

    testrun(OV_ERROR_CODE_PARAMETER_ERROR == ask(&env, &c, "log", NULL));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &c, "log", "{'messages':[1]}"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask_log(&env, &c, 1, HOST, PID, MAX_LOG_TEXT + 1));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask_log(&env, &c, 101, HOST, PID, 1));
    testrun(0 == count_logs("user3"));

    Conn *conn = ov_dict_get(env.api->conns, ov_dict_count(env.api->conns)
                                                 ? first_key(env.api->conns)
                                                 : NULL);
    testrun(conn);

    // 2 of 1000 were sent (within this window, also if it took longer)
    conn->log.count = 2;
    testrun(0 == ask_log_now(&env, &c, conn, 1, MAX_LOG_TEXT));
    for (size_t i = 0; i < 9; i++)
        testrun(0 == ask_log_now(&env, &c, conn, 100, 1));
    testrun(OV_ERROR_CODE_MAX_ERROR == ask_log_now(&env, &c, conn, 100, 1));
    testrun(0 == ask_log_now(&env, &c, conn, 97, 1));
    testrun(OV_ERROR_CODE_MAX_ERROR == ask_log_now(&env, &c, conn, 1, 1));
    testrun(998 == count_logs("user3"));

    // later on
    conn->log.start -= 11 * 1000 * 1000;
    testrun(0 == ask_log(&env, &c, 1, HOST, PID, 1));
    testrun(1 == count_logs("user3"));

    // not more than 1 MB as well
    conn->log.start -= 11 * 1000 * 1000;
    testrun(0 == ask_log(&env, &c, 60, HOST, PID, MAX_LOG_TEXT));
    testrun(0 == ask_log_now(&env, &c, conn, 60, MAX_LOG_TEXT));
    testrun(OV_ERROR_CODE_MAX_ERROR ==
            ask_log_now(&env, &c, conn, 60, MAX_LOG_TEXT));
    testrun(0 == ask_log_now(&env, &c, conn, 1, 1));
    testrun(121 == count_logs("user3"));

    // all connections of a user together: another connection, or this one again
    LogWindow *user = ov_dict_get(env.api->logs, "user3");
    testrun(user);
    conn->log.start -= 11 * 1000 * 1000;
    user->start = ov_time_get_current_time_usecs();
    user->count = 4 * 1000 - 10;
    user->bytes = 0;
    testrun(0 == ask_log(&env, &c, 10, HOST, PID, 1));
    conn->log.start -= 11 * 1000 * 1000;
    user->start = ov_time_get_current_time_usecs();
    testrun(OV_ERROR_CODE_MAX_ERROR == ask_log(&env, &c, 1, HOST, PID, 1));
    user->start -= 11 * 1000 * 1000;
    testrun(0 == ask_log(&env, &c, 1, HOST, PID, 1));
    testrun(1 == user->count);

    // not more users at once than there may be, until the window of one is over
    testrun(ov_dict_del(env.api->logs, "user3"));
    LogWindow *other = NULL;
    for (size_t i = 0; ov_dict_count(env.api->logs) < 1024; i++) {
        char name[20] = {0};
        snprintf(name, sizeof(name), "other%zu", i);
        other = calloc(1, sizeof(LogWindow));
        testrun(other);
        // (ahead: not over, however long this test takes)
        other->start = ov_time_get_current_time_usecs();
        testrun(ov_vocs_api_i_set_by_string(env.api->logs, name, other));
    }
    conn->log.start -= 11 * 1000 * 1000;
    testrun(OV_ERROR_CODE_MAX_ERROR == ask_log(&env, &c, 1, HOST, PID, 1));
    testrun(1024 == ov_dict_count(env.api->logs));
    other->start -= 11 * 1000 * 1000;
    testrun(0 == ask_log(&env, &c, 1, HOST, PID, 1));
    testrun(ov_dict_get(env.api->logs, "user3"));
    testrun(1024 >= ov_dict_count(env.api->logs));

    ov_log_forward_stop();
    client_close(&c);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Who asked for the loops of the role is told */
int test_vad(void) {

    Env env = {0};
    testrun(env_open(&env, 0));
    testrun(!env.api->vad); // not configured

    Client a = {0};
    Client b = {0};
    testrun(login_as(&env, &a, "a", "user1", "role1"));
    testrun(login_as(&env, &b, "b", "user2", "role1"));
    testrun(0 == ask(&env, &a, "db_get_role_loops", NULL));

    ov_vocs_api_i_cb_vad(env.api, "loop1", true);
    WAIT(&env, 1 == told(&a, "vad", "/type", "loop_broadcast",
                         "/parameter/loop", "loop1", NULL));
    testrun(ov_value_is_true(
        ov_value_pointer_get(a.msg[a.count - 1], "/parameter/on")));

    ov_vocs_api_i_cb_vad(env.api, "loop1", false);
    WAIT(&env, 2 == told(&a, "vad", "/type", "loop_broadcast",
                         "/parameter/loop", "loop1", NULL));
    testrun(ov_value_is_false(
        ov_value_pointer_get(a.msg[a.count - 1], "/parameter/on")));

    testrun(0 == ask(&env, &b, "db_get_user_data", NULL));
    testrun(0 == told(&b, "vad", NULL));

    // the manager is the one of the config
    env.api->vad = ov_vocs_vad_create((ov_vocs_vad_config){
        .loop = env.loop,
        .io = env.io,
        .db = env.db,
        .listener.socket = any_port(),
        .password.path = PASSWORD_FILE});
    testrun(env.api->vad);
    ov_vocs_api_update_rights(env.api);
    ov_vocs_api_update_rights(NULL);

    client_close(&a);
    client_close(&b);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Some ov_cc_merge, which registers and counts what it is told */
typedef struct {

    ov_app *app;
    int socket;
    _Atomic size_t merges;

} Merger;

static void merger_connected(void *userdata, int socket) {

    Merger *merger = userdata;
    merger->socket = socket;
    ov_value *msg = ov_value_api_message_create("register", NULL, 0);
    ov_app_send(merger->app, socket, msg);
    ov_value_free(msg);
}

static void merger_merges(void *userdata, const char *name, int socket,
                          const ov_value *input) {

    UNUSED(name);
    UNUSED(socket);
    UNUSED(input);
    ((Merger *)userdata)->merges++;
}

static bool merger_open(Env *env, Merger *merger,
                        ov_socket_configuration socket) {

    merger->app = ov_app_create(
        (ov_app_config){.loop = env->loop,
                        .io = env->io,
                        .events_in_loop = true,
                        .peer.login_path = PASSWORD_FILE,
                        .callbacks.userdata = merger,
                        .callbacks.connected = merger_connected});

    if (!merger->app ||
        !ov_app_register(merger->app, "merges", merger, merger_merges))
        return false;

    ov_app_open_connection(
        merger->app,
        (ov_io_socket_config){.socket = socket, .auto_reconnect = true});
    return true;
}

/* The last thing the client was told: there is no merge */
static bool no_merges(const Client *client) {

    for (size_t i = client->count; i > 0; i--) {

        const ov_value *msg = client->msg[i - 1];
        if (!ov_value_api_event_is(msg, "loop_merges")) continue;

        const ov_value *merges = ov_value_pointer_get(msg, "/parameter/merges");
        return ov_value_is_array(merges) && (0 == ov_value_array_count(merges));
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Merges of loops: who may do what, and who is told */
int test_merges(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    Client a = {0};
    Client b = {0};
    Client c = {0};
    testrun(login_as(&env, &a, "a", "user1", "role1"));
    testrun(login_as(&env, &b, "b", "user2", "role2"));
    testrun(login_as(&env, &c, "c", "user3", "role3"));

    // whatever is merged, the DB (the one of ov_cc) is not changed by it
    ov_value *before = ov_vocs_db_get_all_loops(env.db);
    testrun(before);

    // not configured
    testrun(!env.api->merge);
    testrun(0 == ask(&env, &a, "loop_merges", NULL));
    testrun(ov_value_is_false(
        ov_value_pointer_get(a.msg[a.count - 1], "/response/enabled")));
    testrun(OV_ERROR_CODE_NOT_ENABLED_ERROR ==
            ask(&env, &a, "merge_loops", "{'loops':['loop1','loop2']}"));

    const ov_socket_configuration socket = any_port();
    ov_vocs_merge *merge = ov_vocs_merge_create((ov_vocs_merge_config){
        .loop = env.loop,
        .io = env.io,
        .db = env.db,
        .listener.socket = socket,
        .password.path = PASSWORD_FILE,
        .callback.userdata = env.api,
        .callback.changed = ov_vocs_api_i_cb_merges});
    testrun(merge);
    env.api->merge = merge;

    // no service yet
    testrun(OV_ERROR_CODE_NOT_ENABLED_ERROR ==
            ask(&env, &a, "merge_loops", "{'loops':['loop1','loop2']}"));

    Merger merger = {.socket = -1};
    testrun(merger_open(&env, &merger, socket));
    WAIT(&env, ov_vocs_merge_is_connected(merge));
    WAIT(&env, 1 <= told(&a, "loop_merges", "/type", "system_broadcast", NULL));

    // role1 of a talks in loop1 to loop4, role2 of b listens only in loop3
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &a, "merge_loops", NULL));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &a, "merge_loops", "{'loops':['loop1']}"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &a, "merge_loops", "{'loops':['loop1','loop1']}"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &a, "merge_loops", "{'loops':['loop1',1]}"));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &a, "merge_loops", "{'loops':['loop1','unknown']}"));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &b, "merge_loops", "{'loops':['loop1','loop3']}"));
    testrun(OV_ERROR_CODE_AUTH_PERMISSION ==
            ask(&env, &c, "merge_loops", "{'loops':['loop2','loop3']}"));

    // c wants to know, b did not ask
    testrun(0 == ask(&env, &c, "loop_merges", NULL));
    testrun(0 == ask(&env, &a, "merge_loops", "{'loops':['loop1','loop4']}"));
    char id[100] = {0};
    snprintf(id, sizeof(id), "%s",
             ov_value_get_string(ov_value_pointer_get(a.msg[a.count - 1],
                                                      "/response/id")));
    testrun(ov_id_valid(id));

    WAIT(&env, 1 == told(&a, "loop_merges", "/parameter/merges/0/id", id,
                         "/parameter/merges/0/user", "user1", NULL));

    /* role3 has loop1, but not loop4: told nevertheless, as every client */
    WAIT(&env, 1 == told(&c, "loop_merges", "/parameter/merges/0/id", id,
                         "/parameter/merges/0/loops/1/id", "loop4", NULL));
    testrun(0 == told(&b, "loop_merges", NULL));

    // the service gets it by itself
    WAIT(&env, 1 == merger.merges);

    testrun(OV_ERROR_CODE_ALREADY_SET ==
            ask(&env, &a, "merge_loops", "{'loops':['loop4','loop2']}"));

    // anybody lifts it, also without the permission to talk in the loops
    testrun(OV_ERROR_CODE_NOT_FOUND ==
            ask(&env, &c, "unmerge_loops", "{'id':'unknown'}"));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ask(&env, &c, "unmerge_loops", NULL));
    char parameter[200] = {0};
    snprintf(parameter, sizeof(parameter), "{'id':'%s'}", id);
    testrun(0 == ask(&env, &c, "unmerge_loops", parameter));
    WAIT(&env, 2 == merger.merges);
    WAIT(&env, no_merges(&a));
    WAIT(&env, no_merges(&c));

    // a client without a role neither sees nor changes anything
    Client d = {0};
    testrun(client_open(&d, &env, "d"));
    testrun(0 == login(&env, &d, "user1"));
    testrun(OV_ERROR_CODE_AUTH == ask(&env, &d, "loop_merges", NULL));
    testrun(OV_ERROR_CODE_AUTH ==
            ask(&env, &d, "merge_loops", "{'loops':['loop1','loop2']}"));
    testrun(OV_ERROR_CODE_AUTH == ask(&env, &d, "unmerge_loops", parameter));

    // a loop which is deleted by the control ends its merge
    ov_value *after = ov_vocs_db_get_all_loops(env.db);
    testrun(ov_value_equals(before, after));
    ov_value_free(before);
    ov_value_free(after);

    testrun(0 == ask(&env, &a, "merge_loops", "{'loops':['loop1','loop2']}"));
    testrun(ov_vocs_db_delete_entity(env.db, OV_VOCS_DB_LOOP, "loop2"));
    ov_vocs_api_update_rights(env.api);
    WAIT(&env, no_merges(&c));

    merger.app = ov_app_free(merger.app);
    client_close(&a);
    client_close(&b);
    client_close(&c);
    client_close(&d);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Proxy and mixer of the services */
int test_services(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    ov_ice_proxy_vocs_app_config config = {
        .loop = env.loop,
        .io = env.io,
        .manager = env.proxies,
        .login.path = PASSWORD_FILE,
        .proxy.multiplexing = true,
        .proxy.socket.internal = {.host = "127.0.0.1", .type = UDP},
        .proxy.proxy.external = {.host = "127.0.0.1", .type = UDP}};
    strcpy(config.proxy.proxy.config.dtls.cert, OV_TEST_CERT);
    strcpy(config.proxy.proxy.config.dtls.key, OV_TEST_CERT_KEY);

    ov_ice_proxy_vocs_app *proxy = ov_ice_proxy_vocs_app_create(config);
    ov_mixer_app *mixer =
        ov_mixer_app_create((ov_mixer_app_config){.loop = env.loop,
                                                  .io = env.io,
                                                  .manager = env.mixers,
                                                  .login.path = PASSWORD_FILE});
    testrun(proxy);
    testrun(mixer);
    WAIT(&env, 1 == ov_vocs_api_count_proxies(env.api));
    WAIT(&env, 1 == ov_vocs_api_count_mixers(env.api).mixers);

    Client c = {0};
    testrun(login_as(&env, &c, "c", "user1", "role1"));

    // refused until the proxy counted above is used, see peer_registered
    ov_value *msg = NULL;
    const uint64_t end = ov_time_get_abs_timeout_usec(10 * 1000 * 1000);
    do {
        msg = request(&env, &c, "media", "{'type':'request'}");
    } while ((0 != code_of(msg)) && (ov_time_get_abs_timeout_usec(0) < end));
    testrun(0 == code_of(msg));
    testrun(strstr(string_of(msg, "/response/sdp"), "a=fingerprint"));

    // there is no browser to complete ICE: told by the test
    ov_vocs_api_i_lock(env.api);
    Conn *conn = NULL;
    struct closing first = {.socket = -1};
    ov_dict_for_each(env.api->conns, &first, get_first);
    conn = ov_dict_get(env.api->conns, ov_vocs_api_i_key_of(first.socket));
    testrun(conn);
    ov_id session = {0};
    memcpy(session, conn->session, sizeof(session));
    ov_vocs_api_i_unlock(env.api);

    ov_vocs_api_i_cb_session_completed(env.api, session);
    WAIT(&env, 1 == told(&c, "media_ready", NULL));

    testrun(0 == ask(&env, &c, SWITCH, STATE("loop1", "send")));
    testrun(0 == ask(&env, &c, VOLUME, "{'loop':'loop1','volume':10}"));
    testrun(0 == ask(&env, &c, SWITCH, STATE("loop2", "recv")));
    testrun(0 == ask(&env, &c, SWITCH, STATE("loop1", "recv")));
    testrun(0 == ask(&env, &c, SWITCH, STATE("loop1", "none")));

    char par[200] = {0};
    snprintf(par, sizeof(par), "{'session':'%s'}", session);
    msg = request(&env, &c, "monitor_state_session", par);
    testrun(0 == code_of(msg));
    testrun(ov_value_pointer_get(msg, "/response/backend"));
    testrun(0 == strcmp("recv",
                        string_of(msg, "/response/frontend/loops/loop2")));

    client_close(&c);
    WAIT(&env, 0 == ov_vocs_api_count_mixers(env.api).used);
    WAIT(&env, 0 == ov_vocs_frontend_count_sessions(env.api->frontend));

    testrun(!ov_mixer_app_free(mixer));
    testrun(!ov_ice_proxy_vocs_app_free(proxy));
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define STRESS_CLIENTS 8
#define STRESS_ROUNDS 12

/* Many clients, which come and go, with requests at any time. Whatever is
 * answered is answered once (see answer_of), and nothing is left. */
int test_stress(void) {

    Env env = {0};
    testrun(env_open(&env, 0));

    static Client c[STRESS_CLIENTS];
    Peer proxy = {0};
    Peer mixer[STRESS_CLIENTS] = {0};
    OPEN_PEERS(&env, proxy, mixer, STRESS_CLIENTS);

    const char *ids[] = {"0", "1", "2", "3", "4", "5", "6", "7"};
    const char *users[] = {"user1", "user2", "user3"};
    const char *states[] = {"none", "recv", "send"};
    unsigned int seed = 4711;

    for (int round = 0; round < STRESS_ROUNDS; round++) {

        for (size_t i = 0; i < STRESS_CLIENTS; i++) {

            testrun(login_as(&env, &c[i], ids[i], users[i % 3], "role1"));
            testrun(0 == ask(&env, &c[i], "db_get_role_loops", NULL));
            testrun(media(&env, &c[i], &proxy));
        }

        int first[STRESS_CLIENTS] = {0};
        for (size_t i = 0; i < STRESS_CLIENTS; i++) first[i] = c[i].uuid + 1;

        for (int n = 0; n < 30; n++) {
            for (size_t i = 0; i < STRESS_CLIENTS; i++) {

                char par[100] = {0};
                int loop = 1 + rand_r(&seed) % 4;

                if (rand_r(&seed) % 4) {
                    snprintf(par, sizeof(par),
                             "{'loop':'loop%i','state':'%s'}", loop,
                             states[rand_r(&seed) % 3]);
                    testrun(client_send(&c[i], SWITCH, par));
                } else {
                    snprintf(par, sizeof(par), "{'loop':'loop%i','volume':%i}",
                             loop, n);
                    testrun(client_send(&c[i], VOLUME, par));
                }
            }
            ov_event_loop_run(env.loop, 1);
        }

        // the first half is gone before it is answered
        for (size_t i = 0; i < STRESS_CLIENTS / 2; i++) client_close(&c[i]);

        for (size_t i = STRESS_CLIENTS / 2; i < STRESS_CLIENTS; i++) {

            for (int n = first[i]; n <= c[i].uuid; n++) {
                WAIT(&env, answer_of(&c[i], n));
                testrun(0 == code_of(answer_of(&c[i], n)));
            }
        }

        // the others know who is left
        WAIT(&env, (STRESS_CLIENTS / 2) == count(&env, false));
        WAIT(&env, 0 == count(&env, true));

        for (size_t i = STRESS_CLIENTS / 2; i < STRESS_CLIENTS; i++)
            client_close(&c[i]);

        WAIT(&env, 0 == count(&env, false));
        WAIT(&env, 0 == count(&env, true));
        WAIT(&env, 0 == ov_vocs_api_count_mixers(env.api).used);
        WAIT(&env, 0 == ov_vocs_frontend_count_sessions(env.api->frontend));
        testrun(STRESS_CLIENTS ==
                ov_vocs_api_count_mixers(env.api).mixers);
        testrun(0 == ov_dict_count(env.api->sessions));
    }

    // freed while clients are connected, with requests open
    for (size_t i = 0; i < STRESS_CLIENTS; i++) {
        testrun(login_as(&env, &c[i], ids[i], users[i % 3], "role1"));
        testrun(media(&env, &c[i], &proxy));
    }
    for (size_t i = 0; i < STRESS_CLIENTS; i++)
        testrun(client_send(&c[i], SWITCH, STATE("loop1", "send")));
    ov_event_loop_run(env.loop, 1);
    testrun(!ov_vocs_api_free(env.api));
    env.api = NULL;

    for (size_t i = 0; i < STRESS_CLIENTS; i++) {
        client_close(&c[i]);
        peer_close(&mixer[i]);
    }
    peer_close(&proxy);
    testrun(env_close(&env));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_vocs_api_config_from_value);
    testrun_test(test_ov_vocs_api_create);
    testrun_test(test_request_not_stored);
    testrun_test(test_login);
    testrun_test(test_ice_servers);
    testrun_test(test_ice_servers_done);
    testrun_test(test_db_event_done);
    testrun_test(test_media);
    testrun_test(test_media_lost);
    testrun_test(test_loops);
    testrun_test(test_activity);
    testrun_test(test_rights);
    testrun_test(test_right_not_taken);
    testrun_test(test_right_taken_meanwhile);
    testrun_test(test_joined_again_interrupted);
    testrun_test(test_joined_again_changed);
    testrun_test(test_loop_order);
    testrun_test(test_volume);
    testrun_test(test_admin);
    testrun_test(test_control_admin);
    testrun_test(test_db);
    testrun_test(test_log);
    testrun_test(test_vad);
    testrun_test(test_merges);
    testrun_test(test_services);
    testrun_test(test_stress);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
