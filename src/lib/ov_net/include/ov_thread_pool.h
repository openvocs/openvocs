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

     Provides a thread object that keeps taking elements out of
     queue 1, process each element into some different element and
     putting it into queue 2.

     If locks are provided, they are used to lock down on the queues before
     using them.

     By default, this pool just shifts the elements from queue 1 to
     queue 2 performing no further processing.

     However, by providing a function `process_function` to
     ov_thread_pool_create(),
     arbitrary processing can take place.
     `process_function` is called for each received element.
     The elements are not managed in any ways, thus the process_function will
     have to free them if necessary.

     Either process_func and notify_func are optional.
     If either one is not supplied, default implementations are set up.
     If no process_func is supplied, the received element will be sent back.
     If no notify_func is supplied, NOTIFY_SIGNAL signal will be sent to the
     thread that
     created the pool.

     Some basic statistical counters are maintained (see
     ov_thread_pool_statistics).

 */
/*---------------------------------------------------------------------------*/

#ifndef ov_thread_pool_h
#define ov_thread_pool_h

/*---------------------------------------------------------------------------*/

#include <ov_base/ov_ringbuffer.h>
#include <ov_base/ov_thread_lock.h>

/******************************************************************************
 *                                 CONSTANTS
 ******************************************************************************/

/** Default signal number used to notify the creator thread when no custom notify callback is set. */
extern const int OV_THREADPOOL_NOTIFY_SIGNAL;

/******************************************************************************
 *
 *  TYPEDEFS
 *
 ******************************************************************************/

/**
 * Statistical counters for ov_thread_pool.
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
 * Configuration parameters for creating an ov_thread_pool.
 */
typedef struct {

    /**
     * 0 denotes: Choose at will. More than 10 are cut down to 10 (logged
     * as a notice).
     */
    size_t num_threads;
    void *userdata; /**< Opaque user pointer passed to the worker processing function. */

} ov_thread_pool_config;

/*---------------------------------------------------------------------------*/

typedef struct ov_thread_pool_struct ov_thread_pool;

/**
 * Thread pool object interface managing worker threads over an incoming queue.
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

#endif /* ov_thread_pool_h */
