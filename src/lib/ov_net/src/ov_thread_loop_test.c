/***

  Copyright   2018       German Aerospace Center DLR e.V.,
  German Space Operations Center (GSOC)

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

http://www.apache.org/licenses/LICENSE-2.0

Unless required by processlicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.

This file is part of the openvocs project. http://openvocs.org

 ***/ /**

      \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
      \date               2018-07-12

     **/
/*---------------------------------------------------------------------------*/

#include "ov_thread_loop.c"
#include <errno.h>
#include <ov_test/ov_test.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>

#include <unistd.h>
#include <math.h>
#include <stdint.h>
#include <sys/socket.h>

/*---------------------------------------------------------------------------*/

#define MAX_STRLEN 50000

/******************************************************************************
 *                               HELPER METHODS
 ******************************************************************************/

static bool configs_equal(ov_thread_loop_config c1, ov_thread_loop_config c2) {

    if (c1.message_queue_capacity != c2.message_queue_capacity)
        return false;
    if (c1.lock_timeout_usecs != c2.lock_timeout_usecs)
        return false;
    if (c1.num_threads != c2.num_threads)
        return false;
    if (c1.disable_to_loop_queue != c2.disable_to_loop_queue)
        return false;

    return true;
}

/******************************************************************************
 *                                   TESTS
 ******************************************************************************/

static bool test_handler(ov_thread_loop *p, ov_thread_message *msg) {

    UNUSED(p);

    return 0 != msg;
}

/*----------------------------------------------------------------------------*/

int test_ov_thread_loop_create(void) {

    ov_thread_loop_callbacks callbacks = {0};

    ov_thread_loop *process = ov_thread_loop_create(0, callbacks, 0);

    testrun(0 == process);

    callbacks.handle_message_in_loop = test_handler;

    process = ov_thread_loop_create(0, callbacks, 0);

    testrun(0 == process);

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(0 != loop);

    process = ov_thread_loop_create(loop, callbacks, 0);
    testrun(0 == process);

    callbacks.handle_message_in_thread = test_handler;

    process = ov_thread_loop_create(loop, callbacks, 0);
    testrun(0 != process);

    testrun(0 == ov_thread_loop_free(process));

    int test_data = 42;

    process = ov_thread_loop_create(loop, callbacks, &test_data);

    testrun(0 != process);

    void *data_ptr = ov_thread_loop_get_data(process);

    testrun(0 != data_ptr);
    testrun(42 == *(int *)data_ptr);

    process = ov_thread_loop_free(process);
    testrun(0 == process);

    loop = ov_event_loop_free(loop);
    testrun(0 == loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_thread_pool *pool_free_fails(ov_thread_pool *pool) {
    return pool;
}

/*----------------------------------------------------------------------------*/

int test_ov_thread_loop_free(void) {

    testrun(0 == ov_thread_loop_free(0));

    ov_thread_loop_callbacks callbacks = {

        .handle_message_in_loop = test_handler,
        .handle_message_in_thread = test_handler,

    };

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);

    tpp = ov_thread_loop_free(tpp);

    testrun(0 == tpp);

    /* The pool cannot be stopped: nothing is freed, the threads of it
     * would use queue and lock (run under ASan) */

    tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);
    testrun(ov_thread_loop_start_threads(tpp));
    testrun(tpp->pool);

    ov_thread_pool *(*pool_free)(ov_thread_pool *) = tpp->pool->free;
    tpp->pool->free = pool_free_fails;

    testrun(tpp == ov_thread_loop_free(tpp));
    testrun(tpp->pool);
    testrun(tpp->to_threads.queue);
    testrun(tpp->to_loop.queue);

    tpp->pool->free = pool_free;
    testrun(0 == ov_thread_loop_free(tpp));

    loop = ov_event_loop_free(loop);

    testrun(0 == loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t g_stale_handler_calls = 0;

static bool count_handler(ov_thread_loop *p, ov_thread_message *msg) {

    UNUSED(p);
    UNUSED(msg);
    g_stale_handler_calls++;
    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_thread_loop_free_unregisters(void) {

    /* Run under ASan: free used to close the catch socket without
     * unregistering it, so the loop called msg_to_loop_handler with the
     * freed thread loop once the fd number was reused. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_thread_loop_callbacks callbacks = {
        .handle_message_in_loop = count_handler,
        .handle_message_in_thread = count_handler,
    };

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);

    int old_catch = tpp->to_loop.catch;
    int old_trigger = tpp->to_loop.trigger;

    testrun(0 == ov_thread_loop_free(tpp));

    // reuse both fd numbers (lowest free numbers are reused)
    int sp[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    testrun(((sp[0] == old_catch) || (sp[1] == old_catch)) &&
            ((sp[0] == old_trigger) || (sp[1] == old_trigger)));

    int reused = (sp[0] == old_catch) ? sp[0] : sp[1];
    int peer = (sp[0] == old_catch) ? sp[1] : sp[0];

    // make the reused catch fd readable and run the loop
    void *msg = (void *)0x1;
    testrun(sizeof(msg) == write(peer, &msg, sizeof(msg)));

    g_stale_handler_calls = 0;
    loop->run(loop, 100 * 1000);

    // nothing may have read from the fd or called back
    testrun(0 == g_stale_handler_calls);

    uint8_t buffer[sizeof(msg)] = {0};
    testrun(sizeof(msg) == recv(reused, buffer, sizeof(buffer), MSG_DONTWAIT));

    close(sp[0]);
    close(sp[1]);

    testrun(0 == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_thread_loop_get_data(void) {

    testrun(0 == ov_thread_loop_get_data(0));

    ov_thread_loop_callbacks callbacks = {

        .handle_message_in_loop = test_handler,
        .handle_message_in_thread = test_handler,

    };

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);

    testrun(0 == ov_thread_loop_get_data(tpp));

    tpp = ov_thread_loop_free(tpp);

    testrun(0 == tpp);

    int test_data = 42;

    tpp = ov_thread_loop_create(loop, callbacks, &test_data);

    int *received_data = ov_thread_loop_get_data(tpp);

    testrun(&test_data == received_data);
    testrun(test_data == *received_data);

    tpp = ov_thread_loop_free(tpp);

    testrun(0 == tpp);

    /* The pool cannot be stopped: nothing is freed, the threads of it
     * would use queue and lock (run under ASan) */

    tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);
    testrun(ov_thread_loop_start_threads(tpp));
    testrun(tpp->pool);

    ov_thread_pool *(*pool_free)(ov_thread_pool *) = tpp->pool->free;
    tpp->pool->free = pool_free_fails;

    testrun(tpp == ov_thread_loop_free(tpp));
    testrun(tpp->pool);
    testrun(tpp->to_threads.queue);
    testrun(tpp->to_loop.queue);

    tpp->pool->free = pool_free;
    testrun(0 == ov_thread_loop_free(tpp));

    loop = ov_event_loop_free(loop);

    testrun(0 == loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_thread_loop_reconfigure(void) {

    ov_thread_loop_config config = {0};

    testrun(!ov_thread_loop_reconfigure(0, config));

    ov_thread_loop_callbacks callbacks = {

        .handle_message_in_loop = test_handler,
        .handle_message_in_thread = test_handler,

    };

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(0 != loop);

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);

    testrun(ov_thread_loop_reconfigure(tpp, config));

    config.message_queue_capacity = 10;

    testrun(ov_thread_loop_reconfigure(tpp, config));

    config.lock_timeout_usecs = 12345;

    testrun(ov_thread_loop_reconfigure(tpp, config));

    tpp = ov_thread_loop_free(tpp);

    testrun(0 == tpp);

    /* The pool cannot be stopped: nothing is freed, the threads of it
     * would use queue and lock (run under ASan) */

    tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);
    testrun(ov_thread_loop_start_threads(tpp));
    testrun(tpp->pool);

    ov_thread_pool *(*pool_free)(ov_thread_pool *) = tpp->pool->free;
    tpp->pool->free = pool_free_fails;

    testrun(tpp == ov_thread_loop_free(tpp));
    testrun(tpp->pool);
    testrun(tpp->to_threads.queue);
    testrun(tpp->to_loop.queue);

    tpp->pool->free = pool_free;
    testrun(0 == ov_thread_loop_free(tpp));

    loop = ov_event_loop_free(loop);

    testrun(0 == loop);

    return testrun_log_success();
}

/******************************************************************************
 *                                send_message
 ******************************************************************************/

const ov_thread_message_type NUM_MESSAGE_TYPE =
    OV_THREAD_MESSAGE_TYPE_ENSURE_SIGNED_INT_TYPE;

/*----------------------------------------------------------------------------*/

typedef struct {

    ov_thread_message public;
    size_t msg_number;

} num_message;

/*----------------------------------------------------------------------------*/

ov_thread_message *free_num_message(ov_thread_message *msg) {

    if (0 != msg)
        free(msg);

    msg = 0;

    return msg;
}

/*---------------------------------------------------------------------------*/

ov_thread_message *create_num_message(size_t num) {

    num_message *msg = calloc(1, sizeof(num_message));

    msg->public = (ov_thread_message){
        .magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES,
        .type = NUM_MESSAGE_TYPE,
        .free = free_num_message,
    };

    msg->msg_number = num;

    return (ov_thread_message *)msg;
}

/*----------------------------------------------------------------------------*/

ssize_t msg_get_num(ov_thread_message *msg) {

    if (msg->magic_bytes != OV_THREAD_MESSAGE_MAGIC_BYTES)
        goto error;

    if (msg->type != NUM_MESSAGE_TYPE)
        goto error;

    num_message *nmsg = (num_message *)msg;

    return nmsg->msg_number;

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

static ov_event_loop *loop = 0;

static ov_thread_loop *tpp = 0;

/*----------------------------------------------------------------------------*/

static size_t in_loop_msg_received[50] = {0};

static size_t in_loop_invalid_msgs = 0;
static pthread_mutex_t in_loop_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t in_loop_cv = PTHREAD_COND_INITIALIZER;
static size_t in_loop_received_count = 0;

static bool test_in_loop_handler(ov_thread_loop *self,
                                 ov_thread_message *message) {

    UNUSED(self);

    ssize_t num = msg_get_num(message);

    if (0 > num)
        goto error;

    in_loop_msg_received[num] = true;

    pthread_mutex_lock(&in_loop_mu);
    in_loop_received_count++;
    pthread_cond_broadcast(&in_loop_cv);
    pthread_mutex_unlock(&in_loop_mu);

    message = message->free(message);

    return true;

error:

    ++in_loop_invalid_msgs;
    return false;
}

/*----------------------------------------------------------------------------*/

static bool in_thread_msg_received[50] = {0};

static size_t in_thread_invalid_msgs = 0;

static bool test_in_thread_handler(ov_thread_loop *self,
                                   ov_thread_message *message) {

    UNUSED(self);

    ssize_t num = msg_get_num(message);

    if (0 > num)
        goto error;

    in_thread_msg_received[num] = true;

    /* A full queue to the loop refuses the message, which stays with the
     * sender: wait for the loop and try again. (The queue used to drop
     * its oldest message instead and report success.) */

    for (size_t i = 0; i < 500000; i++) {

        if (ov_thread_loop_send_message(tpp, message, OV_RECEIVER_EVENT_LOOP))
            return true;

        sched_yield();
    }

    message = message->free(message);

error:

    ++in_thread_invalid_msgs;
    return false;
}

/*----------------------------------------------------------------------------*/

static const useconds_t ONE_SECOND = 1000 * 1000;
static size_t num_messages_to_send = 0;

/* the feeder could not stop the loop at its first try */
static atomic_bool feeder_stop_failed = false;

static void *feeder_thread(void *arg) {

    UNUSED(arg);

    OV_ASSERT(0 != loop);
    OV_ASSERT(0 != tpp);

    size_t accepted = 0;

    for (size_t i = 0; num_messages_to_send > i; ++i) {

        /* A refused message (queue full) stays with the sender */
        ov_thread_message *msg = create_num_message(i);

        if (ov_thread_loop_send_message(tpp, msg, OV_RECEIVER_THREAD)) {
            accepted++;
        } else {
            msg = msg->free(msg);
        }
    }

    /* Wait deterministically for the loop to receive all accepted messages
     * (with a 5 s safety deadline). */
    struct timespec deadline = {0};
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 5;

    pthread_mutex_lock(&in_loop_mu);
    while (in_loop_received_count < accepted) {
        if (ETIMEDOUT ==
            pthread_cond_timedwait(&in_loop_cv, &in_loop_mu, &deadline))
            break;
    }
    pthread_mutex_unlock(&in_loop_mu);

    /* stop wakes up the poll of the loop. If that failed, nobody noticed:
     * the loop went on until its maximum runtime of 10 or 20 seconds. It
     * is tried again, at most a second long, and the test fails. */
    for (size_t i = 0; (i < 100) && !loop->stop(loop); i++) {
        atomic_store(&feeder_stop_failed, true);
        usleep(10 * 1000);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

pthread_t spawn_send_thread_for_msgs(size_t num_messages) {

    pthread_t pt;

    pthread_mutex_lock(&in_loop_mu);
    in_loop_received_count = 0;
    pthread_mutex_unlock(&in_loop_mu);

    num_messages_to_send = num_messages;

    pthread_create(&pt, 0, feeder_thread, 0);

    return pt;
}

/*----------------------------------------------------------------------------*/

int test_ov_thread_loop_send_message(void) {

    size_t msg_queue_len = 20;

    testrun(!ov_thread_loop_send_message(0, 0, OV_RECEIVER_THREAD));

    testrun(!ov_thread_loop_send_message(0, 0, OV_RECEIVER_EVENT_LOOP));

    loop = ov_event_loop_default(ov_event_loop_config_default());

    testrun(0 != loop);

    ov_thread_loop_callbacks callbacks = {
        .handle_message_in_thread = test_in_thread_handler,
        .handle_message_in_loop = test_in_loop_handler,
    };

    int testdata = 42;

    tpp = ov_thread_loop_create(loop, callbacks, &testdata);

    testrun(ov_thread_loop_start_threads(tpp));

    pthread_t pt = spawn_send_thread_for_msgs(10);

    loop->run(loop, 20 * ONE_SECOND);

    void *retval;

    pthread_join(pt, &retval);
    testrun(!atomic_load(&feeder_stop_failed));

    const size_t msg_array_len =
        sizeof(in_thread_msg_received) / sizeof(in_thread_msg_received[0]);

    testrun(0 == in_thread_invalid_msgs);
    testrun(0 == in_loop_invalid_msgs);

    for (size_t i = 0; i < 10; ++i) {

        testrun(in_thread_msg_received[i]);
        testrun(in_loop_msg_received[i]);
    }

    for (size_t i = 10; i < msg_array_len; ++i) {

        testrun(!in_thread_msg_received[i]);
        testrun(!in_loop_msg_received[i]);
    }

    for (size_t i = 0; i < msg_array_len; ++i) {

        in_thread_msg_received[i] = false;
        in_loop_msg_received[i] = false;
    }

    ov_thread_loop_config cfg = {

        .message_queue_capacity = msg_queue_len,
        .num_threads = 4,

    };

    testrun(ov_thread_loop_reconfigure(tpp, cfg));

    testrun(ov_thread_loop_start_threads(tpp));

    pt = spawn_send_thread_for_msgs(50);

    loop->run(loop, 10 * ONE_SECOND);

    pthread_join(pt, &retval);
    testrun(!atomic_load(&feeder_stop_failed));

    testrun(0 == in_thread_invalid_msgs);
    testrun(0 == in_loop_invalid_msgs);

    size_t num_in_thread_msgs_received = 0;
    size_t num_in_loop_msgs_received = 0;

    for (size_t i = 0; i < msg_array_len; ++i) {

        if (in_thread_msg_received[i])
            ++num_in_thread_msgs_received;
        if (in_loop_msg_received[i])
            ++num_in_loop_msgs_received;
    }

    testrun(msg_queue_len - 2 < num_in_thread_msgs_received);
    testrun(msg_queue_len - 2 < num_in_loop_msgs_received);

    tpp = ov_thread_loop_free(tpp);

    testrun(0 == tpp);

    /* The pool cannot be stopped: nothing is freed, the threads of it
     * would use queue and lock (run under ASan) */

    tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);
    testrun(ov_thread_loop_start_threads(tpp));
    testrun(tpp->pool);

    ov_thread_pool *(*pool_free)(ov_thread_pool *) = tpp->pool->free;
    tpp->pool->free = pool_free_fails;

    testrun(tpp == ov_thread_loop_free(tpp));
    testrun(tpp->pool);
    testrun(tpp->to_threads.queue);
    testrun(tpp->to_loop.queue);

    tpp->pool->free = pool_free;
    testrun(0 == ov_thread_loop_free(tpp));

    loop = ov_event_loop_free(loop);

    testrun(0 == loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_thread_pool_process_start(void) {

    testrun(!ov_thread_loop_start_threads(0));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());

    testrun(0 != loop);

    ov_thread_loop_callbacks callbacks = {

        .handle_message_in_loop = test_handler,
        .handle_message_in_thread = test_handler,

    };

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);

    testrun(0 != tpp);

    testrun(ov_thread_loop_start_threads(tpp));

    testrun(0 == ov_thread_loop_free(tpp));

    tpp = 0;

    testrun(0 == ov_event_loop_free(loop));

    loop = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_thread_pool_process_stop(void) {

    testrun(!ov_thread_loop_stop_threads(0));

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());

    testrun(0 != loop);

    ov_thread_loop_callbacks callbacks = {

        .handle_message_in_loop = test_handler,
        .handle_message_in_thread = test_handler,

    };

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);

    testrun(0 != tpp);

    testrun(!ov_thread_loop_stop_threads(tpp));

    testrun(ov_thread_loop_start_threads(tpp));

    testrun(ov_thread_loop_stop_threads(tpp));

    testrun(0 == ov_thread_loop_free(tpp));

    tpp = 0;

    testrun(0 == ov_event_loop_free(loop));

    loop = 0;
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_thread_loop_config_to_value(void) {

    ov_thread_loop_config config = {0};

    ov_thread_loop_config read_config;

    ov_value *json = ov_thread_loop_config_to_value(config, 0);

    /* As we set everything to zero, we requested the default values
     * - set them as desired */
    config = (ov_thread_loop_config){
        .message_queue_capacity = MESSAGE_QUEUE_CAPACITY_DEFAULT,
        .lock_timeout_usecs = LOCK_TIMEOUT_USECS_DEFAULT,
        .num_threads = NUM_THREADS_DEFAULT,
        .disable_to_loop_queue = false,
    };

    read_config = ov_thread_loop_config_from_value(json);
    json = ov_value_free(json);

    testrun(configs_equal(config, read_config));

    config.num_threads = 15;

    json = ov_thread_loop_config_to_value(config, 0);
    read_config = ov_thread_loop_config_from_value(json);
    json = ov_value_free(json);
    testrun(configs_equal(config, read_config));

    config.disable_to_loop_queue = true;

    json = ov_thread_loop_config_to_value(config, 0);
    read_config = ov_thread_loop_config_from_value(json);
    json = ov_value_free(json);
    testrun(configs_equal(config, read_config));

    config.lock_timeout_usecs = 41221;

    json = ov_thread_loop_config_to_value(config, 0);
    read_config = ov_thread_loop_config_from_value(json);
    json = ov_value_free(json);
    testrun(configs_equal(config, read_config));

    config.message_queue_capacity = 41;

    json = ov_thread_loop_config_to_value(config, 0);
    read_config = ov_thread_loop_config_from_value(json);
    json = ov_value_free(json);
    testrun(configs_equal(config, read_config));

    ++config.num_threads;

    json = ov_thread_loop_config_to_value(config, 0);
    read_config = ov_thread_loop_config_from_value(json);
    json = ov_value_free(json);
    testrun(configs_equal(config, read_config));

    /* And a last time with an existing JSON object */
    json = ov_value_object();
    testrun(json == ov_thread_loop_config_to_value(config, json));
    read_config = ov_thread_loop_config_from_value(json);
    json = ov_value_free(json);
    testrun(configs_equal(config, read_config));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_thread_loop_config_from_value(void) {

    ov_thread_loop_config default_cfg = {
        .message_queue_capacity = MESSAGE_QUEUE_CAPACITY_DEFAULT,
        .lock_timeout_usecs = LOCK_TIMEOUT_USECS_DEFAULT,
        .num_threads = NUM_THREADS_DEFAULT,
        .disable_to_loop_queue = false,
    };

    ov_thread_loop_config cfg_empty = {0};

    ov_thread_loop_config expected = default_cfg;

    testrun(configs_equal(cfg_empty, ov_thread_loop_config_from_value(0)));

    ov_value *jval = ov_value_json_decode("{}");

    testrun(configs_equal(expected, ov_thread_loop_config_from_value(jval)));

    jval = ov_value_free(jval);

    jval = ov_value_json_decode("{\"" CONFIG_KEY_MESSAGE_QUEUE_CAPACITY "\" : "
                          "13}");

    expected.message_queue_capacity = 13;

    testrun(configs_equal(expected, ov_thread_loop_config_from_value(jval)));

    jval = ov_value_free(jval);

    jval = ov_value_json_decode("{\"" CONFIG_KEY_LOCK_TIMEOUT_USECS "\" :24}");

    expected.message_queue_capacity = MESSAGE_QUEUE_CAPACITY_DEFAULT;
    expected.lock_timeout_usecs = 24;

    testrun(configs_equal(expected, ov_thread_loop_config_from_value(jval)));

    jval = ov_value_free(jval);

    jval = ov_value_json_decode("{\"" CONFIG_KEY_NUM_THREADS "\":35}");

    expected.lock_timeout_usecs = LOCK_TIMEOUT_USECS_DEFAULT;
    expected.num_threads = 35;

    testrun(configs_equal(expected, ov_thread_loop_config_from_value(jval)));

    jval = ov_value_free(jval);

    jval = ov_value_json_decode("{\"" CONFIG_KEY_DISABLE_TO_LOOP_QUEUE "\":"
                          "true}");

    expected = default_cfg;
    expected.disable_to_loop_queue = true;

    testrun(configs_equal(expected, ov_thread_loop_config_from_value(jval)));

    jval = ov_value_free(jval);

    jval = ov_value_json_decode("{\"" CONFIG_KEY_DISABLE_TO_LOOP_QUEUE "\":true,"
                          "\"" CONFIG_KEY_NUM_THREADS "\":9,"
                          "\"" CONFIG_KEY_MESSAGE_QUEUE_CAPACITY "\":8,"
                          "\"" CONFIG_KEY_LOCK_TIMEOUT_USECS "\":7"
                          "}");

    expected = (ov_thread_loop_config){.message_queue_capacity = 8,
                                       .lock_timeout_usecs = 7,
                                       .num_threads = 9,
                                       .disable_to_loop_queue = true};

    testrun(configs_equal(expected, ov_thread_loop_config_from_value(jval)));

    jval = ov_value_free(jval);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static size_t g_check_handled = 0;

static bool check_count_in_loop(ov_thread_loop *self, ov_thread_message *msg) {

    UNUSED(self);

    g_check_handled++;
    ov_thread_message_free(msg);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool check_drop_in_thread(ov_thread_loop *self, ov_thread_message *msg) {

    UNUSED(self);

    ov_thread_message_free(msg);
    return true;
}

/*----------------------------------------------------------------------------*/

int check_send_to_loop_queue(void) {

    /* A full queue to the loop dropped its oldest message for every new
     * one, and every send succeeded: of 20 messages sent to a queue of 5
     * only 5 arrived. With the queue disabled no message was sent at all,
     * every send failed. */

    ov_event_loop *event_loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(event_loop);

    ov_thread_loop_callbacks callbacks = {
        .handle_message_in_thread = check_drop_in_thread,
        .handle_message_in_loop = check_count_in_loop,
    };

    ov_thread_loop *thread_loop =
        ov_thread_loop_create(event_loop, callbacks, NULL);
    testrun(thread_loop);

    const size_t capacity = 5;

    testrun(ov_thread_loop_reconfigure(
        thread_loop, (ov_thread_loop_config){.message_queue_capacity = capacity,
                                             .lock_timeout_usecs = 100 * 1000,
                                             .num_threads = 1}));

    g_check_handled = 0;
    size_t accepted = 0;

    for (size_t i = 0; i < 20; i++) {

        ov_thread_message *msg =
            ov_thread_message_standard_create(OV_GENERIC_MESSAGE, NULL);
        testrun(msg);

        if (ov_thread_loop_send_message(thread_loop, msg,
                                        OV_RECEIVER_EVENT_LOOP)) {
            accepted++;
        } else {
            // refused: the message still belongs to the sender
            ov_thread_message_free(msg);
        }
    }

    testrun(capacity == accepted);

    for (size_t i = 0; (i < 50) && (g_check_handled < accepted); i++)
        event_loop->run(event_loop, 20 * 1000);

    testrun(accepted == g_check_handled);

    // the queue is free again
    for (size_t round = 0; round < 3; round++) {

        for (size_t i = 0; i < capacity; i++) {

            ov_thread_message *msg =
                ov_thread_message_standard_create(OV_GENERIC_MESSAGE, NULL);
            testrun(ov_thread_loop_send_message(thread_loop, msg,
                                                OV_RECEIVER_EVENT_LOOP));
        }

        for (size_t i = 0;
             (i < 50) && (g_check_handled < accepted + (round + 1) * capacity);
             i++)
            event_loop->run(event_loop, 20 * 1000);

        testrun(accepted + (round + 1) * capacity == g_check_handled);
    }

    // without the queue the pointers travel through the socket
    testrun(ov_thread_loop_reconfigure(
        thread_loop, (ov_thread_loop_config){.disable_to_loop_queue = true,
                                             .message_queue_capacity = capacity,
                                             .lock_timeout_usecs = 100 * 1000,
                                             .num_threads = 1}));

    g_check_handled = 0;

    for (size_t i = 0; i < 12; i++) {

        ov_thread_message *msg =
            ov_thread_message_standard_create(OV_GENERIC_MESSAGE, NULL);
        testrun(ov_thread_loop_send_message(thread_loop, msg,
                                            OV_RECEIVER_EVENT_LOOP));
    }

    for (size_t i = 0; (i < 50) && (g_check_handled < 12); i++)
        event_loop->run(event_loop, 20 * 1000);

    testrun(12 == g_check_handled);

    // messages left in the queue are freed with the loop
    testrun(ov_thread_loop_reconfigure(
        thread_loop, (ov_thread_loop_config){.message_queue_capacity = capacity,
                                             .lock_timeout_usecs = 100 * 1000,
                                             .num_threads = 1}));

    for (size_t i = 0; i < 3; i++) {

        ov_thread_message *msg =
            ov_thread_message_standard_create(OV_GENERIC_MESSAGE, NULL);
        testrun(ov_thread_loop_send_message(thread_loop, msg,
                                            OV_RECEIVER_EVENT_LOOP));
    }

    testrun(NULL == ov_thread_loop_free(thread_loop));
    testrun(NULL == event_loop->free(event_loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define FLOOD_MESSAGES 5000

static atomic_size_t g_flood_sent;
static pthread_mutex_t g_flood_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_flood_cv = PTHREAD_COND_INITIALIZER;
static bool g_flood_done = false;

static bool flood_in_thread(ov_thread_loop *self, ov_thread_message *msg) {

    for (size_t i = 0; i < FLOOD_MESSAGES; i++) {

        ov_thread_message *out =
            ov_thread_message_standard_create(OV_GENERIC_MESSAGE, NULL);

        if (ov_thread_loop_send_message(self, out, OV_RECEIVER_EVENT_LOOP)) {
            atomic_fetch_add(&g_flood_sent, 1);
        } else {
            ov_thread_message_free(out);
        }
    }

    pthread_mutex_lock(&g_flood_mu);
    g_flood_done = true;
    pthread_cond_broadcast(&g_flood_cv);
    pthread_mutex_unlock(&g_flood_mu);

    ov_thread_message_free(msg);
    return true;
}

static size_t g_flood_handled;

static bool flood_in_loop(ov_thread_loop *self, ov_thread_message *msg) {

    UNUSED(self);
    g_flood_handled++;
    ov_thread_message_free(msg);
    return true;
}

/* A thread sends more than the trigger socket takes, while the loop does not
 * run: the thread blocked, and free waited for it forever. */
int check_send_to_loop_never_blocks(void) {

    for (size_t round = 0; round < 2; round++) {

        bool run_loop = (0 == round);

        atomic_store(&g_flood_sent, 0);
        g_flood_handled = 0;
        pthread_mutex_lock(&g_flood_mu);
        g_flood_done = false;
        pthread_mutex_unlock(&g_flood_mu);

        ov_event_loop *loop =
            ov_event_loop_default(ov_event_loop_config_default());

        ov_thread_loop *tl = ov_thread_loop_create(
            loop,
            (ov_thread_loop_callbacks){.handle_message_in_thread =
                                           flood_in_thread,
                                       .handle_message_in_loop = flood_in_loop},
            NULL);

        testrun(ov_thread_loop_reconfigure(
            tl, (ov_thread_loop_config){.message_queue_capacity =
                                            2 * FLOOD_MESSAGES,
                                        .lock_timeout_usecs = 1000 * 1000,
                                        .num_threads = 2}));
        testrun(ov_thread_loop_start_threads(tl));

        testrun(ov_thread_loop_send_message(
            tl, ov_thread_message_standard_create(OV_GENERIC_MESSAGE, NULL),
            OV_RECEIVER_THREAD));

        struct timespec deadline = {0};
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += 5;

        pthread_mutex_lock(&g_flood_mu);
        while (!g_flood_done) {
            if (ETIMEDOUT ==
                pthread_cond_timedwait(&g_flood_cv, &g_flood_mu, &deadline))
                break;
        }
        pthread_mutex_unlock(&g_flood_mu);

        testrun(FLOOD_MESSAGES == atomic_load(&g_flood_sent));

        // every message is delivered, with just one trigger
        if (run_loop) {

            for (size_t i = 0;
                 (i < 500) && (g_flood_handled < FLOOD_MESSAGES); i++)
                loop->run(loop, 20 * 1000);

            testrun(FLOOD_MESSAGES == g_flood_handled);
        }

        testrun(NULL == ov_thread_loop_free(tl));
        testrun(NULL == ov_event_loop_free(loop));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/******************************************************************************
 *                        internals and refused input
 ******************************************************************************/

static size_t g_cnt_freed = 0;

static ov_thread_message *cnt_msg_free(ov_thread_message *msg) {

    g_cnt_freed++;
    free(msg);
    return 0;
}

/* a message which counts its free */
static ov_thread_message *cnt_msg(void) {

    ov_thread_message *msg = calloc(1, sizeof(ov_thread_message));
    msg->magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES;
    msg->type = OV_GENERIC_MESSAGE;
    msg->free = cnt_msg_free;
    return msg;
}

/*----------------------------------------------------------------------------*/

static size_t g_cnt_handled = 0;
static ov_thread_message *g_cnt_last = 0;

static bool cnt_handler(ov_thread_loop *self, ov_thread_message *msg) {

    UNUSED(self);
    g_cnt_handled++;
    g_cnt_last = msg;
    return true;
}

/*----------------------------------------------------------------------------*/

static size_t g_fake_set_calls = 0;
static bool g_fake_set_result = false;

static bool fake_loop_set(ov_event_loop *self, int socket, uint8_t events,
                          void *userdata,
                          bool (*callback)(int, uint8_t, void *)) {

    UNUSED(self);
    UNUSED(socket);
    UNUSED(events);
    UNUSED(userdata);
    UNUSED(callback);
    g_fake_set_calls++;
    return g_fake_set_result;
}

static size_t g_fake_unset_calls = 0;

static bool fake_loop_unset(ov_event_loop *self, int socket, void **userdata) {

    UNUSED(self);
    UNUSED(socket);
    UNUSED(userdata);
    g_fake_unset_calls++;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool cnt_insert_fails(ov_ringbuffer *self, void *element) {

    UNUSED(self);
    UNUSED(element);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool socket_is_empty(int fd) {

    uint8_t buf[64] = {0};
    errno = 0;
    ssize_t bytes = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
    return (bytes < 0) && ((EAGAIN == errno) || (EWOULDBLOCK == errno));
}

/*----------------------------------------------------------------------------*/

int check_thread_loop_casts_and_handlers(void) {

    ov_thread_loop_callbacks callbacks = {
        .handle_message_in_loop = cnt_handler,
        .handle_message_in_thread = cnt_handler,
    };

    /* What is no thread loop is none */

    testrun(0 == as_thread_pool_process(0));

    ov_thread_loop *no_loop = calloc(1, sizeof(ov_thread_loop));
    testrun(no_loop);
    testrun(0 == as_thread_pool_process(no_loop));
    no_loop->magic_bytes = MAGIC_BYTES;
    testrun(no_loop == as_thread_pool_process(no_loop));

    /* handler of the loop: no thread loop, no lock - nothing is handled */

    g_cnt_handled = 0;
    no_loop->callbacks = callbacks;
    no_loop->to_loop.catch = -1;
    no_loop->to_loop.trigger = -1;

    testrun(!msg_to_loop_handler(-1, OV_EVENT_IO_IN, 0));
    testrun(!msg_to_loop_handler(-1, OV_EVENT_IO_IN, no_loop)); // no lock
    no_loop->magic_bytes = 0;
    testrun(!msg_to_loop_handler(-1, OV_EVENT_IO_IN, no_loop));
    testrun(0 == g_cnt_handled);

    /* no thread loop, no loop: no signalling */

    testrun(!setup_msg_to_loop_signalling(0));
    no_loop->magic_bytes = MAGIC_BYTES;
    no_loop->event_loop = 0;
    testrun(!setup_msg_to_loop_signalling(no_loop));
    testrun(-1 == no_loop->to_loop.catch);
    testrun(-1 == no_loop->to_loop.trigger);

    /* nothing to send to */

    ov_thread_message *msg = cnt_msg();
    g_cnt_freed = 0;

    testrun(!send_message_pointer_to_loop(0, msg));
    testrun(!send_message_pointer_to_loop(no_loop, msg));
    testrun(!ov_thread_loop_send_message(no_loop, msg, OV_RECEIVER_EVENT_LOOP));
    testrun(!ov_thread_loop_send_message(no_loop, msg, OV_RECEIVER_THREAD));
    testrun(!write_trigger(no_loop, msg));
    testrun(!ov_thread_loop_start_threads(no_loop));
    testrun(!ov_thread_loop_stop_threads(no_loop));

    // the message is still the one of the sender
    testrun(0 == g_cnt_freed);

    drain_direct_messages(0);
    drain_direct_messages(no_loop);

    free(no_loop);
    no_loop = 0;

    /* handle_in_thread: what is no message is not handled, a message
     * without a thread loop is freed */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);

    g_cnt_handled = 0;
    g_cnt_last = 0;

    uint64_t *no_message = calloc(8, sizeof(uint64_t));
    testrun(no_message);

    testrun(!handle_in_thread(tpp, 0));
    testrun(!handle_in_thread(tpp, no_message));
    testrun(0 == g_cnt_handled);
    free(no_message);

    testrun(!handle_in_thread(0, msg));
    testrun(1 == g_cnt_freed);
    testrun(0 == g_cnt_handled);

    msg = cnt_msg();
    testrun(handle_in_thread(tpp, msg));
    testrun(1 == g_cnt_handled);
    testrun(msg == g_cnt_last);
    testrun(1 == g_cnt_freed);

    /* free of the queues */

    free_message(0, 0);
    testrun(1 == g_cnt_freed);
    free_message(0, msg);
    testrun(2 == g_cnt_freed);
    msg = 0;

    testrun(0 == ov_thread_loop_free(tpp));
    testrun(0 == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_thread_loop_handler_queue(void) {

    ov_thread_loop_callbacks callbacks = {
        .handle_message_in_loop = cnt_handler,
        .handle_message_in_thread = cnt_handler,
    };

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);
    testrun(tpp->to_loop.queue);

    g_cnt_handled = 0;
    g_cnt_last = 0;
    g_cnt_freed = 0;

    /* empty queue: nothing is handled */

    testrun(!msg_to_loop_handler(tpp->to_loop.catch, OV_EVENT_IO_IN, tpp));
    testrun(0 == g_cnt_handled);

    /* the lock is held (by this thread): nothing is taken out of the queue,
     * nothing is sent */

    ov_thread_message *msg = cnt_msg();
    testrun(
        ov_thread_loop_send_message(tpp, msg, OV_RECEIVER_EVENT_LOOP));
    testrun(1 == tpp->to_loop.queued);

    ov_thread_message *second = cnt_msg();

    testrun(ov_thread_lock_lock(&tpp->to_loop.lock));
    testrun(!msg_to_loop_handler(tpp->to_loop.catch, OV_EVENT_IO_IN, tpp));
    testrun(0 == g_cnt_handled);
    testrun(1 == tpp->to_loop.queued);
    testrun(
        !ov_thread_loop_send_message(tpp, second, OV_RECEIVER_EVENT_LOOP));
    testrun(1 == tpp->to_loop.queued);
    testrun(ov_thread_lock_unlock(&tpp->to_loop.lock));

    /* the trigger is still there, the message is handled once the lock is
     * free, and the trigger is gone with the last message */

    testrun(!msg_to_loop_handler(tpp->to_loop.catch, OV_EVENT_IO_IN, tpp));
    testrun(1 == g_cnt_handled);
    testrun(msg == g_cnt_last);
    testrun(0 == tpp->to_loop.queued);
    testrun(socket_is_empty(tpp->to_loop.catch));

    /* a message in the queue which was not counted is handled as well */

    testrun(tpp->to_loop.queue->insert(tpp->to_loop.queue, second));
    testrun(0 == tpp->to_loop.queued);
    testrun(!msg_to_loop_handler(tpp->to_loop.catch, OV_EVENT_IO_IN, tpp));
    testrun(2 == g_cnt_handled);
    testrun(second == g_cnt_last);
    testrun(0 == tpp->to_loop.queued);

    /* The trigger cannot be written (its peer is gone): the message is not
     * queued, the sender keeps it */

    int pair[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    close(pair[1]);

    int trigger = tpp->to_loop.trigger;
    tpp->to_loop.trigger = pair[0];

    testrun(!write_trigger(tpp, msg));
    testrun(!ov_thread_loop_send_message(tpp, msg, OV_RECEIVER_EVENT_LOOP));
    testrun(0 == tpp->to_loop.queued);
    testrun(0 == tpp->to_loop.queue->pop(tpp->to_loop.queue));

    // the trigger is written, but the queue does not take the message
    bool (*insert)(ov_ringbuffer *, void *) = tpp->to_loop.queue->insert;
    tpp->to_loop.queue->insert = cnt_insert_fails;
    tpp->to_loop.trigger = trigger;

    testrun(!ov_thread_loop_send_message(tpp, msg, OV_RECEIVER_EVENT_LOOP));
    testrun(0 == tpp->to_loop.queued);
    testrun(0 == tpp->to_loop.queue->pop(tpp->to_loop.queue));

    tpp->to_loop.queue->insert = insert;

    // (the handler of the loop finds nothing, and removes the trigger)
    testrun(!msg_to_loop_handler(tpp->to_loop.catch, OV_EVENT_IO_IN, tpp));
    testrun(2 == g_cnt_handled);
    testrun(socket_is_empty(tpp->to_loop.catch));

    // no trigger at all
    tpp->to_loop.trigger = -1;
    testrun(!write_trigger(tpp, msg));
    testrun(!ov_thread_loop_send_message(tpp, msg, OV_RECEIVER_EVENT_LOOP));
    testrun(0 == tpp->to_loop.queued);

    tpp->to_loop.trigger = trigger;
    close(pair[0]);

    testrun(write_trigger(tpp, msg));
    testrun(!socket_is_empty(tpp->to_loop.catch));
    testrun(socket_is_empty(tpp->to_loop.catch));

    testrun(0 == g_cnt_freed);
    ov_thread_message_free(msg);
    ov_thread_message_free(second);
    testrun(2 == g_cnt_freed);

    testrun(0 == ov_thread_loop_free(tpp));
    testrun(0 == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_thread_loop_direct_messages(void) {

    /* Without the queue to the loop the pointers of the messages are within
     * the socket: they are freed when the socket is emptied. */

    ov_thread_loop_callbacks callbacks = {
        .handle_message_in_loop = cnt_handler,
        .handle_message_in_thread = cnt_handler,
    };

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);

    testrun(ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.disable_to_loop_queue = true,
                                     .num_threads = 1}));
    testrun(0 == tpp->to_loop.queue);

    g_cnt_handled = 0;
    g_cnt_last = 0;
    g_cnt_freed = 0;

    testrun(ov_thread_loop_send_message(tpp, cnt_msg(), OV_RECEIVER_EVENT_LOOP));
    testrun(ov_thread_loop_send_message(tpp, cnt_msg(), OV_RECEIVER_EVENT_LOOP));

    // a pointer to nothing, and something which is no pointer
    ov_thread_message *none = 0;
    testrun((ssize_t)sizeof(none) ==
            send(tpp->to_loop.trigger, &none, sizeof(none), 0));
    testrun(1 == send(tpp->to_loop.trigger, "x", 1, 0));
    testrun(ov_thread_loop_send_message(tpp, cnt_msg(), OV_RECEIVER_EVENT_LOOP));

    // up to that which is no pointer
    drain_direct_messages(tpp);
    testrun(2 == g_cnt_freed);
    testrun(0 == g_cnt_handled);

    // the last one is still there, the handler of the loop gets it
    testrun(!msg_to_loop_handler(tpp->to_loop.catch, OV_EVENT_IO_IN, tpp));
    testrun(1 == g_cnt_handled);
    testrun(g_cnt_last);
    ov_thread_message_free(g_cnt_last);
    testrun(3 == g_cnt_freed);
    testrun(socket_is_empty(tpp->to_loop.catch));

    /* What is no pointer is not handled */

    testrun(1 == send(tpp->to_loop.trigger, "x", 1, 0));
    testrun(!msg_to_loop_handler(tpp->to_loop.catch, OV_EVENT_IO_IN, tpp));
    testrun(1 == g_cnt_handled);

    /* The lock is held: nothing is sent */

    ov_thread_message *msg = cnt_msg();
    testrun(ov_thread_lock_lock(&tpp->to_loop.lock));
    testrun(!ov_thread_loop_send_message(tpp, msg, OV_RECEIVER_EVENT_LOOP));
    testrun(ov_thread_lock_unlock(&tpp->to_loop.lock));
    testrun(socket_is_empty(tpp->to_loop.catch));

    /* Messages within the socket are freed by reconfigure ... */

    testrun(ov_thread_loop_send_message(tpp, msg, OV_RECEIVER_EVENT_LOOP));
    testrun(3 == g_cnt_freed);
    testrun(ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.disable_to_loop_queue = true,
                                     .num_threads = 1}));
    testrun(4 == g_cnt_freed);
    testrun(socket_is_empty(tpp->to_loop.catch));

    /* ... and by free */

    testrun(ov_thread_loop_send_message(tpp, cnt_msg(), OV_RECEIVER_EVENT_LOOP));
    testrun(ov_thread_loop_send_message(tpp, cnt_msg(), OV_RECEIVER_EVENT_LOOP));
    testrun(0 == ov_thread_loop_free(tpp));
    testrun(6 == g_cnt_freed);
    testrun(1 == g_cnt_handled);

    testrun(0 == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_thread_loop_put_into_queue(void) {

    ov_ringbuffer *queue = ov_ringbuffer_create(2, free_message, 0);
    testrun(queue);

    ov_thread_lock lock = {0};
    testrun(ov_thread_lock_init(&lock, 1000));

    g_cnt_freed = 0;

    ov_thread_message *msg = cnt_msg();

    testrun(!put_into_queue(0, &lock, msg));
    testrun(!put_into_queue(queue, &lock, 0));
    testrun(!put_into_queue(0, 0, 0));

    /* without a lock */

    testrun(put_into_queue(queue, 0, msg));
    testrun(msg == queue->pop(queue));
    testrun(0 == queue->pop(queue));

    /* the lock is held: not put into the queue */

    testrun(ov_thread_lock_lock(&lock));
    testrun(!put_into_queue(queue, &lock, msg));
    testrun(0 == queue->pop(queue));
    // (and still held)
    testrun(ov_thread_lock_unlock(&lock));

    testrun(put_into_queue(queue, &lock, msg));

    // free again
    testrun(ov_thread_lock_lock(&lock));
    testrun(ov_thread_lock_unlock(&lock));

    /* the queue is full: refused, nothing is dropped */

    ov_thread_message *second = cnt_msg();
    ov_thread_message *third = cnt_msg();

    testrun(put_into_queue(queue, &lock, second));
    testrun(!put_into_queue(queue, &lock, third));
    testrun(!put_into_queue(queue, 0, third));
    testrun(0 == g_cnt_freed);

    testrun(msg == queue->pop(queue));
    testrun(second == queue->pop(queue));
    testrun(0 == queue->pop(queue));

    /* the queue does not take it */

    bool (*insert)(ov_ringbuffer *, void *) = queue->insert;
    queue->insert = cnt_insert_fails;

    testrun(!put_into_queue(queue, &lock, third));
    testrun(!put_into_queue(queue, 0, third));

    queue->insert = insert;
    testrun(0 == queue->pop(queue));

    testrun(ov_thread_lock_lock(&lock));
    testrun(ov_thread_lock_unlock(&lock));

    /* messages within the queue are freed with it */

    testrun(put_into_queue(queue, &lock, msg));
    testrun(put_into_queue(queue, &lock, second));
    testrun(0 == g_cnt_freed);

    queue = ov_ringbuffer_free(queue);
    testrun(2 == g_cnt_freed);

    ov_thread_message_free(third);
    testrun(3 == g_cnt_freed);

    testrun(ov_thread_lock_clear(&lock));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_thread_loop_event_loop_refuses(void) {

    ov_thread_loop_callbacks callbacks = {
        .handle_message_in_loop = cnt_handler,
        .handle_message_in_thread = cnt_handler,
    };

    /* The loop does not take the socket: no thread loop */

    ov_event_loop *fake = calloc(1, sizeof(ov_event_loop));
    testrun(fake);
    fake->callback.set = fake_loop_set;
    fake->callback.unset = fake_loop_unset;

    g_fake_set_calls = 0;
    g_fake_unset_calls = 0;
    g_fake_set_result = false;

    // not asked without both handlers
    testrun(0 == ov_thread_loop_create(
                     fake,
                     (ov_thread_loop_callbacks){.handle_message_in_thread =
                                                    cnt_handler},
                     0));
    testrun(0 == ov_thread_loop_create(
                     fake,
                     (ov_thread_loop_callbacks){.handle_message_in_loop =
                                                    cnt_handler},
                     0));
    testrun(0 == g_fake_set_calls);

    testrun(0 == ov_thread_loop_create(fake, callbacks, 0));
    testrun(1 == g_fake_set_calls);
    testrun(0 == g_fake_unset_calls);

    /* It takes it once, and not again after a reconfigure */

    g_fake_set_result = true;

    ov_thread_loop *tpp = ov_thread_loop_create(fake, callbacks, 0);
    testrun(tpp);
    // create and the reconfigure within
    testrun(3 == g_fake_set_calls);
    testrun(1 == g_fake_unset_calls);
    testrun(tpp->pool);

    g_fake_set_result = false;
    testrun(!ov_thread_loop_reconfigure(tpp, (ov_thread_loop_config){0}));
    // (tried once more by restore)
    testrun(5 == g_fake_set_calls);
    testrun(2 == g_fake_unset_calls);
    testrun(0 == tpp->pool);

    testrun(!ov_thread_loop_start_threads(tpp));
    testrun(!ov_thread_loop_stop_threads(tpp));

    g_fake_set_result = true;

    /* A loop which cannot unset: nothing to be set again */

    fake->callback.unset = 0;
    testrun(ov_thread_loop_reconfigure(tpp, (ov_thread_loop_config){0}));
    testrun(5 == g_fake_set_calls);
    testrun(tpp->pool);

    /* no socket to catch, no loop */

    int fd_catch = tpp->to_loop.catch;
    tpp->to_loop.catch = -1;
    fake->callback.unset = fake_loop_unset;

    testrun(ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.disable_to_loop_queue = true}));
    testrun(5 == g_fake_set_calls);
    testrun(2 == g_fake_unset_calls);
    testrun(0 == tpp->to_loop.queue);

    tpp->to_loop.catch = fd_catch;
    tpp->event_loop = 0;

    testrun(ov_thread_loop_reconfigure(tpp, (ov_thread_loop_config){0}));
    testrun(5 == g_fake_set_calls);
    testrun(2 == g_fake_unset_calls);
    testrun(tpp->to_loop.queue);

    /* The pool cannot be stopped: not reconfigured */

    ov_thread_pool *pool = tpp->pool;
    ov_ringbuffer *queue = tpp->to_threads.queue;
    ov_thread_pool *(*pool_free)(ov_thread_pool *) = tpp->pool->free;
    tpp->pool->free = pool_free_fails;

    testrun(!ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.message_queue_capacity = 3}));
    testrun(pool == tpp->pool);
    testrun(queue == tpp->to_threads.queue);

    tpp->pool->free = pool_free;

    /* free without a loop, and without a trigger */

    close(tpp->to_loop.trigger);
    tpp->to_loop.trigger = -1;

    testrun(0 == ov_thread_loop_free(tpp));
    testrun(2 == g_fake_unset_calls);

    /* free with a loop which cannot unset */

    fake->callback.unset = fake_loop_unset;
    tpp = ov_thread_loop_create(fake, callbacks, 0);
    testrun(tpp);
    testrun(3 == g_fake_unset_calls);

    fake->callback.unset = 0;
    testrun(0 == ov_thread_loop_free(tpp));
    testrun(3 == g_fake_unset_calls);

    /* free without a socket to catch */

    fake->callback.unset = fake_loop_unset;
    tpp = ov_thread_loop_create(fake, callbacks, 0);
    testrun(tpp);
    testrun(4 == g_fake_unset_calls);

    close(tpp->to_loop.catch);
    tpp->to_loop.catch = -1;
    testrun(0 == ov_thread_loop_free(tpp));
    testrun(4 == g_fake_unset_calls);

    free(fake);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_thread_loop_config_limits(void) {

    /* Values which are no int64_t are not written, the default is */

    ov_thread_loop_config config = {
        .lock_timeout_usecs = UINT64_MAX,
        .message_queue_capacity = UINT64_MAX,
        .num_threads = SIZE_MAX,
    };

    ov_value *val = ov_thread_loop_config_to_value(config, 0);
    testrun(val);

    testrun((double)LOCK_TIMEOUT_USECS_DEFAULT ==
            ov_value_get_number(
                ov_value_object_get(val, CONFIG_KEY_LOCK_TIMEOUT_USECS)));
    testrun((double)MESSAGE_QUEUE_CAPACITY_DEFAULT ==
            ov_value_get_number(
                ov_value_object_get(val, CONFIG_KEY_MESSAGE_QUEUE_CAPACITY)));

    if ((uint64_t)SIZE_MAX > (uint64_t)INT64_MAX) {
        testrun((double)NUM_THREADS_DEFAULT ==
                ov_value_get_number(
                    ov_value_object_get(val, CONFIG_KEY_NUM_THREADS)));
    }

    testrun(0 == ov_value_object_get(val, CONFIG_KEY_DISABLE_TO_LOOP_QUEUE));

    /* a key which is there is replaced, the flag is removed again */

    config = (ov_thread_loop_config){.lock_timeout_usecs = 5,
                                     .message_queue_capacity = 6,
                                     .num_threads = 7,
                                     .disable_to_loop_queue = true};

    testrun(val == ov_thread_loop_config_to_value(config, val));
    testrun(5 == ov_value_get_number(
                     ov_value_object_get(val, CONFIG_KEY_LOCK_TIMEOUT_USECS)));
    testrun(6 == ov_value_get_number(ov_value_object_get(
                     val, CONFIG_KEY_MESSAGE_QUEUE_CAPACITY)));
    testrun(7 ==
            ov_value_get_number(ov_value_object_get(val, CONFIG_KEY_NUM_THREADS)));
    testrun(ov_value_is_true(
        ov_value_object_get(val, CONFIG_KEY_DISABLE_TO_LOOP_QUEUE)));

    config.disable_to_loop_queue = false;
    testrun(val == ov_thread_loop_config_to_value(config, val));
    testrun(0 == ov_value_object_get(val, CONFIG_KEY_DISABLE_TO_LOOP_QUEUE));

    val = ov_value_free(val);

    /* what is no object does not take a config */

    ov_value *no_object = ov_value_number(1);
    testrun(0 == ov_thread_loop_config_to_value(config, no_object));
    testrun(1 == ov_value_get_number(no_object));
    no_object = ov_value_free(no_object);

    /* Values of a config which are no numbers of use: the default */

    const ov_thread_loop_config defaults = {
        .message_queue_capacity = MESSAGE_QUEUE_CAPACITY_DEFAULT,
        .lock_timeout_usecs = LOCK_TIMEOUT_USECS_DEFAULT,
        .num_threads = NUM_THREADS_DEFAULT,
    };

    testrun(configs_equal((ov_thread_loop_config){0},
                          ov_thread_loop_config_from_value(0)));

    const double useless[] = {INFINITY, -INFINITY, NAN, -5,
                              0,        1e300,     9223372036854775808.0};

    for (size_t i = 0; i < sizeof(useless) / sizeof(useless[0]); i++) {

        val = ov_value_object();
        testrun(ov_value_object_set(val, CONFIG_KEY_LOCK_TIMEOUT_USECS,
                                    ov_value_number(useless[i])));
        testrun(ov_value_object_set(val, CONFIG_KEY_MESSAGE_QUEUE_CAPACITY,
                                    ov_value_number(useless[i])));
        testrun(ov_value_object_set(val, CONFIG_KEY_NUM_THREADS,
                                    ov_value_number(useless[i])));
        // only `true` disables
        testrun(ov_value_object_set(val, CONFIG_KEY_DISABLE_TO_LOOP_QUEUE,
                                    ov_value_number(1)));

        testrun(configs_equal(defaults, ov_thread_loop_config_from_value(val)));

        val = ov_value_free(val);
    }

    // fractions are cut off
    val = ov_value_object();
    testrun(ov_value_object_set(val, CONFIG_KEY_LOCK_TIMEOUT_USECS,
                                ov_value_number(12.9)));
    testrun(ov_value_object_set(val, CONFIG_KEY_MESSAGE_QUEUE_CAPACITY,
                                ov_value_number(0.5)));
    testrun(ov_value_object_set(val, CONFIG_KEY_NUM_THREADS,
                                ov_value_number(2.5)));

    ov_thread_loop_config expect = defaults;
    expect.lock_timeout_usecs = 12;
    expect.num_threads = 2;

    testrun(configs_equal(expect, ov_thread_loop_config_from_value(val)));

    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_reconfigure_failure_keeps_state(void) {

    /* A reconfigure which fails (queues which cannot be created) freed the
     * pool and unregistered the handler of messages to the loop first: the
     * thread loop was left without both. All is as it was now. */

    ov_thread_loop_callbacks callbacks = {

        .handle_message_in_loop = test_handler,
        .handle_message_in_thread = test_handler,

    };

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);
    testrun(ov_thread_loop_start_threads(tpp));

    ov_thread_pool *pool = tpp->pool;
    ov_ringbuffer *to_threads = tpp->to_threads.queue;
    ov_ringbuffer *to_loop = tpp->to_loop.queue;

    testrun(pool);
    testrun(to_threads);
    testrun(to_loop);

    // queues which cannot be created
    ov_thread_loop_config config = {.message_queue_capacity = UINT64_MAX};

    testrun(!ov_thread_loop_reconfigure(tpp, config));

    testrun(pool == tpp->pool);
    testrun(to_threads == tpp->to_threads.queue);
    testrun(to_loop == tpp->to_loop.queue);
    testrun(tpp->to_threads.lock_init);
    testrun(tpp->to_loop.lock_init);

    // the handler of messages to the loop is registered still
    void *userdata = NULL;
    testrun(loop->callback.unset(loop, tpp->to_loop.catch, &userdata));
    testrun(tpp == userdata);
    testrun(loop->callback.set(loop, tpp->to_loop.catch, OV_EVENT_IO_IN,
                               tpp, msg_to_loop_handler));

    // and it is usable as before
    testrun(ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.message_queue_capacity = 10}));
    testrun(tpp->pool);

    testrun(0 == ov_thread_loop_free(tpp));

    testrun(0 == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_thread_lock *lock_to_fail = NULL;

static bool lock_init_failing(ov_thread_lock *lock, uint64_t timeout_usecs) {

    if (lock == lock_to_fail)
        return false;

    return ov_thread_lock_init(lock, timeout_usecs);
}

/*----------------------------------------------------------------------------*/

int check_reconfigure_lock_failure_keeps_handler(void) {

    /* A lock which cannot be created after the old state was torn down
     * leaves the thread loop without its pool. Messages to the loop are
     * handled still, if their lock is there: the handler of them was not
     * registered again when the lock of the messages to the threads
     * failed. */

    ov_thread_loop_callbacks callbacks = {

        .handle_message_in_loop = test_handler,
        .handle_message_in_thread = test_handler,

    };

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);
    testrun(ov_thread_loop_start_threads(tpp));

    // (1) the lock of the messages to the threads fails

    lock_to_fail = &tpp->to_threads.lock;
    thread_loop_lock_init = lock_init_failing;

    testrun(!ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.message_queue_capacity = 10}));

    thread_loop_lock_init = ov_thread_lock_init;

    testrun(0 == tpp->pool);
    testrun(!tpp->to_threads.lock_init);
    testrun(tpp->to_loop.lock_init);

    // the handler of messages to the loop is registered
    void *userdata = NULL;
    testrun(loop->callback.unset(loop, tpp->to_loop.catch, &userdata));
    testrun(tpp == userdata);
    testrun(loop->callback.set(loop, tpp->to_loop.catch, OV_EVENT_IO_IN,
                               tpp, msg_to_loop_handler));

    // (2) the lock of the messages to the loop fails: not registered, the
    // handler has nothing to work with

    lock_to_fail = &tpp->to_loop.lock;
    thread_loop_lock_init = lock_init_failing;

    testrun(!ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.message_queue_capacity = 10}));

    thread_loop_lock_init = ov_thread_lock_init;

    testrun(0 == tpp->pool);
    testrun(!tpp->to_loop.lock_init);
    userdata = NULL;
    loop->callback.unset(loop, tpp->to_loop.catch, &userdata);
    testrun(NULL == userdata);

    // usable again with a reconfigure which succeeds
    testrun(loop->callback.set(loop, tpp->to_loop.catch, OV_EVENT_IO_IN,
                               tpp, msg_to_loop_handler));
    testrun(ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.message_queue_capacity = 10}));
    testrun(tpp->pool);
    testrun(tpp->to_threads.lock_init);
    testrun(tpp->to_loop.lock_init);

    testrun(0 == ov_thread_loop_free(tpp));

    testrun(0 == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool (*real_callback_set)(ov_event_loop *self, int socket,
                                 uint8_t events, void *userdata,
                                 bool (*callback)(int socket_fd, uint8_t events,
                                                  void *userdata)) = NULL;

static int callback_set_failures = 0;

static bool callback_set_failing(ov_event_loop *self, int socket,
                                 uint8_t events, void *userdata,
                                 bool (*callback)(int socket_fd, uint8_t events,
                                                  void *userdata)) {

    if (callback_set_failures > 0) {
        callback_set_failures--;
        return false;
    }

    return real_callback_set(self, socket, events, userdata, callback);
}

/*----------------------------------------------------------------------------*/

int check_reconfigure_register_failure_keeps_handler(void) {

    /* The handler of messages to the loop which cannot be registered
     * again once the new pool is there: the pool was freed, and the thread
     * loop was left without the handler, which was not tried again as for
     * any other failure behind the teardown (see restore). */

    ov_thread_loop_callbacks callbacks = {

        .handle_message_in_loop = test_handler,
        .handle_message_in_thread = test_handler,

    };

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);
    testrun(ov_thread_loop_start_threads(tpp));

    real_callback_set = loop->callback.set;
    loop->callback.set = callback_set_failing;
    callback_set_failures = 1;

    testrun(!ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.message_queue_capacity = 10}));

    loop->callback.set = real_callback_set;
    testrun(0 == callback_set_failures);

    testrun(0 == tpp->pool);
    testrun(tpp->to_threads.lock_init);
    testrun(tpp->to_loop.lock_init);

    // the handler of messages to the loop is registered
    void *userdata = NULL;
    testrun(loop->callback.unset(loop, tpp->to_loop.catch, &userdata));
    testrun(tpp == userdata);
    testrun(loop->callback.set(loop, tpp->to_loop.catch, OV_EVENT_IO_IN, tpp,
                               msg_to_loop_handler));

    // usable again with a reconfigure which succeeds
    testrun(ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.message_queue_capacity = 10}));
    testrun(tpp->pool);

    testrun(0 == ov_thread_loop_free(tpp));
    testrun(0 == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_reconfigure_register_failure_twice_degrades(void) {

    /* The handler of messages to the loop which cannot be registered by
     * the reconfigure nor by its restore: degraded (false), without the
     * handler and without a pool, until a reconfigure succeeds. */

    ov_thread_loop_callbacks callbacks = {

        .handle_message_in_loop = test_handler,
        .handle_message_in_thread = test_handler,

    };

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);
    testrun(ov_thread_loop_start_threads(tpp));

    real_callback_set = loop->callback.set;
    loop->callback.set = callback_set_failing;
    callback_set_failures = 2;

    testrun(!ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.message_queue_capacity = 10}));

    loop->callback.set = real_callback_set;
    testrun(0 == callback_set_failures);
    testrun(0 == tpp->pool);

    // the handler is not registered
    void *userdata = tpp;
    testrun(loop->callback.unset(loop, tpp->to_loop.catch, &userdata));
    testrun(NULL == userdata);

    // usable again with a reconfigure which succeeds, the handler is back
    testrun(ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.message_queue_capacity = 10}));
    testrun(tpp->pool);

    testrun(loop->callback.unset(loop, tpp->to_loop.catch, &userdata));
    testrun(tpp == userdata);
    testrun(loop->callback.set(loop, tpp->to_loop.catch, OV_EVENT_IO_IN, tpp,
                               msg_to_loop_handler));

    testrun(0 == ov_thread_loop_free(tpp));
    testrun(0 == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_thread_pool *(*real_pool_free)(ov_thread_pool *self) = NULL;
static ov_thread_pool *pool_kept = NULL;
static ov_thread_loop *pool_loop = NULL;

// as for a pool which cannot be stopped (a join which fails)
static ov_thread_pool *pool_free_refused(ov_thread_pool *self) {

    return self;
}

// the registration fails once the new pool is there, which is not stopped
static bool callback_set_failing_pool_kept(
    ov_event_loop *self, int socket, uint8_t events, void *userdata,
    bool (*callback)(int socket_fd, uint8_t events, void *userdata)) {

    if ((callback_set_failures > 0) && pool_loop && pool_loop->pool) {

        callback_set_failures--;

        pool_kept = pool_loop->pool;
        real_pool_free = pool_kept->free;
        pool_kept->free = pool_free_refused;
        return false;
    }

    return real_callback_set(self, socket, events, userdata, callback);
}

/*----------------------------------------------------------------------------*/

int check_reconfigure_register_failure_pool_not_stopped(void) {

    /* The new pool which cannot be stopped after the registration of the
     * handler failed: it is kept (its threads use the queue and the lock),
     * the handler is registered again by restore. */

    ov_thread_loop_callbacks callbacks = {

        .handle_message_in_loop = test_handler,
        .handle_message_in_thread = test_handler,

    };

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_thread_loop *tpp = ov_thread_loop_create(loop, callbacks, 0);
    testrun(tpp);
    testrun(ov_thread_loop_start_threads(tpp));

    real_callback_set = loop->callback.set;
    loop->callback.set = callback_set_failing_pool_kept;
    callback_set_failures = 1;
    pool_loop = tpp;
    pool_kept = NULL;

    testrun(!ov_thread_loop_reconfigure(
        tpp, (ov_thread_loop_config){.message_queue_capacity = 10}));

    loop->callback.set = real_callback_set;
    pool_loop = NULL;
    testrun(0 == callback_set_failures);

    // kept, and the handler is registered by restore
    testrun(pool_kept);
    testrun(pool_kept == tpp->pool);

    void *userdata = NULL;
    testrun(loop->callback.unset(loop, tpp->to_loop.catch, &userdata));
    testrun(tpp == userdata);
    testrun(loop->callback.set(loop, tpp->to_loop.catch, OV_EVENT_IO_IN, tpp,
                               msg_to_loop_handler));

    pool_kept->free = real_pool_free;

    testrun(0 == ov_thread_loop_free(tpp));
    testrun(0 == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_thread_loop", test_ov_thread_loop_create,
            test_ov_thread_loop_free, test_ov_thread_loop_free_unregisters,
            test_ov_thread_loop_get_data,
            test_ov_thread_loop_reconfigure,
            check_reconfigure_failure_keeps_state,
            check_reconfigure_lock_failure_keeps_handler,
            check_reconfigure_register_failure_keeps_handler,
            check_reconfigure_register_failure_twice_degrades,
            check_reconfigure_register_failure_pool_not_stopped,
            test_ov_thread_loop_send_message,
            test_ov_thread_pool_process_start, test_ov_thread_pool_process_stop,
            test_ov_thread_loop_config_to_value,
            test_ov_thread_loop_config_from_value,
            check_send_to_loop_queue, check_send_to_loop_never_blocks,
            check_thread_loop_casts_and_handlers,
            check_thread_loop_handler_queue,
            check_thread_loop_direct_messages,
            check_thread_loop_put_into_queue,
            check_thread_loop_event_loop_refuses,
            check_thread_loop_config_limits);

/*----------------------------------------------------------------------------*/
