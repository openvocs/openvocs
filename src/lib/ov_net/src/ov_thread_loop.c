/***

  Copyright   2018,2020       German Aerospace Center DLR e.V.,
  German Space Operations Center (GSOC)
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

This file is part of the openvocs project. http://openvocs.org

 ***/
/**
 *
 *   \file               ov_thread_loop.c
 *   \author             Michael J. Beer, DLR/GSOC
 *   \date               2020-03-20
 *
 */
/*---------------------------------------------------------------------------*/

#include "../include/ov_thread_loop.h"
#include "../include/ov_thread_pool.h"
#include <math.h>
#include <ov_base/ov_utils.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_arch_socket.h>

/*---------------------------------------------------------------------------*/

static const uint32_t MAGIC_BYTES = 0x61705450;

/******************************************************************************
 *                           DEFAULT CONFIG VALUES
 ******************************************************************************/

static const uint64_t LOCK_TIMEOUT_USECS_DEFAULT = 100 * 1000;
static const uint64_t MESSAGE_QUEUE_CAPACITY_DEFAULT = 100;
static const size_t NUM_THREADS_DEFAULT = 4;

/******************************************************************************
 *                                CONFIG KEYS
 ******************************************************************************/

#define CONFIG_KEY_LOCK_TIMEOUT_USECS "lock_timeout_usecs"
#define CONFIG_KEY_MESSAGE_QUEUE_CAPACITY "message_queue_capacity"
#define CONFIG_KEY_NUM_THREADS "num_threads"
#define CONFIG_KEY_DISABLE_TO_LOOP_QUEUE "disable_to_loop_queue"

/******************************************************************************
 *                             INTERNAL TYPEDEFS
 ******************************************************************************/

struct ov_thread_loop {

    uint32_t magic_bytes;

    ov_event_loop *event_loop;

    struct {
        ov_ringbuffer *queue;
        ov_thread_lock lock;
        bool lock_init;
    } to_threads;

    ov_thread_pool *pool;

    ov_thread_loop_callbacks callbacks;

    struct to_loop {
        int trigger;
        int catch;
        ov_thread_lock lock;
        bool lock_init;

        /*
         * If this pointer is null, the message pointers will
         * be forwarded over the trigger socket only.
         * Otherwise, they will be enqueued in this queue as well.
         * @see ov_thread_loop_config
         * Synchronization is done using lock.
         */
        ov_ringbuffer *queue;

        /* Messages within queue, guarded by lock. The ringbuffer drops
         * its oldest element when it is full, without a word. */
        size_t queued;
    } to_loop;

    void *data;
};

/******************************************************************************
 *                             INTERNAL FUNCTIONS
 ******************************************************************************/

static ov_thread_loop *as_thread_pool_process(void *vptr) {

    if (0 == vptr)
        return 0;

    ov_thread_loop *tpp = vptr;

    if (MAGIC_BYTES != tpp->magic_bytes) {

        return 0;
    }

    return tpp;
}

/******************************************************************************
 *                                   create
 ******************************************************************************/

/* Remove all triggers from the socket */
static void drain_triggers(ov_thread_loop *self) {

    uint8_t buffer[64 * sizeof(void *)];
    ssize_t bytes = -1;

    do {
        bytes = recv(self->to_loop.catch, buffer, sizeof(buffer), MSG_DONTWAIT);
    } while ((bytes > 0) || ((bytes < 0) && (EINTR == errno)));
}

/*----------------------------------------------------------------------------*/

/* When disable_to_loop_queue is active (to_loop.queue == NULL), in-flight
 * ov_thread_message pointers live directly inside the SOCK_DGRAM socketpair.
 * Drain and free them on shutdown/reconfigure so none leak. */
static void drain_direct_messages(ov_thread_loop *self) {

    if (!self || (self->to_loop.catch < 0))
        return;

    ov_thread_message *msg = NULL;
    ssize_t bytes = -1;

    while (true) {
        bytes = recv(self->to_loop.catch, &msg, sizeof(ov_thread_message *),
                     MSG_DONTWAIT);
        if ((bytes < 0) && (EINTR == errno))
            continue;
        if (bytes != (ssize_t)sizeof(ov_thread_message *))
            break;
        if (msg)
            ov_thread_message_free(msg);
        msg = NULL;
    }
}

/*----------------------------------------------------------------------------*/

static bool msg_to_loop_handler(int fd, uint8_t events, void *userdata) {

    /*
     * This method is actually called by the event loop -
     * hence executed in the event loop thread.
     */
    UNUSED(fd);
    UNUSED(events);

    ov_thread_message *message = 0;

    ov_thread_loop *tpp = as_thread_pool_process(userdata);

    if ((0 == tpp) || !tpp->to_loop.lock_init)
        goto finish;

    ov_ringbuffer *queue = tpp->to_loop.queue;
    ov_thread_lock *lock = &tpp->to_loop.lock;

    if (0 == queue) {

        /* Queue has been disabled, use message pointer from
         * socket directly */

        ssize_t got = 0;
        do {
            got = read(tpp->to_loop.catch, &message,
                       sizeof(ov_thread_message *));
        } while ((-1 == got) && (EINTR == errno));

        if ((ssize_t)sizeof(ov_thread_message *) != got) {

            if ((-1 == got) && ((EAGAIN == errno) || (EWOULDBLOCK == errno)))
                goto finish;

            /* Since the socket buffer has not been emptied,
             * we will be called again */
            ov_log_error("Could not read from catch socket");
            message = 0;
        }

        goto handle_message;
    }

    /* The trigger stays in the socket until the queue is empty: this handler
     * is called again for the next message. */

    if (!ov_thread_lock_lock(lock)) {
        ov_log_error("Could not lock down on trigger socket");
        goto finish;
    }

    message = queue->pop(queue);

    if ((0 != message) && (tpp->to_loop.queued > 0))
        tpp->to_loop.queued--;

    if (0 == tpp->to_loop.queued)
        drain_triggers(tpp);

    if (!ov_thread_lock_unlock(lock)) {
        ov_log_error("Could not unlock trigger socket");
        OV_ASSERT(0 && "MUST NEVER EVER HAPPEN - DEADLOCK!!!");
    }

handle_message:

    OV_ASSERT(tpp->callbacks.handle_message_in_loop);

    if (0 != message) {
        tpp->callbacks.handle_message_in_loop(tpp, message);
    }

finish:

    /* The trigger socket stays registered whatever happened here (false is
     * the answer of a callback which is done with its socket, EOF). */
    return true;
}

/*----------------------------------------------------------------------------*/

static bool setup_msg_to_loop_signalling(ov_thread_loop *self) {

    int sp[2] = {-1, -1};

    if (0 == self) {

        ov_log_error("No thread pool process given");
        goto error;
    }

    if (0 == self->event_loop) {

        ov_log_error("No loop attached to thread pool process");
        goto error;
    }

    /* Create LOCAL datagram socket pair so each message pointer write is
     * preserved as an atomic message boundary (no stream desynchronization). */

    if (0 > ov_arch_socketpair_cloexec(AF_UNIX, SOCK_DGRAM, 0, sp)) {

        char errbuf[128] = {0};
        ov_log_error("Could not create socket pair: %s",
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));

        goto error;
    }

    if (!ov_socket_ensure_nonblocking(sp[1])) {
        ov_log_error("Could not set catch socket non-blocking");
        goto error;
    }

    /* and register with server
     * BEWARE: MUST be level-triggered as the handler will process
     * one message AT MOST
     */
    bool register_successful = self->event_loop->callback.set(
        self->event_loop, sp[1], OV_EVENT_IO_IN, self, msg_to_loop_handler);

    if (!register_successful) {

        ov_log_error("Could not register signal handler");
        goto error;
    }

    self->to_loop.trigger = sp[0];
    self->to_loop.catch = sp[1];

    return true;

error:

    if (sp[0] > -1)
        close(sp[0]);
    if (sp[1] > -1)
        close(sp[1]);

    return false;
}

/*----------------------------------------------------------------------------*/

ov_thread_loop *ov_thread_loop_create(ov_event_loop *event_loop,
                                      ov_thread_loop_callbacks callbacks,
                                      void *thread_pool_process_data) {

    ov_thread_loop *self = 0;

    if (0 == event_loop) {

        ov_log_error("Require event loop");
        goto error;
    }

    if ((0 == callbacks.handle_message_in_thread) ||
        (0 == callbacks.handle_message_in_loop)) {

        ov_log_error("No callbacks set");
        goto error;
    }

    self = calloc(1, sizeof(ov_thread_loop));

    OV_ASSERT(0 != self);

    if (0 == self) {

        ov_log_error("FUBAR: Could not allocate memory");
        goto error;
    }

    self->magic_bytes = MAGIC_BYTES;

    self->data = thread_pool_process_data;

    self->event_loop = event_loop;

    self->callbacks = callbacks;

    /* Set the trigger sockets invalid */
    self->to_loop.trigger = -1;
    self->to_loop.catch = -1;

    if (!setup_msg_to_loop_signalling(self)) {

        ov_log_error("Could not set up message signalling mechanism "
                     "to loop");

        goto error;
    }

    if (!ov_thread_loop_reconfigure(self, (ov_thread_loop_config){0})) {
        ov_log_error("Could not apply initial thread loop configuration");
        ov_thread_loop_free(self);
        return 0;
    }

    return self;

error:

    if (0 != self) {
        free(self);
        self = 0;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_thread_loop *ov_thread_loop_free(ov_thread_loop *self) {

    if (0 == self)
        goto error;

    if (0 != self->pool) {

        self->pool = self->pool->free(self->pool);
    }

    /* A pool which could not be stopped (a join failed, e.g. called from
     * one of its threads) still runs, and its threads use queue and lock:
     * nothing is freed, the thread loop is returned (leaked rather than
     * used after free). */

    if (0 != self->pool) {

        ov_log_error("thread pool could not be stopped - thread loop not "
                     "freed");
        return self;
    }

    /* The handler of the event loop uses queue and lock: it is
     * unregistered BEFORE they are destroyed. unset returns when the
     * handler is neither running nor called again. */

    if (-1 < self->to_loop.catch) {

        /* Unregister before closing: otherwise the event loop keeps
         * polling the closed fd number (spinning on POLLNVAL) and calls
         * msg_to_loop_handler with this freed object once the number is
         * reused for another fd. */
        if (self->event_loop && self->event_loop->callback.unset) {
            self->event_loop->callback.unset(self->event_loop,
                                             self->to_loop.catch, NULL);
        }

        if (0 == self->to_loop.queue)
            drain_direct_messages(self);

        close(self->to_loop.catch);
        self->to_loop.catch = -1;
    }

    self->to_threads.queue = ov_ringbuffer_free(self->to_threads.queue);
    self->to_loop.queue = ov_ringbuffer_free(self->to_loop.queue);

    if (self->to_threads.lock_init) {
        ov_thread_lock_clear(&self->to_threads.lock);
        self->to_threads.lock_init = false;
    }
    if (self->to_loop.lock_init) {
        ov_thread_lock_clear(&self->to_loop.lock);
        self->to_loop.lock_init = false;
    }

    if (-1 < self->to_loop.trigger) {
        close(self->to_loop.trigger);
        self->to_loop.trigger = -1;
    }

    free(self);

    self = 0;

    return 0;

error:

    return self;
}

/*----------------------------------------------------------------------------*/

void *ov_thread_loop_get_data(ov_thread_loop *self) {

    if (0 == self) {
        ov_log_error("got 0 pointer");
        goto error;
    }

    return self->data;

error:

    return 0;
}

/******************************************************************************
 *                                reconfigure
 ******************************************************************************/

static void free_message(void *additional_arg, void *element_to_free) {

    UNUSED(additional_arg);

    if (0 == element_to_free)
        goto error;

    ov_thread_message *msg = element_to_free;
    msg = msg->free(msg);

error:

    return;
}

/*----------------------------------------------------------------------------*/

static bool handle_in_thread(void *tpp_void, void *element) {

    ov_thread_message *message = ov_thread_message_cast(element);

    if (0 == message) {
        ov_log_error("No message given");
        goto error;
    }

    ov_thread_loop *tpp = as_thread_pool_process(tpp_void);

    if (0 == tpp) {
        ov_log_error("No thread pool process given");
        goto error;
    }

    OV_ASSERT(0 != tpp->callbacks.handle_message_in_thread);

    return tpp->callbacks.handle_message_in_thread(tpp, message);

error:

    if (message) {
        message = message->free(message);
    }

    return 0;
}

/*---------------------------------------------------------------------------*/

/* The lock init of reconfigure, replaced by the test to make it fail */
static bool (*thread_loop_lock_init)(ov_thread_lock *lock,
                                     uint64_t timeout_usecs) =
    ov_thread_lock_init;

/*---------------------------------------------------------------------------*/

bool ov_thread_loop_reconfigure(ov_thread_loop *tpp,
                                ov_thread_loop_config config) {

    if (0 == tpp) {

        ov_log_error("Got 0 pointer");
        return false;
    }

    if (0 == config.message_queue_capacity) {
        config.message_queue_capacity = MESSAGE_QUEUE_CAPACITY_DEFAULT;
    }

    if (0 == config.lock_timeout_usecs) {
        config.lock_timeout_usecs = LOCK_TIMEOUT_USECS_DEFAULT;
    }

    if (0 == config.num_threads) {
        config.num_threads = NUM_THREADS_DEFAULT;
    }

    const uint64_t timeout_usecs = config.lock_timeout_usecs;
    const uint64_t max_queue_length = config.message_queue_capacity;
    const size_t num_threads = config.num_threads;

    bool catch_unregistered = false;

    /* The new queues first: if they cannot be created (a capacity too
     * large), all is as it was. Created after the old ones were freed, the
     * loop was left without pool and without its handler for messages. */

    ov_ringbuffer *to_threads =
        ov_ringbuffer_create(max_queue_length, free_message, 0);
    ov_ringbuffer *to_loop = 0;

    if (!to_threads)
        goto error;

    if (!config.disable_to_loop_queue) {

        to_loop = ov_ringbuffer_create(max_queue_length, free_message, 0);
        if (!to_loop)
            goto error;
    }

    /* If threads are there, free them */

    if (0 != tpp->pool) {

        tpp->pool = tpp->pool->free(tpp->pool);
    }

    if (0 != tpp->pool) {
        ov_log_error("Thread pool could not be stopped - refusing to "
                     "reconfigure");
        goto error;
    }

    /* Unregister the event-loop catch handler before tearing down or
     * recreating to_loop.queue and to_loop.lock so msg_to_loop_handler cannot
     * race with reconfiguration. */
    if (-1 < tpp->to_loop.catch && tpp->event_loop &&
        tpp->event_loop->callback.unset) {
        tpp->event_loop->callback.unset(tpp->event_loop, tpp->to_loop.catch,
                                        NULL);
        catch_unregistered = true;
    }

    if (0 != tpp->to_threads.queue) {

        tpp->to_threads.queue =
            tpp->to_threads.queue->free(tpp->to_threads.queue);
    }

    if (0 != tpp->to_loop.queue) {

        tpp->to_loop.queue = tpp->to_loop.queue->free(tpp->to_loop.queue);

        // triggers of messages just freed
        drain_triggers(tpp);
    } else {
        drain_direct_messages(tpp);
    }

    OV_ASSERT(0 == tpp->pool);
    OV_ASSERT(0 == tpp->to_threads.queue);
    OV_ASSERT(0 == tpp->to_loop.queue);

    /* 1st: the new queues */

    tpp->to_threads.queue = to_threads;
    tpp->to_loop.queue = to_loop;
    to_threads = 0;
    to_loop = 0;

    tpp->to_loop.queued = 0;

    if (tpp->to_threads.lock_init) {
        ov_thread_lock_clear(&tpp->to_threads.lock);
        tpp->to_threads.lock_init = false;
    }
    if (tpp->to_loop.lock_init) {
        ov_thread_lock_clear(&tpp->to_loop.lock);
        tpp->to_loop.lock_init = false;
    }

    /* The lock of the messages to the loop first: with it the handler of
     * them is registered again by restore, whatever fails behind it. */

    if (!thread_loop_lock_init(&tpp->to_loop.lock, timeout_usecs))
        goto restore;
    tpp->to_loop.lock_init = true;

    if (!thread_loop_lock_init(&tpp->to_threads.lock, timeout_usecs))
        goto restore;
    tpp->to_threads.lock_init = true;

    /* 2nd: Recreate thread pool */

    tpp->pool = ov_thread_pool_create(
        (ov_thread_queue){
            .queue = tpp->to_threads.queue,
            .lock = &tpp->to_threads.lock,
        },
        handle_in_thread,
        (ov_thread_pool_config){.num_threads = num_threads, .userdata = tpp});
    if (!tpp->pool)
        goto restore;

    tpp->pool->user_data = tpp;

    /* Without the handler the pool goes as well, and the handler is tried
     * once more by restore: left without it, nothing handled the
     * messages to the loop any more. A pool which cannot be stopped (as
     * above) is kept: its threads use the queue and the lock. */
    if (catch_unregistered &&
        !tpp->event_loop->callback.set(tpp->event_loop, tpp->to_loop.catch,
                                       OV_EVENT_IO_IN, tpp,
                                       msg_to_loop_handler)) {

        tpp->pool = tpp->pool->free(tpp->pool);

        if (0 != tpp->pool)
            ov_log_error("Thread pool could not be stopped - kept");

        goto restore;
    }

    return true;

restore:

    /* Out of memory or locks after the old state was torn down: the old
     * pool is gone, but messages to the loop are handled again, as far as
     * the queues and locks are there (see msg_to_loop_handler). The
     * registration of the handler is tried once more: it MAY have failed
     * for want of memory only. If it fails again, the thread loop is
     * degraded: nothing handles the messages to the loop until a
     * reconfigure succeeds (one log, false as for any failure). */

    if (catch_unregistered &&
        (!tpp->to_loop.lock_init ||
         !tpp->event_loop->callback.set(tpp->event_loop, tpp->to_loop.catch,
                                        OV_EVENT_IO_IN, tpp,
                                        msg_to_loop_handler))) {

        ov_log_error("reconfigure failed, thread loop degraded: messages "
                     "to the loop are not handled until a reconfigure "
                     "succeeds");

    } else {

        ov_log_error("reconfigure failed, thread loop %s",
                     tpp->pool ? "with its pool still running"
                               : "without thread pool");
    }

error:

    if (to_threads)
        to_threads = to_threads->free(to_threads);

    if (to_loop)
        to_loop = to_loop->free(to_loop);

    return false;
}

/******************************************************************************
 *                    ov_thread_loop_send_message
 ******************************************************************************/

static bool put_into_queue(ov_ringbuffer *restrict queue,
                           ov_thread_lock *restrict lock, void *element) {

    bool retval = false;

    if (!queue || !element)
        return false;

    if ((0 != lock) && (!ov_thread_lock_lock(lock))) {

        ov_log_error("Could not lock down on queue");
        lock = 0;
        goto finish;
    }

    if (ov_ringbuffer_is_full(queue)) {

        ov_log_error("Queue to threads is full");
        goto finish;
    }

    retval = queue->insert(queue, element);

    if (!retval) {

        ov_log_error("Could not insert into queue");
        goto finish;
    }

    element = 0;

    OV_ASSERT(retval);

    if ((0 != lock) && (!ov_thread_lock_notify(lock))) {

        ov_log_error("Could not notify");
    }

finish:

    if ((0 != lock) && (!ov_thread_lock_unlock(lock))) {

        OV_ASSERT(0 && "Could not unlock queue - we will end in a dead LOCK");
    }

    return retval;
}

/*----------------------------------------------------------------------------*/

/* Never blocks: the loop, which empties the socket, may be waiting for the
 * calling thread to end. */
static bool write_trigger(ov_thread_loop *self, const ov_thread_message *msg) {

    ssize_t bytes = -1;

    if (0 > self->to_loop.trigger)
        return false;

    do {
        bytes = send(self->to_loop.trigger, &msg, sizeof(ov_thread_message *),
                     MSG_DONTWAIT | MSG_NOSIGNAL);
    } while ((bytes < 0) && (EINTR == errno));

    if ((ssize_t)sizeof(ov_thread_message *) == bytes)
        return true;

    char errbuf[128] = {0};
    ov_log_error("Could not write to trigger socket: %s",
                 ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
    return false;
}

/*----------------------------------------------------------------------------*/

static bool send_message_pointer_to_loop(ov_thread_loop *restrict tpp,
                                         ov_thread_message *msg) {

    bool sent = false;

    if ((0 == tpp) || !tpp->to_loop.lock_init) {
        ov_log_error("No thread pool process given (0 pointer or uninitialized lock)");
        goto error;
    }

    if (!ov_thread_lock_lock(&tpp->to_loop.lock)) {
        ov_log_error("Could not lock down on trigger socket");
        goto error;
    }

    ov_ringbuffer *queue = tpp->to_loop.queue;

    if (0 == queue) {

        /* Queue disabled: the pointer travels through the socket only. */
        sent = write_trigger(tpp, msg);

    } else if (tpp->to_loop.queued >= queue->capacity(queue)) {

        /* A full ringbuffer drops (frees) its oldest message to take the
         * new one and reports success: messages vanished while every send
         * succeeded. The sender is told now and keeps its message. */
        ov_log_error("Queue to loop is full");

    } else if ((0 < tpp->to_loop.queued) || write_trigger(tpp, msg)) {

        /* One trigger is enough for all messages queued, see
         * msg_to_loop_handler. There was one for each message: the socket was
         * full after some hundreds, the thread blocked - forever, if the loop
         * was about to join it. */

        sent = queue->insert(queue, msg);
        if (sent)
            tpp->to_loop.queued++;
    }

    if (!ov_thread_lock_unlock(&tpp->to_loop.lock)) {
        ov_log_error("Could not unlock to_loop socket");
        OV_ASSERT(0 && "MUST NEVER EVER HAPPEN - DEADLOCK!!!");
    }

    return sent;

error:
    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_thread_loop_send_message(ov_thread_loop *self,
                                 ov_thread_message *message,
                                 ov_thread_receiver receiver) {

    bool retval = false;

    if (0 == self)
        goto error;
    if (0 == message)
        goto error;

    OV_ASSERT(message);
    OV_ASSERT(self);

    switch (receiver) {

    case OV_RECEIVER_EVENT_LOOP:

        retval = send_message_pointer_to_loop(self, message);
        break;

    case OV_RECEIVER_THREAD:

        if (!self->to_threads.lock_init)
            goto error;

        retval = put_into_queue(self->to_threads.queue, &self->to_threads.lock,
                                message);

        break;

    default:

        OV_ASSERT(0 && "SHOULD NEVER EVER HAPPEN!");
    };

    return retval;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/******************************************************************************
 *                             Start/Stop threads
 ******************************************************************************/

bool ov_thread_loop_start_threads(ov_thread_loop *self) {

    if (0 == self || 0 == self->pool) {

        ov_log_error("No thread pool process given(0 pointer)");
        goto error;
    }

    return self->pool->start(self->pool);

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_thread_loop_stop_threads(ov_thread_loop *self) {

    if (0 == self || 0 == self->pool) {

        ov_log_error("Not thread_pool_process given (0 pointer)");
        goto error;
    }

    return self->pool->stop(self->pool);

error:

    return false;
}

/******************************************************************************
 *                                    JSON
 ******************************************************************************/

ov_value *ov_thread_loop_config_to_value(const ov_thread_loop_config config,
                                             ov_value *target) {

    ov_value *val_to_add = 0;

    ov_value *json = target;
    if (0 == json) {
        json = ov_value_object();
    }

    int64_t lock_timeout_usecs = (int64_t)LOCK_TIMEOUT_USECS_DEFAULT;
    int64_t message_queue_capacity = (int64_t)MESSAGE_QUEUE_CAPACITY_DEFAULT;

    int64_t num_threads = (int64_t)NUM_THREADS_DEFAULT;

    if ((0 < config.lock_timeout_usecs) &&
        (INT64_MAX >= config.lock_timeout_usecs)) {

        lock_timeout_usecs = (int64_t)config.lock_timeout_usecs;
    }

    if ((0 < config.message_queue_capacity) &&
        (INT64_MAX >= config.message_queue_capacity)) {

        message_queue_capacity = (int64_t)config.message_queue_capacity;
    }

    if ((0 < config.num_threads) && ((uint64_t)INT64_MAX >= config.num_threads)) {

        num_threads = (int64_t)config.num_threads;
    }

    ov_value_object_del(json, CONFIG_KEY_LOCK_TIMEOUT_USECS);

    val_to_add = ov_value_number((double)lock_timeout_usecs);

    if ((0 == val_to_add) ||
        !ov_value_object_set(json, CONFIG_KEY_LOCK_TIMEOUT_USECS, val_to_add)) {

        ov_log_error("Could not add %s to JSON", CONFIG_KEY_LOCK_TIMEOUT_USECS);
        goto error;
    }

    val_to_add = 0;

    ov_value_object_del(json, CONFIG_KEY_MESSAGE_QUEUE_CAPACITY);

    val_to_add = ov_value_number((double)message_queue_capacity);

    if ((0 == val_to_add) ||
        !ov_value_object_set(json, CONFIG_KEY_MESSAGE_QUEUE_CAPACITY,
                            val_to_add)) {
        ov_log_error("Could not add %s to JSON",
                     CONFIG_KEY_MESSAGE_QUEUE_CAPACITY);
        goto error;
    }

    val_to_add = 0;

    ov_value_object_del(json, CONFIG_KEY_NUM_THREADS);

    val_to_add = ov_value_number((double)num_threads);

    if ((0 == val_to_add) ||
        !ov_value_object_set(json, CONFIG_KEY_NUM_THREADS, val_to_add)) {

        ov_log_error("Could not add %s to JSON", CONFIG_KEY_NUM_THREADS);

        goto error;
    }

    val_to_add = 0;

    ov_value_object_del(json, CONFIG_KEY_DISABLE_TO_LOOP_QUEUE);

    if (config.disable_to_loop_queue) {
        val_to_add = ov_value_true();
    }

    if ((config.disable_to_loop_queue) && (0 == val_to_add)) {

        ov_log_error("Could not create JSON 'true'");
        goto error;
    }

    if ((0 != val_to_add) &&
        (!ov_value_object_set(json, CONFIG_KEY_DISABLE_TO_LOOP_QUEUE,
                             val_to_add))) {

        ov_log_error("Could not add %s to JSON",
                     CONFIG_KEY_DISABLE_TO_LOOP_QUEUE);
        goto error;
    }

    val_to_add = 0;

    return json;

error:

    if ((0 == target) && (0 != json)) {
        json = ov_value_free(json);
    }

    if (0 != val_to_add) {
        val_to_add = ov_value_free(val_to_add);
    }

    OV_ASSERT(0 == val_to_add);

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_thread_loop_config
ov_thread_loop_config_from_value(ov_value const *json) {

    ov_value const *val = 0;
    ov_thread_loop_config config = {0};

    if (!ov_ptr_valid(json, "No JSON given")) {
        goto finish;
    }

    bool disable_to_loop_queue = false;
    int64_t message_queue_capacity = 0;
    int64_t lock_timeout_usecs = 0;
    int64_t num_threads = 0;

    val = ov_value_pointer_get(json, "/" CONFIG_KEY_MESSAGE_QUEUE_CAPACITY);

    double dval = ov_value_get_number(val);
    if (!isfinite(dval) || (dval <= 0.0) || (dval >= (double)INT64_MAX)) {
        message_queue_capacity = 0;
    } else {
        message_queue_capacity = (int64_t)dval;
    }

    if (0 >= message_queue_capacity) {

        ov_log_warning("No or invalid message queue capacity "
                       "given: "
                       "%" PRIi64,
                       message_queue_capacity);

        message_queue_capacity = MESSAGE_QUEUE_CAPACITY_DEFAULT;
    }

    val = ov_value_pointer_get(json, "/" CONFIG_KEY_LOCK_TIMEOUT_USECS);
    dval = ov_value_get_number(val);
    if (!isfinite(dval) || (dval <= 0.0) || (dval >= (double)INT64_MAX)) {
        lock_timeout_usecs = 0;
    } else {
        lock_timeout_usecs = (int64_t)dval;
    }

    if (0 >= lock_timeout_usecs) {

        ov_log_warning("No or invalid lock timeout given: "
                       "%" PRIi64,
                       lock_timeout_usecs);

        lock_timeout_usecs = LOCK_TIMEOUT_USECS_DEFAULT;
    }

    val = ov_value_pointer_get(json, "/" CONFIG_KEY_NUM_THREADS);
    dval = ov_value_get_number(val);
    if (!isfinite(dval) || (dval <= 0.0) || (dval >= (double)INT64_MAX)) {
        num_threads = 0;
    } else {
        num_threads = (int64_t)dval;
    }

    if ((0 >= num_threads) || (SIZE_MAX < (uint64_t)num_threads)) {

        ov_log_warning("No or invalid number of threads: "
                       "%" PRIi64,
                       num_threads);

        num_threads = NUM_THREADS_DEFAULT;
    }

    val = ov_value_object_get(json, CONFIG_KEY_DISABLE_TO_LOOP_QUEUE);
    disable_to_loop_queue = ov_value_is_true(val);

    config.message_queue_capacity = (uint64_t)message_queue_capacity;
    config.lock_timeout_usecs = (uint64_t)lock_timeout_usecs;
    config.num_threads = (size_t)num_threads;
    config.disable_to_loop_queue = disable_to_loop_queue;

finish:

    return config;
}

/*---------------------------------------------------------------------------*/
