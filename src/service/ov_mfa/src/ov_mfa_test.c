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
        @file           ov_mfa_test.c
        @author         Töpfer, Markus

        @date           2026-12-05

        Tests the events of ov_mfa without io: each event returns its
        response. The second factor itself is tested with ov_webauthn.

        ------------------------------------------------------------------------
*/

#define main ov_mfa_main
#include "ov_mfa.c"
#undef main

#include <ov_test/ov_test.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

// (also defined by math.h of macOS)
#undef DOMAIN
#define DOMAIN "localhost"

/*----------------------------------------------------------------------------*/

typedef struct {

    ov_event_loop *loop;
    ov_vocs_db *db;
    mfa_service mfa;

} env;

static bool env_create(env *e, size_t max_challenges) {

    *e = (env){0};

    e->loop = ov_event_loop_default(ov_event_loop_config_default());
    e->db = ov_vocs_db_create((ov_vocs_db_config){0});

    if (!e->loop || !e->db)
        return false;

    if (!ov_vocs_db_create_entity(e->db, OV_VOCS_DB_DOMAIN, DOMAIN,
                                  OV_VOCS_DB_SCOPE_DOMAIN, NULL) ||
        !ov_vocs_db_create_entity(e->db, OV_VOCS_DB_PROJECT, "p@" DOMAIN,
                                  OV_VOCS_DB_SCOPE_DOMAIN, DOMAIN) ||
        !ov_vocs_db_create_entity(e->db, OV_VOCS_DB_USER, "alice",
                                  OV_VOCS_DB_SCOPE_PROJECT, "p@" DOMAIN) ||
        !ov_vocs_db_create_entity(e->db, OV_VOCS_DB_USER, "bob",
                                  OV_VOCS_DB_SCOPE_PROJECT, "p@" DOMAIN) ||
        !ov_vocs_db_set_password(e->db, "alice", "alice-secret") ||
        !ov_vocs_db_set_password(e->db, "bob", "bob-secret"))
        return false;

    e->mfa.loop = e->loop;
    e->mfa.db = e->db;
    e->mfa.auth = ov_webauthn_create((ov_webauthn_config){
        .loop = e->loop, .db = e->db, .max_challenges = max_challenges});
    e->mfa.sessions = ov_value_object();
    e->mfa.throttle = ov_auth_throttle_create(mfa_throttle_config());
    e->mfa.pending = ov_value_object();

    return e->mfa.auth && e->mfa.sessions && e->mfa.throttle &&
           e->mfa.pending;
}

/* Passwords checked in threads, as by the service */
static bool env_threads(env *e) {

    e->mfa.tloop = ov_thread_loop_create(
        e->loop,
        (ov_thread_loop_callbacks){
            .handle_message_in_thread = login_check_in_thread,
            .handle_message_in_loop = login_check_in_loop},
        &e->mfa);

    return e->mfa.tloop &&
           ov_thread_loop_reconfigure(
               e->mfa.tloop,
               (ov_thread_loop_config){.message_queue_capacity =
                                           LOGIN_CHECKS_MAX + 2,
                                       .num_threads = LOGIN_THREADS}) &&
           ov_thread_loop_start_threads(e->mfa.tloop);
}

/* Runs the loop until each check sent to the threads was answered */
static bool run_until_checked(env *e) {

    for (size_t i = 0; (i < 400) && (0 < e->mfa.checks); ++i) {
        e->loop->run(e->loop, 50 * 1000);
    }

    return 0 == e->mfa.checks;
}

static void env_free(env *e) {

    e->mfa.tloop = ov_thread_loop_free(e->mfa.tloop);
    ov_value_free(e->mfa.pending);

    ov_value_free(e->mfa.sessions);
    ov_auth_throttle_free(e->mfa.throttle);
    ov_webauthn_free(e->mfa.auth);
    ov_vocs_db_free(e->db);
    ov_event_loop_free(e->loop);
}

/*----------------------------------------------------------------------------*/

/* bob has an authenticator - enough for has_credentials */
static bool give_authenticator(env *e, const char *user) {

    ov_value *data = ov_value_json_decode(
        "{\"auth\":{\"AAAA\":{\"credential_id\":\"AAAA\",\"sign_count\":0}}}");

    bool ok = ov_vocs_db_set_user_data(e->db, user, data);
    data = ov_value_free(data);
    return ok && ov_webauthn_user_has_credentials(e->mfa.auth, user);
}

/*----------------------------------------------------------------------------*/

static ov_value *request(const char *event, const char *session,
                              const char *user, const char *pass) {

    ov_value *msg = ov_value_api_message_create(event, NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);

    if (session)
        ov_value_object_set(par, "session", ov_value_string(session));
    if (user)
        ov_value_object_set(par, "user", ov_value_string(user));
    if (pass)
        ov_value_object_set(par, "password", ov_value_string(pass));

    return msg;
}

/* Sends the event on socket, returns the error code of the response (0 for
 * success), the session returned copied to session if given */
static uint64_t send_event(env *e, int socket, const char *event,
                           const char *session, const char *user,
                           const char *pass, char *session_out) {

    ov_value *msg = request(event, session, user, pass);
    ov_value *out = event_handle(&e->mfa, socket, DOMAIN, msg);

    uint64_t code = out ? ov_value_api_get_error_code(out) : 999;

    if (session_out) {
        const char *s =
            ov_value_get_string(ov_value_pointer_get(out, "/response/session"));
        ov_string_copy(session_out, s ? s : "", SESSION_TOKEN_MAX);
    }

    msg = ov_value_free(msg);
    out = ov_value_free(out);
    return code;
}

static uint64_t login(env *e, int socket, const char *user, const char *pass,
                      char *session_out) {

    return send_event(e, socket, "login", NULL, user, pass, session_out);
}

/*----------------------------------------------------------------------------*/

static size_t sessions_of(env *e, const char *user) {

    user_sessions u = {.user = user};
    ov_value_object_for_each(e->mfa.sessions, &u, count_user_sessions);
    return u.count;
}

static ov_value *session_entry(env *e, const char *token) {

    char key[SESSION_KEY_MAX] = {0};
    if (!session_token_key(token, key))
        return NULL;

    return ov_value_object_get(e->mfa.sessions, key);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TESTS
 *
 *      ------------------------------------------------------------------------
 */

int test_login_and_sessions(void) {

    env e = {0};
    testrun(env_create(&e, 0));

    char s1[SESSION_TOKEN_MAX] = {0};
    char s2[SESSION_TOKEN_MAX] = {0};

    testrun(MFA_ERROR_PARAMETER == login(&e, 3, NULL, "x", NULL));
    testrun(MFA_ERROR_PARAMETER == login(&e, 3, "", "x", NULL));
    testrun(MFA_ERROR_PASSWORD == login(&e, 3, "alice", "wrong", NULL));
    testrun(MFA_ERROR_PASSWORD == login(&e, 3, "nobody", "wrong", NULL));

    testrun(0 == login(&e, 3, "alice", "alice-secret", s1));
    testrun(0 < strlen(s1));
    testrun(1 == sessions_of(&e, "alice"));

    /* Another login of the connection: the session before is gone */
    testrun(0 == login(&e, 3, "alice", "alice-secret", s2));
    testrun(0 != strcmp(s1, s2));
    testrun(1 == ov_value_object_count(e.mfa.sessions));
    testrun(MFA_ERROR_NOT_AUTHENTICATED ==
            send_event(&e, 3, "register", s1, NULL, NULL, NULL));

    /* Registering: after the password, on its connection only */
    testrun(MFA_ERROR_NOT_AUTHENTICATED ==
            send_event(&e, 4, "register", s2, NULL, NULL, NULL));
    testrun(MFA_ERROR_NOT_AUTHENTICATED ==
            send_event(&e, 3, "register", NULL, NULL, NULL, NULL));
    testrun(0 == send_event(&e, 3, "register", s2, NULL, NULL, NULL));

    /* At most SESSION_MAX_PER_USER of a user, on many connections */
    for (int socket = 10; socket < 20; ++socket) {
        testrun(0 == login(&e, socket, "alice", "alice-secret", NULL));
        testrun(sessions_of(&e, "alice") <= SESSION_MAX_PER_USER);
    }

    testrun(SESSION_MAX_PER_USER == sessions_of(&e, "alice"));
    testrun(0 == login(&e, 5, "bob", "bob-secret", s1));
    testrun(1 == sessions_of(&e, "bob"));

    /* Closed: its session is gone, the next connection with its number
     * cannot use it */
    connection_closed(&e.mfa, 5);
    testrun(0 == sessions_of(&e, "bob"));
    testrun(MFA_ERROR_NOT_AUTHENTICATED ==
            send_event(&e, 5, "register", s1, NULL, NULL, NULL));

    /* Plaintext tokens are not stored in mfa->sessions (keyed by SHA-256) */
    testrun(0 == login(&e, 5, "bob", "bob-secret", s1));
    testrun(NULL == ov_value_object_get(e.mfa.sessions, s1));
    ov_value *entry = session_entry(&e, s1);
    testrun(NULL != entry);
    testrun(NULL == ov_value_object_get(entry, "token"));

    /* Expired sessions are dropped */
    ov_value_object_set(entry, "expires_usecs", ov_value_number(1));
    cleanup(&e.mfa);
    testrun(0 == sessions_of(&e, "bob"));

    env_free(&e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_login_attempts_limited(void) {

    env e = {0};
    testrun(env_create(&e, 0));

    for (size_t i = 2; i < LOGIN_FAILURES_FREE; ++i) {
        testrun(MFA_ERROR_PASSWORD == login(&e, 3, "alice", "wrong", NULL));
    }

    /* The block starts once the password is checked - it takes its time,
     * a short block was over before the next attempt */
    uint64_t start = mfa_now_usecs();
    testrun(MFA_ERROR_PASSWORD == login(&e, 3, "alice", "wrong", NULL));
    uint64_t end = mfa_now_usecs();

    uint64_t failed =
        ov_auth_throttle_user_last_seen(e.mfa.throttle, "alice");
    testrun(failed <= end);
    testrun(failed >= start + (end - start) / 2);

    /* Below the limit: the right password resets the count */
    testrun(0 == login(&e, 3, "alice", "alice-secret", NULL));
    testrun(!ov_auth_throttle_has_user(e.mfa.throttle, "alice"));

    for (size_t i = 0; i < LOGIN_FAILURES_FREE; ++i) {
        testrun(MFA_ERROR_PASSWORD == login(&e, 4, "alice", "wrong", NULL));
    }

    /* Blocked - even the right password, on any connection */
    testrun(MFA_ERROR_TOO_MANY_ATTEMPTS ==
            login(&e, 5, "alice", "alice-secret", NULL));

    // unknown names the same: nothing tells which exist
    for (size_t i = 0; i < LOGIN_FAILURES_FREE; ++i) {
        testrun(MFA_ERROR_PASSWORD == login(&e, 6, "nobody", "wrong", NULL));
    }
    testrun(MFA_ERROR_TOO_MANY_ATTEMPTS ==
            login(&e, 7, "nobody", "wrong", NULL));

    // others are not blocked
    testrun(0 == login(&e, 5, "bob", "bob-secret", NULL));

    /* The block doubles with each failure, up to 5 min */
    ov_auth_throttle_config cfg = mfa_throttle_config();
    testrun(0 == ov_auth_throttle_delay_usec(&cfg, LOGIN_FAILURES_FREE - 1));
    testrun(LOGIN_BLOCK_FIRST_USECS ==
            ov_auth_throttle_delay_usec(&cfg, LOGIN_FAILURES_FREE));
    testrun(2 * LOGIN_BLOCK_FIRST_USECS ==
            ov_auth_throttle_delay_usec(&cfg, LOGIN_FAILURES_FREE + 1));
    testrun(LOGIN_BLOCK_MAX_USECS ==
            ov_auth_throttle_delay_usec(&cfg, LOGIN_FAILURES_FREE + 30));
    testrun(LOGIN_BLOCK_MAX_USECS ==
            ov_auth_throttle_delay_usec(&cfg, UINT32_MAX));

    /* After the block window elapses, alice is no longer blocked */
    uint64_t alice_last =
        ov_auth_throttle_user_last_seen(e.mfa.throttle, "alice");
    testrun(ov_auth_throttle_is_blocked_at(e.mfa.throttle, 5, NULL, "alice",
                                           alice_last));
    testrun(!ov_auth_throttle_is_blocked_at(
        e.mfa.throttle, 5, NULL, "alice",
        alice_last + LOGIN_BLOCK_FIRST_USECS + 1));
    record_success(&e.mfa, 5, "alice", true);
    testrun(0 == login(&e, 5, "alice", "alice-secret", NULL));
    testrun(!ov_auth_throttle_has_user(e.mfa.throttle, "alice"));

    /* A connection trying many names is refused, until closed */
    char name[32] = {0};
    for (size_t i = 0; i < CONNECTION_FAILURES_MAX; ++i) {
        snprintf(name, sizeof(name), "user%zu", i);
        testrun(MFA_ERROR_PASSWORD == login(&e, 8, name, "wrong", NULL));
    }

    testrun(MFA_ERROR_TOO_MANY_ATTEMPTS ==
            login(&e, 8, "bob", "bob-secret", NULL));
    testrun(0 == login(&e, 9, "bob", "bob-secret", NULL));

    connection_closed(&e.mfa, 8);
    testrun(0 == login(&e, 8, "bob", "bob-secret", NULL));

    env_free(&e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A connection over TCP, which has a peer IP. @returns the socket of the
 * service, -1 on error */
static int connection_open(int *client) {

    struct sockaddr_in sa = {.sin_family = AF_INET};
    socklen_t len = sizeof(sa);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int server = -1;
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    *client = socket(AF_INET, SOCK_STREAM, 0);

    if ((-1 != listener) && (-1 != *client) &&
        (0 == bind(listener, (struct sockaddr *)&sa, sizeof(sa))) &&
        (0 == listen(listener, 1)) &&
        (0 == getsockname(listener, (struct sockaddr *)&sa, &len)) &&
        (0 == connect(*client, (struct sockaddr *)&sa, sizeof(sa))))
        server = accept(listener, NULL, NULL);

    if (-1 != listener)
        close(listener);
    return server;
}

/* Others keep a name in backoff: its user logs in nevertheless, with both
 * factors, from a peer without failures */
int test_login_while_name_in_backoff(void) {

    env e = {0};
    testrun(env_create(&e, 0));
    testrun(give_authenticator(&e, "bob"));

    int client = -1;
    int conn = connection_open(&client);
    testrun(-1 != conn);

    const char *names[] = {"alice", "bob", "nobody"};

    for (size_t n = 0; n < 3; ++n) {
        for (size_t i = 0; i < LOGIN_FAILURES_FREE + 10; ++i)
            record_failure_of(&e.mfa, -1, names[n], "203.0.113.7",
                              mfa_now_usecs());
    }

    testrun(0 == login(&e, conn, "alice", "alice-secret", NULL));

    // others did not get the free failures back, and the check was the one
    testrun(ov_auth_throttle_is_blocked(e.mfa.throttle, -1, NULL, "alice"));
    testrun(MFA_ERROR_TOO_MANY_ATTEMPTS ==
            login(&e, conn, "alice", "alice-secret", NULL));

    /* The second factor is checked, and not refused as the name is (the
     * one sent is wrong) */
    char s[SESSION_TOKEN_MAX] = {0};
    testrun(0 == login(&e, conn, "bob", "bob-secret", s));
    testrun(ov_auth_throttle_is_blocked(e.mfa.throttle, -1, NULL, "bob"));
    testrun(MFA_ERROR_SECOND_FACTOR ==
            send_event(&e, conn, "mfa_login", s, NULL, NULL, NULL));

    // this peer failed now: refused, whether the name exists or not
    testrun(MFA_ERROR_TOO_MANY_ATTEMPTS ==
            login(&e, conn, "nobody", "wrong", NULL));

    close(client);
    close(conn);
    env_free(&e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_failures_bounded(void) {

    env e = {0};
    testrun(env_create(&e, 0));

    const uint64_t second = 1000 * 1000;
    uint64_t now = mfa_now_usecs();
    char name[32] = {0};

    for (size_t i = 0; i < LOGIN_FAILURES_MAX + 10; ++i) {
        snprintf(name, sizeof(name), "user%zu", i);
        record_failure(&e.mfa, 3, name, now + second + i);
    }

    testrun(LOGIN_FAILURES_MAX == ov_auth_throttle_user_count(e.mfa.throttle));

    // the oldest went
    testrun(!ov_auth_throttle_has_user(e.mfa.throttle, "user0"));
    testrun(ov_auth_throttle_has_user(e.mfa.throttle, "user10"));

    /* Forgotten after an hour without failures (the table was full: the
     * oldest, user10, went). The time is the one since the start of the host,
     * which may be less than an hour: the cleanup is the one an hour later. */
    record_failure(&e.mfa, 3, "old", now);
    testrun(ov_auth_throttle_has_user(e.mfa.throttle, "old"));
    testrun(!ov_auth_throttle_has_user(e.mfa.throttle, "user10"));
    cleanup(&e.mfa);
    testrun(ov_auth_throttle_has_user(e.mfa.throttle, "old"));
    ov_auth_throttle_cleanup_at(e.mfa.throttle,
                                now + LOGIN_FAILURES_FORGET_USECS + 1);
    testrun(!ov_auth_throttle_has_user(e.mfa.throttle, "old"));
    testrun(LOGIN_FAILURES_MAX - 1 ==
            ov_auth_throttle_user_count(e.mfa.throttle));

    env_free(&e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_second_factor(void) {

    env e = {0};
    testrun(env_create(&e, 0));
    testrun(give_authenticator(&e, "bob"));

    char s[SESSION_TOKEN_MAX] = {0};

    /* With an authenticator the password is not enough to add another -
     * neither the challenge nor its answer */
    testrun(0 == login(&e, 3, "bob", "bob-secret", s));
    testrun(MFA_ERROR_NOT_AUTHENTICATED ==
            send_event(&e, 3, "register", s, NULL, NULL, NULL));
    testrun(MFA_ERROR_NOT_AUTHENTICATED ==
            send_event(&e, 3, "mfa_register", s, NULL, NULL, NULL));

    /* A wrong second factor ends the session, counts as a failure */
    testrun(MFA_ERROR_NOT_AUTHENTICATED ==
            send_event(&e, 4, "mfa_login", s, NULL, NULL, NULL));
    testrun(MFA_ERROR_SECOND_FACTOR ==
            send_event(&e, 3, "mfa_login", s, NULL, NULL, NULL));
    testrun(0 == sessions_of(&e, "bob"));
    testrun(ov_auth_throttle_has_user(e.mfa.throttle, "bob"));
    testrun(MFA_ERROR_NOT_AUTHENTICATED ==
            send_event(&e, 3, "mfa_login", s, NULL, NULL, NULL));

    testrun(0 == login(&e, 5, "bob", "bob-secret", s));
    testrun(1 == sessions_of(&e, "bob"));
    /* Repeating password login must NOT clear bob's MFA failure count */
    testrun(ov_auth_throttle_has_user(e.mfa.throttle, "bob"));

    /* Password must NEVER be echoed in login success or error responses */
    ov_value *req = request("login", NULL, "bob", "bob-secret");
    ov_value *resp = event_handle(&e.mfa, 5, "localhost", req);
    testrun(NULL != resp);
    testrun(NULL == ov_value_pointer_get(resp, "/request/parameter/password"));
    req = ov_value_free(req);
    resp = ov_value_free(resp);

    req = request("login", NULL, "bob", "wrong");
    resp = event_handle(&e.mfa, 5, "localhost", req);
    testrun(NULL != resp);
    testrun(NULL == ov_value_pointer_get(resp, "/request/parameter/password"));
    req = ov_value_free(req);
    resp = ov_value_free(resp);

    /* Refresh session s after the test login above */
    testrun(0 == login(&e, 5, "bob", "bob-secret", s));

    /* After both factors another may be registered */
    ov_value_object_set(session_entry(&e, s), "state",
                        ov_value_number(SESSION_AUTHENTICATED));
    testrun(MFA_ERROR_NOT_AUTHENTICATED ==
            send_event(&e, 5, "mfa_login", s, NULL, NULL, NULL));
    testrun(MFA_ERROR_REGISTRATION ==
            send_event(&e, 5, "mfa_register", s, NULL, NULL, NULL));

    env_free(&e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_challenge_failed(void) {

    env e = {0};

    // one challenge open at most
    testrun(env_create(&e, 1));
    testrun(give_authenticator(&e, "bob"));

    /* Without a challenge the session was kept, of no use */
    testrun(0 == login(&e, 5, "bob", "bob-secret", NULL));
    testrun(MFA_ERROR_CHALLENGE == login(&e, 6, "bob", "bob-secret", NULL));
    testrun(1 == sessions_of(&e, "bob"));

    env_free(&e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_unknown_event(void) {

    env e = {0};
    testrun(env_create(&e, 0));

    testrun(MFA_ERROR_UNKNOWN_EVENT ==
            send_event(&e, 3, "logout", NULL, NULL, NULL, NULL));

    // no domain of the connection
    ov_value *msg = request("login", NULL, "alice", "alice-secret");
    ov_value *out = event_handle(&e.mfa, 3, NULL, msg);
    testrun(MFA_ERROR_PARAMETER == ov_value_api_get_error_code(out));
    msg = ov_value_free(msg);
    out = ov_value_free(out);

    // closing an unknown connection
    connection_closed(&e.mfa, 77);
    connection_closed(NULL, 77);

    env_free(&e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Sends a login, true if it is answered later, by the threads */
static bool login_queued(env *e, int socket, const char *user,
                         const char *pass) {

    ov_value *msg = request("login", NULL, user, pass);
    ov_value *out = event_handle(&e->mfa, socket, DOMAIN, msg);
    bool queued = !out;

    msg = ov_value_free(msg);
    out = ov_value_free(out);
    return queued;
}

int test_login_off_the_loop(void) {

    env e = {0};
    testrun(env_create(&e, 0));
    testrun(env_threads(&e));

    /* Not checked in the loop: answered later, counted then */
    testrun(login_queued(&e, 3, "alice", "wrong"));
    testrun(1 == e.mfa.checks);

    // one check of a connection at a time
    testrun(MFA_ERROR_TOO_MANY_ATTEMPTS ==
            login(&e, 3, "alice", "alice-secret", NULL));
    testrun(1 == e.mfa.checks);

    testrun(run_until_checked(&e));
    testrun(0 == ov_value_object_count(e.mfa.pending));
    testrun(ov_auth_throttle_has_user(e.mfa.throttle, "alice"));

    /* The right password: a session once checked */
    testrun(login_queued(&e, 3, "alice", "alice-secret"));
    testrun(0 == sessions_of(&e, "alice"));
    testrun(run_until_checked(&e));
    testrun(1 == sessions_of(&e, "alice"));
    testrun(!ov_auth_throttle_has_user(e.mfa.throttle, "alice"));

    /* Closed while checked: the answer is dropped, even for the next
     * connection with its number */
    testrun(login_queued(&e, 4, "bob", "bob-secret"));
    connection_closed(&e.mfa, 4);
    testrun(login_queued(&e, 4, "bob", "wrong"));
    testrun(2 == e.mfa.checks);
    testrun(run_until_checked(&e));
    testrun(0 == sessions_of(&e, "bob"));
    testrun(ov_auth_throttle_has_user(e.mfa.throttle, "bob"));

    /* A failure counts for the user even if the connection was closed -
     * closing it did not save the attempt */
    testrun(login_queued(&e, 5, "nobody", "wrong"));
    connection_closed(&e.mfa, 5);
    testrun(run_until_checked(&e));
    testrun(ov_auth_throttle_has_user(e.mfa.throttle, "nobody"));
    testrun(0 == ov_value_object_count(e.mfa.pending));

    /* Bounded: no more checks at once than LOGIN_CHECKS_MAX */
    e.mfa.checks = LOGIN_CHECKS_MAX;
    testrun(MFA_ERROR_TOO_MANY_ATTEMPTS ==
            login(&e, 6, "bob", "bob-secret", NULL));
    testrun(0 == ov_value_object_count(e.mfa.pending));
    e.mfa.checks = 0;

    env_free(&e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_login_check_secrets(void) {

    env e = {0};
    testrun(env_create(&e, 0));

    ov_value *msg = request("login", NULL, "alice", "alice-secret");
    login_check *check =
        login_check_create(7, msg, "alice", "alice-secret", DOMAIN);
    testrun(check);

    // the request kept for the response has no password
    testrun(!ov_value_pointer_get(check->public.json_message,
                                  "/parameter/password"));
    testrun(0 == strcmp("alice-secret", check->password));

    /* Wiped once checked */
    login_check_password(e.db, check);
    testrun(check->valid);
    testrun(!check->password);

    testrun(!login_check_free(&check->public));
    msg = ov_value_free(msg);

    /* Sanitize-failure fallback must fail closed and never echo raw msg */
    testrun(NULL == success_response(NULL));
    ov_value *err = error_response(NULL, MFA_ERROR_PROCESSING, "failed");
    testrun(err);
    testrun(MFA_ERROR_PROCESSING ==
            (mfa_error)ov_value_api_get_error_code(err));
    testrun(!ov_value_object_get(err, "parameter"));
    err = ov_value_free(err);

    /* Normal error_response must strip /parameter/password */
    ov_value *login_req = request("login", NULL, "alice", "alice-secret");
    err = error_response(login_req, MFA_ERROR_PASSWORD, "wrong");
    testrun(err);
    testrun(!ov_value_pointer_get(err, "/request/parameter/password"));
    testrun(!ov_value_pointer_get(err, "/parameter/password"));
    err = ov_value_free(err);
    login_req = ov_value_free(login_req);

    env_free(&e);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_mfa", test_login_and_sessions, test_login_attempts_limited,
            test_login_while_name_in_backoff, test_failures_bounded,
            test_second_factor, test_challenge_failed,
            test_unknown_event, test_login_off_the_loop,
            test_login_check_secrets);
