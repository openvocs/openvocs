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
        @file           ov_app_core_test.c
        @author         Markus Töpfer

        @date           2026-11-06

        Unit tests for ov_app_core.c.

        ------------------------------------------------------------------------
*/
#include <errno.h>
#include <ov_test/testrun.h>
#include "ov_app_core.c"
#include "ov_app_test_helper.h"
#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC TESTS                                                   #GENERIC
 *
 *      ------------------------------------------------------------------------
 */

int test_init_config(void) {

    testrun(!init_config(NULL));

    ov_app_config config = {0};
    testrun(!init_config(&config));

    int dummy = 0;
    config.loop = (ov_event_loop *)&dummy;
    testrun(!init_config(&config));

    config = (ov_app_config){.io = (ov_io *)&dummy};
    testrun(!init_config(&config));

    /* defaults */
    config = (ov_app_config){.loop = (ov_event_loop *)&dummy,
                                 .io = (ov_io *)&dummy};
    testrun(init_config(&config));
    testrun(0 == strcmp(config.name, "APP"));
    testrun(500000 == config.limits.threadlock_timeout_usec);
    testrun(5000000 == config.limits.response_usec);
    testrun(10000 == config.limits.message_queue_capacity);
    testrun(10000 == config.limits.connection_inputs);
    testrun(0 < config.limits.login_threads);
    testrun(30000000 == config.limits.login_usec);
    testrun(3600000000 == config.limits.max_lifetime_usec);
    size_t expected_threads = (size_t)sysconf(_SC_NPROCESSORS_ONLN);
    if (expected_threads > OV_APP_MAX_THREADS)
        expected_threads = OV_APP_MAX_THREADS;
    testrun(expected_threads == config.limits.threads);
    testrun(0 == strcmp(config.session, "/var/lib/openvocs/sessions"));

    /* configured values are kept */
    config = (ov_app_config){.loop = (ov_event_loop *)&dummy,
                                 .io = (ov_io *)&dummy};
    snprintf(config.name, sizeof(config.name), "%s", "name");
    snprintf(config.session, sizeof(config.session), "%s", "/tmp/x");
    config.limits.threadlock_timeout_usec = 1;
    config.limits.response_usec = 2;
    config.limits.message_queue_capacity = 3;
    config.limits.max_lifetime_usec = 4;
    config.limits.threads = 5;
    testrun(init_config(&config));
    testrun(0 == strcmp(config.name, "name"));
    testrun(0 == strcmp(config.session, "/tmp/x"));
    testrun(1 == config.limits.threadlock_timeout_usec);
    testrun(2 == config.limits.response_usec);
    testrun(3 == config.limits.message_queue_capacity);
    testrun(4 == config.limits.max_lifetime_usec);
    testrun(5 == config.limits.threads);

    /* half of the workers check passwords, one at least */
    testrun(3 == config.limits.login_threads);
    testrun(OV_APP_DEFAULT_MAX_CONNECTION_BYTES ==
            config.limits.max_connection_bytes);

    config = (ov_app_config){.loop = (ov_event_loop *)&dummy,
                             .io = (ov_io *)&dummy};
    config.limits.threads = 1;
    testrun(init_config(&config));
    testrun(1 == config.limits.threads);
    testrun(1 == config.limits.login_threads);

    /* limits of what may be configured */
    config = (ov_app_config){.loop = (ov_event_loop *)&dummy,
                             .io = (ov_io *)&dummy};
    config.limits.threads = OV_APP_MAX_THREADS + 1;
    config.limits.login_threads = 1000;
    config.limits.max_connection_bytes = OV_APP_MAX_CONNECTION_BYTES_CAP + 1;
    config.limits.connection_inputs = 7;
    config.limits.login_usec = 8;
    testrun(init_config(&config));
    testrun(OV_APP_MAX_THREADS == config.limits.threads);
    testrun(OV_APP_MAX_THREADS == config.limits.login_threads);
    testrun(OV_APP_MAX_CONNECTION_BYTES_CAP ==
            config.limits.max_connection_bytes);
    testrun(7 == config.limits.connection_inputs);
    testrun(8 == config.limits.login_usec);

    /* within the limits: kept */
    config = (ov_app_config){.loop = (ov_event_loop *)&dummy,
                             .io = (ov_io *)&dummy};
    config.limits.threads = OV_APP_MAX_THREADS;
    config.limits.login_threads = 2;
    config.limits.max_connection_bytes = OV_APP_MAX_CONNECTION_BYTES_CAP;
    testrun(init_config(&config));
    testrun(OV_APP_MAX_THREADS == config.limits.threads);
    testrun(2 == config.limits.login_threads);
    testrun(OV_APP_MAX_CONNECTION_BYTES_CAP ==
            config.limits.max_connection_bytes);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_create(void) {

    char dir[] = "/tmp/ov_app_test_XXXXXX";
    testrun(mkdtemp(dir));

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    testrun(io);

    /* mandatory parameter */
    testrun(NULL == ov_app_create((ov_app_config){0}));
    testrun(NULL == ov_app_create((ov_app_config){.loop = loop}));
    testrun(NULL == ov_app_create((ov_app_config){.io = io}));

    ov_app_config config = {.loop = loop, .io = io};
    config.limits.threads = 2;
    snprintf(config.session, sizeof(config.session), "%s", dir);

    ov_app *app = ov_app_create(config);
    testrun(ov_app_cast(app));
    testrun(app->tloop);
    testrun(app->connections.dict);
    testrun(app->events.dict);
    testrun(app->clients);
    testrun(app->logins);
    testrun(app->auth);
    testrun(app->async);
    testrun(app->sessions);
    testrun(app->config.loop == loop);
    testrun(app->config.io == io);
    testrun(0 == strcmp(app->config.name, "APP"));
    testrun(2 == app->config.limits.threads);
    testrun(0 == ov_dict_count(app->events.dict));
    testrun(NULL == ov_app_free(app));

    /* with ldap enabled (no connection is made on create) */
    config.ldap.enabled = true;
    snprintf(config.ldap.config.host, sizeof(config.ldap.config.host), "%s",
             "127.0.0.1");
    snprintf(config.ldap.config.pass, sizeof(config.ldap.config.pass), "%s",
             "bind-secret");
    app = ov_app_create(config);
    testrun(ov_app_cast(app));
    testrun(app->auth);
    // the bind password is not kept by the app (see ov_auth_test)
    char zero[sizeof(config.ldap.config.pass)] = {0};
    testrun(0 == memcmp(zero, app->config.ldap.config.pass, sizeof(zero)));
    testrun(NULL == ov_app_free(app));
    config.ldap.enabled = false;
    memset(config.ldap.config.pass, 0, sizeof(config.ldap.config.pass));

    /* session path (session + "/" + name) too long for the session
     * config path (PATH_MAX + 100) */
    memset(config.session, 'a', sizeof(config.session) - 1);
    config.session[0] = '/';
    memset(config.name, 'n', 120);
    testrun(NULL == ov_app_create(config));

    /* exactly fitting (PATH_MAX - 1 + 1 + 99 + terminating zero) */
    memset(config.name, 0, sizeof(config.name));
    memset(config.name, 'n', 99);
    app = ov_app_create(config);
    testrun(ov_app_cast(app));
    testrun(NULL == ov_app_free(app));

    config.name[99] = 'n';
    testrun(NULL == ov_app_create(config));

    io = ov_io_free(io);
    loop = ov_event_loop_free(loop);
    ov_dir_tree_remove(dir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_free(void) {

    testrun(NULL == ov_app_free(NULL));

    /* not an app */
    uint16_t other[8] = {0x1234};
    testrun((ov_app *)other == ov_app_free((ov_app *)other));
    testrun(0x1234 == other[0]);

    /* partially initialized app (as left by a failed create) */
    ov_app *app = calloc(1, sizeof(ov_app));
    testrun(app);
    app->magic_bytes = MAGIC_BYTES;
    testrun(ov_thread_lock_init(&app->events.lock, 1000));
    app->events.lock_init = true;
    testrun(NULL == ov_app_free(app));

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    fixture_teardown(&f);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_cast(void) {

    testrun(NULL == ov_app_cast(NULL));

    uint16_t data[4] = {0};
    testrun(NULL == ov_app_cast(data));

    data[0] = MAGIC_BYTES + 1;
    testrun(NULL == ov_app_cast(data));

    data[0] = MAGIC_BYTES;
    testrun((ov_app *)data == ov_app_cast(data));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_socket_data(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    testrun(NULL == ov_app_get_socket_data(NULL, 1));

    /* unknown socket returns an empty object */
    ov_value *data = ov_app_get_socket_data(f.app, 1);
    testrun(ov_value_is_object(data));
    testrun(0 == ov_value_object_count(data));

    ov_value_object_set(data, "key", ov_value_string("value"));

    testrun(!ov_app_set_socket_data(NULL, 1, &data));
    testrun(!ov_app_set_socket_data(f.app, 1, NULL));
    testrun(data);

    testrun(ov_app_set_socket_data(f.app, 1, &data));
    testrun(NULL == data);

    /* returned data is a copy */
    data = ov_app_get_socket_data(f.app, 1);
    testrun(0 == strcmp("value", ov_value_get_string(
                                     ov_value_pointer_get(data, "/key"))));
    ov_value_object_set(data, "key", ov_value_string("changed"));
    ov_value *again = ov_app_get_socket_data(f.app, 1);
    testrun(0 == strcmp("value", ov_value_get_string(
                                     ov_value_pointer_get(again, "/key"))));
    again = ov_value_free(again);
    data = ov_value_free(data);

    /* other socket is not affected */
    data = ov_app_get_socket_data(f.app, 2);
    testrun(0 == ov_value_object_count(data));
    data = ov_value_free(data);

    testrun(!ov_app_drop_socket_data(NULL, 1));
    testrun(ov_app_drop_socket_data(f.app, 1));
    data = ov_app_get_socket_data(f.app, 1);
    testrun(0 == ov_value_object_count(data));
    data = ov_value_free(data);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_ov_app_broadcast(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.mfa = true;

    ov_value *msg = event_msg("broadcast", "b-1");

    testrun(!ov_app_broadcast(NULL, msg));
    testrun(!ov_app_broadcast(f.app, NULL));

    /* no socket data at all */
    testrun(ov_app_broadcast(f.app, msg));
    testrun(client_recv_nothing(&f));

    /* not authenticated */
    set_flags(f.app, f.conn, true, false, NULL);
    testrun(ov_app_broadcast(f.app, msg));
    testrun(client_recv_nothing(&f));

    /* authenticated */
    set_flags(f.app, f.conn, true, true, NULL);

    /* other authenticated socket which is not connected is skipped */
    set_flags(f.app, 12345, true, true, NULL);

    testrun(ov_app_broadcast(f.app, msg));
    ov_value *in = client_recv(&f);
    testrun(in);
    testrun(0 == strcmp("b-1", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);

    msg = ov_value_free(msg);
    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_broadcast_loop(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.mfa = true;

    ov_value *msg = event_msg("broadcast", "bl-1");

    testrun(!ov_app_broadcast_loop(NULL, msg, "loop1"));
    testrun(!ov_app_broadcast_loop(f.app, NULL, "loop1"));

    /* not authenticated */
    set_flags(f.app, f.conn, false, false, "loop1");
    testrun(ov_app_broadcast_loop(f.app, msg, "loop1"));
    testrun(client_recv_nothing(&f));

    /* authenticated, but no interest */
    set_flags(f.app, f.conn, true, true, NULL);
    testrun(!ov_app_set_interest(NULL, f.conn, "loop1", false));
    testrun(!ov_app_set_interest(f.app, f.conn, NULL, false));
    testrun(ov_app_set_interest(f.app, f.conn, "loop1", false));

    // keys of the login or the data are no interests
    set_password_user(f.app, f.conn, "alice");
    ov_value *data = ov_app_get_socket_data(f.app, f.conn);
    ov_value_object_set(data, "name", ov_value_string("x"));
    testrun(ov_app_set_socket_data(f.app, f.conn, &data));
    testrun(ov_app_broadcast_loop(f.app, msg, "user"));
    testrun(ov_app_broadcast_loop(f.app, msg, "name"));

    testrun(ov_app_broadcast_loop(f.app, msg, "loop1"));
    testrun(client_recv_nothing(&f));

    /* without interest it is a plain broadcast */
    testrun(ov_app_broadcast_loop(f.app, msg, NULL));
    ov_value *in = client_recv(&f);
    testrun(in);
    testrun(0 == strcmp("bl-1", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);

    /* interested in another loop */
    set_flags(f.app, f.conn, true, true, "loop2");
    testrun(ov_app_broadcast_loop(f.app, msg, "loop1"));
    testrun(client_recv_nothing(&f));

    /* interested */
    set_flags(f.app, f.conn, true, true, "loop1");
    testrun(ov_app_broadcast_loop(f.app, msg, "loop1"));
    in = client_recv(&f);
    testrun(in);
    testrun(0 == strcmp("bl-1", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);

    msg = ov_value_free(msg);
    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_collect_receiver(void) {

    ov_app app = {0};
    stub_app_init(&app);
    struct receivers r = {.self = &app};

    ov_dict_config d_config = ov_dict_intptr_key_config(255);
    d_config.value.data_function.free = ov_app_i_connection_removed;
    app.connections.dict = ov_dict_create(d_config);

    for (int i = 1; i <= 200; ++i) {
        testrun(ov_dict_set(app.connections.dict, (void *)(intptr_t)i,
                            ov_app_i_connection_create(&app, i, 1000 + i, NULL), NULL));
    }

    ov_value *val = ov_value_object();

    testrun(collect_receiver(NULL, NULL, &r));
    testrun(collect_receiver((void *)(intptr_t)7, NULL, &r));
    testrun(collect_receiver((void *)(intptr_t)7, val, &r));
    testrun(0 == r.count);

    ov_value_object_set(val, AUTH_KEY_PASSWORD, ov_value_true());

    for (int i = 1; i <= 200; ++i) {
        testrun(collect_receiver((void *)(intptr_t)i, val, &r));
    }
    testrun(200 == r.count);
    testrun(1 == r.list[0].socket);
    testrun(1001 == r.list[0].connection);
    testrun(200 == r.list[199].socket);
    testrun(1200 == r.list[199].connection);

    // not connected
    testrun(collect_receiver((void *)(intptr_t)201, val, &r));
    testrun(200 == r.count);

    app.config.mfa = true;
    testrun(collect_receiver((void *)(intptr_t)7, val, &r));
    testrun(200 == r.count);

    free(r.list);
    val = ov_value_free(val);
    app.connections.dict = ov_dict_free(app.connections.dict);
    stub_app_clear(&app);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/



static pthread_mutex_t flood_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t flood_cv = PTHREAD_COND_INITIALIZER;
static bool flood_started = false;

static void cb_flood(void *userdata, const char *event, int socket,
                     const ov_value *input) {

    UNUSED(event);
    ov_app *app = userdata;

    pthread_mutex_lock(&flood_mu);
    flood_started = true;
    pthread_cond_broadcast(&flood_cv);
    pthread_mutex_unlock(&flood_mu);

    for (size_t i = 0; i < 5000; ++i) {
        ov_app_send(app, socket, input);
    }
}

/* Some worker sends a lot while the app is freed: the loop does not take the
 * messages any more, free waited for the worker forever */
int test_free_while_sending(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    pthread_mutex_lock(&flood_mu);
    flood_started = false;
    pthread_mutex_unlock(&flood_mu);

    testrun(ov_app_register(f.app, "flood", f.app, cb_flood));

    ov_value *msg = ov_value_api_message_create("flood", NULL, 0);
    testrun(ov_app_push(f.app, 500, msg));

    struct timespec deadline = {0};
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 5;

    pthread_mutex_lock(&flood_mu);
    while (!flood_started) {
        if (ETIMEDOUT == pthread_cond_timedwait(&flood_cv, &flood_mu, &deadline))
            break;
    }
    bool started = flood_started;
    pthread_mutex_unlock(&flood_mu);
    testrun(started);

    f.app = ov_app_free(f.app);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_free_app_before_io(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    f.app = ov_app_free(f.app);

    // the sockets are closed, nothing calls back
    char buf[10];
    ssize_t r = -1;
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (r < 0) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {
        ov_event_loop_run(f.loop, 10000);
        r = recv(f.client, buf, sizeof(buf), 0);
    }
    testrun(0 == r);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LOGIN TESTS                                                     #LOGIN
 *
 *      ------------------------------------------------------------------------
 */


int test_broadcast_of_closed_connection(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    Receiver r = {.socket = f.conn, .connection = ov_app_i_connection_id(f.app, f.conn)};

    testrun(ov_app_i_io_broadcast(f.app, "{}", &r, 1));
    ov_value *in = client_recv(&f);
    testrun(in);
    in = ov_value_free(in);

    // queued by some worker, sent by the loop
    set_flags(f.app, f.conn, true, true, NULL);
    ov_value *msg = event_msg("broadcast", "c-1");
    f.app->has_loop_thread = false;
    testrun(ov_app_broadcast(f.app, msg));
    f.app->has_loop_thread = true;
    in = client_recv(&f);
    testrun(in);
    testrun(0 == strcmp("c-1", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);

    // queued, the socket is used by some other connection then
    f.app->has_loop_thread = false;
    testrun(ov_app_broadcast(f.app, msg));
    f.app->has_loop_thread = true;

    Connection *conn =
        ov_dict_get(f.app->connections.dict, (void *)(intptr_t)f.conn);
    testrun(conn);
    r.connection++;
    testrun(ov_app_i_io_broadcast(f.app, "{}", &r, 1));
    in = client_recv(&f);
    testrun(in);
    testrun(0 == strcmp("c-1", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);
    testrun(client_recv_nothing(&f));

    // some late callback does not change the data of the other connection
    ov_value *data = ov_value_object();
    ov_value_object_set(data, "key", ov_value_string("value"));
    testrun(ov_app_set_socket_data(f.app, f.conn, &data));

    ov_app_i_context = (Context){
        .app = f.app, .socket = f.conn, .connection = r.connection};
    testrun(!ov_app_drop_socket_data(f.app, f.conn));
    testrun(!ov_app_set_interest(f.app, f.conn, "loop1", true));
    testrun(!ov_app_logout(f.app, f.conn));
    ov_app_i_context = (Context){0};

    testrun(ov_app_is_authenticated(f.app, f.conn));
    data = ov_app_get_socket_data(f.app, f.conn);
    testrun(1 == ov_value_object_count(data));
    data = ov_value_free(data);

    // a full queue is a failure
    f.app->has_loop_thread = false;
    bool ok = true;
    for (size_t i = 0; ok && (i < 20000); ++i) ok = ov_app_broadcast(f.app, msg);
    f.app->has_loop_thread = true;
    testrun(!ok);

    msg = ov_value_free(msg);
    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_ov_app_get_domain(void) {

    testrun(NULL == ov_app_get_domain(NULL, 1));

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    testrun(NULL == ov_app_get_domain(f.app, -1));
    testrun(NULL == ov_app_get_domain(f.app, f.conn));

    /* domain stored on connection is returned thread-safely (even off loop) */
    lock(&f.app->connections.lock);
    Connection *conn = ov_app_i_connection_get_unlocked(
        f.app, f.conn, ov_io_get_connection_id(f.io, f.conn));
    testrun(conn);
    conn->domain = ov_data_pointer_free(conn->domain);
    conn->domain = ov_string_dup("example.org");
    unlock(&f.app->connections.lock);

    f.app->has_loop_thread = false;
    char *dom = ov_app_get_domain(f.app, f.conn);
    testrun(dom && (0 == strcmp(dom, "example.org")));
    dom = ov_data_pointer_free(dom);

    /* context.domain fast path */
    Context prev = ov_app_i_context;
    ov_app_i_context = (Context){
        .app = f.app, .socket = f.conn, .domain = "ctx.example.org"};
    dom = ov_app_get_domain(f.app, f.conn);
    testrun(dom && (0 == strcmp(dom, "ctx.example.org")));
    dom = ov_data_pointer_free(dom);
    ov_app_i_context = prev;
    f.app->has_loop_thread = true;

    fixture_teardown(&f);
    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

static struct {

    int calls;
    int socket;
    void *userdata;
    char uuid[64];

} timed_out;

static void cb_timed_out(void *userdata, AppAsyncData data) {

    timed_out.calls++;
    timed_out.socket = data.socket;
    timed_out.userdata = userdata;
    snprintf(timed_out.uuid, sizeof(timed_out.uuid), "%s",
             ov_value_api_get_uuid(data.value));

    ov_app_i_async_data_clear(&data);
}

/*----------------------------------------------------------------------------*/

/* Let the entry of id be older than it is */
static bool async_age(AppAsyncStore *store, const char *id, uint64_t usec) {

    AppAsyncEntry *entry = ov_dict_get(store->dict, id);
    if (!entry) return false;

    entry->created_usec -= usec;
    return true;
}

/*----------------------------------------------------------------------------*/

int test_async_store(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    memset(&timed_out, 0, sizeof(timed_out));

    testrun(NULL == ov_app_i_async_store_create(NULL, 1000));
    testrun(NULL == ov_app_i_async_store_free(NULL));
    testrun(NULL == app_async_entry_free(NULL));
    ov_app_i_async_data_clear(NULL);

    /* (without a timeout of the lock a default is used) */
    AppAsyncStore *store = ov_app_i_async_store_create(loop, 0);
    testrun(store);
    testrun(store->lock_init);
    testrun(OV_TIMER_INVALID != store->invalidate_timer);

    ov_value *msg = event_msg("x", "s-1");

    /* --- set and unset ---------------------------------------------------- */

    AppAsyncData data = {.socket = 5,
                         .value = msg,
                         .timedout.userdata = &timed_out,
                         .timedout.callback = cb_timed_out};

    testrun(!ov_app_i_async_set(NULL, "a", data, 1000));
    testrun(!ov_app_i_async_set(store, NULL, data, 1000));
    testrun(!ov_app_i_async_set(store, "a", (AppAsyncData){.socket = 5}, 1000));
    testrun(0 == ov_dict_count(store->dict));

    testrun(ov_app_i_async_set(store, "a", data, 60000000));
    testrun(1 == ov_dict_count(store->dict));

    /* an id is set once: the second data stays the one of the caller */
    ov_value *other = event_msg("x", "s-2");
    testrun(!ov_app_i_async_set(
        store, "a", (AppAsyncData){.socket = 6, .value = other}, 60000000));
    testrun(0 == strcmp("s-2", ov_value_api_get_uuid(other)));
    testrun(1 == ov_dict_count(store->dict));

    AppAsyncData out = ov_app_i_async_unset(NULL, "a");
    testrun(NULL == out.value);
    out = ov_app_i_async_unset(store, NULL);
    testrun(NULL == out.value);
    out = ov_app_i_async_unset(store, "b");
    testrun(NULL == out.value);
    testrun(1 == ov_dict_count(store->dict));

    out = ov_app_i_async_unset(store, "a");
    testrun(msg == out.value);
    testrun(5 == out.socket);
    testrun(cb_timed_out == out.timedout.callback);
    testrun(&timed_out == out.timedout.userdata);
    testrun(0 == ov_dict_count(store->dict));

    out = ov_app_i_async_unset(store, "a");
    testrun(NULL == out.value);
    testrun(0 == timed_out.calls);

    /* --- expiry ------------------------------------------------------------ */

    /* "old" is over its lifetime, "young" is not, "silent" is, but nobody
     * wants to know, and "early" is of a time yet to come (the clock was
     * set back) */
    testrun(ov_app_i_async_set(store, "old", data, 1000));
    testrun(ov_app_i_async_set(
        store, "young", (AppAsyncData){.socket = 6, .value = other}, 60000000));
    testrun(ov_app_i_async_set(
        store, "silent",
        (AppAsyncData){.socket = 7, .value = event_msg("x", "s-3")}, 1000));
    testrun(ov_app_i_async_set(
        store, "early",
        (AppAsyncData){.socket = 8,
                       .value = event_msg("x", "s-4"),
                       .timedout.callback = cb_timed_out},
        1000));

    testrun(async_age(store, "old", 5000));
    testrun(async_age(store, "young", 5000));
    testrun(async_age(store, "silent", 5000));
    testrun(async_age(store, "early", (uint64_t)-60000000));
    testrun(!async_age(store, "unknown", 1));

    /* not the timer of the store: nothing is done */
    uint32_t timer = store->invalidate_timer;
    testrun(!app_async_invalidate_run(timer, NULL));
    testrun(!app_async_invalidate_run(timer + 1, store));
    testrun(timer == store->invalidate_timer);
    testrun(4 == ov_dict_count(store->dict));
    testrun(0 == timed_out.calls);

    testrun(app_async_invalidate_run(timer, store));

    testrun(1 == timed_out.calls);
    testrun(5 == timed_out.socket);
    testrun(&timed_out == timed_out.userdata);
    testrun(0 == strcmp("s-1", timed_out.uuid));

    testrun(2 == ov_dict_count(store->dict));
    testrun(!ov_dict_is_set(store->dict, "old"));
    testrun(!ov_dict_is_set(store->dict, "silent"));
    testrun(ov_dict_is_set(store->dict, "young"));
    testrun(ov_dict_is_set(store->dict, "early"));

    /* armed again, and nothing more to expire */
    testrun(OV_TIMER_INVALID != store->invalidate_timer);
    testrun(app_async_invalidate_run(store->invalidate_timer, store));
    testrun(1 == timed_out.calls);
    testrun(2 == ov_dict_count(store->dict));

    /* --- the steps of it --------------------------------------------------- */

    AppAsyncEntry entry = {.created_usec = 100, .max_lifetime_usec = 10};
    struct async_sweep_ctx sweep = {
        .keys = ov_linked_list_create((ov_list_config){0}), .now = 111};
    testrun(sweep.keys);

    testrun(async_collect_expired(NULL, &entry, &sweep));
    testrun(!async_collect_expired("k", NULL, &sweep));
    testrun(!async_collect_expired("k", &entry, NULL));
    testrun(0 == ov_list_count(sweep.keys));

    sweep.now = 110; // its lifetime, not more
    testrun(async_collect_expired("k", &entry, &sweep));
    testrun(0 == ov_list_count(sweep.keys));
    sweep.now = 99; // before it was created
    testrun(async_collect_expired("k", &entry, &sweep));
    testrun(0 == ov_list_count(sweep.keys));
    sweep.now = 111;
    testrun(async_collect_expired("k", &entry, &sweep));
    testrun(1 == ov_list_count(sweep.keys));
    sweep.keys = ov_list_free(sweep.keys);

    struct async_remove_ctx remove = {.dict = store->dict};
    remove.last = &remove.expired;

    testrun(!async_remove_expired(NULL, &remove));
    testrun(!async_remove_expired("young", NULL));

    /* gone meanwhile (answered): nothing to expire */
    testrun(async_remove_expired("unknown", &remove));
    testrun(!remove.expired);
    testrun(2 == ov_dict_count(store->dict));

    /* taken out of the store without any memory: in any case told */
    testrun(async_remove_expired("young", &remove));
    testrun(async_remove_expired("early", &remove));
    testrun(0 == ov_dict_count(store->dict));
    testrun(remove.expired && remove.expired->next &&
            !remove.expired->next->next);
    while (remove.expired) {
        AppAsyncEntry *next = remove.expired->next;
        remove.expired->data.timedout.callback = NULL;
        async_notify_expired(remove.expired);
        remove.expired = next;
    }
    testrun(1 == timed_out.calls);

    /* --- freed with what is still pending -------------------------------- */

    testrun(NULL == ov_app_i_async_store_free(store));
    testrun(1 == timed_out.calls);

    /* --- messages ---------------------------------------------------------- */

    testrun(NULL == ov_app_i_message_free(NULL));
    testrun(NULL == ov_app_i_message_cast(NULL));

    ov_thread_message *foreign =
        ov_thread_message_standard_create(APP_MSG_SEND, ov_value_object());
    testrun(foreign);
    testrun(NULL == ov_app_i_message_cast(foreign));
    foreign = ov_thread_message_free(foreign);

    AppMessage *amsg = ov_app_i_message_create(APP_MSG_SEND, 3, 4);
    testrun(amsg);
    testrun(amsg == ov_app_i_message_cast(&amsg->public));
    testrun(APP_MSG_SEND == amsg->public.type);
    testrun(3 == amsg->public.socket);
    testrun(4 == amsg->connection);
    amsg->password = ov_string_dup("secret");
    amsg->value = event_msg("x", "s-5");
    testrun(NULL == ov_thread_message_free(&amsg->public));

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_store_of_closed_connection(void) {

    /* Data of a socket is read and written on behalf of the connection the
     * thread works for, if there is one: not for a socket which is used by
     * another connection meanwhile */

    testrun(!ov_app_i_drop_from_unlocked(NULL, 1));

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    uint64_t id = ov_app_i_connection_id(f.app, f.conn);
    testrun(0 != id);

    testrun(NULL == ov_app_i_store_get(NULL, f.app->clients, f.conn));
    testrun(NULL == ov_app_i_store_get(f.app, NULL, f.conn));

    /* nothing to store */
    ov_value *data = NULL;
    char junk[128] = {0};
    ov_value *no_value = (ov_value *)junk;

    testrun(!store_set(NULL, f.app->clients, f.conn, &data));
    testrun(!store_set(f.app, f.app->clients, f.conn, NULL));
    testrun(!store_set(f.app, f.app->clients, f.conn, &data));
    testrun(!store_set(f.app, f.app->clients, f.conn, &no_value));
    testrun(no_value == (ov_value *)junk);
    testrun(!ov_app_i_login_set(f.app, f.conn, NULL));
    testrun(!ov_app_i_login_set(f.app, f.conn, &data));

    data = ov_value_object();
    testrun(!store_set(f.app, NULL, f.conn, &data));
    testrun(data);

    ov_value_object_set(data, "key", ov_value_string("mine"));
    testrun(ov_app_set_socket_data(f.app, f.conn, &data));
    testrun(NULL == data);

    /* --- the worker of this very connection ------------------------------ */

    ov_app_i_context =
        (Context){.app = f.app, .socket = f.conn, .connection = id};

    data = ov_app_get_socket_data(f.app, f.conn);
    testrun(0 == ov_string_compare(
                     "mine", ov_value_get_string(ov_value_object_get(data, "key"))));
    data = ov_value_free(data);
    testrun(ov_app_set_interest(f.app, f.conn, "loop1", true));

    /* --- a worker of a former connection of the socket ------------------- */

    ov_app_i_context =
        (Context){.app = f.app, .socket = f.conn, .connection = id + 1};

    data = ov_app_get_socket_data(f.app, f.conn);
    testrun(ov_value_is_object(data));
    testrun(0 == ov_value_object_count(data));
    ov_value_object_set(data, "key", ov_value_string("stale"));
    testrun(!ov_app_set_socket_data(f.app, f.conn, &data));
    testrun(data);
    data = ov_value_free(data);

    testrun(!ov_app_set_interest(f.app, f.conn, "loop2", true));
    testrun(!ov_app_set_interest(f.app, f.conn, "loop1", false));
    testrun(!ov_app_drop_socket_data(f.app, f.conn));

    /* the data of other sockets is none of its connection */
    data = ov_value_object();
    testrun(ov_app_set_socket_data(f.app, 4242, &data));
    testrun(ov_app_drop_socket_data(f.app, 4242));

    /* --- a worker which does not know its connection (id 0): for a socket
     *     the io knows it is a former one ---------------------------------- */

    ov_app_i_context = (Context){.app = f.app, .socket = f.conn};

    data = ov_app_get_socket_data(f.app, f.conn);
    testrun(0 == ov_value_object_count(data));
    testrun(!ov_app_set_socket_data(f.app, f.conn, &data));
    data = ov_value_free(data);

    /* a worker which knows its connection, of a socket which is none */
    ov_app_i_context = (Context){.app = f.app, .socket = 4244, .connection = 5};
    data = ov_value_object();
    testrun(!ov_app_set_socket_data(f.app, 4244, &data));
    data = ov_value_free(data);

    /* a socket which is no connection of the io at all */
    ov_app_i_context = (Context){.app = f.app, .socket = 4243};
    data = ov_value_object();
    testrun(ov_app_set_socket_data(f.app, 4243, &data));
    testrun(ov_app_drop_socket_data(f.app, 4243));

    ov_app_i_context = (Context){0};

    /* nothing of it changed the data of the connection */
    data = ov_app_get_socket_data(f.app, f.conn);
    testrun(0 == ov_string_compare(
                     "mine", ov_value_get_string(ov_value_object_get(data, "key"))));
    testrun(ov_value_is_true(
        ov_value_pointer_get(data, "/" OV_APP_KEY_INTERESTS "/loop1")));
    testrun(NULL ==
            ov_value_pointer_get(data, "/" OV_APP_KEY_INTERESTS "/loop2"));
    data = ov_value_free(data);

    /* --- interests --------------------------------------------------------- */

    /* off without ever being on: no failure, and nothing but the (empty)
     * interests is stored */
    testrun(ov_app_set_interest(f.app, 77, "loop1", false));
    data = ov_app_get_socket_data(f.app, 77);
    testrun(ov_value_is_object(ov_value_object_get(data, OV_APP_KEY_INTERESTS)));
    testrun(0 == ov_value_object_count(
                     ov_value_object_get(data, OV_APP_KEY_INTERESTS)));

    /* whatever the user stored with that name is no interest */
    ov_value_object_set(data, OV_APP_KEY_INTERESTS, ov_value_string("loop1"));
    testrun(ov_app_set_socket_data(f.app, 77, &data));
    testrun(ov_app_set_interest(f.app, 77, "loop2", true));
    data = ov_app_get_socket_data(f.app, 77);
    testrun(ov_value_is_true(
        ov_value_pointer_get(data, "/" OV_APP_KEY_INTERESTS "/loop2")));
    testrun(1 == ov_value_object_count(
                     ov_value_object_get(data, OV_APP_KEY_INTERESTS)));
    data = ov_value_free(data);

    testrun(ov_app_set_interest(f.app, 77, "loop2", false));
    data = ov_app_get_socket_data(f.app, 77);
    testrun(0 == ov_value_object_count(
                     ov_value_object_get(data, OV_APP_KEY_INTERESTS)));
    data = ov_value_free(data);

    /* --- a broadcast by a worker is sent by the loop ---------------------- */

    set_flags(f.app, f.conn, true, false, NULL);
    testrun(ov_app_is_authenticated(f.app, f.conn));

    ov_value *msg = event_msg("news", "w-1");

    /* somebody logged in without any data has no interests */
    set_flags(f.app, 78, true, false, NULL);
    testrun(ov_app_broadcast_loop(f.app, msg, "loop9"));

    f.app->has_loop_thread = false;
    testrun(ov_app_broadcast_loop(f.app, msg, "loop1"));
    testrun(ov_app_broadcast_loop(f.app, msg, "loop2"));
    f.app->has_loop_thread = true;

    ov_value *in = client_recv(&f);
    testrun(in && (0 == strcmp("w-1", ov_value_api_get_uuid(in))));
    in = ov_value_free(in);

    /* once: nobody is interested in loop2 */
    testrun(client_recv_nothing(&f));
    msg = ov_value_free(msg);

    /* --- domain -------------------------------------------------------------- */

    /* the context of another socket, or one without a domain, says nothing
     * about this one */
    ov_app_i_context = (Context){
        .app = f.app, .socket = f.conn + 1, .domain = "other.example.org"};
    testrun(NULL == ov_app_get_domain(f.app, f.conn));
    ov_app_i_context =
        (Context){.app = f.app, .socket = f.conn, .connection = id, .domain = ""};
    testrun(NULL == ov_app_get_domain(f.app, f.conn));

    Connection *conn =
        ov_dict_get(f.app->connections.dict, (void *)(intptr_t)f.conn);
    testrun(conn);
    conn->domain = ov_data_pointer_free(conn->domain);
    conn->domain = ov_string_dup("example.org");

    char *domain = ov_app_get_domain(f.app, f.conn);
    testrun(domain && (0 == strcmp("example.org", domain)));
    domain = ov_data_pointer_free(domain);

    ov_app_i_context = (Context){0};

    /* a connection without (empty) domain has none */
    conn->domain[0] = 0;
    testrun(NULL == ov_app_get_domain(f.app, f.conn));
    testrun(NULL == ov_app_get_domain(f.app, 4242));

    /* nor has it for a thread which may not ask the io */
    f.app->has_loop_thread = false;
    testrun(NULL == ov_app_get_domain(f.app, f.conn));
    testrun(NULL == ov_app_get_domain(f.app, 4242));
    ov_app_i_context = (Context){.app = f.app, .socket = f.conn};
    testrun(NULL == ov_app_get_domain(f.app, f.conn));
    ov_app_i_context = (Context){0};
    f.app->has_loop_thread = true;

    /* --- the io is gone: told by the io, to its app only ------------------ */

    uint16_t no_app = 0;
    io_freed(NULL);
    io_freed(&no_app);
    testrun(f.io == f.app->config.io);

    fixture_teardown(&f);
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
        signal(SIGPIPE, SIG_IGN);
        testrun_test(test_init_config);
        testrun_test(test_ov_app_create);
        testrun_test(test_ov_app_free);
        testrun_test(test_ov_app_cast);
        testrun_test(test_socket_data);
        testrun_test(test_ov_app_broadcast);
        testrun_test(test_ov_app_broadcast_loop);
        testrun_test(test_collect_receiver);
        testrun_test(test_free_while_sending);
        testrun_test(test_free_app_before_io);
        testrun_test(test_broadcast_of_closed_connection);
        testrun_test(test_ov_app_get_domain);
        testrun_test(test_async_store);
        testrun_test(test_store_of_closed_connection);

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
