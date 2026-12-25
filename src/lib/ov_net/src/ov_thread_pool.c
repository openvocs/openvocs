/***

  Copyright   2018        German Aerospace Center DLR e.V.,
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
*
*\file               ov_thread_pool.c
*\author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
*\date               2018-01-18
*
*\ingroup            ov_net
*
*\brief              Implementation of ov_thread_pool.
*
*/
/*---------------------------------------------------------------------------*/

#ifdef __STDC_NO_ATOMICS__
#error("Compiler does not support C11 atomics")
#endif

#include <ov_log/ov_log.h>

#include <ov_base/ov_constants.h>
#include "../include/ov_thread_pool.h"
#include <ov_base/ov_utils.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <string.h>

/*---------------------------------------------------------------------------*/

static const uint32_t MAGIC_BYTES = 0x4d425472;

static const size_t MAX_NUM_THREADS = OV_THREAD_POOL_MAX_THREADS;

/******************************************************************************
 *
 *  TYPEDEFS
 *
 ******************************************************************************/

/**
 * States a thread might be in
 */
typedef enum {

    STOPPED,
    TO_STOP,
    STARTING,
    RUNNING

} ThreadState;

/*---------------------------------------------------------------------------*/

typedef struct {
    pthread_t id;
    /* written by the thread, read by the ones which start and stop it */
    _Atomic(ThreadState) state;
    /* id is the id of a thread which was created and not joined yet */
    bool created;
    ov_thread_pool *pool;
} ThreadInfo;

/*---------------------------------------------------------------------------*/

/**
 * A processing thread - internal structure
 */
typedef struct {

    ov_thread_pool public;

    ov_thread_queue incoming;

    ThreadInfo *threads;
    _Atomic(int) pool_state;

    /* true while a stop joins the threads: a thread is joined once only */
    atomic_bool stop_in_progress;

    /*
     * Will be called whenever an element is received in incoming_queue
     * The return value will be pushed into the outgoing_queue.
     * @param additional_arg an additional pointer handed over to us upon
     * creation
     */
    ov_thread_pool_function process_func;

    ov_thread_pool_config config;

    ov_thread_pool_statistics statistics;

} internal_pool;

/******************************************************************************
 *
 *  INTERNAL MACROS
 *
 ******************************************************************************/

/* The counters are shared by all threads of the pool, a plain increment
 * loses counts. */
#define INC_COUNTER(x) __atomic_fetch_add(&(x), 1, __ATOMIC_RELAXED)

/******************************************************************************
 *
 *  INTERNAL FUNCTIONS
 *
 ******************************************************************************/

static inline internal_pool *as_internal_pool(void *pool) {

    if ((0 == pool) || (MAGIC_BYTES != ov_magic_u32(pool)))
        goto error;

    return (internal_pool *)pool;

error:

    return 0;
}

/*-*/

static bool spawn_threads(internal_pool *restrict pool);

/*---------------------------------------------------------------------------*/

static bool thread_start(ov_thread_pool *self);
static bool thread_stop(ov_thread_pool *self);
static ov_thread_pool *thread_free(ov_thread_pool *self);

static void *thread_run(void *arg);

static int try_lock_until_stop(ov_thread_lock *restrict lock,
                               _Atomic int *state,
                               uint64_t *restrict blocked_counter);

/******************************************************************************
 *
 *  FUNCTION IMPLEMENTATIONS
 *
 ******************************************************************************/

ov_thread_pool *ov_thread_pool_create(ov_thread_queue incoming,
                                      ov_thread_pool_function process_func,
                                      ov_thread_pool_config config) {

    if (!incoming.queue) {

        ov_log_error("No incoming queue given (0 pointer)");
        goto error;
    }

    if (!process_func) {

        ov_log_error("Require process function");
        goto error;
    }

    if (0 == config.num_threads) {
        config.num_threads = OV_DEFAULT_NUM_THREADS;
    }

    if (MAX_NUM_THREADS < config.num_threads) {
        ov_log_notice("thread pool: %zu threads asked for, %zu used",
                      config.num_threads, MAX_NUM_THREADS);
        config.num_threads = MAX_NUM_THREADS;
    }

    if (!incoming.lock) {
        ov_log_error("thread pool: incoming.lock required for %zu worker "
                     "thread(s) (ov_ringbuffer is not thread-safe)",
                     config.num_threads);
        goto error;
    }

    internal_pool *pool = calloc(1, sizeof(internal_pool));
    if (!pool) {
        ov_log_error("Could not allocate thread pool");
        goto error;
    }

    pool->public.magic_bytes = MAGIC_BYTES;
    pool->public.start = thread_start;
    pool->public.stop = thread_stop;
    pool->public.free = thread_free;
    pool->process_func = process_func;

    pool->incoming = incoming;

    pool->threads = calloc(config.num_threads, sizeof(ThreadInfo));
    if (!pool->threads) {
        ov_log_error("Could not allocate thread info array");
        free(pool);
        goto error;
    }

    for (size_t i = 0; i < config.num_threads; ++i) {
        pool->threads[i].state = STOPPED;
        pool->threads[i].pool = (ov_thread_pool *)pool;
    }

    atomic_init(&pool->pool_state, STOPPED);
    pool->config = config;

    return (ov_thread_pool *)pool;

error:

    return 0;
}

/******************************************************************************
 *
 *  INTERNAL FUNCTIONS
 *
 ******************************************************************************/

static bool spawn_threads(internal_pool *restrict pool) {

    /* Spawn the threads */
    for (size_t i = 0; i < pool->config.num_threads; ++i) {
        pool->threads[i].state = STARTING;
        int status = pthread_create(&pool->threads[i].id, 0, thread_run,
                                    &pool->threads[i]);

        if (0 != status) {

            // never ran: nothing to wait for, nothing to join
            pool->threads[i].state = STOPPED;

            ov_log_error("Thread could not be created/started");
            goto error;
        }

        pool->threads[i].created = true;
    };

    /* And wait until all threads declared themselves 'RUNNING' */

    static const struct timespec t = {
        .tv_sec = 0,
        .tv_nsec = 1000 * 1000,
    };

    bool all_running = false;

    while (!all_running) {

        all_running = true;

        for (size_t i = 0; i < pool->config.num_threads; ++i) {

            sched_yield();
            if (STOPPED == pool->threads[i].state)
                goto error;
            if (RUNNING != pool->threads[i].state) {

                /* all_running was never reset, so this loop ran once and
                 * did not wait for the threads still starting */
                all_running = false;
                nanosleep(&t, 0);
            }
        }
    }

    ov_log_info("Spawned %zu threads", pool->config.num_threads);

    return true;

error:

    return false;
}

/*---------------------------------------------------------------------------*/

static bool thread_start(ov_thread_pool *self) {

    bool started_here = false;
    internal_pool *pool = as_internal_pool(self);

    if (!pool) {

        ov_log_error("Called with 0 pointer");
        goto error;
    }

    int expected = STOPPED;
    if (!atomic_compare_exchange_strong(&pool->pool_state, &expected,
                                        STARTING)) {

        ov_log_error("Thread already running - not going to "
                     "start");
        goto error;
    }

    started_here = true;

    if (!spawn_threads(pool)) {
        ov_log_error("Could not spawn threads");
        goto error;
    }

    atomic_store(&pool->pool_state, RUNNING);
    return true;

error:

    if (started_here && (0 != pool)) {
        /* Transition STARTING -> TO_STOP so thread_stop() joins every
         * thread spawned before the failure and resets state to STOPPED. */
        atomic_store(&pool->pool_state, TO_STOP);
        self->stop(self);
    }

    return false;
}

/*---------------------------------------------------------------------------*/

static bool thread_stop(ov_thread_pool *self) {

    if (!self)
        goto error;

    /* Simpler would be:
     * Enqueue a special pointer into incoming queue.
     * Problem: queue might try to free this pointer ...
     */
    internal_pool *internal = as_internal_pool(self);
    if (!internal)
        goto error;

    bool busy = false;

    if (!atomic_compare_exchange_strong(&internal->stop_in_progress, &busy,
                                        true))
        goto error;

    /* If thread_start() is currently spawning threads (STARTING), wait for
     * it to finish publishing threads[i] and reach RUNNING/TO_STOP/STOPPED. */
    static const struct timespec wait_start = {
        .tv_sec = 0,
        .tv_nsec = 1000 * 1000,
    };
    while (STARTING == atomic_load(&internal->pool_state)) {
        nanosleep(&wait_start, NULL);
    }

    /* A stop which could not join all threads leaves the pool in TO_STOP
     * (e.g. called by one of the workers, which cannot join itself). Such
     * a pool is stopped again here: it was refused as "not running", and
     * as a pool which is not STOPPED cannot be freed it was lost with all
     * its threads. */
    int expected = RUNNING;

    if (!atomic_compare_exchange_strong(&internal->pool_state, &expected,
                                        TO_STOP) &&
        (TO_STOP != expected)) {
        atomic_store(&internal->stop_in_progress, false);
        goto error;
    }

    /* Wake all sleeping workers immediately rather than waiting for lock timeout */
    if (internal->incoming.lock &&
        ov_thread_lock_lock(internal->incoming.lock)) {
        ov_thread_lock_notify_all(internal->incoming.lock);
        ov_thread_lock_unlock(internal->incoming.lock);
    }

    void *result = 0;
    bool all_joined = true;

    for (size_t i = 0; i < internal->config.num_threads; ++i) {

        /* Only threads which were created are joined. After a start which
         * failed all ids were joined, also the ones never set. */
        if (!internal->threads[i].created)
            continue;

        int status = pthread_join(internal->threads[i].id, &result);

        if (0 == status)
            internal->threads[i].created = false;

        if ((0 != status) || (STOPPED != internal->threads[i].state)) {
            char errbuf[128] = {0};
            ov_log_error("Could not stop thread: %s",
                         ov_arch_strerror(status, errbuf, sizeof(errbuf)));
            all_joined = false;
        }
    }

    if (all_joined)
        atomic_store(&internal->pool_state, STOPPED);

    atomic_store(&internal->stop_in_progress, false);

    return all_joined;

error:

    return false;
}

/*---------------------------------------------------------------------------*/

static ov_thread_pool *thread_free(ov_thread_pool *self) {

    if (!self)
        goto error;

    internal_pool *internal = as_internal_pool(self);
    if (!internal)
        goto error;

    if ((STOPPED != atomic_load(&internal->pool_state)) &&
        (!self->stop(self))) {

        ov_log_error("Could not free thread pool - "
                     " still running");
        goto error;
    }

    if (STOPPED != atomic_load(&internal->pool_state)) {
        ov_log_error("Could not stop thread pool");
        goto error;
    }

    free(internal->threads);
    free(self);

    return 0;

error:

    return self;
}

/*---------------------------------------------------------------------------*/

static void *thread_run(void *arg) {

    OV_ASSERT(arg);

    ThreadInfo *thread = (ThreadInfo *)arg;

    if (!thread) {

        ov_log_error("Did not receive a proper thread object (0 "
                     "pointer)");
        goto error;
    }

    internal_pool *pool = as_internal_pool(thread->pool);

    if (!pool) {

        ov_log_error("Did not receive a proper pool object (0 "
                     "pointer)");
        goto error;
    }

    ov_ringbuffer *in = pool->incoming.queue;

    if (!in) {

        ov_log_error("No incoming queue");
        goto error;
    }

    bool (*process)(void *, void *) = pool->process_func;

    if (!process) {

        ov_log_error("No processing function set(0 pointer)");
        goto error;
    }

    ov_thread_lock *in_lock = pool->incoming.lock;

    thread->state = RUNNING;

    if (!try_lock_until_stop(in_lock, &pool->pool_state,
                             &pool->statistics.lock_blocked.incoming)) {

        goto finish;
    }

    /* in_lock:locked */

    /*-----------------------------------------------------------------------
     * MAIN LOOP
     *-----------------------------------------------------------------------*/

    while ((RUNNING == atomic_load(&pool->pool_state)) ||
           (STARTING == atomic_load(&pool->pool_state))) {

        /* in_lock:locked */
        /* element == 0 */

        /* If in_lock is there, its locked */
        void *element = in->pop(in);

        while (in_lock && (!element)) {

            /* in_lock:locked */
            /* element == 0 */

            ov_thread_lock_wait(in_lock);

            int cur_state = atomic_load(&pool->pool_state);
            if ((RUNNING != cur_state) && (STARTING != cur_state)) {

                ov_thread_lock_unlock(in_lock);

                /* in_lock:released */
                /* element == 0 */

                goto finish;
            }

            element = in->pop(in);
        }

        /* in_lock:locked */

        if (!element) {
            /* Without in_lock, avoid 100% CPU busy-spin on empty queue */
            if (!in_lock) {
                struct timespec ts = {.tv_sec = 0, .tv_nsec = 1000000};
                nanosleep(&ts, NULL);
            }
            continue;
        }

        /* in_lock:locked */
        /* element != 0 */

        if (in_lock)
            ov_thread_lock_unlock(in_lock);

        /* in_lock:released */
        /* element != 0 */

        INC_COUNTER(pool->statistics.elements.received);

        if (process(pool->config.userdata, element)) {

            INC_COUNTER(pool->statistics.elements.processed);
        }

        /* in_lock:released */
        /* element == 0 */

        if (!try_lock_until_stop(in_lock, &pool->pool_state,
                                 &pool->statistics.lock_blocked.incoming)) {

            goto finish;
        }

        /* in_lock:locked */
        /* element == 0 */
    };

    /* in_lock:locked */

    if (in_lock) {

        ov_thread_lock_unlock(in_lock);
    }

finish:
error:

    /* in_lock:released */
    thread->state = STOPPED;

    return 0;
}

/*---------------------------------------------------------------------------*/

static int try_lock_until_stop(ov_thread_lock *restrict lock,
                               _Atomic int *state,
                               uint64_t *restrict blocked_counter) {

    if (lock) {

        /* Lock down on the lock and wait for notification without spinning
         * at 100% CPU or flooding logs on contention. */
        struct timespec backoff = {.tv_sec = 0, .tv_nsec = 500000};
        while (!ov_thread_lock_try_lock(lock)) {

            // the counter, the pointer to it was incremented here
            if (blocked_counter)
                INC_COUNTER(*blocked_counter);

            int cur_state = atomic_load(state);
            if ((RUNNING != cur_state) && (STARTING != cur_state)) {
                return false;
            }

            nanosleep(&backoff, NULL);
        }
    }

    return true;
}

/*---------------------------------------------------------------------------*/
