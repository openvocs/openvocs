/***

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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

***/ /**

     \file               ov_thread_loop.h
     \author             Michael J. Beer, DLR/GSOC
     \date               2018-07-11

     @ingroup        ov_net

     Ties together an event loop with a thread pool.
     Provides for means to send information from the callbacks of the loop
     to the pool and back.

 **/
/*---------------------------------------------------------------------------*/

#ifndef ov_thread_loop_h
#define ov_thread_loop_h

#include "ov_event_loop.h"
#include "ov_thread_message.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/******************************************************************************
 *                                  TYPEDEFS
 ******************************************************************************/

/**
 * Target destination for messages sent through an ov_thread_loop.
 */
typedef enum {

    RESERVED_OV_RECEIVER_ENSURE_SIGNED_INT = INT_MIN, /**< Sentinel ensuring a signed underlying enum type. */
    OV_RECEIVER_EVENT_LOOP = 0,                       /**< Deliver message to the event loop thread. */
    OV_RECEIVER_THREAD                                /**< Deliver message to a worker thread in the pool. */

} ov_thread_receiver;

/*----------------------------------------------------------------------------*/

/** Opaque handle combining an event loop with a worker thread pool. */
typedef struct ov_thread_loop ov_thread_loop;

/**
 * Configuration.
 * Values that are zero will be replaced by default values.
 */
typedef struct {

    /**
     * If true, no queue will be used to send messages (from the threads) to
     * the event loop.
     * Using a queue incurs some performance penalty, (using the queue,
     * having to lock down on mutex in EL -> 2 additional context
     * switches).
     * On the other hand, if no queue is used, messages that are lost cause
     * mem leaks.
     * Thus if there is no chance that the EL might be too slow to process
     * all the messages from the threads, it might be useful to switch
     * using the queue off.
     * If in doubt, use the queue.
     */
    bool disable_to_loop_queue;

    uint64_t message_queue_capacity; /**< Maximum number of messages buffered per queue. */

    uint64_t lock_timeout_usecs; /**< Timeout in microseconds for acquiring queue locks. */

    size_t num_threads; /**< Number of worker threads in the thread pool
                             (0: the default, at most OV_THREAD_POOL_MAX_THREADS,
                             see ov_thread_pool_config). */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_thread_loop_config;

/*----------------------------------------------------------------------------*/

/**
 * The functions that are called whenever a message has been sent.
 *
 * BEWARE: All handlers need to free the messages themselves.
 */
typedef struct {

    /**
     * Executed in the threads.
     * Do the processing.
     * Avoid I/O here.
     */
    bool (*handle_message_in_thread)(ov_thread_loop *, ov_thread_message *);

    /** Executed in the loop thread - called by the loop.
     * Avoid processing.
     * Do I/O here.
     */
    bool (*handle_message_in_loop)(ov_thread_loop *, ov_thread_message *);

    /** For later versions, MUST be NULL. */
    void (*reserved[4])(void);
} ov_thread_loop_callbacks;

/******************************************************************************
 *
 *  FUNCTIONS
 *
 ******************************************************************************/

/**
 * Create a new thread_pool_process.
 * In here, only a minimalistic config is done.
 * The actual configuration is done via a call to ov_thread_loop_reconfigure.
 *
 * @param event_loop the event loop to use
 * @param callbacks message handler callbacks for the loop and worker threads
 * @param thread_pool_process_data additional data that can be retrieved
 * in the handlers via ov_thread_loop_get_data()
 */
ov_thread_loop *ov_thread_loop_create(ov_event_loop *event_loop,
                                      ov_thread_loop_callbacks callbacks,
                                      void *thread_pool_process_data);

/*----------------------------------------------------------------------------*/

/**
 * Stop thread pool, free resources.
 *
 * @return NULL, or self if the threads could not be stopped (e.g. called
 * from one of them): then nothing was freed, the threads still run.
 */
ov_thread_loop *ov_thread_loop_free(ov_thread_loop *self);

/**
 * Get the thread_pool_process specific data that was supplied to
 * ov_thread_loop_create()
 *
 * BEWARE: The data is NOT synced!
 */
void *ov_thread_loop_get_data(ov_thread_loop *self);

/*----------------------------------------------------------------------------*/

/** Apply queue, timeout, and thread-count settings to a stopped ov_thread_loop.
 *
 * To be called by the thread which runs the event loop of the thread loop
 * (or while that loop does not run), never by one of the threads of its
 * pool: it stops and replaces the pool, frees the queues the handler of
 * messages to the loop works on, and unsets and sets that handler with the
 * event loop.
 *
 * No other thread may send messages to the thread loop
 * (ov_thread_loop_send_message, to the loop or to the pool) while it is
 * reconfigured: the queues they would be put into are freed and replaced.
 * Stop the senders first (e.g. the threads of the pool are stopped by the
 * reconfigure itself; other threads of the application must be held off by
 * the caller).
 *
 * @return false if it failed. If it failed after the old pool was stopped,
 * the thread loop is left without a pool (or with the new one, if that
 * could not be stopped), but messages to the loop are handled still (as
 * far as their queue and lock are there). If the handler of them cannot be
 * registered with the event loop again either, the thread loop is
 * degraded: messages to the loop are queued, but not handled (logged
 * once). Either way, a reconfigure which succeeds makes it usable again.
 */
bool ov_thread_loop_reconfigure(ov_thread_loop *self,
                                ov_thread_loop_config config);

/*----------------------------------------------------------------------------*/

/**
 * Send messages along.
 * @param self the threaded thread_pool_process.
 * @param message message to be sent.
 * @param receiver denotes the receiver of the message.
 * @return true on success (the message belongs to the thread loop now),
 * false else (e.g. queue full: the message stays with the caller, who
 * must free it or send it again)
 */
bool ov_thread_loop_send_message(ov_thread_loop *self,
                                 ov_thread_message *message,
                                 ov_thread_receiver receiver);

/*----------------------------------------------------------------------------*/

/** Start all worker threads of the ov_thread_loop. */
bool ov_thread_loop_start_threads(ov_thread_loop *self);

/**
 * Stops all threads of the thread pool.
 * Must be done before e.g. resetting the thread_pool_process_data if the
 * threads access it.
 */
bool ov_thread_loop_stop_threads(ov_thread_loop *self);

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/
/**
 * Serialize ov_threads_pool_process_config as JSON.
 * Configuration will be overwritten.
 * @param config Thread loop configuration to serialize.
 * @param target Target JSON object. If null, a new JSON object will be created.
 */
ov_value *ov_thread_loop_config_to_value(const ov_thread_loop_config config,
                                             ov_value *target);

/*----------------------------------------------------------------------------*/

/**
 * Deserialize ov_thread_loop_config from JSON
 */
ov_thread_loop_config
ov_thread_loop_config_from_value(const ov_value *restrict json);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_thread_loop_h */
