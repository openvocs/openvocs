/***

  Copyright   2018       German Aerospace Center DLR e.V.,
  German Space Operations Center (GSOC)

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.

This file is part of the openvocs project. http://openvocs.org

 ***/ /**

      \file               ov_thread_pool_tests.c
      \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
      \date               2018-01-18

      \ingroup            empty

     **/
/*---------------------------------------------------------------------------*/

#include <ov_base/ov_utils.h>
#include "ov_thread_pool.c"
#include <ov_test/ov_test.h>
#include <signal.h>
#include <stdatomic.h>

/*---------------------------------------------------------------------------*/

static const int SLEEP_MSECS = 1000;

/*---------------------------------------------------------------------------*/

int sleep_usec(uint64_t usecs) {

    struct timespec t = {

        .tv_sec = usecs / 1000 / 1000,

    };

    t.tv_nsec = 1000 * (usecs - t.tv_sec * 1000 * 1000);

    if (0 != nanosleep(&t, 0)) {

        return -1;
    }

    return 0;
}

/*---------------------------------------------------------------------------*/

static bool put_into_buffer(void *queue, void *element) {

    testrun(queue);

    ov_thread_queue *q = queue;

    ov_ringbuffer *rb = q->queue;
    ov_thread_lock *lock = q->lock;

    testrun(rb);

    if (0 != lock) {
        testrun(ov_thread_lock_try_lock(lock));
    }

    bool res = rb->insert(rb, element);

    if (0 != lock) {
        testrun(ov_thread_lock_unlock(lock));
    }

    return res;
}

/*---------------------------------------------------------------------------*/

ov_thread_pool *create_test_pool(ov_ringbuffer **b1, ov_thread_lock *l1,
                                 ov_thread_queue *queue) {

    OV_ASSERT(0 != queue);

    ov_ringbuffer *buffer1 = 0;
    ov_ringbuffer *buffer2 = 0;

    if (b1) {

        buffer1 = *b1;
    }

    if (!buffer1) {

        buffer1 = ov_ringbuffer_create(3, 0, 0);
    }

    if (b1) {

        *b1 = buffer1;
    }

    if (queue->queue) {

        buffer2 = queue->queue;
    }

    if (!buffer2) {

        buffer2 = ov_ringbuffer_create(3, 0, 0);
    }

    queue->queue = buffer2;

    ov_thread_queue incoming = {
        .queue = buffer1,
        .lock = l1,
    };

    return ov_thread_pool_create(incoming, put_into_buffer,
                                 (ov_thread_pool_config){
                                     .userdata = queue,
                                 });
}

/*---------------------------------------------------------------------------*/

static void count_frees(void *additional_arg, void *element) {

    UNUSED(element);

    size_t *count = additional_arg;
    ++*count;
}

/*---------------------------------------------------------------------------*/

/* Written by a worker, read by the test */
static _Atomic(void *) dummy_process_function_passed_element = 0;

static bool dummy_process_function(void *pool, void *element) {

    UNUSED(pool);
    atomic_store(&dummy_process_function_passed_element, element);

    return true;
}

/******************************************************************************
 *  TESTS
 ******************************************************************************/

static int test_ov_thread_pool_create(void) {

    ov_thread_queue incoming = {0};

    ov_thread_pool_config config = {0};

    ov_thread_pool *thread = ov_thread_pool_create(incoming, 0, config);

    testrun(!thread);

    ov_ringbuffer *buf1 = ov_ringbuffer_create(3, 0, 0);
    testrun(buf1);

    incoming.queue = buf1;

    testrun(0 == ov_thread_pool_create(incoming, 0, config));

    ov_ringbuffer *buf2 = ov_ringbuffer_create(3, 0, 0);
    testrun(buf2);
    config.userdata = buf2;

    /* Worker pools require incoming.lock (ov_ringbuffer is not thread-safe) */
    testrun(0 == ov_thread_pool_create(incoming, put_into_buffer, config));
    testrun(0 == ov_thread_pool_create(
                     incoming, put_into_buffer,
                     (ov_thread_pool_config){.num_threads = 1}));
    testrun(0 == ov_thread_pool_create(
                     incoming, put_into_buffer,
                     (ov_thread_pool_config){.num_threads = 3}));

    ov_thread_lock create_lock = {0};
    testrun(ov_thread_lock_init(&create_lock, 1000000));
    incoming.lock = &create_lock;

    thread = ov_thread_pool_create(incoming, put_into_buffer, config);

    testrun(thread);

    testrun(thread_start == thread->start);
    testrun(thread_stop == thread->stop);
    testrun(thread_free == thread->free);

    internal_pool *internal = (internal_pool *)thread;

    testrun(internal->incoming.queue == buf1);
    testrun(put_into_buffer == internal->process_func);

    thread = thread->free(thread);

    config = (ov_thread_pool_config){.num_threads = 3};
    thread = ov_thread_pool_create(incoming, put_into_buffer, config);

    testrun(thread);

    testrun(thread_start == thread->start);
    testrun(thread_stop == thread->stop);
    testrun(thread_free == thread->free);

    internal = (internal_pool *)thread;

    testrun(put_into_buffer == internal->process_func);

    testrun(internal->incoming.queue == buf1);

    thread = thread->free(thread);

    thread = ov_thread_pool_create(incoming, dummy_process_function, config);

    testrun(thread);

    testrun(thread_start == thread->start);
    testrun(thread_stop == thread->stop);
    testrun(thread_free == thread->free);

    internal = (internal_pool *)thread;

    testrun(dummy_process_function == internal->process_func);

    testrun(internal->incoming.queue == buf1);

    thread = thread->free(thread);

    thread = ov_thread_pool_create(incoming, dummy_process_function, config);

    testrun(thread);

    testrun(thread_start == thread->start);
    testrun(thread_stop == thread->stop);
    testrun(thread_free == thread->free);

    internal = (internal_pool *)thread;

    testrun(dummy_process_function == internal->process_func);

    testrun(internal->incoming.queue == buf1);

    thread = thread->free(thread);

    thread = ov_thread_pool_create(incoming, dummy_process_function, config);

    testrun(thread);

    testrun(thread_start == thread->start);
    testrun(thread_stop == thread->stop);
    testrun(thread_free == thread->free);

    internal = (internal_pool *)thread;

    testrun(dummy_process_function == internal->process_func);

    testrun(internal->incoming.queue == buf1);

    thread = thread->free(thread);
    ov_thread_lock_clear(&create_lock);
    buf1 = buf1->free(buf1);
    buf2 = buf2->free(buf2);
    testrun(0 == thread);
    testrun(0 == buf1);
    testrun(0 == buf2);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static int test_thread_start(void) {

    testrun(!thread_start(0));

    ov_ringbuffer *b1 = 0;
    ov_ringbuffer *b2 = 0;
    ov_thread_lock l1 = {0};
    ov_thread_lock l2 = {0};

    testrun(ov_thread_lock_init(&l1, 1000000));
    testrun(ov_thread_lock_init(&l2, 1000000));

    ov_thread_queue queue = {
        .lock = &l2,
    };

    ov_thread_pool *thread = create_test_pool(&b1, &l1, &queue);
    testrun(thread);
    testrun(b1);

    b2 = queue.queue;

    testrun(b2);

    internal_pool *internal = (internal_pool *)thread;

    internal->pool_state = RUNNING;
    testrun(!thread_start(thread));

    internal->pool_state = TO_STOP;
    testrun(!thread_start(thread));

    internal->pool_state = STOPPED;
    testrun(thread_start(thread));
    testrun(RUNNING == internal->pool_state);

    /* Check that the thread is running for real */

    int testValue = 13;

    testrun(ov_thread_lock_try_lock(&l1));

    testrun(b1->insert(b1, &testValue));

    // wake the worker, which waits for up to the timeout of the lock
    testrun(ov_thread_lock_notify(&l1));
    testrun(ov_thread_lock_unlock(&l1));

    /* The worker was given exactly the timeout of its lock, 1 second, to
     * notice the value: now and then it had not, and the test failed.
     * Wait for the result instead, for up to 10 seconds. */

    int *received = 0;

    for (size_t i = 0; (i < 1000) && (0 == received); ++i) {

        sched_yield();
        sleep_usec(10 * 1000);

        if (ov_thread_lock_try_lock(&l2)) {
            received = b2->pop(b2);
            testrun(ov_thread_lock_unlock(&l2));
        }
    }

    testrun(received);
    testrun(testValue == *received);
    testrun(0 == b2->pop(b2));

    thread = thread->free(thread);

    b1->free(b1);
    b2->free(b2);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static int test_thread_stop(void) {

    testrun(!thread_stop(0));

    ov_ringbuffer *b1 = 0;
    ov_ringbuffer *b2 = 0;
    ov_thread_lock l1 = {0};
    testrun(ov_thread_lock_init(&l1, 1000000));
    ov_thread_queue queue = {0};

    ov_thread_pool *thread = create_test_pool(&b1, &l1, &queue);
    testrun(thread);
    testrun(b1);

    b2 = queue.queue;
    testrun(b2);

    internal_pool *internal = (internal_pool *)thread;

    testrun(thread->start(thread));

    /* Not while another stop joins the threads */
    atomic_store(&internal->stop_in_progress, true);
    testrun(!thread_stop(thread));
    testrun(RUNNING == internal->pool_state);
    atomic_store(&internal->stop_in_progress, false);

    /* A stopped thread technically cannot be stopped. */
    internal->pool_state = STOPPED;
    testrun(!thread_stop(thread));

    internal->pool_state = RUNNING;
    testrun(thread_stop(thread));
    testrun(STOPPED == internal->pool_state);
    testrun(!atomic_load(&internal->stop_in_progress));

    /* stopping an already stopped thread keeps it stopped ... */
    testrun(!thread_stop(thread));
    testrun(STOPPED == internal->pool_state);

    thread = thread->free(thread);
    ov_thread_lock_clear(&l1);
    b1 = b1->free(b1);
    b2 = b2->free(b2);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

/* The workers use the queues with their lock held: so does the test. */
static void *locked_pop(ov_thread_lock *lock, ov_ringbuffer *buffer) {

    while (!ov_thread_lock_try_lock(lock)) {
        /* NOP */
    };

    void *element = buffer->pop(buffer);
    ov_thread_lock_unlock(lock);

    return element;
}

/*---------------------------------------------------------------------------*/

static int test_thread_run(void) {

    ov_thread_lock in_lock = {0};
    testrun(ov_thread_lock_init(&in_lock, 1000000));

    ov_ringbuffer *in_buf = ov_ringbuffer_create(3, 0, 0);
    ov_ringbuffer *out_buf = out_buf = ov_ringbuffer_create(3, 0, 0);
    testrun(in_buf);
    testrun(out_buf);

    ov_thread_lock out_lock = {0};
    testrun(ov_thread_lock_init(&out_lock, 1000000));

    ov_thread_queue queue = {
        .queue = out_buf,
        .lock = &out_lock,
    };

    ov_thread_pool_config config = {
        .userdata = &queue,
    };

    ov_thread_pool *thread = ov_thread_pool_create(
        (ov_thread_queue){
            .lock = &in_lock,
            .queue = in_buf,
        },
        put_into_buffer, config);

    testrun(thread);

    testrun(thread->start(thread));

    testrun(0 == locked_pop(&out_lock, out_buf));

    while (!ov_thread_lock_try_lock(&in_lock)) {

        /* NOP */
    };

    /* Now input queue should be locked */
    int testValue = 13;

    in_buf->insert(in_buf, &testValue);

    for (size_t repeats = 0; repeats < 10; ++repeats) {

        /* All in all, we will wait 1sec, that should be enough for the
         * thread to grab the element out of the queue -
         * however, it SHOULD NOT, since we locked it  -
         * Thus, our testvalue should stay in the in queue
         */
        sleep_usec(100 * SLEEP_MSECS);
        testrun(&testValue == in_buf->pop(in_buf));
        in_buf->insert(in_buf, &testValue);
    }

    /* Still locked - now unlock and see whether the queue gets emptied */
    testrun(ov_thread_lock_unlock(&in_lock));
    /* Now processing should proceed */

    sched_yield();
    sleep_usec(1000 * SLEEP_MSECS);

    testrun(0 == locked_pop(&in_lock, in_buf));

    /* Element should have appeared in out_buf */
    testrun(&testValue == locked_pop(&out_lock, out_buf));

    /* Repeat, but with out_buf locked */
    testrun(0 == locked_pop(&out_lock, out_buf));

    while (!ov_thread_lock_try_lock(&in_lock)) {

        /* NOP */
    };

    in_buf->insert(in_buf, &testValue);
    for (size_t repeats = 0; repeats < 10; ++repeats) {

        /* All in all, we will wait 1sec, that should be enough for the
         * thread to grab the element out of the queue */
        sleep_usec(100 * SLEEP_MSECS);
        testrun(&testValue == in_buf->pop(in_buf));
        in_buf->insert(in_buf, &testValue);
    }

    /* Still locked - now unlock and see whether the queue gets emptied */
    ov_thread_lock_unlock(&in_lock);

    sched_yield();
    sleep_usec(1000 * SLEEP_MSECS);

    testrun(0 == locked_pop(&in_lock, in_buf));

    thread = thread->free(thread);
    in_buf = in_buf->free(in_buf);

    /* Check whether a given process function will be called if provided */

    in_buf = ov_ringbuffer_create(3, 0, 0);
    testrun(in_buf);

    config.userdata = out_buf;

    thread = ov_thread_pool_create(
        (ov_thread_queue){
            .lock = &in_lock,
            .queue = in_buf,
        },
        dummy_process_function, config);

    testrun(thread);
    testrun(thread->start(thread));

    while (!ov_thread_lock_try_lock(&in_lock)) {

        /* NOP */
    };

    in_buf->insert(in_buf, &testValue);

    /* Still locked - now unlock and see whether the queue gets emptied */
    testrun(ov_thread_lock_notify(&in_lock));
    testrun(ov_thread_lock_unlock(&in_lock));

    sched_yield();
    sleep_usec(1000 * SLEEP_MSECS);

    // testrun(0 == in_buf->pop(in_buf));

    /* dummy_process_function should have been called... */
    testrun(&testValue == atomic_load(&dummy_process_function_passed_element));

    // in_lock was unlocked above: not a second time

    thread = thread->free(thread);
    in_buf = in_buf->free(in_buf);
    out_buf = out_buf->free(out_buf);

    /* Check several threads */

    /* Create ringbuffers with a slighty higher capacity ... */

    size_t free_in = 0;
    size_t free_out = 0;

    in_buf = ov_ringbuffer_create(57, count_frees, &free_in);
    out_buf = ov_ringbuffer_create(57, count_frees, &free_out);

    testrun(in_buf);
    testrun(out_buf);

    queue.queue = out_buf;

    thread = ov_thread_pool_create(
        (ov_thread_queue){
            .lock = &in_lock,
            .queue = in_buf,
        },
        put_into_buffer,
        (ov_thread_pool_config){
            .num_threads = 10,
            .userdata = &queue,
        });

    testrun(thread);
    testrun(thread->start(thread));

    const size_t in_buf_capacity = in_buf->capacity(in_buf);

    for (uintptr_t i = 1; i < in_buf_capacity; ++i) {

        while (!ov_thread_lock_try_lock(&in_lock)) {
            /* NOP */
        };

        testrun(in_buf->insert(in_buf, (void *)i));

        testrun(ov_thread_lock_notify(&in_lock));
        testrun(ov_thread_lock_unlock(&in_lock));
    }

    sched_yield();
    sleep_usec(SLEEP_MSECS * 1000);

    thread = thread->free(thread);
    testrun(0 == thread);

    bool *found = calloc(1, in_buf_capacity);

    for (size_t i = 0; i < in_buf_capacity; ++i) {
        found[i] = false;
    }

    /* Now all testvalues' addresses should have been put into out_buf */
    for (size_t i = 1; i < in_buf_capacity; ++i) {

        uintptr_t content = (uintptr_t)out_buf->pop(out_buf);
        testrun(0 != content);
        // printf("content is %i\n", content);
        testrun(in_buf_capacity > content);

        found[content] = true;
    }

    for (size_t i = 1; i < in_buf_capacity; ++i) {
        testrun(found[i]);
    }

    free(found);
    found = 0;

    in_buf = in_buf->free(in_buf);
    out_buf = out_buf->free(out_buf);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static int test_ov_thread_pool_free(void) {

    testrun(0 == thread_free(0));

    ov_ringbuffer *buf1 = ov_ringbuffer_create(3, 0, 0);
    testrun(buf1);

    ov_thread_lock lock = {0};
    testrun(ov_thread_lock_init(&lock, 1000000));

    ov_thread_queue incoming = {
        .queue = buf1,
        .lock = &lock,
    };

    ov_thread_pool *thread = ov_thread_pool_create(incoming, put_into_buffer,
                                                   (ov_thread_pool_config){0});

    testrun(thread);

    thread = thread->free(thread);
    testrun(0 == thread);

    ov_thread_lock_clear(&lock);
    buf1 = buf1->free(buf1);

    testrun(0 == buf1);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static ov_thread_pool *stopped_by_worker = 0;
static atomic_int stop_by_worker_result = -1;

static bool stop_own_pool(void *userdata, void *element) {

    UNUSED(userdata);
    UNUSED(element);

    atomic_store(&stop_by_worker_result,
                 stopped_by_worker->stop(stopped_by_worker) ? 1 : 0);

    return true;
}

/* The thread sanitizer forgets a thread with the first pthread_join, even
 * if that one fails (EDEADLK): its runtime aborts when the thread is joined
 * again, which is what this test is about. */
#if defined(__SANITIZE_THREAD__)
#define TEST_WITH_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define TEST_WITH_TSAN 1
#endif
#endif

static int check_stop_again_after_failed_join(void) {

#ifdef TEST_WITH_TSAN
    fprintf(stderr, "[SKIP] check_stop_again_after_failed_join: not with "
                    "the thread sanitizer\n");
    if (TEST_WITH_TSAN)
        return testrun_log_success();
#endif

    /* A worker which stops its pool cannot join itself: the stop fails.
     * The pool stayed in TO_STOP then, where it could neither be stopped
     * again nor freed. */

    ov_thread_lock in_lock = {0};
    testrun(ov_thread_lock_init(&in_lock, 1000000));

    ov_ringbuffer *in_buf = ov_ringbuffer_create(3, 0, 0);
    testrun(in_buf);

    ov_thread_pool *pool = ov_thread_pool_create(
        (ov_thread_queue){
            .lock = &in_lock,
            .queue = in_buf,
        },
        stop_own_pool, (ov_thread_pool_config){.num_threads = 2});

    testrun(pool);

    internal_pool *internal = (internal_pool *)pool;

    stopped_by_worker = pool;
    atomic_store(&stop_by_worker_result, -1);

    testrun(pool->start(pool));

    testrun(ov_thread_lock_lock(&in_lock));
    testrun(in_buf->insert(in_buf, &in_lock));
    ov_thread_lock_notify_all(&in_lock);
    testrun(ov_thread_lock_unlock(&in_lock));

    for (size_t i = 0; (i < 5000) && (-1 == atomic_load(&stop_by_worker_result));
         i++)
        usleep(1000);

    // the worker could not join itself
    testrun(0 == atomic_load(&stop_by_worker_result));
    testrun(TO_STOP == atomic_load(&internal->pool_state));
    testrun(!atomic_load(&internal->stop_in_progress));

    // the pool is neither started ...
    testrun(!pool->start(pool));

    // ... nor lost: it is stopped from outside
    testrun(pool->stop(pool));
    testrun(STOPPED == atomic_load(&internal->pool_state));

    for (size_t i = 0; i < 2; i++)
        testrun(!internal->threads[i].created);

    // and may be started, and freed while it runs
    testrun(pool->start(pool));
    testrun(RUNNING == atomic_load(&internal->pool_state));

    // free stops a pool left in TO_STOP as well
    atomic_store(&stop_by_worker_result, -1);

    testrun(ov_thread_lock_lock(&in_lock));
    testrun(in_buf->insert(in_buf, &in_lock));
    ov_thread_lock_notify_all(&in_lock);
    testrun(ov_thread_lock_unlock(&in_lock));

    for (size_t i = 0; (i < 5000) && (-1 == atomic_load(&stop_by_worker_result));
         i++)
        usleep(1000);

    testrun(0 == atomic_load(&stop_by_worker_result));
    testrun(TO_STOP == atomic_load(&internal->pool_state));

    testrun(0 == pool->free(pool));

    in_buf = in_buf->free(in_buf);
    testrun(ov_thread_lock_clear(&in_lock));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static int check_pool_without_threads(void) {

    /* What a thread does with what it gets, run in this thread. */

    ov_ringbuffer *buffer = ov_ringbuffer_create(3, 0, 0);
    testrun(buffer);

    ov_thread_lock lock = {0};
    testrun(ov_thread_lock_init(&lock, 1000));

    // more than the former 10-thread cap is now supported without clamping
    ov_thread_pool *pool16 =
        ov_thread_pool_create((ov_thread_queue){.queue = buffer, .lock = &lock},
                              dummy_process_function,
                              (ov_thread_pool_config){.num_threads = 16});
    testrun(pool16);
    internal_pool *internal16 = as_internal_pool(pool16);
    testrun(internal16);
    testrun(16 == internal16->config.num_threads);
    testrun(NULL == pool16->free(pool16));

    // the number of threads still has a high safety upper limit, and a default
    ov_thread_pool *pool =
        ov_thread_pool_create((ov_thread_queue){.queue = buffer, .lock = &lock},
                              dummy_process_function,
                              (ov_thread_pool_config){.num_threads = 1000});
    testrun(pool);

    internal_pool *internal = as_internal_pool(pool);
    testrun(internal);
    testrun(OV_THREAD_POOL_MAX_THREADS == internal->config.num_threads);
    testrun(MAX_NUM_THREADS == internal->config.num_threads);
    testrun(STOPPED == atomic_load(&internal->pool_state));
    testrun(dummy_process_function == internal->process_func);
    testrun(buffer == internal->incoming.queue);
    testrun(&lock == internal->incoming.lock);

    for (size_t i = 0; i < MAX_NUM_THREADS; i++) {
        testrun(STOPPED == internal->threads[i].state);
        testrun(pool == internal->threads[i].pool);
        testrun(!internal->threads[i].created);
    }

    // not running: not stopped, but freed
    testrun(!pool->stop(pool));
    testrun(STOPPED == atomic_load(&internal->pool_state));
    testrun(!atomic_load(&internal->stop_in_progress));

    // a stop is going on already
    atomic_store(&internal->stop_in_progress, true);
    atomic_store(&internal->pool_state, RUNNING);
    testrun(!pool->stop(pool));
    testrun(RUNNING == atomic_load(&internal->pool_state));
    testrun(atomic_load(&internal->stop_in_progress));

    // ... which keeps the pool from being freed
    testrun(pool == pool->free(pool));
    testrun(MAGIC_BYTES == pool->magic_bytes);

    atomic_store(&internal->stop_in_progress, false);

    // no thread was created: there is nothing to join
    testrun(pool->stop(pool));
    testrun(STOPPED == atomic_load(&internal->pool_state));
    testrun(!atomic_load(&internal->stop_in_progress));

    // something which is no pool
    uint32_t no_pool[8] = {0};
    testrun(0 == as_internal_pool(0));
    testrun(0 == as_internal_pool(no_pool));
    testrun(!thread_start(0));
    testrun(!thread_start((ov_thread_pool *)no_pool));
    testrun(!thread_stop(0));
    testrun(!thread_stop((ov_thread_pool *)no_pool));
    testrun(0 == thread_free(0));
    testrun((ov_thread_pool *)no_pool ==
            thread_free((ov_thread_pool *)no_pool));

    /* A thread without pool, queue or function ends at once. */

    ThreadInfo info = {.state = STARTING, .pool = NULL};
    testrun(0 == thread_run(&info));
    testrun(STOPPED == info.state);

    info = (ThreadInfo){.state = STARTING,
                        .pool = (ov_thread_pool *)no_pool};
    testrun(0 == thread_run(&info));
    testrun(STOPPED == info.state);

    internal->incoming.queue = NULL;
    info = (ThreadInfo){.state = STARTING, .pool = pool};
    testrun(0 == thread_run(&info));
    testrun(STOPPED == info.state);
    internal->incoming.queue = buffer;

    internal->process_func = NULL;
    info = (ThreadInfo){.state = STARTING, .pool = pool};
    testrun(0 == thread_run(&info));
    testrun(STOPPED == info.state);
    internal->process_func = dummy_process_function;

    /* A thread of a pool which is not running takes nothing from the
     * queue. */

    int element = 0;
    testrun(buffer->insert(buffer, &element));

    atomic_store(&dummy_process_function_passed_element, 0);

    info = (ThreadInfo){.state = STARTING, .pool = pool};
    testrun(0 == thread_run(&info));
    testrun(STOPPED == info.state);
    testrun(0 == atomic_load(&dummy_process_function_passed_element));
    testrun(0 == internal->statistics.elements.received);
    testrun(0 == internal->statistics.elements.processed);
    testrun(0 == internal->statistics.lock_blocked.incoming);

    // with a lock: it is free again afterwards
    internal->incoming.lock = &lock;

    info = (ThreadInfo){.state = STARTING, .pool = pool};
    testrun(0 == thread_run(&info));
    testrun(STOPPED == info.state);
    testrun(0 == internal->statistics.lock_blocked.incoming);
    testrun(0 == internal->statistics.elements.received);

    testrun(ov_thread_lock_try_lock(&lock));

    // the lock is held: the thread counts it and ends as nothing runs
    info = (ThreadInfo){.state = STARTING, .pool = pool};
    testrun(0 == thread_run(&info));
    testrun(STOPPED == info.state);
    testrun(1 == internal->statistics.lock_blocked.incoming);
    testrun(0 == internal->statistics.elements.received);

    /* The lock on its own. */

    _Atomic int state = STOPPED;
    uint64_t blocked = 0;

    // none
    testrun(try_lock_until_stop(NULL, &state, &blocked));
    testrun(try_lock_until_stop(NULL, &state, NULL));
    testrun(0 == blocked);

    // held
    testrun(!try_lock_until_stop(&lock, &state, &blocked));
    testrun(1 == blocked);
    testrun(!try_lock_until_stop(&lock, &state, NULL));
    testrun(1 == blocked);

    state = TO_STOP;
    testrun(!try_lock_until_stop(&lock, &state, &blocked));
    testrun(2 == blocked);

    // free
    testrun(ov_thread_lock_unlock(&lock));

    testrun(try_lock_until_stop(&lock, &state, &blocked));
    testrun(2 == blocked);
    testrun(ov_thread_lock_unlock(&lock));

    state = RUNNING;
    testrun(try_lock_until_stop(&lock, &state, NULL));
    testrun(ov_thread_lock_unlock(&lock));

    // the element is still in the queue
    testrun(&element == buffer->pop(buffer));
    testrun(0 == buffer->pop(buffer));

    internal->incoming.lock = NULL;
    testrun(0 == pool->free(pool));

    testrun(ov_thread_lock_clear(&lock));
    buffer = buffer->free(buffer);
    testrun(0 == buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_thread_pool", test_ov_thread_pool_create, test_thread_start,
            test_thread_stop, test_thread_run, test_ov_thread_pool_free,
            check_stop_again_after_failed_join, check_pool_without_threads);
