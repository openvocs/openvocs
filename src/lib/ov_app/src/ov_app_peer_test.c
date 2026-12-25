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
        @file           ov_app_peer_test.c
        @author         Markus Töpfer
        @date           2026-12-13

        Apps which process their events in the event loop, and the login of
        services.

        ------------------------------------------------------------------------
*/
#include "ov_app_peer.c"

#include <ov_test/ov_test.h>

#include <stdio.h>
#include <sys/stat.h>
#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

/*----------------------------------------------------------------------------*/

typedef struct Env {

    ov_event_loop *loop;
    ov_io *io;
    ov_socket_configuration address;

    char dir[64];
    char right[PATH_MAX]; // password files
    char wrong[PATH_MAX];

} Env;

/* An app and what it got */
typedef struct Side {

    ov_app *app;
    int socket;

    int connected;
    int closed;
    int count;        // events
    int nested;       // callbacks active now
    int nested_most;  // and at most
    char order[64];   // "x" of each event
    uint64_t code;    // of the last one

    bool answer;
    bool close;       // close the connection with the first event
    const char *push; // event pushed for another socket with the first one
    bool free;        // free the app with the first one
    ov_app *freed;
    const char *greet; // sent once connected

} Side;

/*----------------------------------------------------------------------------*/

static bool write_password(const char *path, const char *text, mode_t mode) {

    FILE *file = fopen(path, "w");
    if (!file) return false;

    bool ok = (0 <= fputs(text, file));
    return (0 == fclose(file)) && ok && (0 == chmod(path, mode));
}

/*----------------------------------------------------------------------------*/

static bool env_init(Env *env) {

    *env = (Env){0};
    strcpy(env->dir, "/tmp/ov_app_peer_test_XXXXXX");
    if (!mkdtemp(env->dir)) return false;

    snprintf(env->right, PATH_MAX, "%s/right", env->dir);
    snprintf(env->wrong, PATH_MAX, "%s/wrong", env->dir);

    env->loop = ov_event_loop_default(ov_event_loop_config_default());
    env->io = ov_io_create((ov_io_config){.loop = env->loop});
    env->address = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    return env->io && write_password(env->right, "secret\n", 0600) &&
           write_password(env->wrong, "guess\n", 0600);
}

/*----------------------------------------------------------------------------*/

static void env_clear(Env *env) {

    ov_io_free(env->io);
    ov_event_loop_free(env->loop);
    unlink(env->right);
    unlink(env->wrong);
    rmdir(env->dir);
}

/*----------------------------------------------------------------------------*/

#define RUN(env, usec) (env)->loop->run((env)->loop, usec)

#define WAIT(env, condition)                                                   \
    do {                                                                       \
        for (uint64_t start_ = ov_time_get_current_time_usecs();               \
             !(condition) && \
             (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) RUN(env, 10000);\
        testrun(condition);                                                    \
    } while (0)

/*----------------------------------------------------------------------------*/

static bool send_json(Side *side, const char *json) {

    ov_value *msg = ov_value_json_decode(json);
    bool ok = msg && ov_app_send(side->app, side->socket, msg);
    ov_value_free(msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

static void cb_event(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    UNUSED(name);

    Side *side = userdata;

    side->socket = socket;
    side->code = ov_value_api_get_error_code(input);
    side->nested++;

    if (side->nested_most < side->nested) side->nested_most = side->nested;

    const char *x =
        ov_value_get_string(ov_value_pointer_get(input, "/parameter/x"));

    size_t used = strlen(side->order);
    if (x) snprintf(side->order + used, sizeof(side->order) - used, "%s", x);

    if ((0 == side->count++) && side->push) {
        ov_value *msg = ov_value_json_decode(side->push);
        // for this connection, processed afterwards, and for another one
        if (!ov_app_push(side->app, socket, msg)) ov_value_free(msg);
        msg = ov_value_json_decode(side->push);
        if (!ov_app_push(side->app, 4711, msg)) ov_value_free(msg);
    }

    if (side->answer && !ov_value_api_get_response(input)) {
        ov_value *out = ov_value_api_create_success_response(input);
        ov_app_send(side->app, socket, out);
        ov_value_free(out);
    }

    if (side->free) side->freed = ov_app_free(side->app);

    if (side->close) ov_app_close(side->app, socket);

    side->nested--;
}

/*----------------------------------------------------------------------------*/

static void cb_connected(void *userdata, int socket) {

    Side *side = userdata;
    side->socket = socket;
    side->connected++;
    if (side->greet) send_json(side, side->greet);
}

static void cb_close(void *userdata, int socket) {

    UNUSED(socket);
    ((Side *)userdata)->closed++;
}

/*----------------------------------------------------------------------------*/

static bool side_open(Side *side, Env *env, const char *password,
                      const char *login) {

    ov_app_config config = {.loop = env->loop,
                            .io = env->io,
                            .name = "side",
                            .events_in_loop = true,
                            .callbacks.userdata = side,
                            .callbacks.connected = cb_connected,
                            .callbacks.close = cb_close};

    if (password)
        snprintf(config.peer.password_path, PATH_MAX, "%s", password);
    if (login) snprintf(config.peer.login_path, PATH_MAX, "%s", login);

    side->socket = -1;
    side->app = ov_app_create(config);

    return side->app && ov_app_register(side->app, "ping", side, cb_event);
}

static bool side_listen(Side *side, Env *env) {

    return -1 < ov_app_open_listener(
                    side->app, (ov_io_socket_config){.socket = env->address});
}

static bool side_connect(Side *side, Env *env) {

    int connected = side->connected;

    if (0 > ov_app_open_connection(
                side->app, (ov_io_socket_config){.socket = env->address}))
        return false;

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (connected == side->connected) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        RUN(env, 10000);

    return connected < side->connected;
}

/*----------------------------------------------------------------------------*/

#define PING(x)                                                                \
    "{\"event\":\"ping\",\"uuid\":\"1\",\"parameter\":{\"x\":\"" x "\"}}"

/*----------------------------------------------------------------------------*/

int test_events_in_loop(void) {

    Env env;
    testrun(env_init(&env));

    Side server = {.answer = true};
    Side client = {0};

    testrun(side_open(&server, &env, NULL, NULL));
    testrun(side_open(&client, &env, NULL, NULL));

    // neither threads, nor anything for the login of users
    testrun(!server.app->tloop && !server.app->login.tloop);
    testrun(!server.app->auth && !server.app->sessions && !server.app->async);
    testrun(!ov_app_enable_login(server.app));

    testrun(side_listen(&server, &env));
    testrun(side_connect(&client, &env));

    // in the order received, one after the other, and answered
    testrun(send_json(&client, PING("a")));
    testrun(send_json(&client, PING("b")));
    testrun(send_json(&client, PING("c")));
    WAIT(&env, 3 == client.count);
    testrun(0 == strcmp("abc", server.order));
    testrun(1 == server.nested_most);

    // unknown events, and JSON which is no event
    testrun(send_json(&client, "{\"event\":\"other\"}"));
    testrun(send_json(&client, "{\"x\":1}"));
    testrun(send_json(&client, PING("d")));
    WAIT(&env, 4 == client.count);

    // no JSON: closed
    testrun(ov_io_send(env.io, client.socket,
                       (ov_memory_pointer){(uint8_t *)"}}", 2}));
    WAIT(&env, (1 == server.closed) && (1 == client.closed));
    testrun(0 == ov_dict_count(server.app->connections.dict));

    // nothing is sent to a connection which is gone
    testrun(!send_json(&server, PING("e")));

    testrun(NULL == ov_app_free(client.app));
    testrun(NULL == ov_app_free(server.app));
    env_clear(&env);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_callbacks(void) {

    Env env;
    testrun(env_init(&env));

    Side client = {0};
    testrun(side_open(&client, &env, NULL, NULL));

    /* An event pushed within a callback: the one of the same connection is
     * processed afterwards, the one of another one at once */

    Side server = {.push = PING("p")};
    testrun(side_open(&server, &env, NULL, NULL));
    testrun(side_listen(&server, &env));
    testrun(side_connect(&client, &env));
    testrun(send_json(&client, PING("a")));
    WAIT(&env, 3 == server.count);
    testrun(0 == strcmp("app", server.order));
    testrun(2 == server.nested_most);
    testrun(NULL == ov_app_i_context.app);

    // closed by the callback: what was received behind is dropped
    server.count = 1;
    server.close = true;
    char two[256];
    snprintf(two, sizeof(two), "%s%s", PING("b"), PING("c"));
    testrun(ov_io_send(env.io, client.socket,
                       (ov_memory_pointer){(uint8_t *)two, strlen(two)}));
    WAIT(&env, 1 == client.closed);
    testrun(0 == strcmp("appb", server.order));
    testrun(1 == server.closed);

    // the app cannot be freed by a callback
    server.close = false;
    server.free = true;
    testrun(side_connect(&client, &env));
    testrun(send_json(&client, PING("f")));
    WAIT(&env, server.freed);
    testrun(server.app == server.freed);
    testrun(0 == strcmp("appbf", server.order));

    testrun(NULL == ov_app_free(server.app));
    testrun(NULL == ov_app_free(client.app));
    env_clear(&env);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_login(void) {

    Env env;
    testrun(env_init(&env));

    Side server = {.answer = true};
    Side client = {0};

    testrun(side_open(&server, &env, env.right, NULL));
    testrun(side_listen(&server, &env));

    // without login: refused, and an answer is not answered
    testrun(side_open(&client, &env, NULL, NULL));
    testrun(side_connect(&client, &env));
    testrun(send_json(&client, PING("a")));
    WAIT(&env, 1 == client.count);
    testrun(OV_ERROR_CODE_AUTH == client.code);
    testrun(send_json(&client, "{\"event\":\"ping\",\"response\":{}}"));
    RUN(&env, 50000);
    testrun(1 == client.count);
    testrun(0 == server.count);

    // a login without password
    testrun(send_json(&client, "{\"event\":\"broker_login\"}"));
    testrun(send_json(&client, PING("b")));
    WAIT(&env, 2 == client.count);
    testrun(OV_ERROR_CODE_AUTH == client.code);

    // an error which nobody asked for is no login
    testrun(send_json(&client, "{\"event\":\"broker_login\",\"error\":{"
                               "\"code\":1,\"description\":\"x\"}}"));
    testrun(send_json(&client, PING("c")));
    WAIT(&env, 3 == client.count);
    testrun(OV_ERROR_CODE_AUTH == client.code);
    testrun(0 == server.count);
    testrun(NULL == ov_app_free(client.app));

    // logged in before the first event of the client
    client = (Side){.greet = PING("d")};
    testrun(side_open(&client, &env, NULL, env.right));
    testrun(side_connect(&client, &env));
    WAIT(&env, 1 == client.count);
    testrun(0 == client.code);
    testrun(0 == strcmp("d", server.order));
    testrun(0 == ov_dict_count(client.app->peer.retries));

    /* A manager which refuses a login nobody sent gets no password */
    testrun(send_json(&server, "{\"event\":\"broker_login\",\"error\":{"
                               "\"code\":1,\"description\":\"x\"}}"));
    RUN(&env, 50000);
    testrun(0 == ov_dict_count(client.app->peer.retries));

    // the next connection of the same peer is not logged in
    ov_app_close(client.app, client.socket);
    WAIT(&env, 2 == server.closed);
    testrun(NULL == ov_app_free(client.app));
    client = (Side){.greet = PING("e")};
    testrun(side_open(&client, &env, NULL, NULL));
    testrun(side_connect(&client, &env));
    WAIT(&env, 1 == client.count);
    testrun(OV_ERROR_CODE_AUTH == client.code);
    testrun(1 == server.count);

    testrun(NULL == ov_app_free(client.app));
    testrun(NULL == ov_app_free(server.app));
    env_clear(&env);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_login_again(void) {

    Env env;
    testrun(env_init(&env));

    Side server = {.answer = true};
    Side client = {0};

    testrun(side_open(&server, &env, env.right, NULL));
    testrun(side_listen(&server, &env));
    testrun(side_open(&client, &env, NULL, env.wrong));
    testrun(PEER_RETRY_FIRST_USEC == client.app->peer.first_usec);
    client.app->peer.first_usec = 20000;
    client.app->peer.max_usec = 50000;

    testrun(side_connect(&client, &env));

    void *key = (void *)(intptr_t)client.socket;
    PeerRetry *retry = ov_dict_get(client.app->peer.retries, key);
    testrun(retry);

    // refused: later, and later, but not later than the maximum
    WAIT(&env, 50000 == retry->delay_usec);
    testrun(send_json(&client, PING("a")));
    WAIT(&env, 1 == client.count);
    testrun(OV_ERROR_CODE_AUTH == client.code);

    // no password in the file is tried again as well
    testrun(write_password(env.wrong, "\n", 0600));
    RUN(&env, 200000);
    testrun(retry == ov_dict_get(client.app->peer.retries, key));
    testrun(OV_TIMER_INVALID != retry->timer);

    /* The right password. The server refuses the peer for some time, as it
     * failed too often. */
    testrun(write_password(env.wrong, "secret\n", 0600));
    WAIT(&env, 0 == ov_dict_count(client.app->peer.retries));
    testrun(send_json(&client, PING("b")));
    WAIT(&env, 2 == client.count);
    testrun(0 == client.code);

    // a connection closed while it waits, and the app freed while one does
    testrun(write_password(env.wrong, "guess\n", 0600));
    client.app->peer.first_usec = 10 * 1000 * 1000;
    ov_app_close(client.app, client.socket);

    for (int i = 0; i < 2; i++) {

        testrun(side_connect(&client, &env));
        key = (void *)(intptr_t)client.socket;
        retry = ov_dict_get(client.app->peer.retries, key);
        testrun(retry);
        WAIT(&env, OV_TIMER_INVALID != retry->timer);

        if (0 == i) {
            testrun(ov_app_close(client.app, client.socket));
            testrun(0 == ov_dict_count(client.app->peer.retries));
        }
    }

    testrun(NULL == ov_app_free(client.app));
    testrun(NULL == ov_app_free(server.app));

    // without a password of its own the server lets nobody in
    testrun(write_password(env.right, "", 0600));
    testrun(write_password(env.wrong, "secret\n", 0644));
    server = (Side){0};
    client = (Side){0};
    testrun(side_open(&server, &env, env.right, NULL));
    testrun(side_listen(&server, &env));
    testrun(side_open(&client, &env, NULL, env.wrong));
    testrun(side_connect(&client, &env));
    retry = ov_dict_get(client.app->peer.retries,
                        (void *)(intptr_t)client.socket);
    WAIT(&env, OV_TIMER_INVALID != retry->timer);

    testrun(NULL == ov_app_free(client.app));
    testrun(NULL == ov_app_free(server.app));
    env_clear(&env);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_login_threads(void) {

    /* The password of services is checked by an app with threads too */

    Env env;
    testrun(env_init(&env));

    Side server = {.answer = true};
    Side client = {.greet = PING("a")};

    ov_app_config config = {
        .loop = env.loop, .io = env.io, .limits.threads = 2};

    snprintf(config.session, PATH_MAX, "%s", env.dir);

    // which does not log in itself
    snprintf(config.peer.login_path, PATH_MAX, "%s", env.right);
    testrun(!ov_app_create(config));
    config.peer.login_path[0] = 0;

    snprintf(config.peer.password_path, PATH_MAX, "%s", env.right);
    server.app = ov_app_create(config);
    testrun(server.app);
    testrun(ov_app_register(server.app, "ping", &server, cb_event));
    testrun(side_listen(&server, &env));

    // and whose events are not logged
    testrun(!ov_app_connect_cc(server.app,
                               (ov_io_socket_config){.socket = env.address}));

    testrun(side_open(&client, &env, NULL, env.right));
    testrun(side_connect(&client, &env));
    WAIT(&env, 1 == client.count);
    testrun(0 == client.code);
    testrun(NULL == ov_app_free(client.app));

    client = (Side){.greet = PING("b")};
    testrun(side_open(&client, &env, NULL, env.wrong));
    testrun(side_connect(&client, &env));
    WAIT(&env, 1 == client.count);
    testrun(OV_ERROR_CODE_AUTH == client.code);

    testrun(NULL == ov_app_free(client.app));
    testrun(NULL == ov_app_free(server.app));

    char path[PATH_MAX + 16];
    snprintf(path, sizeof(path), "rm -rf %s/APP", env.dir);
    testrun(0 == system(path));
    env_clear(&env);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_connect_cc(void) {

    Env env;
    testrun(env_init(&env));

    // the log: whatever is sent to it
    ov_socket_configuration address = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});
    int listener = ov_socket_create(address, false, NULL);
    testrun(-1 < listener);

    Side server = {.answer = true};
    Side client = {0};
    testrun(side_open(&server, &env, env.right, NULL));
    testrun(side_listen(&server, &env));

    testrun(!ov_app_connect_cc(NULL, (ov_io_socket_config){0}));
    testrun(!ov_app_connect_cc(server.app, (ov_io_socket_config){0}));
    testrun(ov_app_connect_cc(server.app,
                              (ov_io_socket_config){.socket = address}));

    int log = accept(listener, NULL, NULL);
    testrun(-1 < log);
    testrun(ov_socket_ensure_nonblocking(log));

    testrun(side_open(&client, &env, NULL, env.right));
    testrun(side_connect(&client, &env));
    testrun(send_json(&client, PING("xyz")));
    WAIT(&env, 1 == client.count);
    RUN(&env, 50000);

    char buffer[8192] = {0};
    testrun(0 < recv(log, buffer, sizeof(buffer) - 1, 0));
    testrun(strstr(buffer, "xyz"));
    testrun(strstr(buffer, "broker_login"));
    testrun(!strstr(buffer, "secret"));

    close(log);
    close(listener);
    testrun(NULL == ov_app_free(client.app));
    testrun(NULL == ov_app_free(server.app));
    env_clear(&env);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_socket_allowed(void) {

    const struct {
        const char *host;
        ov_socket_transport type;
        bool plaintext;
        bool ok;
    } cases[] = {
        {"127.0.0.1", TCP, false, true},   {"127.1.2.3", TCP, false, true},
        {"localhost", TCP, false, true},   {"::1", TCP, false, true},
        {"::ffff:127.0.0.1", TCP, false, true},
        {"0.0.0.0", TCP, false, false},    {"::", TCP, false, false},
        {"10.0.0.1", TCP, false, false},   {"128.0.0.1", TCP, false, false},
        {"::2", TCP, false, false},        {"::ffff:10.0.0.1", TCP, false, false},
        {"example.org", TCP, false, false}, {"", TCP, false, false},
        {"localhost.evil", TCP, false, false},
        {"10.0.0.1", TCP, true, true},     {"10.0.0.1", TLS, false, true},
        {"0.0.0.0", TLS, false, true},     {"/run/x.sock", LOCAL, false, true},
        {"127.0.0.1", NETWORK_TRANSPORT_TYPE_ERROR, false, false},
        {"127.0.0.1", NETWORK_TRANSPORT_TYPE_ERROR, true, false},
        {"127.0.0.1", UDP, false, false},  {"10.0.0.1", UDP, true, false},
        {"127.0.0.1", DTLS, true, false},
        {"127.0.0.1", NETWORK_TRANSPORT_TYPE_OOB, true, false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ov_socket_configuration socket = {.type = cases[i].type, .port = 1};
        snprintf(socket.host, sizeof(socket.host), "%s", cases[i].host);
        testrun(cases[i].ok ==
                ov_peer_login_socket_allowed(&socket, cases[i].plaintext, "t"));
    }

    testrun(!ov_peer_login_socket_allowed(NULL, true, "t"));
    ov_socket_configuration local = {.type = TCP, .host = "127.0.0.1"};
    testrun(ov_peer_login_socket_allowed(&local, false, NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_password_file(void) {

    Env env;
    testrun(env_init(&env));

    // the first line of the file, which has at most 2045 bytes
    const struct {
        const char *text;
        const char *password;
    } files[] = {{"a", "a"},       {"a b\r\n", "a b"}, {"a\nb\n", "a"},
                 {"", NULL},       {"\n", NULL},       {"\r\nx", NULL}};

    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {

        testrun(write_password(env.wrong, files[i].text, 0600));
        ov_value *msg = ov_peer_login_message(env.wrong);
        const char *password = ov_value_get_string(
            ov_value_pointer_get(msg, "/parameter/password"));

        testrun(files[i].password ? (password && (0 == strcmp(files[i].password,
                                                              password)))
                                  : !msg);
        testrun(NULL == ov_peer_login_message_free(msg));
    }

    for (size_t size = 2044; size < 2050; size++) {

        char text[2100] = {0};
        memset(text, 'x', size);
        testrun(write_password(env.wrong, text, 0600));
        ov_value *msg = ov_peer_login_message(env.wrong);

        // cut passwords are no passwords
        const char *password = ov_value_get_string(
            ov_value_pointer_get(msg, "/parameter/password"));
        testrun((size < 2046) ? (password && (size == strlen(password)))
                              : !msg);
        ov_peer_login_message_free(msg);
    }

    testrun(!ov_peer_login_message(NULL));
    testrun(!ov_peer_login_message(""));
    testrun(!ov_peer_login_message("/no/such/file"));

    // only logged
    testrun(write_password(env.wrong, "test\n", 0644));
    ov_peer_login_check_file(env.wrong);
    ov_peer_login_check_file("/no/such/file");
    ov_peer_login_check_file(NULL);

    testrun(!ov_peer_login_create(NULL, "x"));
    testrun(!ov_peer_login_create("", "x"));
    testrun(!ov_peer_login_create("x", NULL));
    testrun(!ov_peer_login_free(NULL));
    ov_peer_login_closed(NULL, 1);

    env_clear(&env);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_path_allowed(void) {

    Env env;
    testrun(env_init(&env));

    char dir_slash[PATH_MAX] = {0};
    snprintf(dir_slash, sizeof(dir_slash), "%s/", env.dir);

    char sub[PATH_MAX] = {0};
    snprintf(sub, sizeof(sub), "%s/sub", env.dir);
    testrun(0 == mkdir(sub, 0700));

    char sub_file[PATH_MAX] = {0};
    snprintf(sub_file, sizeof(sub_file), "%s/pw", sub);
    testrun(write_password(sub_file, "secret\n", 0600));

    char link_file[PATH_MAX] = {0};
    snprintf(link_file, sizeof(link_file), "%s/link_file", env.dir);
    testrun(0 == symlink(env.right, link_file));

    char link_escape[PATH_MAX] = {0};
    snprintf(link_escape, sizeof(link_escape), "%s/link_escape", env.dir);
    testrun(0 == symlink("/etc/passwd", link_escape));

    char link_dir[PATH_MAX] = {0};
    snprintf(link_dir, sizeof(link_dir), "%s/link_dir", env.dir);
    testrun(0 == symlink("/etc", link_dir));

    char link_dir_target[PATH_MAX] = {0};
    snprintf(link_dir_target, sizeof(link_dir_target), "%s/passwd", link_dir);

    char vocs_pw[PATH_MAX] = {0};
    snprintf(vocs_pw, sizeof(vocs_pw), "%s/password_vocs", env.dir);
    testrun(write_password(vocs_pw, "secret\n", 0600));

    char key_file[PATH_MAX] = {0};
    snprintf(key_file, sizeof(key_file), "%s/services.key", env.dir);
    testrun(write_password(key_file, "secret\n", 0600));

    char dotdot[PATH_MAX] = {0};
    snprintf(dotdot, sizeof(dotdot), "%s/sub/../right", env.dir);

    char missing[PATH_MAX] = {0};
    snprintf(missing, sizeof(missing), "%s/missing", env.dir);

    testrun(ov_peer_login_path_allowed(env.right, dir_slash));
    testrun(ov_peer_login_path_allowed(env.right, env.dir));
    testrun(ov_peer_login_path_allowed(sub_file, dir_slash));

    testrun(!ov_peer_login_path_allowed(NULL, dir_slash));
    testrun(!ov_peer_login_path_allowed("", dir_slash));
    testrun(!ov_peer_login_path_allowed(env.right, NULL));
    testrun(!ov_peer_login_path_allowed(env.right, "relative/dir"));
    testrun(!ov_peer_login_path_allowed(dir_slash, dir_slash));
    testrun(!ov_peer_login_path_allowed(sub, dir_slash));
    testrun(!ov_peer_login_path_allowed("/etc/passwd", dir_slash));
    testrun(!ov_peer_login_path_allowed(dotdot, dir_slash));
    testrun(!ov_peer_login_path_allowed(missing, dir_slash));
    testrun(!ov_peer_login_path_allowed(link_file, dir_slash));
    testrun(!ov_peer_login_path_allowed(link_escape, dir_slash));
    testrun(!ov_peer_login_path_allowed(link_dir_target, dir_slash));
    testrun(!ov_peer_login_path_allowed(vocs_pw, dir_slash));
    testrun(!ov_peer_login_path_allowed(key_file, dir_slash));

    // read_password itself refuses symlinks via O_NOFOLLOW
    testrun(NULL == ov_peer_login_message(link_file));

    unlink(key_file);
    unlink(vocs_pw);
    unlink(link_dir);
    unlink(link_escape);
    unlink(link_file);
    unlink(sub_file);
    rmdir(sub);

    env_clear(&env);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_events_in_loop);
    testrun_test(test_callbacks);
    testrun_test(test_login);
    testrun_test(test_login_again);
    testrun_test(test_login_threads);
    testrun_test(test_connect_cc);
    testrun_test(test_password_file);
    testrun_test(test_socket_allowed);
    testrun_test(test_path_allowed);

    return testrun_counter;
}

testrun_run(all_tests);
