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

     \file               ov_thread_pool.h
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-01-18

     @ingroup        ov_net

     A pool of worker threads which keep taking elements out of one
     incoming queue (ov_thread_queue) and hand each to process_func.

     Both process_func and incoming.lock are required: ov_thread_pool_create()
     fails without either (ov_ringbuffer is not thread-safe, also with a
     single worker). There is no second (outgoing) queue, no default
     processing and no notification of the creator (no signal is sent).

     A producer pushes elements into incoming.queue with incoming.lock held
     and notifies the lock afterwards (the workers wait on it while the queue
     is empty). process_func is called on a worker thread, without the lock
     held, with config.userdata and the element. The elements are not
     managed in any way: process_func owns each element it is given and
     frees it if necessary; its result counts the element as processed
     (true) or not (false). Elements left in the queue at stop are not
     touched.

     Some basic statistical counters are maintained (see
     ov_thread_pool_statistics).

 */
/*---------------------------------------------------------------------------*/

#ifndef ov_thread_pool_h
#define ov_thread_pool_h

/*---------------------------------------------------------------------------*/

#include <ov_base/ov_ringbuffer.h>
#include <ov_base/ov_thread_lock.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/******************************************************************************
 *
 *  TYPEDEFS
 *
 ******************************************************************************/

/**
 * Statistical counters for ov_thread_pool.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    /** Counters for blocked lock acquisitions. */
    struct {
        uint64_t incoming; /**< Number of times locking the incoming queue timed out or blocked. */
    } lock_blocked; /**< Counters for blocked lock acquisitions. */

    /** Counters for processed queue elements. */
    struct {
        uint64_t received;  /**< Total elements dequeued from the incoming queue. */
        uint64_t processed; /**< Total elements successfully processed by worker threads. */
        uint64_t lost;      /**< Total elements lost due to processing failure or drop. */
    } elements; /**< Counters for processed queue elements. */

} ov_thread_pool_statistics;

/*---------------------------------------------------------------------------*/

/**
 * Upper safety bound on worker threads per ov_thread_pool instance.
 */
#define OV_THREAD_POOL_MAX_THREADS 256

/**
 * Configuration parameters for creating an ov_thread_pool.
 */
typedef struct {

    /**
     * 0 denotes: Choose at will (OV_DEFAULT_NUM_THREADS). Values above
     * OV_THREAD_POOL_MAX_THREADS are clamped (logged as a notice).
     */
    size_t num_threads;
    void *userdata; /**< Opaque user pointer passed to the worker processing function. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_thread_pool_config;

/*---------------------------------------------------------------------------*/

typedef struct ov_thread_pool_struct ov_thread_pool;

/**
 * Thread pool object interface managing worker threads over an incoming queue.
 *
 * Allocated by the library only: members are appended in later versions,
 * sizeof is no contract.
 */
struct ov_thread_pool_struct {

    uint32_t magic_bytes; /**< Magic bytes identifying a valid ov_thread_pool instance. */

    bool (*start)(ov_thread_pool *self); /**< Start the worker threads. */
    bool (*stop)(ov_thread_pool *self);  /**< Stop and join all worker threads. */
    ov_thread_pool *(*free)(ov_thread_pool *self); /**< Stop and free the thread pool. */

    ov_thread_pool_statistics (*get_statistics)(ov_thread_pool *self); /**< Return a snapshot of pool statistics. */

    void *user_data; /**< Optional opaque user data associated with the pool. */
};

/*---------------------------------------------------------------------------*/

/**
 * Thread-safe ringbuffer queue paired with its synchronization lock.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    ov_thread_lock *lock; /**< Lock synchronizing access to queue. */
    ov_ringbuffer *queue; /**< Underlying ringbuffer holding queued elements. */

} ov_thread_queue;

/*---------------------------------------------------------------------------*/

/** Callback invoked by worker threads for each element popped from the incoming queue. */
typedef bool (*ov_thread_pool_function)(void *userdata, void *element);

/******************************************************************************
 *
 *  FUNCTIONS
 *
 ******************************************************************************/

/** Create a new ov_thread_pool reading from incoming_queue and processing via process_func. */
ov_thread_pool *ov_thread_pool_create(ov_thread_queue incoming_queue,
                                      ov_thread_pool_function process_func,
                                      ov_thread_pool_config config);

/*---------------------------------------------------------------------------*/


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_thread_pool_h */
