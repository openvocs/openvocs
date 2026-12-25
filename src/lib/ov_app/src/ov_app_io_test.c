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
        @file           ov_app_io_test.c
        @author         Markus Töpfer

        @date           2026-11-06

        Unit tests for ov_app_io.c.

        ------------------------------------------------------------------------
*/
#include <errno.h>
#include <ov_test/testrun.h>
#include <sched.h>
#include "ov_app_io.c"
#include "ov_app_test_helper.h"
#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)


static ov_app *nested_app = NULL;

static void cb_nested_register(void *userdata, const char *name, int socket,
                               const ov_value *input) {

    capture *cap = userdata;

    bool r = ov_app_register(nested_app, "nested", cap, cb_capture_event);

    cb_capture_event(userdata, name, socket, input);

    pthread_mutex_lock(&cap->lock);
    cap->nested_register = r ? 1 : 0;
    pthread_mutex_unlock(&cap->lock);
}

/*----------------------------------------------------------------------------*/

int test_ov_app_subscribe(void) {

    // (there until the app is gone)
    capture first = {0};
    capture second = {0};
    capture_init(&first);
    capture_init(&second);

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    testrun(!ov_app_subscribe(NULL, "hello", &first, cb_capture_event));
    testrun(!ov_app_subscribe(f.app, NULL, &first, cb_capture_event));
    testrun(!ov_app_subscribe(f.app, "hello", NULL, cb_capture_event));
    testrun(!ov_app_subscribe(f.app, "hello", &first, NULL));
    testrun(!ov_app_subscribe(f.app, "unknown", &first, cb_capture_event));
    testrun(!f.app->events.subscriptions);

    testrun(ov_app_register(f.app, "other", &f.cap, cb_capture_event));
    testrun(ov_app_subscribe(f.app, "hello", &first, cb_capture_event));
    testrun(ov_app_subscribe(f.app, "hello", &second, cb_capture_event));

    // before any event a subscription is removed (rollback of a plugin)
    capture third = {0};
    testrun(!ov_app_i_events_started(f.app));
    testrun(ov_app_subscribe(f.app, "hello", &third, cb_capture_event));
    ov_app_i_unsubscribe(f.app, "hello", &third, cb_capture_event);
    testrun(&second == f.app->events.subscriptions->userdata);

    testrun(client_send(&f, "{\"event\":\"other\"}"));
    testrun(client_send(&f, "{\"event\":\"hello\",\"parameter\":{"
                            "\"a\":1,\"password\":\"x\",\"session\":\"y\","
                            "\"ldap\":{\"password\":\"z\",\"b\":1}}}"));

    // the event itself gets all of it
    testrun(wait_calls(&f, 2));
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         ((0 == capture_calls(&first)) || (0 == capture_calls(&second))) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, 5000);

    testrun(2 == capture_calls(&f.cap));
    testrun(1 == capture_calls(&first));
    testrun(1 == capture_calls(&second));

    pthread_mutex_lock(&f.cap.lock);
    testrun(ov_value_pointer_get(f.cap.last, "/parameter/password"));
    pthread_mutex_unlock(&f.cap.lock);

    capture *subscribers[] = {&first, &second};
    for (size_t i = 0; i < 2; i++) {
        const ov_value *msg = subscribers[i]->last;
        testrun(ov_value_pointer_get(msg, "/parameter/a"));
        testrun(!ov_value_pointer_get(msg, "/parameter/password"));
        testrun(!ov_value_pointer_get(msg, "/parameter/session"));
        testrun(ov_value_pointer_get(msg, "/parameter/ldap/b"));
        testrun(0 == strcmp(OV_EVENT_CC_REDACTED,
                            ov_value_get_string(ov_value_pointer_get(
                                msg, "/parameter/ldap/password"))));
    }

    // workers walk the list without lock now: nothing is removed any more
    testrun(ov_app_i_events_started(f.app));
    ov_app_i_unsubscribe(f.app, "hello", &second, cb_capture_event);
    testrun(&second == f.app->events.subscriptions->userdata);

    fixture_teardown(&f);
    capture_clear(&first);
    capture_clear(&second);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_register(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    capture *cap = &f.cap;

    testrun(!ov_app_register(NULL, "x", cap, cb_capture_event));
    testrun(!ov_app_register(f.app, NULL, cap, cb_capture_event));
    testrun(!ov_app_register(f.app, "x", NULL, cb_capture_event));
    testrun(!ov_app_register(f.app, "x", cap, NULL));

    /* "hello" registered by the fixture */
    testrun(1 == ov_dict_count(f.app->events.dict));

    testrun(!ov_app_is_registered(NULL, "x"));
    testrun(!ov_app_is_registered(f.app, NULL));
    testrun(!ov_app_is_registered(f.app, "x"));
    testrun(ov_app_is_registered(f.app, "hello"));

    testrun(ov_app_register(f.app, "x", cap, cb_capture_event));
    testrun(ov_app_is_registered(f.app, "x"));
    testrun(2 == ov_dict_count(f.app->events.dict));
    ListenerEvent *ev = ov_dict_get(f.app->events.dict, "x");
    testrun(ev);
    testrun(ev->userdata == cap);
    testrun(ev->callback == cb_capture_event);

    /* re-register replaces */
    testrun(ov_app_register(f.app, "x", f.app, cb_nested_register));
    testrun(2 == ov_dict_count(f.app->events.dict));
    ev = ov_dict_get(f.app->events.dict, "x");
    testrun(ev);
    testrun(ev->userdata == f.app);
    testrun(ev->callback == cb_nested_register);

    /* not any more: others are still added */
    ov_app_protect_events(f.app);
    testrun(!ov_app_register(f.app, "x", cap, cb_capture_event));
    testrun(!ov_app_register_public(f.app, "x", cap, cb_capture_event));
    testrun(ev == ov_dict_get(f.app->events.dict, "x"));
    testrun(ev->callback == cb_nested_register);
    testrun(ov_app_register(f.app, "y", cap, cb_capture_event));
    testrun(3 == ov_dict_count(f.app->events.dict));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static pthread_mutex_t parallel_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t parallel_cv = PTHREAD_COND_INITIALIZER;
static int parallel_in = 0;
static int parallel_done = 0;
static bool parallel_ok = true;

/* Each call waits for all 3 on a condvar rendezvous: passes only if 3 run in parallel */
static void cb_parallel(void *userdata, const char *event, int socket,
                        const ov_value *msg) {

    (void)userdata; (void)event; (void)socket; (void)msg;

    struct timespec deadline = {0};
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 5;

    pthread_mutex_lock(&parallel_mu);
    parallel_in++;
    if (3 == parallel_in)
        pthread_cond_broadcast(&parallel_cv);
    while (3 > parallel_in) {
        if (ETIMEDOUT ==
            pthread_cond_timedwait(&parallel_cv, &parallel_mu, &deadline))
            break;
    }
    if (3 != parallel_in)
        parallel_ok = false;
    parallel_done++;
    if (3 == parallel_done)
        pthread_cond_broadcast(&parallel_cv);
    pthread_mutex_unlock(&parallel_mu);
}

/*----------------------------------------------------------------------------*/

int test_parallel(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    pthread_mutex_lock(&parallel_mu);
    parallel_in = 0;
    parallel_done = 0;
    parallel_ok = true;
    pthread_mutex_unlock(&parallel_mu);

    testrun(ov_app_register(f.app, "parallel", f.app, cb_parallel));

    for (int s = 101; s <= 103; ++s) {
        testrun(ov_app_push(f.app, s, event_msg("parallel", "x")));
    }

    // some connection is not delayed by the others
    testrun(ov_app_push(f.app, 104, event_msg("hello", "x")));
    testrun(wait_calls(&f, 1));

    struct timespec deadline = {0};
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 5;

    pthread_mutex_lock(&parallel_mu);
    while (3 > parallel_done) {
        if (ETIMEDOUT ==
            pthread_cond_timedwait(&parallel_cv, &parallel_mu, &deadline))
            break;
    }
    int in_count = parallel_in;
    bool ok = parallel_ok;
    pthread_mutex_unlock(&parallel_mu);

    testrun(3 == in_count);
    testrun(ok);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static atomic_bool serial_busy;
static atomic_bool serial_ok;

static void cb_serial(void *userdata, const char *event, int socket,
                      const ov_value *msg) {

    if (atomic_exchange(&serial_busy, true)) atomic_store(&serial_ok, false);
    for (int i = 0; i < 64; ++i)
        sched_yield();
    atomic_store(&serial_busy, false);
    cb_capture_event(userdata, event, socket, msg);
}

/*----------------------------------------------------------------------------*/

int test_serial_per_connection(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    atomic_store(&serial_busy, false);
    atomic_store(&serial_ok, true);
    testrun(ov_app_register(f.app, "serial", &f.cap, cb_serial));

    for (int i = 0; i < 50; ++i) {
        testrun(ov_app_push(f.app, 101, event_msg("serial", "x")));
    }
    testrun(wait_calls(&f, 50));
    testrun(atomic_load(&serial_ok));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_input_limit(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    f.app->config.limits.connection_inputs = 3;

    // stall the workers of this connection
    lock(&f.app->events.lock);

    bool refused = false;
    for (int i = 0; !refused && (i < 10); ++i) {
        ov_value *msg = event_msg("hello", "x");
        refused = !ov_app_push(f.app, 101, msg);
        if (refused) msg = ov_value_free(msg);
    }
    unlock(&f.app->events.lock);
    testrun(refused);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define STRESS_CLIENTS 12
#define STRESS_MSGS 40

static void cb_echo(void *userdata, const char *event, int socket,
                    const ov_value *msg) {

    (void)event;

    // socket data, as used by the login
    ov_app *app = userdata;
    ov_value *data = ov_app_get_socket_data(app, socket);
    ov_value_object_set(data, "n", ov_value_string(ov_value_api_get_uuid(msg)));
    ov_app_set_socket_data(app, socket, &data);
    ov_value_free(data);

    ov_app_send(app, socket, msg);
}

/*----------------------------------------------------------------------------*/

int test_stress(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    testrun(ov_app_register(f.app, "echo", f.app, cb_echo));

    int client[STRESS_CLIENTS] = {0};
    char *in[STRESS_CLIENTS] = {0};
    size_t len[STRESS_CLIENTS] = {0};

    for (int c = 0; c < STRESS_CLIENTS; ++c) {
        client[c] = ov_socket_create(f.listener_config.socket, true, NULL);
        testrun(0 < client[c]);
        testrun(ov_socket_ensure_nonblocking(client[c]));
        in[c] = calloc(1, 100000);
    }

    for (int m = 0; m < STRESS_MSGS; ++m) {

        for (int c = 0; c < STRESS_CLIENTS; ++c) {

            char msg[100];
            int l = snprintf(msg, sizeof(msg),
                             "{\"event\":\"echo\",\"uuid\":\"%i-%i.\"}", c, m);
            // split at some point
            int at = 1 + (m + c) % (l - 2);
            testrun(at == send(client[c], msg, at, 0));
            testrun(l - at == send(client[c], msg + at, l - at, 0));
        }
        ov_event_loop_run(f.loop, 1000);

        // some connections are closed meanwhile, with events pending
        int gone = ov_socket_create(f.listener_config.socket, true, NULL);
        const char *str = "{\"event\":\"echo\",\"uuid\":\"x\"}{\"event\":";
        send(gone, str, strlen(str), MSG_NOSIGNAL);
        if (m % 2) ov_event_loop_run(f.loop, 1000);
        close(gone);
    }

    char last[30];
    bool done = false;

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         !done &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {

        ov_event_loop_run(f.loop, 10000);
        done = true;

        for (int c = 0; c < STRESS_CLIENTS; ++c) {
            ssize_t r = recv(client[c], in[c] + len[c], 99999 - len[c], 0);
            if (r > 0) len[c] += r;
            snprintf(last, sizeof(last), "%i-%i.", c, STRESS_MSGS - 1);
            if (!strstr(in[c], last)) done = false;
        }
    }
    testrun(done);

    // all of them, in order, to the right one
    for (int c = 0; c < STRESS_CLIENTS; ++c) {

        char *pos = in[c];
        for (int m = 0; m < STRESS_MSGS; ++m) {
            snprintf(last, sizeof(last), "%i-%i.", c, m);
            pos = strstr(pos, last);
            testrun(pos);
        }
        free(in[c]);
        close(client[c]);
    }

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_push(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 20000));

    ov_value *msg = event_msg("hello", "p-1");

    testrun(!ov_app_push(NULL, 1, msg));
    testrun(!ov_app_push(f.app, 1, NULL));

    /* dispatched to the registered callback (in a worker thread) */
    testrun(ov_app_push(f.app, 77, msg));
    msg = NULL;
    testrun(wait_calls(&f, 1));

    pthread_mutex_lock(&f.cap.lock);
    testrun(77 == f.cap.socket);
    testrun(0 == strcmp(f.cap.event, "hello"));
    testrun(0 == strcmp("p-1", ov_value_api_get_uuid(f.cap.last)));
    pthread_mutex_unlock(&f.cap.lock);

    /* unknown event is consumed without callback */
    testrun(ov_app_push(f.app, 77, event_msg("unknown", "p-2")));

    /* not even an event */
    testrun(ov_app_push(f.app, 77, ov_value_object()));
    testrun(ov_app_push(f.app, 77, ov_value_string("text")));

    testrun(ov_app_push(f.app, 77, event_msg("hello", "p-3")));
    testrun(wait_calls(&f, 2));
    testrun(2 == capture_calls(&f.cap));

    /* registration from within a callback, no dead lock */
    nested_app = f.app;
    testrun(ov_app_register(f.app, "nest", &f.cap, cb_nested_register));
    testrun(ov_app_push(f.app, 78, event_msg("nest", "p-4")));
    testrun(wait_calls(&f, 3));
    pthread_mutex_lock(&f.cap.lock);
    testrun(1 == f.cap.nested_register);
    testrun(78 == f.cap.socket);
    pthread_mutex_unlock(&f.cap.lock);
    testrun(ov_dict_get(f.app->events.dict, "nested"));
    nested_app = NULL;

    /* while the event lock is busy, messages wait */
    testrun(ov_thread_lock_try_lock(&f.app->events.lock));
    testrun(ov_app_push(f.app, 79, event_msg("hello", "p-5")));
    for (size_t i = 0; i < 50; ++i) {
        ov_event_loop_run(f.loop, 10000);
    }
    testrun(3 == capture_calls(&f.cap));
    testrun(ov_thread_lock_unlock(&f.app->events.lock));
    testrun(wait_calls(&f, 4));

    /* and dispatched again once the lock is free */
    testrun(ov_app_push(f.app, 80, event_msg("hello", "p-6")));
    testrun(wait_calls(&f, 5));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* As connection_schedule, for a worker which is called by the test */
static void make_ready(ov_app *app, Connection *conn) {

    conn->scheduled = true;

    lock(&app->connections.lock);
    size_t threads = app->config.limits.threads;
    app->config.limits.threads = 0; // wake none
    unlock(&app->connections.lock);

    connection_schedule(conn);

    lock(&app->connections.lock);
    app->config.limits.threads = threads;
    app->ready.workers++;
    unlock(&app->connections.lock);
}

int test_handle_in_app_thread(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    // the workers are done
    for (size_t i = 0; i < 100000; ++i) {
        lock(&f.app->connections.lock);
        size_t workers = f.app->ready.workers;
        unlock(&f.app->connections.lock);
        if (0 == workers) break;
        sched_yield();
    }
    testrun(0 == f.app->ready.workers);

    testrun(!ov_app_i_handle_in_app_thread(NULL, NULL));
    testrun(!ov_app_i_handle_in_app_thread(f.app->tloop, NULL));

    // other messages
    testrun(!ov_app_i_handle_in_app_thread(
        f.app->tloop,
        ov_thread_message_standard_create(42, ov_value_object())));
    AppMessage *msg = ov_app_i_message_create(APP_MSG_SEND, 5, 0);
    testrun(!ov_app_i_handle_in_app_thread(f.app->tloop, &msg->public));

    // nothing ready
    f.app->ready.workers = 1;
    msg = ov_app_i_message_create(APP_MSG_INPUT, 0, 0);
    testrun(ov_app_i_handle_in_app_thread(f.app->tloop, &msg->public));
    testrun(0 == f.app->ready.workers);

    Connection *conn = ov_app_i_connection_create(f.app, 5, 0, NULL);
    testrun(conn);

    // called synchronously
    Input *input = calloc(1, sizeof(Input));
    input->event = event_msg("hello", "t-2");
    testrun(ov_list_queue_push(conn->inputs, input));
    make_ready(f.app, conn);
    msg = ov_app_i_message_create(APP_MSG_INPUT, 0, 0);
    testrun(ov_app_i_handle_in_app_thread(f.app->tloop, &msg->public));
    testrun(1 == capture_calls(&f.cap));
    testrun(5 == f.cap.socket);
    testrun(!conn->scheduled);
    testrun(NULL == ov_app_i_context.app);
    testrun(0 == f.app->ready.workers);
    testrun(NULL == f.app->ready.first);
    testrun(NULL == f.app->ready.last);

    // closed while scheduled: freed, the input is ignored
    input = calloc(1, sizeof(Input));
    input->event = event_msg("hello", "t-3");
    testrun(ov_list_queue_push(conn->inputs, input));
    make_ready(f.app, conn);
    ov_app_i_connection_removed(conn);
    msg = ov_app_i_message_create(APP_MSG_INPUT, 0, 0);
    testrun(ov_app_i_handle_in_app_thread(f.app->tloop, &msg->public));
    testrun(1 == capture_calls(&f.cap));

    // freed with the app, if no worker got it
    conn = ov_app_i_connection_create(f.app, 6, 0, NULL);
    make_ready(f.app, conn);
    ov_app_i_connection_removed(conn);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t workers_of(ov_app *app) {

    lock(&app->connections.lock);
    size_t workers = app->ready.workers;
    unlock(&app->connections.lock);
    return workers;
}

/* A callback which takes the lock its pusher holds, as the ones of
 * ov_vocs_frontend do */
static pthread_mutex_t g_pusher = PTHREAD_MUTEX_INITIALIZER;
static atomic_int g_nested;
static atomic_int g_processed;
static pthread_t g_pusher_thread;

static void cb_takes_lock(void *userdata, const char *name, int socket,
                          const ov_value *input) {

    (void)userdata;
    (void)name;
    (void)socket;
    (void)input;

    atomic_fetch_add(&g_processed, 1);

    // it would wait for itself
    if (pthread_equal(g_pusher_thread, pthread_self())) {
        atomic_fetch_add(&g_nested, 1);
        return;
    }

    pthread_mutex_lock(&g_pusher);
    pthread_mutex_unlock(&g_pusher);
}

/* No worker can be woken, and none runs: what is ready is processed neither
 * by the caller nor by the event loop, but by the worker woken later */
int check_no_worker_woken(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    const uint64_t deadline = ov_time_get_current_time_usecs() + 10000000;
    while ((0 != workers_of(f.app)) &&
           (ov_time_get_current_time_usecs() < deadline))
        sched_yield();
    testrun(0 == workers_of(f.app));

    g_pusher_thread = pthread_self();
    atomic_store(&g_nested, 0);
    atomic_store(&g_processed, 0);
    testrun(ov_app_register(f.app, "locking", &f, cb_takes_lock));

    Connection *conn = ov_app_i_connection_create(f.app, 5, 0, NULL);
    testrun(conn);

    // more than one: processed one after the other
    for (int i = 0; i < 3; i++) {
        Input *input = calloc(1, sizeof(Input));
        input->event = event_msg("locking", "t-w");
        testrun(ov_list_queue_push(conn->inputs, input));
    }
    conn->scheduled = true;

    ov_thread_loop *tloop = f.app->tloop;

    f.app->tloop = NULL; // refuses each message
    pthread_mutex_lock(&g_pusher);
    connection_schedule(conn);
    pthread_mutex_unlock(&g_pusher);
    f.app->tloop = tloop;

    testrun(0 == atomic_load(&g_processed));
    testrun(0 == workers_of(f.app));
    testrun(conn == f.app->ready.first);

    // the event loop wakes a worker
    while ((3 > atomic_load(&g_processed)) &&
           (ov_time_get_current_time_usecs() < deadline))
        ov_event_loop_run(f.loop, 10000);

    testrun(3 == atomic_load(&g_processed));
    testrun(0 == atomic_load(&g_nested));

    while ((0 != workers_of(f.app)) &&
           (ov_time_get_current_time_usecs() < deadline))
        sched_yield();
    testrun(0 == workers_of(f.app));
    testrun(!conn->scheduled);
    testrun(NULL == f.app->ready.first);

    // nothing ready, or stopped: none is woken
    ov_app_i_ready_sweep(NULL);
    ov_app_i_ready_sweep(f.app);
    testrun(0 == workers_of(f.app));

    // each wake message was given back
    for (size_t i = 0; i < OV_APP_MAX_THREADS; ++i)
        testrun(!atomic_load(&f.app->ready.wake[i].used));

    // there are as many as workers
    for (size_t i = 0; i < OV_APP_MAX_THREADS; ++i)
        testrun(wake_message_get(f.app));
    testrun(!wake_message_get(f.app));
    for (size_t i = 0; i < OV_APP_MAX_THREADS; ++i)
        testrun(!ov_thread_message_free(&f.app->ready.wake[i].public));

    ov_app_i_connection_removed(conn);
    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_handle_in_app_loop(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    testrun(!ov_app_i_handle_in_app_loop(NULL, NULL));
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, NULL));

    AppMessage *amsg = ov_app_i_message_create(APP_MSG_SEND, 0, 0);
    amsg->value = event_msg("x", "l-1");
    testrun(!ov_app_i_handle_in_app_loop(NULL, &amsg->public));

    /* wrong type */
    amsg = ov_app_i_message_create(APP_MSG_INPUT, 0, 0);
    amsg->value = event_msg("x", "l-1");
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));

    /* unknown socket */
    amsg = ov_app_i_message_create(APP_MSG_SEND, 12345, 0);
    amsg->value = event_msg("x", "l-2");
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));

    /* connection 0: no check of the connection, refused */
    amsg = ov_app_i_message_create(APP_MSG_SEND, f.conn, 0);
    amsg->value = event_msg("x", "l-0");
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    amsg = ov_app_i_message_create(APP_MSG_CLOSE, f.conn, 0);
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));

    /* not queued for a socket which is no connection of the app */
    f.app->has_loop_thread = false;
    ov_value *out = event_msg("x", "l-0");
    testrun(!ov_app_send(f.app, 12345, out));
    testrun(!ov_app_close(f.app, 12345));
    out = ov_value_free(out);
    f.app->has_loop_thread = true;

    /* sent to the client */
    amsg = ov_app_i_message_create(APP_MSG_SEND, f.conn,
                                   ov_io_get_connection_id(f.io, f.conn));
    amsg->value = event_msg("x", "l-3");
    testrun(ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));

    ov_value *in = client_recv(&f);
    testrun(in);
    testrun(0 == strcmp("l-3", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_callbacks(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    /* invalid input, message is freed (checked with valgrind) */
    json_io_success(NULL, 1, event_msg("hello", "j-1"));
    testrun(!websocket_input(NULL, 1, (ov_memory_pointer){0}));
    testrun(!websocket_input(f.app, 1, (ov_memory_pointer){0}));
    websocket_io_callback(NULL, 1, event_msg("hello", "j-1"));
    websocket_io_callback(f.app, 1, NULL);
    json_io_failure(NULL, 1);

    /* valid input is pushed */
    const char *raw = "{\"event\":\"hello\",\"uuid\":\"j-2\"}";
    testrun(websocket_input(f.app, 31,
                            (ov_memory_pointer){.start = (uint8_t *)raw,
                                                .length = strlen(raw)}));
    testrun(wait_calls(&f, 1));
    testrun(31 == f.cap.socket);

    websocket_io_callback(f.app, 32, event_msg("hello", "j-3"));
    testrun(wait_calls(&f, 2));
    testrun(32 == f.cap.socket);

    /* io_socket feeds the json buffer */
    const char *str = "{\"event\":\"hello\",\"uuid\":\"j-4\"}";
    testrun(io_socket(f.app, 33, NULL,
                      (ov_memory_pointer){.start = (uint8_t *)str,
                                          .length = strlen(str)}));
    testrun(wait_calls(&f, 3));
    testrun(33 == f.cap.socket);

    /* failure closes the connection */
    testrun(client_send(&f, "nojson"));
    char buf[10];
    ssize_t r = -1;
    for (size_t i = 0; i < 100; ++i) {
        ov_event_loop_run(f.loop, 10000);
        r = recv(f.client, buf, sizeof(buf), 0);
        if (r >= 0) break;
    }
    testrun(0 == r);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_enable_websocket_events(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    testrun(!ov_app_enable_websocket_events(NULL, "localhost", "/"));
    testrun(!ov_app_enable_websocket_events(f.app, NULL, "/"));
    testrun(!ov_app_enable_websocket_events(f.app, "localhost", NULL));

    /* io without domains configured */
    testrun(!ov_app_enable_websocket_events(f.app, "localhost", "/"));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKET TESTS                                                    #SOCKET
 *
 *      ------------------------------------------------------------------------
 */

int test_socket_io_roundtrip(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    /* fixture already received the first message on conn */
    testrun(f.conn > 0);
    testrun(f.listener > 0);

    /* two messages in one write */
    testrun(client_send(&f, "{\"event\":\"hello\",\"uuid\":\"r-1\"}"
                            "{\"event\":\"hello\",\"uuid\":\"r-2\"}"));
    testrun(wait_calls(&f, 2));
    testrun(f.conn == f.cap.socket);

    /* message split over two writes */
    testrun(client_send(&f, "{\"event\":\"hel"));
    for (size_t i = 0; i < 5; ++i) {
        ov_event_loop_run(f.loop, 10000);
    }
    testrun(2 == capture_calls(&f.cap));
    testrun(client_send(&f, "lo\",\"uuid\":\"r-3\"}"));
    testrun(wait_calls(&f, 3));
    pthread_mutex_lock(&f.cap.lock);
    testrun(0 == strcmp("r-3", ov_value_api_get_uuid(f.cap.last)));
    pthread_mutex_unlock(&f.cap.lock);

    /* send */
    ov_value *msg = event_msg("reply", "r-4");
    testrun(!ov_app_send(NULL, f.conn, msg));
    testrun(!ov_app_send(f.app, f.conn, NULL));
    testrun(!ov_app_send(f.app, 12345, msg));
    testrun(ov_app_send(f.app, f.conn, msg));
    msg = ov_value_free(msg);

    ov_value *in = client_recv(&f);
    testrun(in);
    testrun(0 == strcmp("reply", ov_value_api_get_event(in)));
    testrun(0 == strcmp("r-4", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);

    /* invalid JSON closes the connection */
    testrun(client_send(&f, "}}not json{{"));
    char buf[10];
    ssize_t r = -1;
    for (size_t i = 0; i < 100; ++i) {
        ov_event_loop_run(f.loop, 10000);
        r = recv(f.client, buf, sizeof(buf), 0);
        if (r >= 0) break;
    }
    testrun(0 == r);
    testrun(1 == f.cap.closed);
    testrun(f.conn == f.cap.closed_socket);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_close(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    testrun(!ov_app_close(NULL, f.conn));
    /* unknown socket: nothing to close, reported as success by ov_io */
    testrun(ov_app_close(f.app, 12345));
    testrun(0 == f.cap.closed);

    testrun(ov_app_close(f.app, f.conn));
    testrun(1 == f.cap.closed);
    testrun(f.conn == f.cap.closed_socket);

    char buf[10];
    ssize_t r = -1;
    for (size_t i = 0; i < 100; ++i) {
        ov_event_loop_run(f.loop, 10000);
        r = recv(f.client, buf, sizeof(buf), 0);
        if (r >= 0) break;
    }
    testrun(0 == r);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_open_listener(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    testrun(-1 == ov_app_open_listener(NULL, f.listener_config));

    /* port in use */
    testrun(-1 == ov_app_open_listener(f.app, f.listener_config));

    /* user callbacks are replaced by the app */
    ov_io_socket_config config = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"}),
        .callbacks.userdata = &f.cap,
        .callbacks.close = cb_close_capture};

    int listener = ov_app_open_listener(f.app, config);
    testrun(-1 != listener);

    int client = ov_socket_create(config.socket, true, NULL);
    testrun(-1 != client);
    const char *str = "{\"event\":\"hello\",\"uuid\":\"o-1\"}";
    testrun((ssize_t)strlen(str) == send(client, str, strlen(str), 0));
    testrun(wait_calls(&f, 1));
    testrun(f.conn != f.cap.socket);
    close(client);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_app_open_connection(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    ov_io_socket_config config = {.socket = f.listener_config.socket};

    testrun(-1 == ov_app_open_connection(NULL, config));
    testrun(0 == f.cap.connected);

    /* the connection is tried at once, the socket is announced by the
     * connected callback in any case */
    int opened = ov_app_open_connection(f.app, config);

    int conn = -1;
    for (size_t i = 0; i < 300; ++i) {
        ov_event_loop_run(f.loop, 10000);
        pthread_mutex_lock(&f.cap.lock);
        if (f.cap.connected > 0) conn = f.cap.connected_socket;
        pthread_mutex_unlock(&f.cap.lock);
        if (-1 != conn) break;
    }
    testrun(-1 != conn);
    testrun(1 == f.cap.connected);
    testrun((-1 == opened) || (conn == opened));

    /* the app is client and server here: message over the connection */
    ov_value *msg = event_msg("hello", "c-1");
    testrun(ov_app_send(f.app, conn, msg));
    msg = ov_value_free(msg);
    testrun(wait_calls(&f, 1));
    pthread_mutex_lock(&f.cap.lock);
    int server_side = f.cap.socket;
    testrun(0 == strcmp("c-1", ov_value_api_get_uuid(f.cap.last)));
    pthread_mutex_unlock(&f.cap.lock);
    testrun(server_side != conn);
    testrun(server_side != f.conn);

    /* and back */
    msg = event_msg("hello", "c-2");
    testrun(ov_app_send(f.app, server_side, msg));
    msg = ov_value_free(msg);
    testrun(wait_calls(&f, 2));
    pthread_mutex_lock(&f.cap.lock);
    testrun(conn == f.cap.socket);
    pthread_mutex_unlock(&f.cap.lock);

    /* With login enabled, whoever connected to the app has to log in. The
     * peer the app connected to itself has not: its events are processed. */
    testrun(ov_app_enable_login(f.app));
    testrun(!ov_app_is_authenticated(f.app, conn));
    testrun(!ov_app_is_authenticated(f.app, server_side));

    msg = event_msg("hello", "c-3");
    testrun(ov_app_send(f.app, server_side, msg));
    msg = ov_value_free(msg);
    testrun(wait_calls(&f, 3));
    pthread_mutex_lock(&f.cap.lock);
    testrun(conn == f.cap.socket);
    testrun(0 == strcmp("c-3", ov_value_api_get_uuid(f.cap.last)));
    testrun(NULL == ov_value_api_get_error(f.cap.last));
    pthread_mutex_unlock(&f.cap.lock);

    /* the other way the event is refused: what comes back is the error */
    msg = event_msg("hello", "c-4");
    testrun(ov_app_send(f.app, conn, msg));
    msg = ov_value_free(msg);
    testrun(wait_calls(&f, 4));
    pthread_mutex_lock(&f.cap.lock);
    testrun(conn == f.cap.socket);
    testrun(0 == strcmp("c-4", ov_value_api_get_uuid(f.cap.last)));
    testrun(is_error(f.cap.last, OV_ERROR_CODE_AUTH));
    testrun(0 == ov_string_compare("not authenticated",
                                   ov_value_api_get_error_desc(f.cap.last)));
    pthread_mutex_unlock(&f.cap.lock);

    /* no io any more: nothing to connect or listen with */
    ov_io *io = f.app->config.io;
    f.app->config.io = NULL;
    testrun(-1 == ov_app_open_connection(f.app, config));
    testrun(-1 == ov_app_open_listener(f.app, config));
    testrun(!ov_app_enable_websocket_events(f.app, "localhost", "/"));
    f.app->config.io = io;

    fixture_teardown(&f);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKET DATA TESTS                                               #DATA
 *
 *      ------------------------------------------------------------------------
 */



static atomic_int order_next;
static atomic_bool order_ok;
static pthread_mutex_t order_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t order_cv = PTHREAD_COND_INITIALIZER;
static bool order_release = false;

static void cb_order(void *userdata, const char *event, int socket,
                     const ov_value *msg) {

    (void)event;
    ov_app *app = userdata;

    int n = atoi(ov_value_api_get_uuid(msg));
    if (n != atomic_load(&order_next)) atomic_store(&order_ok, false);

    // Hold message 0 until all 100 messages have been queued on the connection
    if (0 == n) {
        struct timespec deadline = {0};
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += 5;
        pthread_mutex_lock(&order_mu);
        while (!order_release) {
            if (ETIMEDOUT ==
                pthread_cond_timedwait(&order_cv, &order_mu, &deadline))
                break;
        }
        pthread_mutex_unlock(&order_mu);
    }

    ov_app_send(app, socket, msg);
    atomic_fetch_add(&order_next, 1);
}

/*----------------------------------------------------------------------------*/

int test_order_and_slow_callback(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 20000));
    atomic_store(&order_next, 0);
    atomic_store(&order_ok, true);
    pthread_mutex_lock(&order_mu);
    order_release = false;
    pthread_mutex_unlock(&order_mu);

    testrun(ov_app_register(f.app, "order", f.app, cb_order));

    for (int i = 0; i < 100; ++i) {
        char uuid[10];
        snprintf(uuid, sizeof(uuid), "%i", i);
        testrun(ov_app_push(f.app, f.conn, event_msg("order", uuid)));
    }

    pthread_mutex_lock(&order_mu);
    order_release = true;
    pthread_cond_broadcast(&order_cv);
    pthread_mutex_unlock(&order_mu);

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (100 > atomic_load(&order_next)) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {
        ov_event_loop_run(f.loop, 10000);
    }
    testrun(100 == atomic_load(&order_next));
    testrun(atomic_load(&order_ok));

    // sent by the loop
    ov_value *in = client_recv(&f);
    testrun(in);
    in = ov_value_free(in);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static atomic_int slow_calls;

static void cb_slow(void *userdata, const char *event, int socket,
                    const ov_value *input) {

    UNUSED(userdata);
    UNUSED(event);
    UNUSED(socket);
    UNUSED(input);

    usleep(50000);
    atomic_fetch_add(&slow_calls, 1);
}


int test_small_queue(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    f.app = ov_app_free(f.app);

    ov_app_config config = {.loop = f.loop, .io = f.io};
    config.limits.threads = 1;
    config.limits.message_queue_capacity = 3;
    snprintf(config.session, sizeof(config.session), "%s", f.dir);
    f.app = ov_app_create(config);
    testrun(f.app);
    testrun(ov_app_register(f.app, "slow", f.app, cb_slow));

    f.listener_config = (ov_io_socket_config){
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"})};
    testrun(-1 != ov_app_open_listener(f.app, f.listener_config));

    atomic_store(&slow_calls, 0);
    int clients[20];

    for (size_t i = 0; i < 20; ++i) clients[i] = connect_client(&f);
    for (size_t i = 0; i < 20; ++i)
        testrun(send_str(clients[i], "{\"event\":\"slow\"}"));

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (20 > atomic_load(&slow_calls)) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, 10000);

    testrun(20 == atomic_load(&slow_calls));

    for (size_t i = 0; i < 20; ++i) close(clients[i]);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Many events sent at once do not keep the others waiting */
int test_one_event_per_turn(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));
    testrun(ov_app_register(f.app, "slow", f.app, cb_slow));
    atomic_store(&slow_calls, 0);

    // as many busy connections as there are workers
    int clients[4];
    for (size_t i = 0; i < 4; ++i) {
        clients[i] = connect_client(&f);
        for (size_t k = 0; k < 40; ++k)
            testrun(send_str(clients[i], "{\"event\":\"slow\"}"));
    }

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (4 > atomic_load(&slow_calls)) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, 10000);

    testrun(client_send(&f, "{\"event\":\"hello\",\"uuid\":\"e-1\"}"));
    testrun(wait_calls(&f, 1));
    testrun(40 > atomic_load(&slow_calls));

    // all are processed
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (160 > atomic_load(&slow_calls)) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, 10000);

    testrun(160 == atomic_load(&slow_calls));

    // Pause background workers so this single-step test drives conn exclusively
    lock(&f.app->connections.lock);
    f.app->ready.stop = true;
    unlock(&f.app->connections.lock);
    for (size_t i = 0; i < 100000; ++i) {
        lock(&f.app->connections.lock);
        size_t w = f.app->ready.workers;
        unlock(&f.app->connections.lock);
        if (0 == w) break;
        sched_yield();
    }

    // events parsed before some invalid input are processed first
    Connection *conn = ov_app_i_connection_create(f.app, 5, 0, NULL);
    testrun(conn);
    json_io_success(conn, 5, event_msg("hello", "e-2"));
    json_io_success(conn, 5, event_msg("hello", "e-3"));
    json_io_failure(conn, 5);
    make_ready(f.app, conn);
    testrun(conn == ov_app_i_ready_pop_unlocked(f.app));
    testrun(connection_process(conn));
    connection_schedule(conn);
    testrun(2 == capture_calls(&f.cap));
    testrun(!conn->close_called);

    for (size_t i = 0; i < 100000; ++i) {
        lock(&f.app->connections.lock);
        bool sched = conn->scheduled;
        Connection *next = ov_app_i_ready_pop_unlocked(f.app);
        unlock(&f.app->connections.lock);
        if (!sched && !next) break;
        if (!next) sched_yield();
        else if (connection_process(next)) connection_schedule(next);
    }

    testrun(3 == capture_calls(&f.cap));
    testrun(conn->close_called);
    lock(&f.app->connections.lock);
    f.app->ready.workers = 0;
    f.app->ready.stop = false;
    unlock(&f.app->connections.lock);
    conn = ov_app_i_connection_free(conn);

    for (size_t i = 0; i < 4; ++i) close(clients[i]);

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Others are served while passwords are checked */

/*----------------------------------------------------------------------------*/

int test_connection_events(void) {

    /* The events parsed for a connection wait in order, limited in number,
     * and nothing is taken once the input failed */

    ov_app app = {0};
    stub_app_init(&app);
    app.config.limits.connection_inputs = 2;

    testrun(NULL == ov_app_i_connection_free(NULL));
    testrun(NULL == ov_app_i_connection_removed(NULL));
    testrun(NULL == ov_app_i_input_free(NULL));

    Connection *conn = ov_app_i_connection_create(&app, -1, 7, "example.com");
    testrun(conn);
    testrun(&app == conn->app);
    testrun(-1 == conn->socket);
    testrun(7 == conn->id);
    testrun(0 == ov_string_compare("example.com", conn->domain));
    testrun(0 == conn->peer_ip[0]);
    testrun(!conn->accepted);
    testrun(NULL == event_pop(conn));

    json_io_success(conn, -1, event_msg("hello", "1"));
    json_io_success(conn, -1, event_msg("hello", "2"));
    testrun(2 == conn->parsed_events);
    testrun(!conn->failed);
    testrun(conn->first_event && conn->last_event);
    testrun(0 == strcmp("1", ov_value_api_get_uuid(conn->first_event->event)));
    testrun(0 == strcmp("2", ov_value_api_get_uuid(conn->last_event->event)));

    /* one too many: the input failed, the event is not taken */
    json_io_success(conn, -1, event_msg("hello", "3"));
    testrun(conn->failed);
    testrun(2 == conn->parsed_events);
    testrun(0 == strcmp("2", ov_value_api_get_uuid(conn->last_event->event)));

    /* the ones parsed before are still to be processed, in order */
    Input *event = event_pop(conn);
    testrun(event && (0 == strcmp("1", ov_value_api_get_uuid(event->event))));
    testrun(1 == conn->parsed_events);
    event = ov_app_i_input_free(event);

    /* failed stays failed, also with room again */
    testrun(conn->failed);
    json_io_success(conn, -1, event_msg("hello", "4"));
    testrun(1 == conn->parsed_events);

    const char *raw = "{\"event\":\"hello\",\"uuid\":\"5\"}";
    ov_buffer *bytes = ov_buffer_create(strlen(raw));
    testrun(ov_buffer_set(bytes, raw, strlen(raw)));
    process_bytes(conn, bytes);
    testrun(NULL == conn->buffer);
    testrun(1 == conn->parsed_events);

    event = event_pop(conn);
    testrun(event && (0 == strcmp("2", ov_value_api_get_uuid(event->event))));
    event = ov_app_i_input_free(event);
    testrun(0 == conn->parsed_events);
    testrun(NULL == conn->first_event);
    testrun(NULL == conn->last_event);
    testrun(NULL == event_pop(conn));

    /* removed from the app while a worker has it: closed, but kept for the
     * worker to free */
    conn->scheduled = true;
    testrun(NULL == ov_app_i_connection_removed(conn));
    testrun(conn->closed);
    testrun(7 == conn->id);
    testrun(NULL == ov_app_i_connection_free(conn));

    /* --- no limit of events: all are taken -------------------------------- */

    app.config.limits.connection_inputs = 0;
    conn = ov_app_i_connection_create(&app, -1, 9, NULL);
    testrun(conn);
    for (size_t i = 0; i < 50; ++i)
        json_io_success(conn, -1, event_msg("hello", "n"));
    testrun(!conn->failed);
    testrun(50 == conn->parsed_events);
    testrun(NULL == ov_app_i_connection_free(conn));

    /* --- bytes: events of one read, the rest waits for the next --------- */

    app.config.limits.connection_inputs = 10;
    app.config.limits.max_connection_bytes = 0; // the default applies

    conn = ov_app_i_connection_create(&app, -1, 8, NULL);
    testrun(conn);
    testrun(NULL == conn->domain);

    const char *two = "{\"event\":\"hello\",\"uuid\":\"6\"}"
                      "{\"event\":\"hello\",\"uuid\":\"7\"}{\"event\":";
    testrun(ov_buffer_set(bytes, two, strlen(two)));
    process_bytes(conn, bytes);
    testrun(conn->buffer);
    testrun(!conn->failed);
    testrun(2 == conn->parsed_events);
    testrun(0 == strcmp("6", ov_value_api_get_uuid(conn->first_event->event)));

    const char *rest = "\"hello\",\"uuid\":\"8\"}";
    testrun(ov_buffer_set(bytes, rest, strlen(rest)));
    process_bytes(conn, bytes);
    testrun(!conn->failed);
    testrun(3 == conn->parsed_events);
    testrun(0 == strcmp("8", ov_value_api_get_uuid(conn->last_event->event)));

    /* no JSON: failed, what was parsed stays */
    const char *junk = "}]";
    testrun(ov_buffer_set(bytes, junk, strlen(junk)));
    process_bytes(conn, bytes);
    testrun(conn->failed);
    testrun(3 == conn->parsed_events);

    /* input without content is freed as any other */
    Input *input = calloc(1, sizeof(Input));
    testrun(input);
    input->bytes = ov_buffer_create(16);
    testrun(input->bytes && (0 == input->bytes->length));
    testrun(NULL == ov_app_i_input_free(input));

    /* freed with the events still waiting */
    testrun(NULL == ov_app_i_connection_free(conn));

    bytes = ov_buffer_free(bytes);

    /* --- the lock fails (fatal): the event is not lost ------------------ */

    app.config.limits.connection_inputs = 10;
    conn = ov_app_i_connection_create(&app, -1, 11, NULL);
    testrun(conn);
    json_io_success(conn, -1, event_msg("hello", "9"));
    testrun(1 == conn->parsed_events);
    conn->scheduled = true;

    // (held by this thread: EDEADLK, which lock() does not retry)
    testrun(ov_thread_lock_try_lock(&app.connections.lock));
    connection_process(conn);
    testrun(ov_thread_lock_unlock(&app.connections.lock));

    testrun(conn->first_event);
    testrun(1 == conn->parsed_events);
    testrun(0 == strcmp("9", ov_value_api_get_uuid(conn->first_event->event)));
    testrun(NULL == ov_app_i_connection_free(conn));

    /* --- open or not, without the lock of an app set up ------------------ */

    ov_app bare = {0};
    testrun(ov_app_i_connection_is_open(&bare, 5, 1));
    bare.config.io = (ov_io *)&bare; // (not used, just there)
    testrun(!ov_app_i_connection_is_open(&bare, 5, 1));

    stub_app_clear(&app);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static Input *bytes_input(const char *str) {

    Input *input = calloc(1, sizeof(Input));
    if (!input) return NULL;

    input->bytes = ov_buffer_create(strlen(str));
    if (!input->bytes || !ov_buffer_set(input->bytes, str, strlen(str)))
        return ov_app_i_input_free(input);

    return input;
}

/*----------------------------------------------------------------------------*/

int test_io_refused(void) {

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    uint64_t id = ov_app_i_connection_id(f.app, f.conn);
    testrun(0 != id);

    Connection *conn =
        ov_dict_get(f.app->connections.dict, (void *)(intptr_t)f.conn);
    testrun(conn);
    testrun(conn->accepted);
    testrun(0 == strcmp("127.0.0.1", conn->peer_ip));

    /* --- callbacks of the io with nothing to work with ------------------ */

    const char *raw = "{\"event\":\"hello\",\"uuid\":\"x-1\"}";
    ov_memory_pointer content = {.start = (uint8_t *)raw,
                                 .length = strlen(raw)};

    testrun(!io_socket(NULL, f.conn, NULL, content));
    testrun(!io_socket(f.app, f.conn, NULL, (ov_memory_pointer){0}));
    testrun(!io_socket(f.app, f.conn, NULL,
                       (ov_memory_pointer){.start = (uint8_t *)raw}));
    close_socket(NULL, f.conn);
    cb_connected(NULL, f.conn);

    /* nothing of it closed the connection or was taken for an event */
    testrun(id == ov_app_i_connection_id(f.app, f.conn));
    testrun(0 == f.cap.closed);
    testrun(0 == capture_calls(&f.cap));

    /* the connected callback is optional */
    f.app->config.callbacks.connected = NULL;
    cb_connected(f.app, f.conn);
    testrun(0 == f.cap.connected);
    f.app->config.callbacks.connected = cb_connected_capture;
    cb_connected(f.app, f.conn);
    testrun(1 == f.cap.connected);
    testrun(f.conn == f.cap.connected_socket);

    /* --- an event of the websocket for a connection which is gone ------- */

    f.app->has_loop_thread = false; // as some worker: finds no new connection
    websocket_io_callback(f.app, 9999, event_msg("hello", "x-2"));
    f.app->has_loop_thread = true;
    for (size_t i = 0; i < 3; ++i) ov_event_loop_run(f.loop, 10000);
    testrun(0 == capture_calls(&f.cap));

    /* --- the login state told to the io ---------------------------------- */

    testrun(!ov_app_i_io_authenticated(NULL, f.conn, id, true));
    testrun(!ov_app_i_io_authenticated(f.app, f.conn, 0, true));
    testrun(!ov_app_i_io_authenticated(f.app, f.conn, id + 1, true));
    testrun(!ov_app_i_io_authenticated(f.app, 9999, id, true));
    testrun(ov_app_i_io_authenticated(f.app, f.conn, id, true));
    testrun(ov_app_i_io_authenticated(f.app, f.conn, id, false));

    ov_io *io = f.app->config.io;
    f.app->config.io = NULL;
    testrun(!ov_app_i_io_authenticated(f.app, f.conn, id, true));
    f.app->config.io = io;

    /* by a worker: queued for the loop, which tells the io */
    f.app->has_loop_thread = false;
    testrun(ov_app_i_io_authenticated(f.app, f.conn, id, true));
    testrun(ov_app_i_io_authenticated(f.app, f.conn, id + 1, true));
    f.app->has_loop_thread = true;
    for (size_t i = 0; i < 3; ++i) ov_event_loop_run(f.loop, 10000);

    AppMessage *amsg = ov_app_i_message_create(APP_MSG_AUTHENTICATED, f.conn, id);
    testrun(ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    amsg = ov_app_i_message_create(APP_MSG_UNAUTHENTICATED, f.conn, id);
    testrun(ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));

    /* of a connection which is closed meanwhile, or never was */
    amsg = ov_app_i_message_create(APP_MSG_AUTHENTICATED, f.conn, id + 1);
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    amsg = ov_app_i_message_create(APP_MSG_AUTHENTICATED, 9999, 0);
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));

    /* --- messages of somebody else are no messages of the app ----------- */

    int types[] = {APP_MSG_SEND, APP_MSG_AUTHENTICATED, APP_MSG_UNAUTHENTICATED,
                   APP_MSG_LDAP, APP_MSG_BROADCAST, 4711};

    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {

        ov_thread_message *foreign =
            ov_thread_message_standard_create(types[i], ov_value_object());
        testrun(foreign);
        foreign->socket = f.conn;
        testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, foreign));
    }

    testrun(0 == atomic_load(&f.app->login.queued));
    testrun(client_recv_nothing(&f));
    testrun(id == ov_app_i_connection_id(f.app, f.conn));

    /* a broadcast is sent to whoever still is the connection it was for */
    amsg = ov_app_i_message_create(APP_MSG_BROADCAST, 0, 0);
    amsg->text = ov_string_dup("{\"event\":\"news\",\"uuid\":\"b-1\"}");
    amsg->receivers = calloc(2, sizeof(Receiver));
    amsg->receivers[0] = (Receiver){.socket = f.conn, .connection = id + 1};
    amsg->receivers[1] = (Receiver){.socket = f.conn, .connection = id};
    amsg->count = 2;
    testrun(ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));

    ov_value *in = client_recv(&f);
    testrun(in && (0 == strcmp("b-1", ov_value_api_get_uuid(in))));
    in = ov_value_free(in);
    testrun(client_recv_nothing(&f));

    /* --- input of a connection is limited in bytes ----------------------- */

    /* (as if some worker had the connection: nothing is processed, the
     * input waits) */
    lock(&f.app->connections.lock);
    conn->scheduled = true;
    unlock(&f.app->connections.lock);

    f.app->config.limits.max_connection_bytes = 40;

    Input *input = bytes_input(
        "{\"event\":\"hello\",\"uuid\":\"more than 40 bytes of input\"}");
    testrun(input);
    testrun(!ov_app_i_connection_push(f.app, f.conn, id, input));
    testrun(0 == conn->pending_bytes);
    input = ov_app_i_input_free(input);

    input = bytes_input("{\"event\":\"hello\",\"uuid\":\"p-1\"}");
    testrun(input && (30 == input->bytes->length));
    testrun(ov_app_i_connection_push(f.app, f.conn, id, input));
    testrun(30 == conn->pending_bytes);

    /* fits the limit alone, not with what waits */
    input = bytes_input("{\"event\":\"hello\",\"uuid\":\"p-2\"}");
    testrun(!ov_app_i_connection_push(f.app, f.conn, id, input));
    testrun(30 == conn->pending_bytes);
    testrun(1 == ov_list_count(conn->inputs));
    input = ov_app_i_input_free(input);

    /* an event counts no bytes, the result of a login is always taken */
    f.app->config.limits.connection_inputs = 1;
    input = calloc(1, sizeof(Input));
    input->event = event_msg("hello", "p-3");
    testrun(!ov_app_i_connection_push(f.app, f.conn, id, input));
    input = ov_app_i_input_free(input);

    input = calloc(1, sizeof(Input));
    input->auth.request = event_msg("login", "p-4");
    ov_value_object_set(input->auth.request, ASYNC_KEY_CONNECTION,
                        ov_value_int((int64_t)id));
    input->auth.result = OV_LDAP_AUTH_REJECTED;
    testrun(ov_app_i_connection_push(f.app, f.conn, id, input));
    testrun(2 == ov_list_count(conn->inputs));
    testrun(30 == conn->pending_bytes);

    /* not for another connection of the socket */
    input = calloc(1, sizeof(Input));
    input->event = event_msg("hello", "p-5");
    f.app->has_loop_thread = false;
    testrun(!ov_app_i_connection_push(f.app, f.conn, id + 1, input));
    f.app->has_loop_thread = true;
    input = ov_app_i_input_free(input);

    /* no limit set: the default, which is far more */
    f.app->config.limits.connection_inputs = 100;
    f.app->config.limits.max_connection_bytes = 0;
    input = bytes_input("{\"event\":\"hello\",\"uuid\":\"p-6\"}");
    testrun(ov_app_i_connection_push(f.app, f.conn, id, input));
    testrun(60 == conn->pending_bytes);

    /* the worker takes it: all processed in order, the bytes are counted
     * as taken */
    testrun(0 == capture_calls(&f.cap));
    connection_schedule(conn);

    in = client_recv(&f);
    testrun(is_error(in, OV_ERROR_CODE_AUTH));
    testrun(0 == strcmp("p-4", ov_value_api_get_uuid(in)));
    in = ov_value_free(in);

    testrun(wait_calls(&f, 2));
    pthread_mutex_lock(&f.cap.lock);
    testrun(0 == strcmp("p-6", ov_value_api_get_uuid(f.cap.last)));
    pthread_mutex_unlock(&f.cap.lock);

    size_t pending = 1;
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 != pending) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {
        lock(&f.app->connections.lock);
        pending = conn->pending_bytes + (conn->scheduled ? 1 : 0);
        unlock(&f.app->connections.lock);
        sched_yield();
    }
    testrun(0 == pending);

    /* --- closed by a message, of the connection it is for only ---------- */

    testrun(!ov_app_close(NULL, f.conn));

    amsg = ov_app_i_message_create(APP_MSG_CLOSE, f.conn, id + 1);
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    testrun(id == ov_app_i_connection_id(f.app, f.conn));
    testrun(0 == f.cap.closed);

    amsg = ov_app_i_message_create(APP_MSG_CLOSE, f.conn, id);
    testrun(ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    testrun(run_until_closed(&f));
    testrun(f.conn == f.cap.closed_socket);
    testrun(0 == ov_app_i_connection_id(f.app, f.conn));
    testrun(NULL ==
            ov_dict_get(f.app->connections.dict, (void *)(intptr_t)f.conn));

    fixture_teardown(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_websocket_events_of_domain(void) {

    /* Websocket events are enabled for an uri of a domain the io has */

    char dir[PATH_MAX] = {0};
    snprintf(dir, sizeof(dir), "%s", "/tmp/ov_app_test_XXXXXX");
    testrun(mkdtemp(dir));

    char sessions[PATH_MAX] = {0};
    snprintf(sessions, sizeof(sessions), "%s", "/tmp/ov_app_test_XXXXXX");
    testrun(mkdtemp(sessions));

    ov_value *conf = ov_value_object();
    ov_value *cert = ov_value_object();
    ov_value_object_set(conf, OV_KEY_NAME, ov_value_string("openvocs.test"));
    ov_value_object_set(conf, OV_KEY_PATH, ov_value_string(dir));
    ov_value_object_set(conf, OV_KEY_CERTIFICATE, cert);
    ov_value_object_set(cert, OV_KEY_FILE, ov_value_string(OV_TEST_CERT));
    ov_value_object_set(cert, OV_KEY_KEY, ov_value_string(OV_TEST_CERT_KEY));

    char file[PATH_MAX + 32] = {0};
    snprintf(file, sizeof(file), "%s/openvocs.test", dir);
    testrun(ov_value_json_write_file(file, conf, false));
    conf = ov_value_free(conf);

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_io_config io_config = {.loop = loop};
    snprintf(io_config.domain.path, sizeof(io_config.domain.path), "%s", dir);
    ov_io *io = ov_io_create(io_config);
    testrun(io);
    testrun(ov_io_get_domain(io, "openvocs.test"));

    ov_app_config config = {.loop = loop, .io = io};
    config.limits.threads = 1;
    snprintf(config.session, sizeof(config.session), "%s", sessions);
    ov_app *app = ov_app_create(config);
    testrun(app);

    testrun(!ov_app_enable_websocket_events(app, "unknown.test", "/events"));
    testrun(!ov_app_enable_websocket_events(app, NULL, "/events"));
    testrun(!ov_app_enable_websocket_events(app, "openvocs.test", NULL));

    /* not by a thread which is not the one of the loop */
    app->has_loop_thread = false;
    testrun(!ov_app_enable_websocket_events(app, "openvocs.test", "/events"));
    app->has_loop_thread = true;

    testrun(ov_app_enable_websocket_events(app, "openvocs.test", "/events"));

    /* the uri is the one of the app now: its input and its close are not
     * given to somebody else */
    int other = 0;
    testrun(!ov_io_set_websocket_input(io, "openvocs.test", "/events", &other,
                                       websocket_input));
    testrun(!ov_io_set_websocket_close(io, "openvocs.test", "/events", &other,
                                       close_socket));
    testrun(ov_io_set_websocket_input(io, "openvocs.test", "/events", app,
                                      websocket_input));
    testrun(!ov_io_set_websocket_input(io, "openvocs.test", "/other", app,
                                       websocket_input));

    /* another uri of the domain */
    testrun(ov_app_enable_websocket_events(app, "openvocs.test", "/second"));

    app = ov_app_free(app);
    testrun(NULL == app);

    /* freed: the io has no events of the app any more */
    testrun(!ov_io_set_websocket_input(io, "openvocs.test", "/events", &other,
                                       websocket_input));

    io = ov_io_free(io);
    loop = ov_event_loop_free(loop);
    ov_dir_tree_remove(dir);
    ov_dir_tree_remove(sessions);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool cb_ignore_message(ov_thread_loop *tloop, ov_thread_message *msg) {

    (void)tloop;
    ov_thread_message_free(msg);
    return true;
}

/*----------------------------------------------------------------------------*/

int test_fixture_helpers(void) {

    /* What the tests of the app rely on */

    testrun(!is_error(NULL, OV_ERROR_CODE_AUTH));
    testrun(!is_success(NULL, "u"));

    ov_value *request = event_msg("x", "u-1");
    ov_value *error = ov_value_api_create_error_response(
        request, OV_ERROR_CODE_AUTH, OV_ERROR_DESC_AUTH);
    ov_value *success = ov_value_api_create_success_response(request);

    testrun(is_error(error, OV_ERROR_CODE_AUTH));
    testrun(!is_error(error, OV_ERROR_CODE_PROCESSING_ERROR));
    testrun(!is_error(success, OV_ERROR_CODE_AUTH));
    testrun(!is_error(request, OV_ERROR_CODE_AUTH));
    testrun(is_success(success, "u-1"));
    testrun(!is_success(success, "u-2"));
    testrun(!is_success(error, "u-1"));
    testrun(!is_success(request, "u-1"));

    request = ov_value_free(request);
    error = ov_value_free(error);
    success = ov_value_free(success);

    /* a stub without locks is cleared as one with them */
    ov_app stub = {0};
    stub_app_clear(&stub);
    stub_app_init(&stub);
    testrun(stub.connections.lock_init && stub.events.lock_init);
    testrun(ov_app_cast(&stub));
    stub_app_clear(&stub);

    capture cap;
    capture_init(&cap);
    cb_capture_event(&cap, NULL, 3, NULL);
    testrun(1 == capture_calls(&cap));
    testrun(0 == cap.event[0]);
    testrun(3 == cap.socket);
    testrun(NULL == cap.last);
    capture_clear(&cap);

    FIXTURE(f);
    testrun(fixture_setup(&f, NULL, 500000));

    /* the client gets what is sent, one message at a time, whatever is
     * within its strings */
    const char *raw = " \r\n\t{\"uuid\":\"h-1\",\"text\":\"}{\\\"]\\\\\","
                      "\"list\":[{\"a\":[1,2]}]}";
    testrun(ov_io_send(f.io, f.conn,
                       (ov_memory_pointer){.start = (uint8_t *)raw,
                                           .length = strlen(raw)}));
    ov_value *in = client_recv(&f);
    testrun(in && (0 == strcmp("h-1", ov_value_api_get_uuid(in))));
    testrun(0 == ov_string_compare(
                     "}{\"]\\", ov_value_get_string(ov_value_object_get(in, "text"))));
    testrun(2 == ov_value_array_count(ov_value_pointer_get(in, "/list/0/a")));
    in = ov_value_free(in);

    const char *list = "[1,[2,3],\"]\"]";
    testrun(ov_io_send(f.io, f.conn,
                       (ov_memory_pointer){.start = (uint8_t *)list,
                                           .length = strlen(list)}));
    in = client_recv(&f);
    testrun(3 == ov_value_array_count(in));
    in = ov_value_free(in);

    /* something received is not nothing */
    testrun(client_recv_nothing(&f));
    testrun(ov_io_send(f.io, f.conn,
                       (ov_memory_pointer){.start = (uint8_t *)list,
                                           .length = strlen(list)}));
    testrun(!client_recv_nothing(&f));

    /* --- messages for the loop of something which is no app -------------- */

    int no_app = 0;
    ov_thread_loop *tloop = ov_thread_loop_create(
        f.loop,
        (ov_thread_loop_callbacks){.handle_message_in_thread = cb_ignore_message,
                                   .handle_message_in_loop = cb_ignore_message},
        &no_app);
    testrun(tloop);

    AppMessage *amsg = ov_app_i_message_create(APP_MSG_SEND, f.conn, 0);
    amsg->value = event_msg("x", "h-2");
    testrun(!ov_app_i_handle_in_app_loop(tloop, &amsg->public));
    amsg = ov_app_i_message_create(APP_MSG_INPUT, 0, 0);
    testrun(!ov_app_i_handle_in_app_thread(tloop, &amsg->public));
    testrun(client_recv_nothing(&f));
    tloop = ov_thread_loop_free(tloop);

    /* a check with LDAP for a connection closed meanwhile, without the id
     * of a request: nothing to end, nothing done */
    uint64_t id = ov_app_i_connection_id(f.app, f.conn);
    atomic_store(&f.app->login.queued, 1);
    amsg = ov_app_i_message_create(APP_MSG_LDAP, f.conn, id + 1);
    testrun(!ov_app_i_handle_in_app_loop(f.app->tloop, &amsg->public));
    testrun(0 == atomic_load(&f.app->login.queued));
    testrun(id == ov_app_i_connection_id(f.app, f.conn));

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
        testrun_test(test_ov_app_register);
    testrun_test(test_ov_app_subscribe);
        testrun_test(test_parallel);
        testrun_test(test_serial_per_connection);
        testrun_test(test_input_limit);
        testrun_test(test_stress);
        testrun_test(test_ov_app_push);
        testrun_test(test_handle_in_app_thread);
        testrun_test(check_no_worker_woken);
    testrun_test(test_handle_in_app_loop);
        testrun_test(test_io_callbacks);
        testrun_test(test_ov_app_enable_websocket_events);
        testrun_test(test_socket_io_roundtrip);
        testrun_test(test_ov_app_close);
        testrun_test(test_ov_app_open_listener);
        testrun_test(test_ov_app_open_connection);
        testrun_test(test_order_and_slow_callback);
        testrun_test(test_small_queue);
        testrun_test(test_one_event_per_turn);
        testrun_test(test_connection_events);
        testrun_test(test_io_refused);
        testrun_test(test_websocket_events_of_domain);
        testrun_test(test_fixture_helpers);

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
