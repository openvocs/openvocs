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
        @file           ov_app_login_test.c
        @author         Markus Töpfer

        @date           2026-11-06

        Unit tests for ov_app_login.c.

        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>

#include "../include/ov_event_session.h"
#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

/* The sessions cannot be deleted, if set */
static bool g_sessions_stay = false;

static bool delete_user_sessions(ov_event_session *self, const char *user,
                                 size_t *deleted) {

    if (!g_sessions_stay)
        return ov_event_session_delete_user_checked(self, user, deleted);

    if (deleted) *deleted = 0;
    return false;
}

#define ov_event_session_delete_user_checked delete_user_sessions
#include "ov_app_login.c"
#undef ov_event_session_delete_user_checked
#include "ov_app_test_helper.h"

int test_auth_state(void){

    ov_event_loop *loop = ov_event_loop_default(
        ov_event_loop_config_default());
    testrun(loop);

    ov_app app = {0};
    stub_app_init(&app);
    app.logins = ov_app_i_create_value_socket_dict();
    testrun(app.logins);

    int s1 = 11;
    int s2 = 12;

    /* no password login -> no user */
    testrun(NULL == ov_app_i_auth_password_user(&app, s1));
    testrun(!ov_app_i_auth_mfa_passed(&app, s1));

    set_password_user(&app, s1, "alice");
    char *user = ov_app_i_auth_password_user(&app, s1);
    testrun(user && 0 == strcmp(user, "alice"));
    user = ov_data_pointer_free(user);
    testrun(NULL == ov_app_i_auth_password_user(&app, s2));

    /* clearing drops the full state */
    ov_value *data = ov_app_i_login_get(&app, s1);
    ov_value_object_set(data, AUTH_KEY_MFA, ov_value_true());
    ov_app_i_login_set(&app, s1, &data);
    testrun(ov_app_i_auth_mfa_passed(&app, s1));
    auth_reset_socket(&app, s1);
    testrun(NULL == ov_app_i_auth_password_user(&app, s1));
    testrun(!ov_app_i_auth_mfa_passed(&app, s1));

    app.logins = ov_dict_free(app.logins);
    stub_app_clear(&app);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


static void password_result(ov_app *app, int socket, const char *uuid,
                            const char *user, ov_ldap_auth_result result) {

    ov_value *msg = login_msg(uuid, user);
    set_async(app, uuid, socket, msg);
    ov_value_free(msg);
    cb_event_auth_password_cb(app, uuid, result);
}

/*----------------------------------------------------------------------------*/


int test_login_flow(void){

    ov_event_loop *loop = ov_event_loop_default(
        ov_event_loop_config_default());
    testrun(loop);

    ov_app app = {0};
    stub_app_init(&app);
    app.config.limits.response_usec = 5000000;
    app.config.mfa = true;
    app.logins = ov_app_i_create_value_socket_dict();
    app.async = ov_app_i_async_store_create(loop, 500000);

    ov_event_session_config sc = {.loop = loop};
    snprintf(sc.path, sizeof(sc.path), "%s/sessions", OV_TEST_RESOURCE_DIR);
    app.sessions = ov_event_session_create(sc);

    testrun(app.logins && app.async && app.sessions);

    int s1 = 21;
    int s2 = 22;
    char *user = NULL;

    /* --- without password login nothing MFA related is possible ------- */

    ov_value *msg = user_msg("login_request_mfa_challenge", "alice");
    ov_app_i_cb_event_login_request_mfa_challenge(&app, "x", s1, msg);
    testrun(!has_challenge(&app, s1));
    msg = ov_value_free(msg);

    testrun(NULL == ov_app_i_auth_user_may_register(&app, s1, NULL));
    testrun(!ov_app_is_authenticated(&app, s1));

    /* --- rejected password leaves no state ----------------------------- */

    password_result(&app, s1, "uuid-1", "alice", OV_LDAP_AUTH_REJECTED);
    testrun(NULL == ov_app_i_auth_password_user(&app, s1));
    testrun(!ov_app_is_authenticated(&app, s1));

    /* --- granted password: user bound, MFA still required ------------- */

    password_result(&app, s1, "uuid-2", "alice", OV_LDAP_AUTH_GRANTED);
    user = ov_app_i_auth_password_user(&app, s1);
    testrun(user && 0 == strcmp(user, "alice"));
    user = ov_data_pointer_free(user);
    testrun(!ov_app_i_auth_mfa_passed(&app, s1));
    testrun(!ov_app_is_authenticated(&app, s1));

    /* password state is per socket */
    testrun(NULL == ov_app_i_auth_password_user(&app, s2));

    /* registration only for the password user of the socket, and the first
     * one allowed by an admin only: none without a DB (see
     * ov_app_mfa_test.c, test_auth_user_may_register) */
    msg = user_msg("x", "bob");
    testrun(NULL == ov_app_i_auth_user_may_register(&app, s1, msg));
    msg = ov_value_free(msg);
    msg = user_msg("x", "alice");
    testrun(NULL == ov_app_i_auth_user_may_register(&app, s1, msg));
    msg = ov_value_free(msg);

    /* MFA login challenge for another user is refused */
    msg = user_msg("login_request_mfa_login", "bob");
    ov_app_i_cb_event_login_request_mfa_login(&app, "x", s1, msg);
    testrun(!has_challenge(&app, s1));
    msg = ov_value_free(msg);

    /* --- failing MFA does not authenticate, challenge is consumed ----- */

    ov_value *c = challenge_json("challengeA");
    testrun(ov_app_i_auth_store_challenge(&app, s1, c, MFA_TYPE_GET));
    ov_value *params = mfa_params(MFA_TYPE_GET, "challengeA");
    msg = ov_value_api_message_create("login_perform_mfa_login", "u-2", 0);
    ov_value *p = NULL;
    ov_value_copy((void **)&p, params);
    ov_value_object_set(msg, "parameter", p);

    ov_app_i_cb_event_login_perform_mfa_login(&app, "x", s1, msg);
    testrun(!ov_app_i_auth_mfa_passed(&app, s1));
    testrun(!has_challenge(&app, s1));
    testrun(!ov_app_is_authenticated(&app, s1));

    /* MFA on a socket without password login is refused */
    testrun(ov_app_i_auth_store_challenge(&app, s2, c, MFA_TYPE_GET));
    ov_app_i_cb_event_login_perform_mfa_login(&app, "x", s2, msg);
    testrun(!ov_app_i_auth_mfa_passed(&app, s2));

    msg = ov_value_free(msg);
    params = ov_value_free(params);
    c = ov_value_free(c);

    /* --- fully authenticated, then new password login resets MFA ------ */

    ov_value *data = ov_app_i_login_get(&app, s1);
    ov_value_object_set(data, AUTH_KEY_MFA, ov_value_true());
    ov_app_i_login_set(&app, s1, &data);
    testrun(ov_app_is_authenticated(&app, s1));

    password_result(&app, s1, "uuid-3", "bob", OV_LDAP_AUTH_GRANTED);
    user = ov_app_i_auth_password_user(&app, s1);
    testrun(user && 0 == strcmp(user, "bob"));
    user = ov_data_pointer_free(user);
    testrun(!ov_app_i_auth_mfa_passed(&app, s1));
    testrun(!ov_app_is_authenticated(&app, s1));

    /* and a rejected login drops everything */
    data = ov_app_i_login_get(&app, s1);
    ov_value_object_set(data, AUTH_KEY_MFA, ov_value_true());
    ov_app_i_login_set(&app, s1, &data);
    password_result(&app, s1, "uuid-4", "bob", OV_LDAP_AUTH_REJECTED);
    testrun(NULL == ov_app_i_auth_password_user(&app, s1));
    testrun(!ov_app_is_authenticated(&app, s1));

    app.sessions = ov_event_session_free(app.sessions);
    app.async = ov_app_i_async_store_free(app.async);
    app.logins = ov_dict_free(app.logins);
    stub_app_clear(&app);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_is_authenticated(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.mfa = true;

    testrun(!ov_app_is_authenticated(NULL, 1));
    testrun(!ov_app_is_authenticated(f.app, 1));

    set_flags(f.app, 1, true, false, NULL);
    testrun(!ov_app_is_authenticated(f.app, 1));

    set_flags(f.app, 1, false, true, NULL);
    testrun(!ov_app_is_authenticated(f.app, 1));

    set_flags(f.app, 1, true, true, NULL);
    testrun(ov_app_is_authenticated(f.app, 1));
    testrun(!ov_app_is_authenticated(f.app, 2));

    /* only JSON true counts */
    ov_value *data = ov_app_i_login_get(f.app, 3);
    ov_value_object_set(data, AUTH_KEY_PASSWORD, ov_value_string("true"));
    ov_value_object_set(data, AUTH_KEY_MFA, ov_value_int(1));
    testrun(ov_app_i_login_set(f.app, 3, &data));
    testrun(!ov_app_is_authenticated(f.app, 3));

    /* session based relogin only is not enough */
    data = ov_app_i_login_get(f.app, 4);
    ov_value_object_set(data, AUTH_KEY_SESSION, ov_value_true());
    testrun(ov_app_i_login_set(f.app, 4, &data));
    testrun(!ov_app_is_authenticated(f.app, 4));

    /* without MFA it is, as is the password */
    f.app->config.mfa = false;
    testrun(ov_app_is_authenticated(f.app, 4));
    set_flags(f.app, 5, true, false, NULL);
    testrun(ov_app_is_authenticated(f.app, 5));
    set_flags(f.app, 5, false, true, NULL);
    testrun(!ov_app_is_authenticated(f.app, 5));
    testrun(!ov_app_is_authenticated(f.app, 6));
    f.app->config.mfa = true;

    /* the data of the socket is not the login */
    testrun(ov_app_drop_socket_data(f.app, 1));
    testrun(ov_app_is_authenticated(f.app, 1));
    testrun(!ov_app_is_authenticated(f.app, 7));
    data = ov_value_object();
    ov_value_object_set(data, AUTH_KEY_PASSWORD, ov_value_true());
    ov_value_object_set(data, AUTH_KEY_MFA, ov_value_true());
    testrun(ov_app_set_socket_data(f.app, 7, &data));
    testrun(!ov_app_is_authenticated(f.app, 7));

    /* user and logout */
    testrun(NULL == ov_app_get_user(NULL, 1));
    testrun(NULL == ov_app_get_user(f.app, 8));
    set_password_user(f.app, 8, "alice");
    testrun(NULL == ov_app_get_user(f.app, 8));
    f.app->config.mfa = false;
    char *user = ov_app_get_user(f.app, 8);
    testrun(user && (0 == strcmp(user, "alice")));
    user = ov_data_pointer_free(user);
    f.app->config.mfa = true;

    testrun(!ov_app_logout(NULL, 1));
    testrun(ov_app_logout(f.app, 1));
    testrun(!ov_app_is_authenticated(f.app, 1));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_disconnect_drops_login(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    set_flags(f.app, f.conn, true, true, NULL);
    testrun(ov_app_is_authenticated(f.app, f.conn));

    // incomplete input, must not be the begin of the next connections input
    testrun(client_send(&f, "{\"event\":"));
    for (size_t i = 0; i < 5; ++i) ov_event_loop_run(f.loop, 10000);

    close(f.client);
    f.client = -1;
    testrun(run_until_closed(&f));
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(0 == ov_app_i_connection_id(f.app, f.conn));

    // next connection, gets the same socket
    int former = f.conn;
    f.client = ov_socket_create(f.listener_config.socket, true, NULL);
    testrun(-1 != f.client);
    testrun(ov_socket_ensure_nonblocking(f.client));
    testrun(client_send(&f, "{\"event\":\"hello\",\"uuid\":\"d-1\"}"));
    testrun(wait_calls(&f, 1));
    testrun(former == f.cap.socket);
    testrun(!ov_app_is_authenticated(f.app, former));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_result_of_closed_connection(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    testrun(0 != ov_app_i_connection_id(f.app, f.conn));

    uint64_t old = ov_app_i_connection_id(f.app, f.conn);

    ov_value *msg = login_params_msg("o-1", "alice", "secret");
    testrun(set_async(f.app, "o-1", f.conn, msg));

    /* password is not kept */
    AppAsyncData data = ov_app_i_async_unset(f.app->async, "o-1");
    testrun(data.value);
    testrun(NULL == ov_value_pointer_get(data.value, "/parameter/password"));
    testrun(ov_value_pointer_get(data.value, "/parameter/user"));
    ov_app_i_async_data_clear(&data);
    testrun(set_async(f.app, "o-1", f.conn, msg));

    // the client is gone, the socket is used by somebody else
    close(f.client);
    testrun(run_until_closed(&f));
    f.client = ov_socket_create(f.listener_config.socket, true, NULL);
    testrun(ov_socket_ensure_nonblocking(f.client));
    testrun(client_send(&f, "{\"event\":\"hello\",\"uuid\":\"o-2\"}"));
    testrun(wait_calls(&f, 1));
    testrun(f.conn == f.cap.socket);
    testrun(old != ov_app_i_connection_id(f.app, f.conn));

    cb_event_auth_password_cb(f.app, "o-1", OV_LDAP_AUTH_GRANTED);
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(client_recv_nothing(&f));

    // some timeout is not answered to the other connection either
    ov_value_object_set(msg, ASYNC_KEY_CONNECTION, ov_value_int(old));
    async_timedout(f.app, (AppAsyncData){.socket = f.conn, .value = msg});
    testrun(client_recv_nothing(&f));

    // queued input of the former connection is ignored
    ov_app_i_context = (Context){.app = f.app, .socket = f.conn, .connection = old};
    f.app->has_loop_thread = false; // as some worker
    ov_value *late = event_msg("hello", "o-3");
    testrun(!ov_app_push(f.app, f.conn, late));
    late = ov_value_free(late);
    f.app->has_loop_thread = true;
    ov_app_i_context = (Context){0};
    testrun(1 == capture_calls(&f.cap));

    // as is output
    AppMessage *amsg = ov_app_i_message_create(APP_MSG_SEND, f.conn, old);
    amsg->value = event_msg("hello", "o-4");
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    amsg = ov_app_i_message_create(APP_MSG_CLOSE, f.conn, old);
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    testrun(client_recv_nothing(&f));

    // and data is neither read nor stored on behalf of it
    set_flags(f.app, f.conn, true, true, NULL);
    ov_app_i_context = (Context){.app = f.app, .socket = f.conn, .connection = old};
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    ov_value *val = ov_value_object();
    testrun(!ov_app_set_socket_data(f.app, f.conn, &val));
    ov_app_i_context = (Context){0};
    testrun(ov_app_is_authenticated(f.app, f.conn));
    val = ov_value_free(val);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_async_timeout_answered(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.limits.response_usec = 100000;
    f.app->config.limits.login_usec = 100000;

    ov_value *msg = login_params_msg("t-1", "alice", "secret");
    testrun(set_async(f.app, "internal", f.conn, msg));
    msg = ov_value_free(msg);

    ov_value *in = NULL;
    for (size_t i = 0; !in && (i < 10); ++i) in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_TIMEOUT));
    testrun(0 == strcmp("t-1", ov_value_api_get_uuid(in)));

    char *str = ov_value_json_encode(in);
    testrun(NULL == strstr(str, "secret"));
    testrun(NULL == strstr(str, ASYNC_KEY_CONNECTION));
    free(str);
    in = ov_value_free(in);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_expired_login_answered(void) {

    /* A login the thread takes after its deadline is not checked any more,
     * still it is answered and ends: before, the thread dropped the
     * request, nobody answered, and the connection stayed "login pending"
     * - refusing each later login. */

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.limits.response_usec = 100000;
    f.app->config.limits.login_usec = 100000;

    Connection *conn =
        ov_dict_get(f.app->connections.dict, (void *)(intptr_t)f.conn);
    testrun(conn);

    testrun(NULL == login_begin_user(f.app, f.conn, "alice"));
    testrun(conn->login.pending);

    ov_value *msg = login_params_msg("e-1", "alice", "secret");
    testrun(set_async(f.app, "e-1", f.conn, msg));
    msg = ov_value_free(msg);

    AppMessage *amsg = ov_app_i_message_create(
        APP_MSG_LOGIN, f.conn, ov_app_i_connection_id(f.app, f.conn));
    testrun(amsg);
    amsg->id = ov_string_dup("e-1");
    amsg->user = ov_string_dup("alice");
    amsg->password = ov_string_dup("secret");
    amsg->deadline_usec = ov_time_get_current_time_usecs() - 1;

    atomic_fetch_add(&f.app->login.queued, 1);
    testrun(ov_app_i_handle_in_login_thread(f.app->login.tloop, &amsg->public));
    testrun(0 == atomic_load(&f.app->login.queued));

    ov_value *in = NULL;
    for (size_t i = 0; !in && (i < 10); ++i) in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_TIMEOUT));
    testrun(0 == strcmp("e-1", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);

    testrun(!conn->login.pending);
    testrun(NULL == login_begin_user(f.app, f.conn, "alice"));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Begins a password check of user on the connection, and waits until it
 * is answered with a timeout */
static bool slow_check_timed_out(fixture *f, const char *id,
                                 const char *user) {

    if (NULL != login_begin_user(f->app, f->conn, user)) return false;

    ov_value *msg = login_params_msg(id, user, "wrong");
    bool ok = set_async(f->app, id, f->conn, msg);
    msg = ov_value_free(msg);
    if (!ok) return false;

    ov_value *in = NULL;
    for (size_t i = 0; !in && (i < 10); ++i) in = client_recv(f);
    ok = is_error(in, OV_ERROR_TIMEOUT);
    in = ov_value_free(in);
    return ok;
}

/*----------------------------------------------------------------------------*/

int test_late_result_of_timed_out_check(void) {

    /* A check slower than login_usec (LDAP, DB) is answered with a
     * timeout, but still runs: it stays begun at the throttle, and its
     * wrong password is a failure when the result comes. */

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.limits.response_usec = 100000;
    f.app->config.limits.login_usec = 100000;

    Connection *conn =
        ov_dict_get(f.app->connections.dict, (void *)(intptr_t)f.conn);
    testrun(conn);

    testrun(slow_check_timed_out(&f, "late-0", "mallory"));
    testrun(!conn->login.pending);

    // still in work at the throttle
    testrun(1 == f.app->login.late_count);
    testrun(ov_auth_throttle_has_user(f.app->throttle, "mallory"));

    // some result which is no failure ends it
    cb_auth_result(f.app, "late-0", OV_LDAP_AUTH_ERROR);
    testrun(0 == f.app->login.late_count);
    testrun(!ov_auth_throttle_has_user(f.app->throttle, "mallory"));

    // ends once only
    testrun(!ov_app_i_login_late_end(f.app, "late-0", OV_LDAP_AUTH_REJECTED));
    testrun(!ov_auth_throttle_has_user(f.app->throttle, "mallory"));

    // wrong passwords are counted, by both callbacks
    char id[32] = {0};
    for (size_t i = 1; i <= LOGIN_FREE_FAILURES; ++i) {

        testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, NULL,
                                             "mallory"));
        snprintf(id, sizeof(id), "late-%zu", i);
        testrun(slow_check_timed_out(&f, id, "mallory"));

        if (1 == i % 2) {
            cb_auth_result(f.app, id, OV_LDAP_AUTH_REJECTED);
        } else {
            cb_event_auth_password_cb(f.app, id, OV_LDAP_AUTH_REJECTED);
        }
        testrun(0 == f.app->login.late_count);
    }

    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, NULL, "mallory"));
    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, "127.0.0.1",
                                        NULL));

    /* A check taken by the thread after its time out: not run, it ends */
    testrun(lock(&f.app->connections.lock));
    late_add(f.app, "late-x", "bob", "192.0.2.1");
    unlock(&f.app->connections.lock);
    testrun(1 == f.app->login.late_count);
    ov_app_i_login_expired(f.app, "late-x");
    testrun(0 == f.app->login.late_count);

    /* bounded: the oldest one ends */
    testrun(lock(&f.app->connections.lock));
    for (size_t i = 0; i < LOGIN_LATE_MAX + 5; ++i) {
        snprintf(id, sizeof(id), "full-%zu", i);
        late_add(f.app, id, "carol", NULL);
    }
    unlock(&f.app->connections.lock);
    testrun(LOGIN_LATE_MAX == f.app->login.late_count);
    testrun(!ov_app_i_login_late_end(f.app, "full-0", OV_LDAP_AUTH_ERROR));
    testrun(ov_app_i_login_late_end(f.app, "full-5", OV_LDAP_AUTH_ERROR));
    testrun(LOGIN_LATE_MAX - 1 == f.app->login.late_count);

    // freed with the app
    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_enable_login(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    testrun(!ov_app_enable_login(NULL));

    testrun(ov_app_enable_login(f.app));
    testrun(8 == ov_dict_count(f.app->events.dict));

    const char *events[] = {"login",
                            "login_update",
                            OV_VALUE_API_UPDATE_LOGIN,
                            "login_request_mfa_challenge",
                            "login_register_mfa_credential",
                            "login_request_mfa_login",
                            "login_perform_mfa_login"};

    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); ++i) {
        ListenerEvent *ev = ov_dict_get(f.app->events.dict, events[i]);
        testrun(ev);
        testrun(ev->userdata == f.app);
        testrun(ev->callback);
    }

    /* may be called again */
    testrun(ov_app_enable_login(f.app));
    testrun(8 == ov_dict_count(f.app->events.dict));

    /* login over the wire, handled in the worker thread */
    testrun(client_send(&f, "{\"event\":\"login\",\"uuid\":\"w-1\","
                            "\"client\":\"c\",\"parameter\":{}}"));
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PARAMETER_ERROR));
    testrun(0 == strcmp("w-1", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_set_async(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    ov_value *msg = event_msg("x", "a-1");

    testrun(!set_async(NULL, "a-1", 1, msg));
    testrun(!set_async(f.app, NULL, 1, msg));
    testrun(!set_async(f.app, "a-1", 1, NULL));

    testrun(set_async(f.app, "a-1", 7, msg));

    AppAsyncData data = ov_app_i_async_unset(f.app->async, "a-1");
    testrun(data.value);
    testrun(7 == data.socket);
    testrun(data.value != msg);
    testrun(0 == strcmp("a-1", ov_value_api_get_uuid(data.value)));
    testrun(data.timedout.userdata == f.app);
    testrun(data.timedout.callback == async_timedout);
    ov_app_i_async_data_clear(&data);

    /* gone */
    data = ov_app_i_async_unset(f.app->async, "a-1");
    testrun(NULL == data.value);

    /* timeout callback frees the data, also on invalid userdata */
    ov_value *copy = NULL;
    ov_value_copy((void **)&copy, msg);
    async_timedout(NULL, (AppAsyncData){.socket = 1, .value = copy});
    copy = NULL;
    ov_value_copy((void **)&copy, msg);
    async_timedout(f.app, (AppAsyncData){.socket = 1, .value = copy});

    msg = ov_value_free(msg);
    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cb_event_login(void) {

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));

    /* invalid input, nothing sent */
    ov_value *msg = login_params_msg("l-1", "alice", "secret");
    cb_event_login(NULL, "login", f.conn, msg);
    cb_event_login(f.app, NULL, f.conn, msg);
    cb_event_login(f.app, "login", f.conn, NULL);
    testrun(client_recv_nothing(&f));
    msg = ov_value_free(msg);

    /* missing password */
    msg = login_params_msg("l-2", "alice", NULL);
    cb_event_login(f.app, "login", f.conn, msg);
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PARAMETER_ERROR));
    testrun(0 == strcmp("l-2", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);
    msg = ov_value_free(msg);

    /* missing user */
    msg = login_params_msg("l-3", NULL, "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PARAMETER_ERROR));
    in = ov_value_free(in);
    msg = ov_value_free(msg);

    /* former auth state is dropped by a new login attempt */
    set_flags(f.app, f.conn, true, true, NULL);
    testrun(ov_app_is_authenticated(f.app, f.conn));

    /* wrong password (checked against db, answered synchronously) */
    msg = login_params_msg("l-4", "alice", "wrong");
    cb_event_login(f.app, "login", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == strcmp("l-4", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);
    msg = ov_value_free(msg);

    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    /* async entry consumed */
    AppAsyncData adata = ov_app_i_async_unset(f.app->async, "l-4");
    testrun(NULL == adata.value);

    /* unknown user */
    msg = login_params_msg("l-5", "bob", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    msg = ov_value_free(msg);

    /* duplicate uuid in flight */
    msg = login_params_msg("l-6", "alice", "wrong");
    testrun(set_async(f.app, "l-6", f.conn, msg));
    cb_event_login(f.app, "login", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR) ||
            is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    msg = ov_value_free(msg);

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cb_event_login_without_db(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    ov_value *msg = login_params_msg("n-1", "alice", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
    testrun(0 == strcmp("n-1", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);

    /* the failed request is not left pending (no async timeout later) */
    AppAsyncData pending = ov_app_i_async_unset(f.app->async, "n-1");
    testrun(NULL == pending.value);
    ov_app_i_async_data_clear(&pending);
    msg = ov_value_free(msg);

    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static const char *grant_login(fixture *f, const char *uuid, const char *user,
                               char *session, size_t session_size) {

    ov_value *msg = login_params_msg(uuid, user, "secret");
    set_async(f->app, uuid, f->conn, msg);
    msg = ov_value_free(msg);

    cb_event_auth_password_cb(f->app, uuid, OV_LDAP_AUTH_GRANTED);

    ov_value *in = client_recv(f);
    const char *id = ov_value_get_string(
        ov_value_pointer_get(ov_value_api_get_response(in), "/session"));

    if (!is_success(in, uuid) || !id) {
        in = ov_value_free(in);
        return NULL;
    }

    snprintf(session, session_size, "%s", id);
    in = ov_value_free(in);
    return session;
}

/*----------------------------------------------------------------------------*/

int test_cb_event_auth_password_cb(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.mfa = true;

    /* invalid input */
    cb_event_auth_password_cb(NULL, "x", OV_LDAP_AUTH_GRANTED);
    cb_event_auth_password_cb(f.app, NULL, OV_LDAP_AUTH_GRANTED);

    /* unknown uuid */
    cb_event_auth_password_cb(f.app, "unknown", OV_LDAP_AUTH_GRANTED);
    testrun(client_recv_nothing(&f));
    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    /* granted with MFA enabled: password step succeeds, no pre-MFA session */
    ov_value *msg_mfa = login_params_msg("g-mfa", "alice", "secret");
    testrun(set_async(f.app, "g-mfa", f.conn, msg_mfa));
    msg_mfa = ov_value_free(msg_mfa);
    cb_event_auth_password_cb(f.app, "g-mfa", OV_LDAP_AUTH_GRANTED);
    ov_value *in_mfa = client_recv(&f);
    testrun(is_success(in_mfa, "g-mfa"));
    testrun(NULL == ov_value_pointer_get(ov_value_api_get_response(in_mfa), "/session"));
    in_mfa = ov_value_free(in_mfa);

    char *user = ov_app_i_auth_password_user(f.app, f.conn);
    testrun(user && 0 == strcmp(user, "alice"));
    user = ov_data_pointer_free(user);
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    char *skey = session_key("client-1", "alice");
    testrun(skey);
    char suser[128] = {0};
    testrun(!ov_event_session_get_user_copy(f.app->sessions, skey, suser,
                                            sizeof(suser)));

    /* granted with MFA disabled: session issued immediately */
    f.app->config.mfa = false;
    char session[128] = {0};
    testrun(grant_login(&f, "g-1", "alice", session, sizeof(session)));

    ov_value *data = ov_app_i_login_get(f.app, f.conn);
    testrun(NULL == ov_value_pointer_get(data, "/session"));
    testrun(0 == strcmp("client-1", ov_value_get_string(
                                        ov_value_pointer_get(data, "/client"))));
    data = ov_value_free(data);

    testrun(ov_event_session_get_user_copy(f.app->sessions, skey, suser,
                                           sizeof(suser)));
    testrun(0 == strcmp("alice", suser));
    skey = ov_data_pointer_free(skey);
    f.app->config.mfa = true;

    /* granted without user in the request is rejected */
    ov_value *msg = event_msg("login", "g-2");
    testrun(set_async(f.app, "g-2", f.conn, msg));
    msg = ov_value_free(msg);
    cb_event_auth_password_cb(f.app, "g-2", OV_LDAP_AUTH_GRANTED);
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    /* rejected */
    f.app->config.mfa = false;
    testrun(grant_login(&f, "g-3", "alice", session, sizeof(session)));
    f.app->config.mfa = true;
    msg = login_params_msg("g-4", "alice", "x");
    testrun(set_async(f.app, "g-4", f.conn, msg));
    msg = ov_value_free(msg);
    cb_event_auth_password_cb(f.app, "g-4", OV_LDAP_AUTH_REJECTED);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == strcmp("g-4", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);
    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    /* not checked: not logged in, but told that it is not the password */
    msg = login_params_msg("g-6", "alice", "x");
    testrun(set_async(f.app, "g-6", f.conn, msg));
    msg = ov_value_free(msg);
    cb_event_auth_password_cb(f.app, "g-6", OV_LDAP_AUTH_ERROR);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH_NOT_CHECKED));
    in = ov_value_free(in);
    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    /* unknown result value is a reject */
    msg = login_params_msg("g-5", "alice", "x");
    testrun(set_async(f.app, "g-5", f.conn, msg));
    msg = ov_value_free(msg);
    cb_event_auth_password_cb(f.app, "g-5", (ov_ldap_auth_result)42);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *relogin_msg(const char *uuid, const char *client,
                                  const char *user, const char *session) {

    ov_value *msg = ov_value_api_message_create("login", uuid, 0);
    ov_value_object_set(msg, "client", ov_value_string(client));
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value_object_set(par, "user", ov_value_string(user));
    ov_value_object_set(par, "password", ov_value_string(session));
    return msg;
}

/*----------------------------------------------------------------------------*/

int test_cb_event_login_session(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    char session[128] = {0};
    testrun(grant_login(&f, "s-1", "alice", session, sizeof(session)));

    /* relogin with the session id as password */
    set_flags(f.app, f.conn, true, true, NULL);
    ov_value *msg = relogin_msg("s-2", "client-1", "alice", session);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);

    ov_value *in = client_recv(&f);
    testrun(is_success(in, "s-2"));
    const char *new_session = ov_value_get_string(
        ov_value_pointer_get(ov_value_api_get_response(in), "/session"));
    testrun(new_session);
    char session2[128] = {0};
    snprintf(session2, sizeof(session2), "%s", new_session);
    in = ov_value_free(in);

    ov_value *data = ov_app_i_login_get(f.app, f.conn);
    testrun(ov_value_is_true(ov_value_pointer_get(data, "/" AUTH_KEY_SESSION)));
    testrun(NULL == ov_value_pointer_get(data, "/session"));
    data = ov_value_free(data);

    /* same user: state kept */
    testrun(ov_app_is_authenticated(f.app, f.conn));

    /* relogin on another socket, authenticated by the session */
    msg = relogin_msg("s-3", "client-1", "alice", session2);
    cb_event_login(f.app, "login", 4242, msg);
    msg = ov_value_free(msg);
    data = ov_app_i_login_get(f.app, 4242);
    testrun(ov_value_is_true(ov_value_pointer_get(data, "/" AUTH_KEY_SESSION)));
    testrun(0 == strcmp("alice", ov_value_get_string(
                                     ov_value_pointer_get(data, "/" AUTH_KEY_USER))));
    data = ov_value_free(data);
    testrun(ov_app_is_authenticated(f.app, 4242));
    testrun(NULL == ov_app_i_auth_password_user(f.app, 4242));

    /* wrong session id falls back to password login (fails, no db) */
    msg = relogin_msg("s-4", "client-1", "alice", "wrong-session");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* a session of another user does not inherit auth state */
    testrun(grant_login(&f, "s-5", "alice", session, sizeof(session)));
    set_flags(f.app, f.conn, true, true, NULL);

    ov_id bob_id = {0};
    testrun(ov_app_i_session_init(f.app, "client-2", "bob", bob_id));
    char bob[128] = {0};
    snprintf(bob, sizeof(bob), "%s", bob_id);

    msg = relogin_msg("s-6", "client-2", "bob", bob);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_success(in, "s-6"));
    in = ov_value_free(in);

    f.app->config.mfa = true;
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* with MFA an unauthenticated socket does not probe session_verify
     * (no session-token timing oracle); it falls back to password login
     * which fails (no db) and drops prior unauthenticated state */
    testrun(ov_app_i_session_init(f.app, "client-2", "bob", bob_id));
    snprintf(bob, sizeof(bob), "%s", bob_id);
    msg = relogin_msg("s-7", "client-2", "bob", bob);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    /* with MFA an already MFA-authenticated connection for the same user CAN
     * renew its session */
    testrun(ov_app_i_session_init(f.app, "client-2", "bob", bob_id));
    snprintf(bob, sizeof(bob), "%s", bob_id);
    data = ov_app_i_login_get(f.app, f.conn);
    ov_value_object_set(data, AUTH_KEY_USER, ov_value_string("bob"));
    ov_value_object_set(data, AUTH_KEY_PASSWORD, ov_value_true());
    ov_value_object_set(data, AUTH_KEY_MFA, ov_value_true());
    testrun(ov_app_i_login_set(f.app, f.conn, &data));
    testrun(ov_app_is_authenticated(f.app, f.conn));
    msg = relogin_msg("s-8", "client-2", "bob", bob);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_success(in, "s-8"));
    in = ov_value_free(in);
    f.app->config.mfa = false;
    data = ov_app_i_login_get(f.app, f.conn);
    testrun(0 == strcmp("bob", ov_value_get_string(
                                   ov_value_pointer_get(data, "/" AUTH_KEY_USER))));
    data = ov_value_free(data);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *update_msg(const char *uuid, const char *client,
                                 const char *user, const char *session) {

    ov_value *msg = ov_value_api_message_create("login_update", uuid, 0);
    if (client) ov_value_object_set(msg, "client", ov_value_string(client));
    ov_value *par = ov_value_api_set_parameter(msg);
    if (user) ov_value_object_set(par, "user", ov_value_string(user));
    if (session) ov_value_object_set(par, "session", ov_value_string(session));
    return msg;
}

/*----------------------------------------------------------------------------*/

int test_cb_event_login_update(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    ov_id sid = {0};
    testrun(ov_app_i_session_init(f.app, "client-1", "alice", sid));
    char session[128] = {0};
    snprintf(session, sizeof(session), "%s", sid);

    /* invalid input */
    ov_value *msg = update_msg("u-1", "client-1", "alice", session);
    cb_event_login_update(NULL, "login_update", f.conn, msg);
    cb_event_login_update(f.app, NULL, f.conn, msg);
    cb_event_login_update(f.app, "login_update", f.conn, NULL);
    testrun(client_recv_nothing(&f));
    msg = ov_value_free(msg);

    /* missing parameter */
    const char *variants[][3] = {{NULL, "alice", session},
                                 {"client-1", NULL, session},
                                 {"client-1", "alice", NULL}};

    for (size_t i = 0; i < 3; ++i) {
        msg = update_msg("u-2", variants[i][0], variants[i][1],
                         variants[i][2]);
        cb_event_login_update(f.app, "login_update", f.conn, msg);
        msg = ov_value_free(msg);
        ov_value *in = client_recv(&f);
        testrun(is_error(in, OV_ERROR_CODE_PARAMETER_ERROR));
        in = ov_value_free(in);
    }

    /* a client which is no key of a session */
    char name[OV_APP_MAX_CLIENT_CHARS + 2] = {0};
    memset(name, 'c', sizeof(name) - 1);

    for (int update = 0; update < 2; update++) {

        if (update) {
            msg = update_msg("u-2", name, "alice", session);
            cb_event_login_update(f.app, "login_update", f.conn, msg);
        } else {
            msg = relogin_msg("u-2", name, "alice", session);
            cb_event_login(f.app, "login", f.conn, msg);
        }
        msg = ov_value_free(msg);
        ov_value *refused = client_recv(&f);
        testrun(is_error(refused, OV_ERROR_CODE_PARAMETER_ERROR));
        refused = ov_value_free(refused);
    }

    /* wrong session */
    msg = update_msg("u-3", "client-1", "alice", "wrong");
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    msg = ov_value_free(msg);
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
    in = ov_value_free(in);

    /* wrong user */
    msg = update_msg("u-4", "client-1", "bob", session);
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
    in = ov_value_free(in);

    /* valid */
    msg = update_msg("u-5", "client-1", "alice", session);
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_success(in, "u-5"));
    ov_value *res = ov_value_api_get_response(in);
    testrun(0 == strcmp("alice", ov_value_get_string(
                                     ov_value_pointer_get(res, "/user"))));
    testrun(0 == strcmp(session, ov_value_get_string(
                                     ov_value_pointer_get(res, "/session"))));
    in = ov_value_free(in);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_auth_state_helpers(void) {

    /* NULL safe */
    auth_state_clear(NULL);

    ov_value *data = ov_value_object();
    ov_value_object_set(data, AUTH_KEY_USER, ov_value_string("u"));
    ov_value_object_set(data, AUTH_KEY_PASSWORD, ov_value_true());
    ov_value_object_set(data, AUTH_KEY_MFA, ov_value_true());
    ov_value_object_set(data, AUTH_KEY_SESSION, ov_value_true());
    ov_value_object_set(data, AUTH_KEY_CHALLENGE, ov_value_string("c"));
    ov_value_object_set(data, AUTH_KEY_CHALLENGE_TYPE, ov_value_string("t"));
    ov_value_object_set(data, "other", ov_value_string("kept"));

    auth_state_clear(data);
    testrun(1 == ov_value_object_count(data));
    testrun(ov_value_pointer_get(data, "/other"));
    data = ov_value_free(data);

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_app app = {0};
    stub_app_init(&app);
    app.logins = ov_app_i_create_value_socket_dict();
    testrun(app.logins);

    /* store challenge input validation */
    ov_value *c = challenge_json("abc");
    testrun(!ov_app_i_auth_store_challenge(&app, 1, NULL, MFA_TYPE_GET));
    testrun(!ov_app_i_auth_store_challenge(&app, 1, c, NULL));
    testrun(ov_app_i_auth_store_challenge(&app, 1, c, MFA_TYPE_GET));
    testrun(has_challenge(&app, 1));

    /* invalid base64 in clientDataJSON consumes the challenge */
    ov_value *params = ov_value_object();
    ov_value *res = ov_value_object();
    ov_value_object_set(params, "response", res);
    ov_value_object_set(res, "clientDataJSON", ov_value_string("!!!*"));
    testrun(!ov_app_i_auth_consume_challenge(&app, 1, params, MFA_TYPE_GET));
    testrun(!has_challenge(&app, 1));

    /* base64 of something not JSON */
    testrun(ov_app_i_auth_store_challenge(&app, 1, c, MFA_TYPE_GET));
    ov_value_object_set(res, "clientDataJSON", ov_value_string("bm90IGpzb24"));
    testrun(!ov_app_i_auth_consume_challenge(&app, 1, params, MFA_TYPE_GET));
    testrun(!has_challenge(&app, 1));

    /* NULL params */
    testrun(ov_app_i_auth_store_challenge(&app, 1, c, MFA_TYPE_GET));
    testrun(!ov_app_i_auth_consume_challenge(&app, 1, NULL, MFA_TYPE_GET));
    testrun(!has_challenge(&app, 1));

    params = ov_value_free(params);
    c = ov_value_free(c);

    /* ov_app_i_user_has_mfa_credentials without db */
    testrun(!ov_app_i_user_has_mfa_credentials(&app, "alice"));

    /* reset of unknown socket */
    auth_reset_socket(&app, 99);
    testrun(NULL == ov_app_i_auth_password_user(&app, 99));

    app.logins = ov_dict_free(app.logins);
    stub_app_clear(&app);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_events_need_login(void) {

    /* With login enabled, a peer not logged in gets the events of the
     * login and public ones only */

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.mfa = true;

    // not yet enabled: anybody gets anything
    testrun(client_send(&f, "{\"event\":\"hello\",\"uuid\":\"n-1\"}"));
    testrun(wait_calls(&f, 1));

    testrun(ov_app_enable_login(f.app));

    testrun(client_send(&f, "{\"event\":\"hello\",\"uuid\":\"n-2\"}"));
    ov_value *msg = client_recv(&f);
    testrun(is_error(msg, OV_ERROR_CODE_AUTH));
    msg = ov_value_free(msg);
    testrun(1 == capture_calls(&f.cap));

    // the password alone is not enough with MFA
    set_flags(f.app, f.conn, true, false, NULL);
    testrun(client_send(&f, "{\"event\":\"hello\",\"uuid\":\"n-3\"}"));
    msg = client_recv(&f);
    testrun(is_error(msg, OV_ERROR_CODE_AUTH));
    msg = ov_value_free(msg);
    testrun(1 == capture_calls(&f.cap));

    set_flags(f.app, f.conn, true, true, NULL);
    testrun(client_send(&f, "{\"event\":\"hello\",\"uuid\":\"n-4\"}"));
    testrun(wait_calls(&f, 2));

    // a public event, not logged in any more
    testrun(ov_app_logout(f.app, f.conn));
    testrun(ov_app_register_public(f.app, "ping", &f.cap, cb_capture_event));
    testrun(client_send(&f, "{\"event\":\"ping\",\"uuid\":\"n-5\"}"));
    testrun(wait_calls(&f, 3));
    testrun(client_send(&f, "{\"event\":\"hello\",\"uuid\":\"n-6\"}"));
    msg = client_recv(&f);
    testrun(is_error(msg, OV_ERROR_CODE_AUTH));
    msg = ov_value_free(msg);
    testrun(3 == capture_calls(&f.cap));

    testrun(!ov_app_register_public(NULL, "x", &f.cap, cb_capture_event));
    testrun(!ov_app_register_public(f.app, NULL, &f.cap, cb_capture_event));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool relogin_ok(fixture *f, const char *uuid, const char *user,
                       char *session, size_t size) {

    ov_value *msg = relogin_msg(uuid, "client-1", user, session);
    cb_event_login(f->app, "login", f->conn, msg);
    msg = ov_value_free(msg);

    ov_value *in = client_recv(f);
    const char *id = ov_value_get_string(
        ov_value_pointer_get(ov_value_api_get_response(in), "/session"));

    bool ok = is_success(in, uuid) && id;
    if (ok) snprintf(session, size, "%s", id);
    in = ov_value_free(in);
    return ok;
}

/*----------------------------------------------------------------------------*/

int test_sessions_revoked(void) {

    /* A session is dropped with ov_app_drop_sessions and with its user;
     * a login granted by LDAP is one of a user of the LDAP domain only */

    ov_vocs_db *db = app_test_db();
    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));

    char session[128] = {0};
    char old[128] = {0};

    testrun(0 == ov_app_drop_sessions(NULL, "alice"));
    testrun(0 == ov_app_drop_sessions(f.app, NULL));
    testrun(0 == ov_app_drop_sessions(f.app, "alice"));

    testrun(grant_login(&f, "r-1", "alice", session, sizeof(session)));
    snprintf(old, sizeof(old), "%s", session);
    testrun(relogin_ok(&f, "r-2", "alice", session, sizeof(session)));

    // renewed: the former id is none any more
    testrun(0 != strcmp(old, session));
    testrun(!relogin_ok(&f, "r-3", "alice", old, sizeof(old)));

    // dropped, e.g. the password was changed
    testrun(relogin_ok(&f, "r-4", "alice", session, sizeof(session)));
    testrun(1 == ov_app_drop_sessions(f.app, "alice"));
    testrun(!relogin_ok(&f, "r-5", "alice", session, sizeof(session)));

    // the user is gone: so is the session
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "bob",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    testrun(grant_login(&f, "r-6", "bob", session, sizeof(session)));
    testrun(relogin_ok(&f, "r-7", "bob", session, sizeof(session)));
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "bob"));
    testrun(!relogin_ok(&f, "r-8", "bob", session, sizeof(session)));
    testrun(0 == ov_app_drop_sessions(f.app, "bob"));

    // LDAP: the user of that id of its domain, nobody else
    testrun(app_test_mark_ldap(db, "domain1", "alice"));
    f.app->config.ldap.enabled = true;
    snprintf(f.app->config.ldap.config.domain,
             sizeof(f.app->config.ldap.config.domain), "%s", "domain1");

    testrun(grant_login(&f, "l-1", "alice", session, sizeof(session)));
    testrun(!grant_login(&f, "l-2", "Alice", session, sizeof(session)));
    testrun(!grant_login(&f, "l-3", "nobody", session, sizeof(session)));

    snprintf(f.app->config.ldap.config.domain,
             sizeof(f.app->config.ldap.config.domain), "%s", "domain2");
    testrun(!grant_login(&f, "l-4", "alice", session, sizeof(session)));

    f.app->config.ldap.enabled = false;

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_login_flood(void) {

    ov_vocs_db *db = app_test_db();
    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));
    testrun(ov_app_enable_login(f.app));
    // (the client is not logged in)
    testrun(ov_app_register_public(f.app, "hello", &f.cap, cb_capture_event));

    const char *login = "{\"event\":\"login\",\"uuid\":\"1\",\"client\":\"c\","
                        "\"parameter\":{\"user\":\"alice\",\"password\":\"x\"}}";

    int clients[8];
    for (size_t i = 0; i < 8; ++i) {
        clients[i] = connect_client(&f);
        for (size_t k = 0; k < 100; ++k) send_str(clients[i], login);
    }

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(client_send(&f, "{\"event\":\"hello\",\"uuid\":\"f-1\"}"));
    testrun(wait_calls(&f, 1));
    testrun(2000000 > ov_time_get_current_time_usecs() - start);

    for (size_t i = 0; i < 8; ++i) close(clients[i]);

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_login_limits(void) {

    ov_vocs_db *db = app_test_db();
    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));
    uint64_t id = ov_app_i_connection_id(f.app, f.conn);

    // one at a time
    testrun(NULL == login_begin_user(f.app, f.conn, NULL));
    testrun(NULL != login_begin_user(f.app, f.conn, NULL));

    ov_value *msg = login_params_msg("p-1", "alice", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);

    // of some other connection
    login_end_user(f.app, f.conn, id + 1, NULL, NULL, LOGIN_NOT_CHECKED);
    testrun(NULL != login_begin_user(f.app, f.conn, NULL));

    // not checked is no failure
    for (size_t i = 0; i < 10; ++i) {
        login_end_user(f.app, f.conn, id, NULL, NULL, LOGIN_NOT_CHECKED);
        testrun(NULL == login_begin_user(f.app, f.conn, NULL));
    }

    // delayed after some failures
    for (size_t i = 0; i < LOGIN_FREE_FAILURES - 1; ++i) {
        login_end_user(f.app, f.conn, id, NULL, NULL, LOGIN_REJECTED);
        testrun(NULL == login_begin_user(f.app, f.conn, NULL));
    }

    login_end_user(f.app, f.conn, id, NULL, NULL, LOGIN_REJECTED);
    testrun(NULL != login_begin_user(f.app, f.conn, NULL));

    cb_event_login(f.app, "login", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    // the delay is limited
    for (size_t i = 0; i < 100; ++i)
        login_end_user(f.app, f.conn, id, NULL, NULL, LOGIN_REJECTED);
    Connection *conn =
        ov_dict_get(f.app->connections.dict, (void *)(intptr_t)f.conn);
    testrun(ov_auth_throttle_is_blocked(f.app->throttle, f.conn, NULL, NULL));
    testrun(!ov_auth_throttle_is_blocked_at(
        f.app->throttle, f.conn, NULL, NULL,
        ov_auth_throttle_now_usec() + LOGIN_DELAY_MAX_USEC + 1));

    // over, the right password is accepted and resets the failures
    ov_auth_throttle_connection_closed(f.app->throttle, f.conn);
    cb_event_login(f.app, "login", f.conn, msg);
    in = client_recv(&f);
    testrun(is_success(in, "p-1"));

    // without the password
    char *str = ov_value_json_encode(in);
    testrun(NULL == strstr(str, "secret"));
    str = ov_data_pointer_free(str);

    // nor the session used
    const char *session = ov_value_get_string(
        ov_value_pointer_get(ov_value_api_get_response(in), "/session"));
    testrun(session);
    ov_value *again = relogin_msg("p-2", "client-1", "alice", session);
    ov_value *in2 = NULL;
    cb_event_login(f.app, "login", f.conn, again);
    in2 = client_recv(&f);
    testrun(is_success(in2, "p-2"));
    str = ov_value_json_encode(in2);
    testrun(NULL == strstr(str, session));
    str = ov_data_pointer_free(str);

    in = ov_value_free(in);
    in2 = ov_value_free(in2);
    again = ov_value_free(again);
    msg = ov_value_free(msg);

    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, f.conn, NULL, "alice"));
    testrun(!ov_auth_throttle_has_user(f.app->throttle, "alice"));
    testrun(!conn->login.pending);

    // another user with the same client does not replace the session
    ov_id other = {0};
    testrun(ov_app_i_session_init(f.app, "client-1", "bob", other));
    char *alice_key = session_key("client-1", "alice");
    testrun(alice_key);
    char suser[128] = {0};
    testrun(ov_event_session_get_user_copy(f.app->sessions, alice_key, suser,
                                           sizeof(suser)));
    testrun(0 == strcmp("alice", suser));

    // logged out with the session
    testrun(ov_app_logout(f.app, f.conn));
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(!ov_event_session_get_user_copy(f.app->sessions, alice_key, suser,
                                            sizeof(suser)));
    alice_key = ov_data_pointer_free(alice_key);
    testrun(session_verify(f.app, "client-1", "bob", other));

    // the queue is limited
    atomic_store(&f.app->login.queued, LOGIN_QUEUE_CAPACITY);
    msg = login_params_msg("p-3", "alice", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
    in = ov_value_free(in);
    msg = ov_value_free(msg);
    testrun(LOGIN_QUEUE_CAPACITY == atomic_load(&f.app->login.queued));
    testrun(!conn->login.pending);
    atomic_store(&f.app->login.queued, 0);

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A socket is used by somebody else before some broadcast is sent */

int test_security_and_concurrency_hardening(void) {

    /* 1. session_key prevents '/' delimiter collisions */
    char *k1 = session_key("c", "a/b");
    char *k2 = session_key("b/c", "a");
    testrun(k1 && k2 && (0 != strcmp(k1, k2)));
    k1 = ov_data_pointer_free(k1);
    k2 = ov_data_pointer_free(k2);

    /* 2. sanitize_log_str strips CR/LF/ESC */
    char safe[64] = {0};
    sanitize_log_str("ok\r\n\x1b[31mevil", safe, sizeof(safe));
    testrun(NULL == strchr(safe, '\r'));
    testrun(NULL == strchr(safe, '\n'));
    testrun(NULL == strchr(safe, '\x1b'));

    /* 3. lock() fails fast on fatal EINVAL / EDEADLK instead of spinning */
    testrun(!lock(NULL));
    ov_thread_lock tl = {0};
    testrun(ov_thread_lock_init(&tl, 100000));
    testrun(lock(&tl));
    testrun(!lock(&tl)); // re-entrant EDEADLK must not hang
    unlock(&tl);
    ov_thread_lock_clear(&tl);

    /* 4. Per-user throttle persists across connections + stale-context logout */
    ov_vocs_db *db = app_test_db();
    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));

    uint64_t id1 = ov_app_i_connection_id(f.app, f.conn);
    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i) {
        login_end_user(f.app, f.conn, id1, "alice", NULL, LOGIN_REJECTED);
    }

    int c2 = connect_client(&f);
    testrun(c2 >= 0);
    ov_event_loop_run(f.loop, 10000);
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "alice"));
    testrun(NULL != login_begin_user(f.app, f.conn, "alice"));
    close(c2);

    /* 5. Stale context on reused FD cannot read or logout active session */
    ov_id sid = {0};
    testrun(ov_app_i_session_init(f.app, "client-1", "alice", sid));
    ov_value *ldata = ov_value_object();
    ov_value_object_set(ldata, AUTH_KEY_USER, ov_value_string("alice"));
    ov_value_object_set(ldata, AUTH_KEY_PASSWORD, ov_value_true());
    ov_value_object_set(ldata, "client", ov_value_string("client-1"));
    testrun(ov_app_i_login_set(f.app, f.conn, &ldata));

    ov_app_i_context = (Context){.app = f.app, .socket = f.conn, .connection = id1 + 99};
    ov_value *leaked = ov_app_i_store_get(f.app, f.app->logins, f.conn);
    testrun(leaked && (0 == ov_value_object_count(leaked)));
    leaked = ov_value_free(leaked);
    testrun(!ov_app_logout(f.app, f.conn));
    ov_app_i_context = (Context){0};

    // Active connection's session and login must remain intact
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(session_verify(f.app, "client-1", "alice", sid));

    /* 6. Oversized clientDataJSON rejected in ov_app_i_auth_consume_challenge */
    ov_value *ch = challenge_json("tok123");
    testrun(ov_app_i_auth_store_challenge(f.app, f.conn, ch, MFA_TYPE_GET));
    char *huge = calloc(OV_APP_MFA_MAX_CLIENT_DATA_CHARS + 100, 1);
    testrun(huge);
    memset(huge, 'A', OV_APP_MFA_MAX_CLIENT_DATA_CHARS + 50);
    ov_value *hp = ov_value_object();
    ov_value *hr = ov_value_object();
    ov_value_object_set(hp, "response", hr);
    ov_value_object_set(hr, "clientDataJSON", ov_value_string(huge));
    testrun(!ov_app_i_auth_consume_challenge(f.app, f.conn, hp, MFA_TYPE_GET));
    free(huge);
    ov_value_free(hp);
    ov_value_free(ch);

    /* 7. Off-loop-thread IO mutation functions are refused */
    f.app->has_loop_thread = false;
    testrun(-1 == ov_app_open_listener(f.app, f.listener_config));
    testrun(-1 == ov_app_open_connection(f.app, f.listener_config));
    testrun(!ov_app_enable_websocket_events(f.app, "localhost", "/ws"));
    f.app->has_loop_thread = true;

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_session_relogin_throttle_and_bucket_isolation(void) {

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));
    f.app->config.mfa = false;

    /* Establish a valid session for alice */
    char session[128] = {0};
    testrun(grant_login(&f, "s-1", "alice", session, sizeof(session)));

    /* Trip the auth throttle for alice + client IP via failed attempts */
    uint64_t cid = ov_app_i_connection_id(f.app, f.conn);
    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 2; ++i) {
        login_end_user(f.app, f.conn, cid, "alice", NULL, LOGIN_REJECTED);
    }
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "alice"));

    /* Session relogin MUST be rejected while throttled */
    ov_value *msg = login_params_msg("s-2", "alice", session);
    ov_value_object_set(msg, "client", ov_value_string("client-1"));
    cb_event_login(f.app, "login", f.conn, msg);
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    msg = ov_value_free(msg);

    /* Username spraying (> OV_APP_AUTH_THROTTLE_BUCKETS distinct users)
     * must NOT evict the active IP throttle bucket. */
    for (size_t i = 0; i < OV_APP_AUTH_THROTTLE_BUCKETS + 32; ++i) {
        char spray[64] = {0};
        snprintf(spray, sizeof(spray), "spray_%zu", i);
        login_end_user(f.app, -1, 0, spray, NULL, LOGIN_REJECTED);
    }
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "fresh_user"));

    /* Missing uuid MUST be refused before session_verify (no throttle bypass) */
    ov_value *no_uuid = relogin_msg("tmp", "client-1", "alice", session);
    ov_value_object_del(no_uuid, "uuid");
    cb_event_login(f.app, "login", f.conn, no_uuid);
    no_uuid = ov_value_free(no_uuid);
    ov_value *resp = client_recv(&f);
    testrun(is_error(resp, OV_ERROR_CODE_PARAMETER_ERROR));
    resp = ov_value_free(resp);

    /* A client which closes before its result is counted for its IP
     * still: closing must not skip the IP throttle */
    const char *gone_ip = "203.0.113.50";
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, gone_ip,
                                         "carol"));
    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 2; ++i) {
        char user[64] = {0};
        snprintf(user, sizeof(user), "gone_%zu", i);
        login_end_user(f.app, f.conn, cid + 1000, user, gone_ip,
                       LOGIN_REJECTED);
    }
    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, gone_ip,
                                        "carol"));

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static Connection *fixture_connection(fixture *f) {

    return ov_dict_get(f->app->connections.dict, (void *)(intptr_t)f->conn);
}

/*----------------------------------------------------------------------------*/

/* The backoff of a name is caused by anybody: it must not refuse the
 * relogin of a valid session of the name from a peer which did not fail */
static int test_relogin_while_user_in_backoff(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.mfa = false;

    char session[128] = {0};
    testrun(grant_login(&f, "b-1", "alice", session, sizeof(session)));

    /* somebody else fails for alice from another address */
    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 2; ++i)
        login_end_user(f.app, 9999, 77, "alice", "203.0.113.7",
                       LOGIN_REJECTED);

    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "alice"));
    testrun(!ov_app_i_auth_throttle_is_blocked(f.app, f.conn, NULL));

    // the reserved check of the name is taken (by another peer)
    testrun(ov_auth_throttle_begin(f.app->throttle, -1, "198.51.100.1",
                                   "alice"));
    ov_auth_throttle_end(f.app->throttle, "198.51.100.1", "alice");

    /* a wrong password (no session) is refused by the backoff still */
    ov_value *msg = relogin_msg("b-2", "client-1", "alice", "wrong");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    
    /* the session of alice is not */
    msg = relogin_msg("b-3", "client-1", "alice", session);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_success(in, "b-3"));
    const char *renewed = ov_value_get_string(
        ov_value_pointer_get(ov_value_api_get_response(in), "/session"));
    testrun(renewed);
    snprintf(session, sizeof(session), "%s", renewed);
    in = ov_value_free(in);
    testrun(ov_app_is_authenticated(f.app, f.conn));

    /* The relogin with a session does not reset the failures of the name:
     * whoever holds one session got free guesses of the password by it,
     * during the backoff too. */
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "alice"));

    /* nor is the update of the session refused */

    msg = update_msg("b-4", "client-1", "alice", session);
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_success(in, "b-4"));
    in = ov_value_free(in);

    /* a wrong session is refused by the backoff. It is a failure of the
     * peer (not one more of the name): else sessions are guessed without
     * any limit while the name is in backoff. */
    msg = update_msg("b-5", "client-1", "alice", "wrong");
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!ov_app_i_auth_peer_is_blocked(f.app, f.conn));

    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 2; ++i) {
        msg = update_msg("b-5", "client-1", "alice", "wrong");
        cb_event_login_update(f.app, "login_update", f.conn, msg);
        msg = ov_value_free(msg);
        in = client_recv(&f);
        testrun(is_error(in, OV_ERROR_CODE_AUTH));
        in = ov_value_free(in);
    }
    testrun(ov_app_i_auth_peer_is_blocked(f.app, f.conn));

    /* a peer in backoff itself is refused with a valid session too */
    uint64_t cid = ov_app_i_connection_id(f.app, f.conn);
    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 2; ++i)
        login_end_user(f.app, f.conn, cid, "bob", NULL, LOGIN_REJECTED);
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, NULL));

    msg = relogin_msg("b-6", "client-1", "alice", session);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* During the backoff of a name (which anybody can cause) a failure of the
 * peer is a wrong guess of a session which exists only. A password, the
 * right one included, is refused without being checked: counted, whoever
 * retried its own password put its address in backoff, and with it the
 * valid sessions of everybody behind the same NAT. */
static int test_login_while_user_in_backoff_counted(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.mfa = false;

    testrun(0 == strcmp("127.0.0.1", fixture_connection(&f)->peer_ip));

    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 2; ++i)
        login_end_user(f.app, 9999, 77, "alice", "203.0.113.7",
                       LOGIN_REJECTED);

    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "alice"));
    testrun(!ov_app_i_auth_peer_is_blocked(f.app, f.conn));

    // the reserved check of the name is taken (by another peer)
    testrun(ov_auth_throttle_begin(f.app->throttle, -1, "198.51.100.1",
                                   "alice"));
    ov_auth_throttle_end(f.app->throttle, "198.51.100.1", "alice");

    /* alice retries her password: client-1 has no session of alice */
    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 2; ++i) {
        ov_value *msg = relogin_msg("c-1", "client-1", "alice", "secret");
        cb_event_login(f.app, "login", f.conn, msg);
        msg = ov_value_free(msg);
        ov_value *in = client_recv(&f);
        testrun(is_error(in, OV_ERROR_CODE_AUTH));
        in = ov_value_free(in);
    }

    testrun(!ov_app_i_auth_peer_is_blocked(f.app, f.conn));

    /* NAT: neither is anybody else of her address refused, ... */
    testrun(!ov_auth_throttle_is_peer_blocked(f.app->throttle, -1,
                                              "127.0.0.1"));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, "127.0.0.1",
                                         "bob"));

    /* ... the relogin of a valid session from there is served */
    char session[128] = {0};
    testrun(grant_login(&f, "c-2", "bob", session, sizeof(session)));

    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 2; ++i) {
        ov_value *msg = relogin_msg("c-3", "client-1", "alice", "secret");
        cb_event_login(f.app, "login", f.conn, msg);
        msg = ov_value_free(msg);
        ov_value *in = client_recv(&f);
        testrun(is_error(in, OV_ERROR_CODE_AUTH));
        in = ov_value_free(in);
    }

    testrun(relogin_ok(&f, "c-4", "bob", session, sizeof(session)));

    /* What has the form of a session is a guess of a session, which is
     * limited for the peer - whether a session of alice and the client
     * exists or not: counted only if one exists told the guesser which
     * sessions exist. What has not the form is a password (above). */
    ov_id sid = {0};
    testrun(ov_app_i_session_init(f.app, "client-1", "alice", sid));

    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 2; ++i) {
        ov_value *msg = relogin_msg("c-5", "client-1", "alice", "wrong");
        cb_event_login(f.app, "login", f.conn, msg);
        msg = ov_value_free(msg);
        ov_value *in = client_recv(&f);
        testrun(is_error(in, OV_ERROR_CODE_AUTH));
        in = ov_value_free(in);
    }
    testrun(!ov_app_i_auth_peer_is_blocked(f.app, f.conn));

    const char *guess = "0123abcd-0000-4000-8000-00000000beef";

    for (size_t i = 0; i < LOGIN_FREE_FAILURES - 1; ++i) {
        // client-2 has no session of alice: the same
        ov_value *msg =
            relogin_msg("c-5", (i % 2) ? "client-2" : "client-1", "alice",
                        guess);
        cb_event_login(f.app, "login", f.conn, msg);
        msg = ov_value_free(msg);
        ov_value *in = client_recv(&f);
        testrun(is_error(in, OV_ERROR_CODE_AUTH));
        in = ov_value_free(in);
    }

    // one failure is free still
    testrun(!ov_app_i_auth_peer_is_blocked(f.app, f.conn));

    ov_value *msg = relogin_msg("c-6", "client-2", "alice", guess);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);

    testrun(ov_app_i_auth_peer_is_blocked(f.app, f.conn));

    // the form of a session id
    testrun(looks_like_session(guess));
    testrun(looks_like_session(sid));
    testrun(!looks_like_session(NULL));
    testrun(!looks_like_session(""));
    testrun(!looks_like_session("wrong"));
    testrun(!looks_like_session("0123abcd-0000-4000-8000-00000000bee"));
    testrun(!looks_like_session("0123abcd-0000-4000-8000-00000000beef0"));
    testrun(!looks_like_session("0123abcd-0000-4000-8000000000000beef"));
    testrun(!looks_like_session("0123ABCD-0000-4000-8000-00000000beef"));
    testrun(!looks_like_session("0123abcg-0000-4000-8000-00000000beef"));

    // (its session is the one it was)
    testrun(session_verify(f.app, "client-1", "alice", sid));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Others keep a name in backoff: its user logs in nevertheless, from a peer
 * without failures. The others do not get the free failures back by it. A
 * name which does not exist is answered the same. */
static int test_login_reserved_while_user_in_backoff(void) {

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 5000000));
    f.app->config.mfa = false;

    const char *names[] = {"nobody", "alice"};

    for (size_t n = 0; n < 2; ++n) {

        for (size_t i = 0; i < LOGIN_FREE_FAILURES + 5; ++i)
            login_end_user(f.app, 9999, 77, names[n], "203.0.113.7",
                           LOGIN_REJECTED);

        testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, names[n]));
    }

    ov_value *msg = relogin_msg("r-1", "client-1", "alice", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    ov_value *in = client_recv(&f);
    testrun(is_success(in, "r-1"));
    in = ov_value_free(in);
    testrun(ov_app_is_authenticated(f.app, f.conn));

    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "alice"));

    // checked too: a wrong password of a name nobody has, a failure
    msg = relogin_msg("r-2", "client-1", "nobody", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(ov_auth_throttle_peer_failed_at(f.app->throttle, f.conn, NULL,
                                            ov_auth_throttle_now_usec()));

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A relogin with a session is no reason to forget the failures of the
 * connection: with one session of its own a peer got its free failures
 * back as often as it wanted */
static int test_relogin_keeps_connection_failures(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.mfa = false;

    char session[128] = {0};
    testrun(grant_login(&f, "k-1", "alice", session, sizeof(session)));

    // of the connection only: no address, no name
    for (size_t i = 0; i < LOGIN_FREE_FAILURES - 1; ++i)
        ov_auth_throttle_record_failure(f.app->throttle, f.conn, NULL, NULL);

    testrun(!ov_auth_throttle_is_peer_blocked(f.app->throttle, f.conn, NULL));

    testrun(relogin_ok(&f, "k-2", "alice", session, sizeof(session)));

    ov_auth_throttle_record_failure(f.app->throttle, f.conn, NULL, NULL);

    testrun(ov_auth_throttle_is_peer_blocked(f.app->throttle, f.conn, NULL));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A neighbour (same /24) which fails for a name puts the name and the
 * network in backoff: the valid sessions of the name, of peers which never
 * failed, are not refused by that. */
static int test_relogin_while_network_in_backoff(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.mfa = false;

    testrun(0 == strcmp("127.0.0.1", fixture_connection(&f)->peer_ip));

    char session[128] = {0};
    testrun(grant_login(&f, "n-1", "alice", session, sizeof(session)));

    for (size_t i = 0;
         i < LOGIN_FREE_FAILURES * OV_AUTH_THROTTLE_NET_FREE_FACTOR + 2; ++i)
        login_end_user(f.app, 9999, 77, "alice", "127.0.0.9", LOGIN_REJECTED);

    // the name, and (without a name) the network
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "alice"));
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, NULL));
    testrun(!ov_app_i_auth_peer_is_blocked(f.app, f.conn));

    ov_value *msg = relogin_msg("n-2", "client-1", "alice", session);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    ov_value *in = client_recv(&f);
    testrun(is_success(in, "n-2"));
    const char *renewed = ov_value_get_string(
        ov_value_pointer_get(ov_value_api_get_response(in), "/session"));
    testrun(renewed);
    snprintf(session, sizeof(session), "%s", renewed);
    in = ov_value_free(in);

    msg = update_msg("n-3", "client-1", "alice", session);
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_success(in, "n-3"));
    in = ov_value_free(in);

    // a password is refused still, once the reserved check of the network
    // is taken
    testrun(ov_auth_throttle_begin(f.app->throttle, -1, "127.0.0.8", "alice"));
    ov_auth_throttle_end(f.app->throttle, "127.0.0.8", "alice");
    msg = relogin_msg("n-4", "client-1", "alice", "wrong");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The success of a connection is not the one of the next connection which
 * got its socket */
static int test_record_authenticated_of_former_connection(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    uint64_t id = ov_app_i_connection_id(f.app, f.conn);
    testrun(0 != id);

    ov_app_i_auth_record_authenticated(NULL, f.conn, "alice");

    ov_auth_throttle_record_failure(f.app->throttle, f.conn, NULL, "alice");
    testrun(ov_auth_throttle_has_user(f.app->throttle, "alice"));

    /* the worker of a former connection of the socket */
    ov_app_i_context =
        (Context){.app = f.app, .socket = f.conn, .connection = id + 1};
    ov_app_i_auth_record_authenticated(f.app, f.conn, "alice");
    ov_app_i_context = (Context){0};
    testrun(ov_auth_throttle_has_user(f.app->throttle, "alice"));

    /* the one of the connection */
    ov_app_i_context =
        (Context){.app = f.app, .socket = f.conn, .connection = id};
    ov_app_i_auth_record_authenticated(f.app, f.conn, "alice");
    ov_app_i_context = (Context){0};
    testrun(!ov_auth_throttle_has_user(f.app->throttle, "alice"));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static Input *queued_result(const char *user, const char *ip,
                            ov_ldap_auth_result result) {

    Input *input = calloc(1, sizeof(Input));
    if (!input) return NULL;

    input->auth.request = login_params_msg("q-1", user, NULL);
    input->auth.result = result;
    if (ip)
        ov_value_object_set(input->auth.request, ASYNC_KEY_PEER_IP,
                            ov_value_string(ip));
    return input;
}

/*----------------------------------------------------------------------------*/

/* A result which is queued for a connection when it goes ends the login at
 * the throttle, and is counted if rejected */
static int test_queued_result_of_freed_connection(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    const char *ip = "198.51.100.9";

    ov_app_i_login_end_dropped(NULL, NULL, OV_LDAP_AUTH_REJECTED);
    ov_app_i_login_end_dropped(f.app, NULL, OV_LDAP_AUTH_REJECTED);

    /* granted: the check is ended, nothing is left of it */
    Connection *conn = ov_app_i_connection_create(f.app, -1, 4711, NULL);
    testrun(conn);
    testrun(ov_auth_throttle_begin(f.app->throttle, -1, ip, "carol"));
    testrun(ov_auth_throttle_has_user(f.app->throttle, "carol"));

    Input *input = queued_result("carol", ip, OV_LDAP_AUTH_GRANTED);
    testrun(input && input->auth.request);
    testrun(ov_list_queue_push(conn->inputs, input));

    conn = ov_app_i_connection_free(conn);
    testrun(!ov_auth_throttle_has_user(f.app->throttle, "carol"));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, ip, "carol"));

    /* rejected: counted for the name and the IP the client had */
    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i) {

        conn = ov_app_i_connection_create(f.app, -1, 4712 + i, NULL);
        testrun(conn);
        testrun(ov_auth_throttle_begin(f.app->throttle, -1, ip, "carol"));
        input = queued_result("carol", ip, OV_LDAP_AUTH_REJECTED);
        testrun(input && input->auth.request);
        testrun(ov_list_queue_push(conn->inputs, input));
        conn = ov_app_i_connection_free(conn);
    }

    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, NULL, "carol"));
    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, ip, NULL));

    /* not checked (no LDAP server): no failure */
    for (size_t i = 0; i < 2 * LOGIN_FREE_FAILURES; ++i) {

        conn = ov_app_i_connection_create(f.app, -1, 4750 + i, NULL);
        testrun(conn);
        testrun(ov_auth_throttle_begin(f.app->throttle, -1, "198.51.100.10",
                                       "dora"));
        input = queued_result("dora", "198.51.100.10", OV_LDAP_AUTH_ERROR);
        testrun(ov_list_queue_push(conn->inputs, input));
        conn = ov_app_i_connection_free(conn);
    }

    testrun(!ov_auth_throttle_has_user(f.app->throttle, "dora"));

    /* other input is freed only */
    conn = ov_app_i_connection_create(f.app, -1, 4800, NULL);
    testrun(conn);
    input = calloc(1, sizeof(Input));
    testrun(input);
    testrun(ov_list_queue_push(conn->inputs, input));
    conn = ov_app_i_connection_free(conn);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Checks of user from ip which may be in work at once, begun here */
static size_t begin_all(ov_app *app, const char *ip, const char *user) {

    size_t count = 0;
    while ((count < 1000) && ov_auth_throttle_begin(app->throttle, -1, ip, user))
        count++;
    return count;
}

/*----------------------------------------------------------------------------*/

int test_login_begin_and_end(void) {

    /* The app without io (freed before the app): nothing is refused, there
     * is nobody to answer to */
    ov_app stub = {0};
    stub_app_init(&stub);
    testrun(NULL == login_begin_user(&stub, 5, "alice"));
    stub_app_clear(&stub);

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    Connection *conn = fixture_connection(&f);
    testrun(conn);
    uint64_t id = ov_app_i_connection_id(f.app, f.conn);
    testrun(0 != id);
    testrun(0 == strcmp("127.0.0.1", conn->peer_ip));

    /* a socket which is no connection */
    const char *refused = login_begin_user(f.app, 9999, "alice");
    testrun(refused && (0 == strcmp("connection closed", refused)));

    /* nor for the worker of a former connection of the socket */
    ov_app_i_context =
        (Context){.app = f.app, .socket = f.conn, .connection = id + 1};
    refused = login_begin_user(f.app, f.conn, "alice");
    testrun(refused && (0 == strcmp("connection closed", refused)));
    testrun(!conn->login.pending);
    ov_app_i_context = (Context){0};

    /* others log in with the same name: busy, which is no failure */
    size_t begun = begin_all(f.app, "198.51.100.1", "alice");
    testrun(0 < begun);
    testrun(LOGIN_BUSY == login_begin_user(f.app, f.conn, "alice"));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, f.conn, "127.0.0.1",
                                         "alice"));
    for (size_t i = 0; i < begun; i++)
        ov_auth_throttle_end(f.app->throttle, "198.51.100.1", "alice");

    /* begun for a name, which is kept until the check ends */
    testrun(NULL == login_begin_user(f.app, f.conn, "alice"));
    testrun(conn->login.pending);
    testrun(conn->login.user && (0 == strcmp("alice", conn->login.user)));

    refused = login_begin_user(f.app, f.conn, "bob");
    testrun(refused && (0 == strcmp("login pending", refused)));
    testrun(0 == strcmp("alice", conn->login.user));

    /* the end of some other connection of the socket is not the end here */
    login_end_user(f.app, f.conn, id + 1, NULL, NULL, LOGIN_NOT_CHECKED);
    testrun(conn->login.pending);

    login_end_user(f.app, f.conn, id, "alice", NULL, LOGIN_NOT_CHECKED);
    testrun(!conn->login.pending);
    testrun(NULL == conn->login.user);
    testrun(!ov_auth_throttle_has_user(f.app->throttle, "alice"));

    /* --- a client which closed is counted with the IP it had ------------ */

    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, "10.1.2.3", NULL));

    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i)
        login_end_user(f.app, 9999, 77, "mallory", "10.1.2.3", LOGIN_REJECTED);

    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, "10.1.2.3", NULL));
    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, NULL, "mallory"));

    /* nobody else is */
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, "10.9.9.9",
                                         "alice"));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, f.conn, "127.0.0.1",
                                         "alice"));

    /* without a name the IP given is not one to count for */
    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i) {
        login_end_user(f.app, 9999, 77, NULL, "10.2.2.2", LOGIN_REJECTED);
        login_end_user(f.app, 9999, 77, "", "10.2.2.2", LOGIN_REJECTED);
    }
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, "10.2.2.2", NULL));

    /* nor is a failure with a name and no IP a failure of some IP */
    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i) {
        login_end_user(f.app, 9999, 77, "nadia", NULL, LOGIN_REJECTED);
        login_end_user(f.app, 9999, 77, "nadia", "", LOGIN_REJECTED);
    }
    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, NULL, "nadia"));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, "10.2.2.2", NULL));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, "127.0.0.1",
                                         NULL));

    /* --- a check begun is ended when its connection is closed ----------- */

    size_t limit = begin_all(f.app, "10.3.3.3", "carol");
    testrun(0 < limit);
    testrun(!ov_auth_throttle_begin(f.app->throttle, -1, "10.3.3.3", "carol"));

    ov_value *pending = login_params_msg("b-1", "carol", NULL);
    ov_value_object_set(pending, ASYNC_KEY_PEER_IP, ov_value_string("10.3.3.3"));
    AppAsyncData adata = {.socket = 9999, .value = pending};

    /* nothing to end */
    ov_app_i_login_end_closed(NULL, 9999, 77, &adata);
    ov_app_i_login_end_closed(f.app, 9999, 77, NULL);
    ov_app_i_login_end_closed(f.app, 9999, 77, &(AppAsyncData){0});
    testrun(!ov_auth_throttle_begin(f.app->throttle, -1, "10.3.3.3", "carol"));

    /* one ended, one more may begin */
    ov_app_i_login_end_closed(f.app, 9999, 77, &adata);
    testrun(ov_auth_throttle_begin(f.app->throttle, -1, "10.3.3.3", "carol"));
    testrun(!ov_auth_throttle_begin(f.app->throttle, -1, "10.3.3.3", "carol"));

    /* it was not checked: no failure */
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, "10.3.3.3",
                                         NULL));
    pending = ov_value_free(pending);

    /* --- a peer without a known IP: the connection and the name --------- */

    conn->peer_ip[0] = 0;

    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i) {
        testrun(NULL == login_begin_user(f.app, f.conn, "zoe"));
        login_end_user(f.app, f.conn, id, NULL, NULL, LOGIN_REJECTED);
    }

    refused = login_begin_user(f.app, f.conn, "zoe");
    testrun(refused &&
            (0 == strcmp("too many failed logins, try again later", refused)));
    testrun(!conn->login.pending);

    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "somebody"));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, "127.0.0.1",
                                         NULL));

    /* a login of somebody unknown to the app resets nothing */
    ov_app_i_auth_record_authenticated(NULL, f.conn, "zoe");
    ov_app_i_auth_record_authenticated(f.app, 9999, "zoe");
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "zoe"));

    /* the one of the connection does */
    ov_app_i_auth_record_authenticated(f.app, f.conn, "zoe");
    testrun(!ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "zoe"));
    testrun(NULL == login_begin_user(f.app, f.conn, "zoe"));
    login_end_user(f.app, f.conn, id, NULL, NULL, LOGIN_GRANTED);

    /* failures recorded for a socket which is no connection are the ones
     * of the name only */
    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i)
        ov_app_i_auth_throttle_record_failure(f.app, 9999, "oscar");
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, 9999, "oscar"));
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "oscar"));
    testrun(!ov_app_i_auth_throttle_is_blocked(f.app, 9999, "zoe"));
    testrun(!ov_app_i_auth_throttle_is_blocked(f.app, f.conn, "zoe"));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_pending_request_data(void) {

    /* What is kept of a request until its password is checked */

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    Connection *conn = fixture_connection(&f);
    testrun(conn);
    uint64_t id = ov_app_i_connection_id(f.app, f.conn);

    /* the client claims to be somebody else, somewhere else */
    ov_value *msg = login_params_msg("q-1", "alice", "secret");
    ov_value_object_set(ov_value_api_get_parameter(msg), "session",
                        ov_value_string("session-id"));
    ov_value_object_set(msg, ASYNC_KEY_PEER_IP, ov_value_string("6.6.6.6"));
    ov_value_object_set(msg, ASYNC_KEY_CONNECTION, ov_value_int(1));
    ov_value_object_set(msg, ASYNC_KEY_DOMAIN, ov_value_string("evil"));

    testrun(set_async(f.app, "q-1", f.conn, msg));
    testrun(!set_async(f.app, "q-1", f.conn, msg));

    AppAsyncData data = ov_app_i_async_unset(f.app->async, "q-1");
    testrun(data.value);
    testrun(f.conn == data.socket);
    testrun(0 == ov_string_compare(
                     "127.0.0.1", ov_value_get_string(ov_value_object_get(
                                      data.value, ASYNC_KEY_PEER_IP))));
    testrun((int64_t)id == ov_value_get_int(ov_value_object_get(
                               data.value, ASYNC_KEY_CONNECTION)));
    /* (plain TCP: the connection has no domain) */
    const char *domain = ov_value_get_string(
        ov_value_object_get(data.value, ASYNC_KEY_DOMAIN));
    testrun(!domain || (0 == domain[0]));
    testrun(NULL == ov_value_pointer_get(data.value, "/parameter/password"));
    testrun(NULL == ov_value_pointer_get(data.value, "/parameter/session"));
    testrun(0 == ov_string_compare("alice",
                                   ov_value_get_string(ov_value_pointer_get(
                                       data.value, "/parameter/user"))));

    /* the request of the caller is not changed */
    testrun(0 == ov_string_compare("secret",
                                   ov_value_get_string(ov_value_pointer_get(
                                       msg, "/parameter/password"))));
    ov_app_i_async_data_clear(&data);
    testrun(NULL == data.value);

    /* the domain is the one of the connection the thread works for */
    ov_app_i_context = (Context){
        .app = f.app, .socket = f.conn, .connection = id, .domain = "domain1"};
    testrun(0 == ov_string_compare("domain1",
                                   ov_app_i_socket_domain(f.app, f.conn)));
    testrun(set_async(f.app, "q-2", f.conn, msg));
    ov_app_i_context = (Context){0};
    domain = ov_app_i_socket_domain(f.app, f.conn);
    testrun(!domain || (0 == domain[0]));

    data = ov_app_i_async_unset(f.app->async, "q-2");
    testrun(0 == ov_string_compare(
                     "domain1", ov_value_get_string(ov_value_object_get(
                                    data.value, ASYNC_KEY_DOMAIN))));
    ov_app_i_async_data_clear(&data);

    /* no IP known, none kept */
    conn->peer_ip[0] = 0;
    testrun(set_async(f.app, "q-3", f.conn, msg));
    data = ov_app_i_async_unset(f.app->async, "q-3");
    testrun(data.value);
    testrun(NULL == ov_value_object_get(data.value, ASYNC_KEY_PEER_IP));
    ov_app_i_async_data_clear(&data);

    /* a socket which is no connection: neither id nor IP */
    testrun(set_async(f.app, "q-4", 9999, msg));
    data = ov_app_i_async_unset(f.app->async, "q-4");
    testrun(data.value);
    testrun(9999 == data.socket);
    testrun(NULL == ov_value_object_get(data.value, ASYNC_KEY_PEER_IP));
    testrun(NULL == ov_value_object_get(data.value, ASYNC_KEY_CONNECTION));
    ov_app_i_async_data_clear(&data);

    /* the worker of a former connection of the socket: not its IP */
    conn->peer_ip[0] = '9';
    ov_app_i_context =
        (Context){.app = f.app, .socket = f.conn, .connection = id + 1};
    testrun(set_async(f.app, "q-4b", f.conn, msg));
    ov_app_i_context = (Context){0};
    conn->peer_ip[0] = 0;
    data = ov_app_i_async_unset(f.app->async, "q-4b");
    testrun(data.value);
    testrun(NULL == ov_value_object_get(data.value, ASYNC_KEY_PEER_IP));
    testrun((int64_t)(id + 1) == ov_value_get_int(ov_value_object_get(
                                     data.value, ASYNC_KEY_CONNECTION)));
    ov_app_i_async_data_clear(&data);

    /* a timeout without a request answers nobody */
    async_timedout(f.app, (AppAsyncData){.socket = f.conn});

    /* no check possible (no db) for a request which is not pending: nobody
     * is answered; for a pending one the client is, and the login ended */
    ov_app_i_login_check_password(f.app, "q-5", "alice", "secret", false);
    testrun(client_recv_nothing(&f));

    testrun(NULL == login_begin_user(f.app, f.conn, "alice"));
    testrun(set_async(f.app, "q-6", f.conn, msg));
    ov_app_i_login_check_password(f.app, "q-6", "alice", "secret", false);
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
    testrun(0 == strcmp("q-1", ov_value_api_get_uuid(in)));
    char *str = ov_value_json_encode(in);
    testrun(str && (NULL == strstr(str, "secret")));
    testrun(NULL == strstr(str, "session-id"));
    testrun(NULL == strstr(str, ASYNC_KEY_CONNECTION));
    str = ov_data_pointer_free(str);
    in = ov_value_free(in);

    testrun(!conn->login.pending);
    data = ov_app_i_async_unset(f.app->async, "q-6");
    testrun(NULL == data.value);

    msg = ov_value_free(msg);
    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

// the users are changed between the request and its result
static bool request_drops = false;

/* Result of the password check of a request of the client of the fixture */
static ov_value *auth_result(fixture *f, const char *uuid, const char *user,
                             const char *client, ov_ldap_auth_result result) {

    ov_value *msg = ov_value_api_message_create("login", uuid, 0);
    if (client) ov_value_object_set(msg, "client", ov_value_string(client));
    ov_value *par = ov_value_api_set_parameter(msg);
    if (user) ov_value_object_set(par, "user", ov_value_string(user));
    ov_value_object_set(
        msg, ASYNC_KEY_CONNECTION,
        ov_value_int((int64_t)ov_app_i_connection_id(f->app, f->conn)));
    ov_value_object_set(msg, ASYNC_KEY_DROPS,
                        ov_value_int((int64_t)atomic_load(&f->app->drops) -
                                     (request_drops ? 1 : 0)));

    ov_app_i_process_auth_result(
        f->app, (AppAsyncData){.socket = f->conn, .value = msg}, result);

    return client_recv(f);
}

/*----------------------------------------------------------------------------*/

int test_process_auth_result(void) {

    ov_vocs_db *db = app_test_db();
    testrun(db);
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "bob",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));
    // the users of the LDAP checks below are the ones of an import
    testrun(app_test_mark_ldap(db, "domain1", "alice"));
    testrun(app_test_mark_ldap(db, "domain2", "bob"));

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));

    Connection *conn = fixture_connection(&f);
    testrun(conn);
    uint64_t id = ov_app_i_connection_id(f.app, f.conn);

    /* (the IP of the client is not what is tested: without, its failures
     * do not delay the tests which follow) */
    conn->peer_ip[0] = 0;

    /* nothing to work with (the request is freed nevertheless) */
    ov_value *msg = login_params_msg("a-0", "alice", NULL);
    ov_app_i_process_auth_result(
        NULL, (AppAsyncData){.socket = f.conn, .value = msg},
        OV_LDAP_AUTH_GRANTED);
    ov_app_i_process_auth_result(f.app, (AppAsyncData){.socket = f.conn},
                                 OV_LDAP_AUTH_GRANTED);
    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    /* --- without client id: logged in, but there is no session ---------- */

    ov_value *in = auth_result(&f, "a-1", "alice", NULL, OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "a-1"));
    testrun(NULL == ov_value_pointer_get(in, "/response/session"));
    in = ov_value_free(in);

    testrun(ov_app_is_authenticated(f.app, f.conn));
    char *user = ov_app_get_user(f.app, f.conn);
    testrun(user && (0 == strcmp("alice", user)));
    user = ov_data_pointer_free(user);

    ov_value *data = ov_app_i_login_get(f.app, f.conn);
    testrun(NULL == ov_value_object_get(data, "client"));
    data = ov_value_free(data);

    /* with one there is, and the client is kept for the logout */
    in = auth_result(&f, "a-2", "alice", "client-9", OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "a-2"));
    const char *session =
        ov_value_get_string(ov_value_pointer_get(in, "/response/session"));
    testrun(session);
    testrun(session_verify(f.app, "client-9", "alice", session));
    in = ov_value_free(in);

    data = ov_app_i_login_get(f.app, f.conn);
    testrun(0 == ov_string_compare("client-9",
                                   ov_value_get_string(
                                       ov_value_object_get(data, "client"))));
    data = ov_value_free(data);

    /* --- LDAP without a domain: of which one bob is cannot be told ------ */

    f.app->config.ldap.enabled = true;
    f.app->config.ldap.config.domain[0] = 0;

    in = auth_result(&f, "d-1", "bob", "c", OV_LDAP_AUTH_GRANTED);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    ov_auth_throttle_connection_closed(f.app->throttle, f.conn);

    // unless there is just one
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_DOMAIN, "domain2"));
    in = auth_result(&f, "d-1b", "alice", "c", OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "d-1b"));
    in = ov_value_free(in);
    user = ov_app_get_user(f.app, f.conn);
    testrun(user && (0 == strcmp("alice", user)));
    user = ov_data_pointer_free(user);

    in = auth_result(&f, "d-2", "nobody", "c", OV_LDAP_AUTH_GRANTED);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == strcmp("d-2", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);

    /* refused: the login of alice is gone too */
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(NULL == ov_app_get_user(f.app, f.conn));

    /* granted for nobody */
    in = auth_result(&f, "d-2b", NULL, "c", OV_LDAP_AUTH_GRANTED);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    ov_auth_throttle_connection_closed(f.app->throttle, f.conn);

    /* with a domain: bob is none of it */
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "bob",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));
    testrun(app_test_mark_ldap(db, "domain2", "bob"));
    snprintf(f.app->config.ldap.config.domain,
             sizeof(f.app->config.ldap.config.domain), "%s", "domain1");
    in = auth_result(&f, "d-3", "bob", "c", OV_LDAP_AUTH_GRANTED);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* a local user (not of the import) was checked against the DB, not
     * LDAP (ov_auth_authenticate_password): of any domain */
    ov_auth_throttle_connection_closed(f.app->throttle, f.conn);
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "carol",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));
    in = auth_result(&f, "d-3b", "carol", "c", OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "d-3b"));
    in = ov_value_free(in);
    testrun(ov_app_logout(f.app, f.conn));

    /* a rejected one stays rejected, whoever it is */
    ov_auth_throttle_connection_closed(f.app->throttle, f.conn);
    in = auth_result(&f, "d-4", "alice", "c", OV_LDAP_AUTH_REJECTED);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* the password was changed while the former one was checked: whoever
     * did it found no login to be closed */
    f.app->config.ldap.enabled = false;
    ov_auth_throttle_connection_closed(f.app->throttle, f.conn);
    request_drops = true;
    testrun(ov_app_drop_user(f.app, "alice"));
    in = auth_result(&f, "d-6", "alice", "c", OV_LDAP_AUTH_GRANTED);
    testrun(is_error(in, OV_ERROR_CODE_AUTH_BUSY));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    request_drops = false;

    // the next one is checked against the new one
    in = auth_result(&f, "d-7", "alice", "c", OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "d-7"));
    in = ov_value_free(in);

    // the same for a session
    const int64_t drops = (int64_t)atomic_load(&f.app->drops);
    testrun(!login_outdated(f.app, f.conn, "alice", drops));
    testrun(ov_app_is_authenticated(f.app, f.conn));
    ov_id kept_session = {0};
    testrun(ov_app_i_session_init(f.app, "c", "alice", kept_session));
    testrun(login_outdated(f.app, f.conn, "alice", drops - 1));
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(!session_verify(f.app, "c", "alice", kept_session));

    in = auth_result(&f, "d-8", "alice", "c", OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "d-8"));
    in = ov_value_free(in);

    // another connection of the same socket is not closed
    testrun(ov_app_i_close_connection(f.app, f.conn, id + 1000));
    testrun(id == ov_io_get_connection_id(f.app->config.io, f.conn));
    testrun(ov_app_logout(f.app, f.conn));
    f.app->config.ldap.enabled = true;

    /* without db there is nobody to compare with: LDAP decides */
    ov_vocs_db *kept = f.app->config.db;
    f.app->config.db = NULL;
    in = auth_result(&f, "d-5", "nobody", "c", OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "d-5"));
    in = ov_value_free(in);
    f.app->config.db = kept;

    f.app->config.ldap.enabled = false;
    testrun(ov_app_logout(f.app, f.conn));

    /* --- the connection is gone: nobody is logged in or answered -------- */

    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, "10.4.4.4", NULL));

    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i) {

        msg = login_params_msg("g-1", "dave", NULL);
        ov_value_object_set(msg, ASYNC_KEY_CONNECTION,
                            ov_value_int((int64_t)id + 1000));
        ov_value_object_set(msg, ASYNC_KEY_PEER_IP,
                            ov_value_string("10.4.4.4"));
        ov_app_i_process_auth_result(
            f.app, (AppAsyncData){.socket = f.conn, .value = msg},
            OV_LDAP_AUTH_REJECTED);
    }

    /* its failures are counted nevertheless, for the IP it had */
    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, "10.4.4.4", NULL));
    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, NULL, "dave"));

    /* a granted one is no failure, and no login of whoever has the socket */
    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i) {

        msg = login_params_msg("g-2", "erin", NULL);
        ov_value_object_set(msg, ASYNC_KEY_CONNECTION,
                            ov_value_int((int64_t)id + 1000));
        ov_value_object_set(msg, ASYNC_KEY_PEER_IP,
                            ov_value_string("10.5.5.5"));
        ov_app_i_process_auth_result(
            f.app, (AppAsyncData){.socket = f.conn, .value = msg},
            OV_LDAP_AUTH_GRANTED);
    }

    testrun(client_recv_nothing(&f));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, "10.5.5.5", NULL));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, NULL, "erin"));
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cb_auth_result(void) {

    /* The result of a check done by another thread (LDAP calls back within
     * the event loop): it is input of the connection, processed by its
     * worker */

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    cb_auth_result(NULL, "r-0", OV_LDAP_AUTH_GRANTED);
    cb_auth_result(f.app, NULL, OV_LDAP_AUTH_GRANTED);
    cb_auth_result(f.app, "unknown", OV_LDAP_AUTH_GRANTED);
    testrun(client_recv_nothing(&f));
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* granted */
    ov_value *msg = login_params_msg("r-1", "alice", "secret");
    testrun(set_async(f.app, "id-1", f.conn, msg));
    msg = ov_value_free(msg);

    cb_auth_result(f.app, "id-1", OV_LDAP_AUTH_GRANTED);

    ov_value *in = client_recv(&f);
    testrun(is_success(in, "r-1"));
    testrun(ov_value_get_string(ov_value_pointer_get(in, "/response/session")));
    // without MFA: nothing to follow
    testrun(NULL == ov_value_pointer_get(in, "/response/mfa_required"));
    char *str = ov_value_json_encode(in);
    testrun(str && (NULL == strstr(str, ASYNC_KEY_CONNECTION)));
    testrun(NULL == strstr(str, ASYNC_KEY_PEER_IP));
    str = ov_data_pointer_free(str);
    in = ov_value_free(in);

    testrun(ov_app_is_authenticated(f.app, f.conn));
    char *user = ov_app_get_user(f.app, f.conn);
    testrun(user && (0 == strcmp("alice", user)));
    user = ov_data_pointer_free(user);

    /* taken: a second result of the same check is none */
    cb_auth_result(f.app, "id-1", OV_LDAP_AUTH_REJECTED);
    testrun(ov_app_is_authenticated(f.app, f.conn));

    /* rejected: answered, and the former login is gone */
    msg = login_params_msg("r-2", "alice", "wrong");
    testrun(set_async(f.app, "id-2", f.conn, msg));
    msg = ov_value_free(msg);

    cb_auth_result(f.app, "id-2", OV_LDAP_AUTH_REJECTED);

    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == strcmp("r-2", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* called by the worker of the connection itself (the db answered):
     * processed at once */
    msg = login_params_msg("r-2b", "alice", "secret");
    testrun(set_async(f.app, "id-2b", f.conn, msg));
    msg = ov_value_free(msg);

    ov_app_i_context =
        (Context){.app = f.app,
                  .socket = f.conn,
                  .connection = ov_app_i_connection_id(f.app, f.conn)};
    cb_auth_result(f.app, "id-2b", OV_LDAP_AUTH_GRANTED);
    testrun(ov_app_is_authenticated(f.app, f.conn));
    ov_app_i_context = (Context){0};

    in = client_recv(&f);
    testrun(is_success(in, "r-2b"));
    in = ov_value_free(in);

    /* --- the client closed before the result came ----------------------- */

    char id[32] = {0};

    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i) {

        snprintf(id, sizeof(id), "gone-%zu", i);
        msg = login_params_msg("r-3", "frank", "x");
        testrun(set_async(f.app, id, f.conn, msg));
        msg = ov_value_free(msg);
    }

    msg = login_params_msg("r-4", "grace", "x");
    testrun(set_async(f.app, "gone-granted", f.conn, msg));
    msg = ov_value_free(msg);

    close(f.client);
    f.client = -1;
    testrun(run_until_closed(&f));
    testrun(0 == ov_app_i_connection_id(f.app, f.conn));

    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, NULL, "frank"));

    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i) {

        snprintf(id, sizeof(id), "gone-%zu", i);
        cb_auth_result(f.app, id, OV_LDAP_AUTH_REJECTED);

        AppAsyncData left = ov_app_i_async_unset(f.app->async, id);
        testrun(NULL == left.value);
    }

    /* counted for the name and for the IP the client had */
    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, NULL, "frank"));
    testrun(ov_auth_throttle_is_blocked(f.app->throttle, -1, "127.0.0.1", NULL));

    cb_auth_result(f.app, "gone-granted", OV_LDAP_AUTH_GRANTED);
    AppAsyncData left = ov_app_i_async_unset(f.app->async, "gone-granted");
    testrun(NULL == left.value);
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, NULL, "grace"));
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(NULL == ov_app_i_auth_password_user(f.app, f.conn));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Login of user, both factors passed */
static void data_set_user(ov_app *app, int socket, const char *user) {

    ov_value *data = ov_app_i_login_get(app, socket);
    ov_value_object_set(data, AUTH_KEY_USER, ov_value_string(user));
    ov_value_object_set(data, AUTH_KEY_PASSWORD, ov_value_true());
    ov_value_object_set(data, AUTH_KEY_MFA, ov_value_true());
    ov_app_i_login_set(app, socket, &data);
    ov_value_free(data);
}

/*----------------------------------------------------------------------------*/

int test_login_update_refused(void) {

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));

    ov_id sid = {0};
    testrun(ov_app_i_session_init(f.app, "client-1", "alice", sid));
    char session[128] = {0};
    snprintf(session, sizeof(session), "%s", sid);

    /* --- with MFA a session is updated by whoever is logged in only ----- */

    f.app->config.mfa = true;

    ov_value *msg = update_msg("w-1", "client-1", "alice", session);
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    ov_value *in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == strcmp("w-1", ov_value_api_get_uuid(in)));
    char *str = ov_value_json_encode(in);
    testrun(str && (NULL == strstr(str, session)));
    str = ov_data_pointer_free(str);
    in = ov_value_free(in);

    /* the password alone is no login */
    set_flags(f.app, f.conn, true, false, NULL);
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);

    /* both factors, of another user: the session of alice is not kept
     * alive by bob, who knows it */
    data_set_user(f.app, f.conn, "bob");
    testrun(ov_app_is_authenticated(f.app, f.conn));
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(session_verify(f.app, "client-1", "alice", session));

    data_set_user(f.app, f.conn, "alice");
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    in = client_recv(&f);
    testrun(is_success(in, "w-1"));
    testrun(0 == ov_string_compare("alice",
                                   ov_value_get_string(ov_value_pointer_get(
                                       in, "/response/user"))));
    in = ov_value_free(in);
    msg = ov_value_free(msg);

    /* With MFA the session of alice renews the login of alice only: who
     * is logged in as somebody else is asked for the password (which the
     * session is not), and logged out */
    data_set_user(f.app, f.conn, "bob");
    testrun(ov_app_is_authenticated(f.app, f.conn));
    msg = relogin_msg("w-1b", "client-1", "alice", session);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == strcmp("w-1b", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(session_verify(f.app, "client-1", "alice", session));
    ov_auth_throttle_connection_closed(f.app->throttle, f.conn);
    ov_auth_throttle_record_success(f.app->throttle, -1, NULL, "alice", true);

    /* as alice it does */
    data_set_user(f.app, f.conn, "alice");
    msg = relogin_msg("w-1c", "client-1", "alice", session);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_success(in, "w-1c"));
    snprintf(session, sizeof(session), "%s",
             ov_value_get_string(ov_value_pointer_get(in, "/response/session")));
    in = ov_value_free(in);
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(session_verify(f.app, "client-1", "alice", session));

    f.app->config.mfa = false;
    testrun(ov_app_logout(f.app, f.conn));
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* (logged out: the session of the client went with it) */
    testrun(!session_verify(f.app, "client-1", "alice", session));
    testrun(ov_app_i_session_init(f.app, "client-1", "alice", sid));
    snprintf(session, sizeof(session), "%s", sid);

    /* --- the user of a session is gone: so are its sessions ------------- */

    ov_id gid = {0};
    testrun(ov_app_i_session_init(f.app, "client-2", "ghost", gid));
    char ghost[128] = {0};
    snprintf(ghost, sizeof(ghost), "%s", gid);
    testrun(session_verify(f.app, "client-2", "ghost", ghost));
    testrun(!session_user_exists(f.app, "ghost"));
    testrun(!session_verify(f.app, "client-2", "ghost", ghost));
    testrun(session_user_exists(f.app, "alice"));
    testrun(session_verify(f.app, "client-1", "alice", session));

    /* gone, and without any session: nothing dropped, still nobody */
    testrun(!session_user_exists(f.app, "ghost"));
    testrun(session_verify(f.app, "client-1", "alice", session));

    testrun(ov_app_i_session_init(f.app, "client-2", "ghost", gid));
    snprintf(ghost, sizeof(ghost), "%s", gid);

    msg = update_msg("w-2", "client-2", "ghost", ghost);
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
    in = ov_value_free(in);
    testrun(!session_verify(f.app, "client-2", "ghost", ghost));
    testrun(0 == ov_app_drop_sessions(f.app, "ghost"));

    /* nor is such a session a login: the password is asked for, and there
     * is none for nobody */
    testrun(ov_app_i_session_init(f.app, "client-2", "ghost", gid));
    snprintf(ghost, sizeof(ghost), "%s", gid);

    msg = relogin_msg("w-3", "client-2", "ghost", ghost);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == strcmp("w-3", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(0 == ov_app_drop_sessions(f.app, "ghost"));

    /* a session without the client it is one of is none either */
    msg = relogin_msg("w-4", "client-1", "alice", session);
    ov_value_object_del(msg, "client");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(session_verify(f.app, "client-1", "alice", session));

    /* --- too many failures of the name: not even the right session ------ */

    ov_auth_throttle_connection_closed(f.app->throttle, f.conn);
    testrun(!ov_app_i_auth_throttle_is_blocked(f.app, 9999, "alice"));
    for (size_t i = 0; i < LOGIN_FREE_FAILURES; ++i)
        ov_app_i_auth_throttle_record_failure(f.app, 9999, "alice");
    testrun(ov_app_i_auth_throttle_is_blocked(f.app, 9999, "alice"));

    msg = update_msg("w-5", "client-1", "alice", session);
    cb_event_login_update(f.app, "login_update", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == ov_string_compare("too many failed logins, try again later",
                                   ov_value_api_get_error_desc(in)));
    in = ov_value_free(in);

    msg = relogin_msg("w-6", "client-1", "alice", session);
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* the session is not used up by that */
    testrun(session_verify(f.app, "client-1", "alice", session));

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_helpers(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    ov_id sid = {0};
    ov_id renewed = {0};

    testrun(NULL == session_key(NULL, "alice"));
    testrun(NULL == session_key("client-1", NULL));

    /* no session without client or user */
    testrun(!ov_app_i_session_init(f.app, NULL, "alice", sid));
    testrun(!ov_app_i_session_init(f.app, "client-1", NULL, sid));
    testrun(ov_app_i_session_init(f.app, "client-1", "alice", sid));

    testrun(session_verify(f.app, "client-1", "alice", sid));
    testrun(!session_verify(f.app, NULL, "alice", sid));
    testrun(!session_verify(f.app, "client-1", NULL, sid));
    testrun(!session_verify(f.app, "client-2", "alice", sid));
    testrun(!session_verify(f.app, "client-1", "bob", sid));

    testrun(session_update(f.app, "client-1", "alice", sid));
    testrun(!session_update(f.app, NULL, "alice", sid));
    testrun(!session_update(f.app, "client-1", "alice", "other"));

    testrun(!session_renew(f.app, NULL, "alice", sid, renewed));
    testrun(!session_renew(f.app, "client-1", "alice", "other", renewed));
    testrun(session_verify(f.app, "client-1", "alice", sid));
    testrun(session_renew(f.app, "client-1", "alice", sid, renewed));
    testrun(0 != strcmp(sid, renewed));
    testrun(!session_verify(f.app, "client-1", "alice", sid));
    testrun(session_verify(f.app, "client-1", "alice", renewed));

    /* nothing deleted without the client, or for another one */
    session_delete(f.app, NULL, "alice");
    session_delete(f.app, "client-2", "alice");
    testrun(session_verify(f.app, "client-1", "alice", renewed));
    session_delete(f.app, "client-1", "alice");
    testrun(!session_verify(f.app, "client-1", "alice", renewed));

    /* without db each user of a session exists */
    testrun(session_user_exists(f.app, "anybody"));

    /* --- logout ---------------------------------------------------------- */

    /* nobody logged in: nothing to drop, which is no failure */
    testrun(ov_app_logout(f.app, 777));
    testrun(!ov_app_is_authenticated(f.app, 777));

    /* logged in without a name (data set by flags only): nobody */
    set_flags(f.app, f.conn, true, true, NULL);
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(NULL == ov_app_get_user(f.app, f.conn));

    /* the session of the client logged out is deleted, no other */
    char session[128] = {0};
    testrun(grant_login(&f, "h-1", "alice", session, sizeof(session)));
    testrun(session_verify(f.app, "client-1", "alice", session));
    testrun(ov_app_i_session_init(f.app, "client-2", "alice", sid));

    uint64_t id = ov_app_i_connection_id(f.app, f.conn);

    /* not on behalf of a connection which is closed */
    ov_app_i_context =
        (Context){.app = f.app, .socket = f.conn, .connection = id + 1};
    testrun(!auth_reset_socket(f.app, f.conn));
    testrun(!ov_app_logout(f.app, f.conn));
    ov_app_i_context = (Context){0};
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(session_verify(f.app, "client-1", "alice", session));

    testrun(!auth_reset_socket(NULL, f.conn));

    testrun(ov_app_logout(f.app, f.conn));
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(NULL == ov_app_get_user(f.app, f.conn));
    testrun(!session_verify(f.app, "client-1", "alice", session));
    testrun(session_verify(f.app, "client-2", "alice", sid));

    /* a reset is no logout: the session stays */
    testrun(grant_login(&f, "h-2", "alice", session, sizeof(session)));
    testrun(auth_reset_socket(f.app, f.conn));
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(session_verify(f.app, "client-1", "alice", session));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static AppMessage *login_message(fixture *f, int type, uint64_t connection,
                                 const char *id, const char *user,
                                 const char *password) {

    AppMessage *amsg = ov_app_i_message_create(type, f->conn, connection);
    if (!amsg) return NULL;

    amsg->id = ov_string_dup(id);
    amsg->user = ov_string_dup(user);
    amsg->password = ov_string_dup(password);
    return amsg;
}

/*----------------------------------------------------------------------------*/

int test_login_messages(void) {

    /* The messages a login is forwarded with, to the login threads or (for
     * LDAP) to the event loop */

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));

    Connection *conn = fixture_connection(&f);
    testrun(conn);
    uint64_t id = ov_app_i_connection_id(f.app, f.conn);

    /* --- login threads --------------------------------------------------- */

    /* not for them */
    AppMessage *amsg = login_message(&f, APP_MSG_LOGIN, id, "m-0", "alice", "x");
    testrun(!ov_app_i_handle_in_login_thread(NULL, &amsg->public));
    amsg = login_message(&f, APP_MSG_SEND, id, "m-0", "alice", "x");
    testrun(!ov_app_i_handle_in_login_thread(f.app->login.tloop, &amsg->public));
    ov_thread_message *foreign =
        ov_thread_message_standard_create(APP_MSG_LOGIN, ov_value_object());
    testrun(foreign);
    testrun(!ov_app_i_handle_in_login_thread(f.app->login.tloop, foreign));
    testrun(0 == atomic_load(&f.app->login.queued));

    /* the connection is closed meanwhile: not checked, nothing pending
     * left, and the check begun for the name is ended */
    size_t limit = begin_all(f.app, "10.6.6.6", "heidi");
    testrun(0 < limit);

    ov_value *msg = login_params_msg("m-1", "heidi", NULL);
    ov_value_object_set(msg, ASYNC_KEY_PEER_IP, ov_value_string("10.6.6.6"));
    testrun(ov_app_i_async_set(
        f.app->async, "m-1",
        (AppAsyncData){.socket = f.conn, .value = msg}, 5000000));

    atomic_store(&f.app->login.queued, 1);
    amsg = login_message(&f, APP_MSG_LOGIN, id + 1, "m-1", "heidi", "secret");
    testrun(ov_app_i_handle_in_login_thread(f.app->login.tloop, &amsg->public));
    testrun(0 == atomic_load(&f.app->login.queued));

    AppAsyncData left = ov_app_i_async_unset(f.app->async, "m-1");
    testrun(NULL == left.value);
    testrun(ov_auth_throttle_begin(f.app->throttle, -1, "10.6.6.6", "heidi"));
    testrun(!ov_auth_throttle_begin(f.app->throttle, -1, "10.6.6.6", "heidi"));

    /* closed, and nothing pending: nothing to end */
    atomic_store(&f.app->login.queued, 1);
    amsg = login_message(&f, APP_MSG_LOGIN, id + 1, "m-2", "heidi", "secret");
    testrun(ov_app_i_handle_in_login_thread(f.app->login.tloop, &amsg->public));
    testrun(!ov_auth_throttle_begin(f.app->throttle, -1, "10.6.6.6", "heidi"));

    /* --- LDAP: checked within the loop ---------------------------------- */

    /* The app and its auth with LDAP, as one with ldap enabled: a fake
     * directory answers with the passwords of the db. alice is a user of
     * the import, the auth routes her to LDAP as the app does. */
    ov_ldap *former_ldap =
        ov_auth_i_swap_ldap(f.app->auth, app_test_fake_ldap(db));
    testrun(NULL == former_ldap);
    f.app->config.ldap.enabled = true;
    testrun(app_test_set_ldap(db, "domain1", "alice", true));
    testrun(ov_auth_uses_ldap(f.app->auth, "alice"));

    /* the request of a connection closed meanwhile is dropped, its check
     * ended */
    msg = login_params_msg("m-3", "heidi", NULL);
    ov_value_object_set(msg, ASYNC_KEY_PEER_IP, ov_value_string("10.6.6.6"));
    testrun(ov_app_i_async_set(
        f.app->async, "m-3",
        (AppAsyncData){.socket = f.conn, .value = msg}, 5000000));

    atomic_store(&f.app->login.queued, 1);
    amsg = login_message(&f, APP_MSG_LDAP, id + 1, "m-3", "heidi", "secret");
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    testrun(0 == atomic_load(&f.app->login.queued));

    left = ov_app_i_async_unset(f.app->async, "m-3");
    testrun(NULL == left.value);
    testrun(ov_auth_throttle_begin(f.app->throttle, -1, "10.6.6.6", "heidi"));

    /* too late: not checked, answered with a timeout */
    msg = login_params_msg("m-4", "alice", "secret");
    testrun(set_async(f.app, "m-4", f.conn, msg));
    msg = ov_value_free(msg);

    atomic_store(&f.app->login.queued, 1);
    amsg = login_message(&f, APP_MSG_LDAP, id, "m-4", "alice", "secret");
    amsg->deadline_usec = ov_time_get_current_time_usecs() - 1;
    testrun(ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    testrun(0 == atomic_load(&f.app->login.queued));
    ov_value *timedout = NULL;
    for (size_t i = 0; !timedout && (i < 10); ++i) timedout = client_recv(&f);
    testrun(is_error(timedout, OV_ERROR_TIMEOUT));
    timedout = ov_value_free(timedout);
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    left = ov_app_i_async_unset(f.app->async, "m-4");
    testrun(NULL == left.value);
    testrun(0 == f.app->login.late_count);

    /* in time: checked and answered */
    msg = login_params_msg("m-5", "alice", "secret");
    testrun(set_async(f.app, "m-5", f.conn, msg));
    msg = ov_value_free(msg);

    atomic_store(&f.app->login.queued, 1);
    amsg = login_message(&f, APP_MSG_LDAP, id, "m-5", "alice", "secret");
    amsg->deadline_usec = ov_time_get_current_time_usecs() + 5000000;
    testrun(ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    testrun(0 == atomic_load(&f.app->login.queued));

    ov_value *in = client_recv(&f);
    testrun(is_success(in, "m-5"));
    in = ov_value_free(in);
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(ov_app_logout(f.app, f.conn));

    /* without a deadline: checked whenever it is its turn */
    msg = login_params_msg("m-5b", "alice", "wrong");
    testrun(set_async(f.app, "m-5b", f.conn, msg));
    msg = ov_value_free(msg);

    atomic_store(&f.app->login.queued, 1);
    amsg = login_message(&f, APP_MSG_LDAP, id, "m-5b", "alice", "wrong");
    testrun(ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == strcmp("m-5b", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));

    /* --- the whole way with LDAP ----------------------------------------- */

    // alice is a local user again
    testrun(app_test_set_ldap(db, "domain1", "alice", false));
    testrun(!ov_auth_uses_ldap(f.app->auth, "alice"));

    /* a user of the DB is checked by a worker, also with LDAP on: its slow
     * hash is not one of the loop */
    msg = login_params_msg("m-5c", "alice", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    /* queued for the worker, which may have taken it already (it counts
     * it off as it starts): pending until the loop of this thread answers */
    testrun(1 >= atomic_load(&f.app->login.queued));
    testrun(conn->login.pending);
    in = client_recv(&f);
    testrun(is_success(in, "m-5c"));
    in = ov_value_free(in);
    testrun(0 == atomic_load(&f.app->login.queued));
    testrun(ov_app_logout(f.app, f.conn));

    // one of the import of LDAP (the fake directory of the auth)
    testrun(app_test_mark_ldap(db, "domain1", "alice"));

    /* called within the loop: checked at once */
    msg = login_params_msg("m-6", "alice", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    testrun(0 == atomic_load(&f.app->login.queued));
    in = client_recv(&f);
    testrun(is_success(in, "m-6"));
    in = ov_value_free(in);
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(!conn->login.pending);
    testrun(ov_app_logout(f.app, f.conn));

    msg = login_params_msg("m-7", "alice", "wrong");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == strcmp("m-7", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);
    testrun(!ov_app_is_authenticated(f.app, f.conn));
    testrun(!conn->login.pending);

    /* called by a worker: forwarded to the loop, which checks and answers */
    ov_app_i_context = (Context){.app = f.app, .socket = f.conn, .connection = id};
    f.app->has_loop_thread = false;
    msg = login_params_msg("m-8", "alice", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    f.app->has_loop_thread = true;
    ov_app_i_context = (Context){0};

    testrun(1 == atomic_load(&f.app->login.queued));
    testrun(conn->login.pending);

    in = client_recv(&f);
    testrun(is_success(in, "m-8"));
    testrun(ov_value_get_string(ov_value_pointer_get(in, "/response/session")));
    in = ov_value_free(in);
    testrun(0 == atomic_load(&f.app->login.queued));
    testrun(!conn->login.pending);
    testrun(ov_app_is_authenticated(f.app, f.conn));

    f.app->config.ldap.enabled = false;
    testrun(app_test_fake_ldap(db) ==
            ov_auth_i_swap_ldap(f.app->auth, former_ldap));
    testrun(app_test_set_ldap(db, "domain1", "alice", false));
    testrun(ov_app_logout(f.app, f.conn));

    /* --- limits of the time a login may take ----------------------------- */

    /* no end of time: the deadline does not wrap to one in the past */
    f.app->config.limits.response_usec = UINT64_MAX;
    msg = login_params_msg("m-9", "alice", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_success(in, "m-9"));
    in = ov_value_free(in);
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(ov_app_logout(f.app, f.conn));

    /* the time of a response is the one of a login, if that is longer */
    f.app->config.limits.response_usec = 60000000;
    f.app->config.limits.login_usec = 1;
    msg = login_params_msg("m-10", "alice", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    in = client_recv(&f);
    testrun(is_success(in, "m-10"));
    in = ov_value_free(in);
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(0 == atomic_load(&f.app->login.queued));

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_login_backend_changed(void) {

    /* An LDAP import changed the backend of a user between the routing of
     * its login and the check: not checked (neither a slow hash within the
     * loop nor LDAP within a worker), answered with a processing error, and
     * no failure of the throttle */

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));

    Connection *conn = fixture_connection(&f);
    testrun(conn);
    uint64_t id = ov_app_i_connection_id(f.app, f.conn);
    char ip[OV_HOST_NAME_MAX] = {0};
    snprintf(ip, sizeof(ip), "%s", conn->peer_ip);
    testrun(ip[0]);

    ov_ldap *former_ldap =
        ov_auth_i_swap_ldap(f.app->auth, app_test_fake_ldap(db));
    testrun(NULL == former_ldap);
    f.app->config.ldap.enabled = true;

    /* the internal check refuses a routing which is no longer the one of
     * the user, without a callback */
    testrun(!ov_auth_uses_ldap(f.app->auth, "alice"));
    testrun(!ov_auth_i_authenticate_password(f.app->auth, "x-0", "alice",
                                             "secret", true,
                                             (ov_ldap_auth_callback){0}));

    /* more than the free failures of the throttle: none is counted */
    for (size_t i = 0; i < 2 * OV_AUTH_THROTTLE_DEFAULT_FREE_FAILURES; ++i) {

        char uuid[32] = {0};
        snprintf(uuid, sizeof(uuid), "x-%zu", i + 1);

        /* routed to LDAP (the loop), a local user of the DB meanwhile */
        testrun(login_begin_user(f.app, f.conn, "alice") == NULL);
        testrun(conn->login.pending);

        ov_value *msg = login_params_msg(uuid, "alice", "secret");
        testrun(set_async(f.app, uuid, f.conn, msg));
        msg = ov_value_free(msg);

        atomic_store(&f.app->login.queued, 1);
        AppMessage *amsg =
            login_message(&f, APP_MSG_LDAP, id, uuid, "alice", "secret");
        amsg->deadline_usec = ov_time_get_current_time_usecs() + 5000000;
        testrun(ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
        testrun(0 == atomic_load(&f.app->login.queued));

        ov_value *in = client_recv(&f);
        testrun(is_error(in, OV_ERROR_CODE_PROCESSING_ERROR));
        testrun(0 == strcmp(uuid, ov_value_api_get_uuid(in)));
        in = ov_value_free(in);

        testrun(!ov_app_is_authenticated(f.app, f.conn));
        testrun(!conn->login.pending);
        AppAsyncData left = ov_app_i_async_unset(f.app->async, uuid);
        testrun(NULL == left.value);
    }

    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, ip, NULL));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, -1, NULL, "alice"));
    testrun(!ov_auth_throttle_is_blocked(f.app->throttle, f.conn, NULL, NULL));

    /* the next one, routed as the user is now, is checked */
    ov_value *msg = login_params_msg("x-ok", "alice", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    msg = ov_value_free(msg);
    ov_value *in = client_recv(&f);
    testrun(is_success(in, "x-ok"));
    in = ov_value_free(in);
    testrun(ov_app_is_authenticated(f.app, f.conn));
    testrun(ov_app_logout(f.app, f.conn));

    f.app->config.ldap.enabled = false;
    testrun(app_test_fake_ldap(db) ==
            ov_auth_i_swap_ldap(f.app->auth, former_ldap));

    fixture_teardown(&f);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

int test_internal_helpers(void) {

    /* secrets are wiped and removed, whatever else the object holds */
    ov_value *obj = ov_value_object();
    ov_value_object_set(obj, "password", ov_value_string("secret"));
    ov_value_object_set(obj, "empty", ov_value_string(""));
    ov_value_object_set(obj, "number", ov_value_int(5));
    ov_value_object_set(obj, "user", ov_value_string("alice"));

    wipe_value_secret(NULL, "password");
    wipe_value_secret(obj, NULL);
    testrun(4 == ov_value_object_count(obj));

    wipe_value_secret(obj, "password");
    wipe_value_secret(obj, "empty");
    wipe_value_secret(obj, "number");
    wipe_value_secret(obj, "unknown");
    testrun(1 == ov_value_object_count(obj));
    testrun(0 == ov_string_compare(
                     "alice", ov_value_get_string(ov_value_object_get(obj, "user"))));
    obj = ov_value_free(obj);

    testrun(NULL == wipe_string_free(NULL));
    testrun(NULL == wipe_string_free(ov_string_dup("secret")));

    /* what is logged of the input of a client */
    char out[8] = "unset";
    sanitize_log_str("abc", NULL, 8);
    sanitize_log_str("abc", out, 0);
    testrun(0 == strcmp("unset", out));

    sanitize_log_str(NULL, out, sizeof(out));
    testrun(0 == strcmp("(null)", out));

    sanitize_log_str("a\x7f" "b\x01" "c\n", out, sizeof(out));
    testrun(0 == strcmp("a?b?c?", out));

    sanitize_log_str("0123456789", out, sizeof(out));
    testrun(0 == strcmp("0123456", out));

    sanitize_log_str("", out, sizeof(out));
    testrun(0 == out[0]);

    sanitize_log_str("abc", out, 1);
    testrun(0 == out[0]);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

typedef struct {

    size_t count;
    ov_app_login last;
    char user[64];
    char host[64];

} logins;

static void cb_login(void *userdata, const ov_app_login *login) {

    logins *self = userdata;
    self->count++;
    self->last = *login;
    snprintf(self->user, sizeof(self->user), "%s", login->user);
    snprintf(self->host, sizeof(self->host), "%s", login->host);
}

/*----------------------------------------------------------------------------*/

/* Whether the count-th login which was told is this one */
static bool told(fixture *f, const logins *self, size_t count,
                 const char *user, ov_app_login_step step,
                 ov_app_login_result result) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (self->count < count) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f->loop, 5000);

    return (count == self->count) && (0 == strcmp(user, self->user)) &&
           (step == self->last.step) && (result == self->last.result);
}

/*----------------------------------------------------------------------------*/

static int test_ov_app_subscribe_login(void) {

    ov_vocs_db *db = app_test_db();
    testrun(db);

    FIXTURE(f);
    testrun(fixture_setup(&f, db, 500000));

    logins got = {0};
    logins other = {0};
    testrun(!ov_app_subscribe_login(NULL, &got, cb_login));
    testrun(!ov_app_subscribe_login(f.app, NULL, cb_login));
    testrun(!ov_app_subscribe_login(f.app, &got, NULL));
    testrun(ov_app_subscribe_login(f.app, &got, cb_login));
    testrun(ov_app_subscribe_login(f.app, &other, cb_login));

    // password
    ov_value *in = auth_result(&f, "1", "alice", "client-1",
                               OV_LDAP_AUTH_GRANTED);
    testrun(is_success(in, "1"));
    char session[sizeof(ov_id)] = {0};
    snprintf(session, sizeof(session), "%s",
             ov_value_get_string(ov_value_pointer_get(in, "/response/session")));
    in = ov_value_free(in);
    testrun(told(&f, &got, 1, "alice", OV_APP_LOGIN_PASSWORD,
                 OV_APP_LOGIN_GRANTED));
    testrun(0 == strcmp("127.0.0.1", got.host));
    testrun(0 != got.last.port);
    testrun(1 == other.count);

    in = auth_result(&f, "2", "mallory", "c", OV_LDAP_AUTH_REJECTED);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    in = ov_value_free(in);
    testrun(told(&f, &got, 2, "mallory", OV_APP_LOGIN_PASSWORD,
                 OV_APP_LOGIN_REJECTED));
    testrun(0 == strcmp("127.0.0.1", got.host));

    // neither right nor wrong
    in = auth_result(&f, "3", "alice", "c", OV_LDAP_AUTH_ERROR);
    in = ov_value_free(in);

    // session
    testrun(relogin_ok(&f, "4", "alice", session, sizeof(session)));
    testrun(told(&f, &got, 3, "alice", OV_APP_LOGIN_SESSION,
                 OV_APP_LOGIN_GRANTED));

    // the client is gone: of the result which comes later
    ov_value *request = ov_value_json_decode(
        "{\"_peer_ip\":\"10.0.0.9\",\"parameter\":{\"user\":\"eve\"}}");
    testrun(request);
    ov_app_i_login_end_dropped(f.app, request, OV_LDAP_AUTH_GRANTED);
    ov_app_i_login_end_dropped(f.app, request, OV_LDAP_AUTH_REJECTED);
    testrun(told(&f, &got, 4, "eve", OV_APP_LOGIN_PASSWORD,
                 OV_APP_LOGIN_REJECTED));
    testrun(0 == strcmp("10.0.0.9", got.host));
    testrun(0 == got.last.port);
    ov_value_free(request);

    testrun(lock(&f.app->connections.lock));
    late_add(f.app, "late", "eve", "10.0.0.8");
    unlock(&f.app->connections.lock);
    testrun(ov_app_i_login_late_end(f.app, "late", OV_LDAP_AUTH_REJECTED));
    testrun(told(&f, &got, 5, "eve", OV_APP_LOGIN_PASSWORD,
                 OV_APP_LOGIN_REJECTED));
    testrun(0 == strcmp("10.0.0.8", got.host));

    // the same address for whoever asks for it
    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;
    testrun(!ov_app_get_peer(NULL, f.conn, host, &port));
    testrun(!ov_app_get_peer(f.app, f.conn, NULL, &port));
    testrun(!ov_app_get_peer(f.app, f.conn + 1000, host, &port));
    testrun(ov_app_get_peer(f.app, f.conn, host, NULL));
    testrun(ov_app_get_peer(f.app, f.conn, host, &port));
    testrun(0 == strcmp("127.0.0.1", host));
    testrun(0 != port);

    // the socket is the one of another connection meanwhile
    const Context outside = ov_app_i_context;
    ov_app_i_context = (Context){
        .app = f.app,
        .socket = f.conn,
        .connection = ov_app_i_connection_id(f.app, f.conn) + 1000};
    const bool reused = ov_app_get_peer(f.app, f.conn, host, &port);
    ov_app_i_context = outside;
    testrun(!reused);

    // no connection, no user
    ov_app_i_login_tell(f.app, f.conn + 1000, NULL, OV_APP_LOGIN_MFA,
                        OV_APP_LOGIN_BLOCKED);
    testrun(told(&f, &got, 6, "", OV_APP_LOGIN_MFA, OV_APP_LOGIN_BLOCKED));
    testrun(0 == strcmp("", got.host));
    testrun(6 == other.count);

    // with a second factor the password is no login
    f.app->config.mfa = true;
    in = auth_result(&f, "5", "alice", "c", OV_LDAP_AUTH_GRANTED);
    in = ov_value_free(in);
    ov_value *msg = login_params_msg("6", "alice", "x");
    ov_app_i_cb_event_login_perform_mfa_login(f.app, "x", f.conn, msg);
    ov_value_free(msg);
    testrun(told(&f, &got, 7, "alice", OV_APP_LOGIN_MFA,
                 OV_APP_LOGIN_REJECTED));
    f.app->config.mfa = false;

    // the peer is in backoff: refused before anything is checked
    for (size_t i = 0; i < LOGIN_FREE_FAILURES + 2; i++)
        ov_app_i_auth_throttle_record_failure(f.app, f.conn, "alice");
    testrun(ov_app_i_auth_peer_is_blocked(f.app, f.conn));
    msg = login_params_msg("7", "alice", "secret");
    cb_event_login(f.app, "login", f.conn, msg);
    ov_value_free(msg);
    testrun(told(&f, &got, 8, "alice", OV_APP_LOGIN_PASSWORD,
                 OV_APP_LOGIN_BLOCKED));

    testrun(!relogin_ok(&f, "8", "alice", session, sizeof(session)));
    testrun(told(&f, &got, 9, "alice", OV_APP_LOGIN_SESSION,
                 OV_APP_LOGIN_BLOCKED));

    fixture_teardown(&f);
    ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Sessions which cannot be deleted are told, the logins are closed all the same */
int test_drop_user_sessions_stay(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    const int socket = 4711; // no connection
    set_password_user(f.app, socket, "alice");
    char *user = ov_app_i_auth_password_user(f.app, socket);
    testrun(user);
    user = ov_data_pointer_free(user);

    g_sessions_stay = true;
    testrun(!ov_app_drop_user(f.app, "alice"));
    testrun(0 == ov_app_drop_sessions(f.app, "alice"));
    g_sessions_stay = false;
    testrun(!ov_app_i_auth_password_user(f.app, socket));

    // none is no failure
    testrun(ov_app_drop_user(f.app, "alice"));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

        testrun_init();
        signal(SIGPIPE, SIG_IGN);
        testrun_test(test_auth_state);
    testrun_test(test_drop_user_sessions_stay);
        testrun_test(test_login_flow);
        testrun_test(test_ov_app_is_authenticated);
        testrun_test(test_disconnect_drops_login);
        testrun_test(test_result_of_closed_connection);
        testrun_test(test_async_timeout_answered);
        testrun_test(test_expired_login_answered);
        testrun_test(test_late_result_of_timed_out_check);
        testrun_test(test_ov_app_enable_login);
        testrun_test(test_set_async);
        testrun_test(test_cb_event_login);
        testrun_test(test_cb_event_login_without_db);
        testrun_test(test_cb_event_auth_password_cb);
        testrun_test(test_cb_event_login_session);
        testrun_test(test_cb_event_login_update);
        testrun_test(test_auth_state_helpers);
        testrun_test(test_events_need_login);
    testrun_test(test_sessions_revoked);
    testrun_test(test_login_flood);
        testrun_test(test_login_limits);
        testrun_test(test_security_and_concurrency_hardening);
        testrun_test(test_session_relogin_throttle_and_bucket_isolation);
        testrun_test(test_login_begin_and_end);
        testrun_test(test_relogin_while_user_in_backoff);
        testrun_test(test_login_while_user_in_backoff_counted);
        testrun_test(test_login_reserved_while_user_in_backoff);
        testrun_test(test_relogin_keeps_connection_failures);
        testrun_test(test_relogin_while_network_in_backoff);
        testrun_test(test_record_authenticated_of_former_connection);
        testrun_test(test_queued_result_of_freed_connection);
        testrun_test(test_pending_request_data);
        testrun_test(test_process_auth_result);
        testrun_test(test_cb_auth_result);
        testrun_test(test_login_update_refused);
        testrun_test(test_session_helpers);
        testrun_test(test_login_messages);
        testrun_test(test_login_backend_changed);
        testrun_test(test_internal_helpers);
        testrun_test(test_ov_app_subscribe_login);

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
