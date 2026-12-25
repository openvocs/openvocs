/***
        ------------------------------------------------------------------------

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

        ------------------------------------------------------------------------
*//**
        @file           ov_event_loop_linux.c
        @author         Michael Beer

        @date           2019-09-04

        @ingroup        ov_event_loop_linux

        @brief          Linux version of ov_event_loop_poll

        ------------------------------------------------------------------------
*/

#if defined __linux__

#include "../include/ov_event_loop_linux.h"

_Static_assert(OV_TIMER_INVALID == 0, "OV_TIMER_INVALID is a valid timer id");

#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_time.h>

#include <ov_base/ov_utils.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

/* Thats the linux specific part ... */
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/timerfd.h>

/* At most this many idle timerfds are cached for reuse */
#define OV_EVENT_LOOP_LINUX_TIMER_CACHE_MAX 64

/*-----------------------------------*/

static const uint16_t IMPL_POLL_LOOP_TYPE = 0xf001;

static const uint8_t WAKEUP_SIGNAL = (uint8_t)'w';

/* Events taken with one epoll_wait (it was 1: one system call for each
 * event). An event of a registration removed by a callback of the same
 * batch is dropped, see struct callback. */
#define MAX_NO_READY_EVENTS 64
const uint64_t TIMER_NAGGING_INTERVAL_USEC = 50 * 1000;

/*---------------------------------------------------------------------------*/

struct callback {

    int fd;
    bool (*callback)(int socket_fd, uint8_t events, void *data);
    void *data;

    /* Registration number, also stored in the epoll event: an event for a
     * fd unset (and maybe registered again) after epoll_wait returned it is
     * dropped instead of delivered to the new callback. */
    uint32_t generation;
};

/*----------------------------------------------------------------------------*/

struct timer_cache_entry {
    int fd;
    void *tdata;
};

/*----------------------------------------------------------------------------*/

/* Threading: sockets and timers MAY be set and unset from any thread while
 * the loop runs in another one. epoll itself is thread safe, the tables
 * below were not: they used to be changed by other threads while the loop
 * thread looked up and called callbacks without synchronisation.
 *
 * lock guards callbacks, timers_available, last_timer_id, last_generation,
 * the timer data and the dispatch state; all *_unsafe functions are called
 * with it held. Callbacks are called without the lock, so they MAY set and
 * unset sockets and timers. Unset from another thread waits while the
 * callback runs: when it returns, the callback is not running and will not
 * be called, so the socket MAY be closed and the data freed. running is
 * atomic, stop() is called from signal handlers and MUST NOT lock. */

typedef struct {

    ov_event_loop public;
    ov_event_loop_config config;

    atomic_bool running;

    /* Stop asked for, maybe before the loop runs: it was lost then, a signal
     * between the setup of a service and its run did not end it */
    atomic_bool stop;

    pthread_mutex_t lock;
    pthread_cond_t idle; // signalled when a callback returned
    bool lock_initialized;

    // the thread running the loop and its current callback
    struct {
        pthread_t thread;
        bool running;
        int fd;         // -1 if no socket callback runs
        uint32_t timer; // OV_TIMER_INVALID if no timer callback runs

        // number of the callback started last, see wait_for_callback_unsafe
        uint64_t sequence;
    } dispatch;

    uint32_t last_generation;

    _Atomic int wakeup_fd;

    int epoll_fd;

    /* The registrations, indexed by fd (fd -1 for an unused entry). Grows
     * with the highest fd registered.
     *
     * It was a hash table of max.sockets + max.timers entries with
     * linear probing: a removed entry stayed a marker which every lookup
     * had to skip. After a while of connections opened and closed, each
     * lookup of an fd not registered went through all of the table. The
     * services size it to the file limit (up to 2 million entries). */
    struct callback *callbacks;
    size_t callbacks_size;

    // number of registrations, at most max_callbacks
    size_t registered;
    size_t max_callbacks;

    /* Pending timers by id: open addressing, ids[i] == OV_TIMER_INVALID is
     * an unused entry. A timer id was looked up by going through all of
     * the callbacks, for each timer set and unset, with the lock held:
     * 3.9 ms for each timer with a table for the file limit of 1048576. */
    struct {
        uint32_t *ids;
        int *fds;
        size_t size;
        size_t used;
    } timer_index;

    /* The pending timers by deadline, a binary min heap: the earliest of
     * them which are not within a batch of epoll, see order_timer_events.
     * They were looked for by going through all of the timer index for
     * each batch which was full (and through the timers of the batch for
     * each of them). */
    struct {
        struct timer_data **items;
        size_t size;
        size_t capacity;
    } timer_heap;

    // number of the last batch of epoll, see struct timer_data
    uint64_t batch;

    // comparisons done to order batches (for the test of their cost)
    uint64_t order_work;

    struct {
        struct timer_cache_entry *timers;
        size_t current;
        size_t size;
    } timers_available;

    /* Timer ids are not the timer fds: fds are cached and handed out again,
     * so a stale id must not match a newer timer using the same fd. */
    uint32_t last_timer_id;

} Loop;

/*----------------------------------------------------------------------------*/

/* The names of the flags of events, separated by '|'. It wrote each name
 * one byte behind the end of the one before, so only the first name was
 * printed, and its terminator was set relative to the end of what was
 * written: behind the end of the buffer. */
static char *epoll_event_to_str(uint32_t events, char *out, size_t out_size) {

    static const struct {
        uint32_t flag;
        char const *name;
    } names[] = {
        {EPOLLIN, "IN"},         {EPOLLPRI, "PRI"},
        {EPOLLOUT, "OUT"},       {EPOLLRDNORM, "RDNORM"},
        {EPOLLRDBAND, "RDBAND"}, {EPOLLWRNORM, "WRNORM"},
        {EPOLLWRBAND, "WRBAND"}, {EPOLLMSG, "MSG"},
        {EPOLLERR, "ERR"},       {EPOLLHUP, "HUP"},
        {EPOLLRDHUP, "RDHUP"},   {EPOLLEXCLUSIVE, "EXCLUSIVE"},
        {EPOLLWAKEUP, "WAKEUP"}, {EPOLLONESHOT, "ONESHOT"},
        {EPOLLET, "ET"},
    };

    if ((0 == out) || (0 == out_size))
        return out;

    out[0] = 0;
    size_t used = 0;

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {

        if (0 == (events & names[i].flag))
            continue;

        int n = snprintf(out + used, out_size - used, "%s%s",
                         (0 == used) ? "" : "|", names[i].name);

        if ((0 > n) || ((size_t)n >= out_size - used))
            break;

        used += (size_t)n;
    }

    return out;
}

/*----------------------------------------------------------------------------*/

static void log_epoll_event(int log_fd, struct epoll_event *event) {

    OV_ASSERT(0 != event);

    // (0 is a file handle)
    if (0 > log_fd)
        return;

    int fd = (int)(uint32_t)event->data.u64;

    char str_events[255] = {0};

    epoll_event_to_str(event->events, str_events, sizeof(str_events));

    if (0 > dprintf(log_fd, "    ep-evt: (%i) events: %s\n", fd, str_events)) {
        char errbuf[128] = {0};
        fprintf(stderr, "Could not write to log fd: %s\n",
                ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
    }
}

/*----------------------------------------------------------------------------*/

static uint32_t to_epoll_flags(uint8_t ov_flag) {

    uint32_t events = 0;

    if (ov_flag & OV_EVENT_IO_IN) {
        /* (no EPOLLPRI: nobody reads urgent data, which was reported again
         * with each pass) */
        events |= EPOLLIN;
    }

    if (ov_flag & OV_EVENT_IO_OUT) {
        events |= EPOLLOUT;
    }

    if (ov_flag & OV_EVENT_IO_CLOSE) {
        events |= EPOLLHUP;
    }

    /* A peer which is done sending (half close) is reported as CLOSE, as
     * the kqueue loop does (EV_EOF of its read filter, which it attaches
     * for IN, or for CLOSE / ERR without IN and OUT): without EPOLLRDHUP it
     * was IN only, again with each pass while the socket stayed registered.
     * (No events at all stay none: refused.) */
    if ((ov_flag & OV_EVENT_IO_IN) ||
        (!(ov_flag & OV_EVENT_IO_OUT) &&
         (ov_flag & (OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR)))) {
        events |= EPOLLRDHUP;
    }

    if (ov_flag & OV_EVENT_IO_ERR) {
        events |= EPOLLERR;
    }

    return events;
}

/******************************************************************************
-                                 CALLBACKS
 ******************************************************************************/

static ov_event_loop *impl_event_loop_linux_free(ov_event_loop *self);

static bool impl_event_loop_linux_is_running(const ov_event_loop *self);

static bool impl_event_loop_linux_stop(ov_event_loop *self);

static bool impl_event_loop_linux_run(ov_event_loop *self, uint64_t max);

static bool impl_event_loop_linux_callback_set(
    ov_event_loop *self, int socket, uint8_t events, void *data,
    bool (*callback)(int socket_fd, uint8_t events, void *data));

static bool impl_event_loop_linux_callback_unset(ov_event_loop *self, int socket,
                                                 void **userdata);

static uint32_t impl_event_loop_linux_timer_set(ov_event_loop *self,
                                                uint64_t relative_usec, void *data,
                                                bool (*callback)(uint32_t id,
                                                                 void *data));

static bool impl_event_loop_linux_timer_unset(ov_event_loop *self, uint32_t id,
                                              void **userdata);

/*----------------------------------------------------------------------------*/

static Loop *cast_to_loop(const void *x) {

    if (0 == x)
        return 0;
    if (0 == ov_event_loop_cast(x))
        return 0;
    if (IMPL_POLL_LOOP_TYPE != ((ov_event_loop *)x)->type)
        return 0;

    return (Loop *)x;
}

/*----------------------------------------------------------------------------*/

static bool wakeup_unsafe(Loop *restrict loop) {

    OV_ASSERT(0 != loop);

    /* (loop->callbacks was looked at here, without the lock: it is
     * reallocated when the table grows) */
    int wakeup_fd = atomic_load(&loop->wakeup_fd);

    if (0 > wakeup_fd)
        return false;

    /* Called from stop(), also within signal handlers: errno of the
     * interrupted code is kept, an interrupted send is repeated. A full
     * socket (EAGAIN) holds wakeups which were not read yet, the loop
     * will wake up. */

    int saved = errno;
    ssize_t sent = -1;

    do {
        sent = send(wakeup_fd, &WAKEUP_SIGNAL, sizeof(WAKEUP_SIGNAL),
                    MSG_DONTWAIT);
    } while ((sent < 0) && (EINTR == errno));

    bool result = (sizeof(WAKEUP_SIGNAL) == sent) ||
                  ((sent < 0) && ((EAGAIN == errno) || (EWOULDBLOCK == errno)));

    errno = saved;
    return result;
}

/*----------------------------------------------------------------------------*/

static bool read_and_drop(int fd, uint8_t events, void *data) {

    UNUSED(events);
    UNUSED(data);

    char buf[100];
    return -1 < read(fd, buf, sizeof(buf) / sizeof(buf[0]));
}

/******************************************************************************
-                            CALLBACK REGISTERING
 ******************************************************************************/

/* loop->callbacks is indexed by fd, see Loop */

#define CALLBACK_SLOT_FREE -1

/*----------------------------------------------------------------------------*/

/**
 * Returns the entry of fd, or 0 if fd is not registered.
 */
static struct callback *get_callback_for_fd_unsafe(Loop *restrict loop,
                                                   int fd) {

    OV_ASSERT(0 != loop);

    if ((0 > fd) || (0 == loop->callbacks) ||
        ((size_t)fd >= loop->callbacks_size))
        return 0;

    struct callback *cb = loop->callbacks + fd;

    return (fd == cb->fd) ? cb : 0;
}

/*----------------------------------------------------------------------------*/

#define CALLBACK_TABLE_MAX_ENTRIES 1048576u

static bool grow_callbacks_unsafe(Loop *loop, int fd) {

    OV_ASSERT(0 != loop);
    OV_ASSERT(0 <= fd);

    if ((size_t)fd < loop->callbacks_size)
        return true;

    size_t max_entries = SIZE_MAX / sizeof(struct callback);
    if (max_entries > CALLBACK_TABLE_MAX_ENTRIES)
        max_entries = CALLBACK_TABLE_MAX_ENTRIES;
    if ((size_t)fd >= max_entries) {
        ov_log_error("fd %i exceeds maximum callback table size", fd);
        return false;
    }

    size_t size = (loop->callbacks_size > max_entries / 2)
                      ? max_entries
                      : 2 * loop->callbacks_size;

    if (size <= (size_t)fd)
        size = (size_t)fd + 1;

    // (in steps of 256 entries, without overflowing SIZE_MAX)
    if (size <= max_entries - 255)
        size = (size + 255) & ~(size_t)255;

    if ((size <= (size_t)fd) || (size > max_entries)) {
        ov_log_error("Could not grow the table of the loop to fd %i", fd);
        return false;
    }

    struct callback *callbacks =
        realloc(loop->callbacks, size * sizeof(struct callback));

    if (0 == callbacks) {
        ov_log_error("Could not grow the table of the loop to fd %i", fd);
        return false;
    }

    for (size_t i = loop->callbacks_size; i < size; ++i) {
        memset(callbacks + i, 0, sizeof(struct callback));
        callbacks[i].fd = CALLBACK_SLOT_FREE;
    }

    loop->callbacks = callbacks;
    loop->callbacks_size = size;

    return true;
}

/*----------------------------------------------------------------------------*/

/**
 * Returns the entry of fd if registered, or the entry to register fd in,
 * or 0 if there are max_callbacks registrations already.
 */
static struct callback *get_slot_for_fd_unsafe(Loop *restrict loop, int fd) {

    OV_ASSERT(0 != loop);

    struct callback *cb = get_callback_for_fd_unsafe(loop, fd);
    if (cb)
        return cb;

    if ((0 > fd) || (0 == loop->callbacks))
        return 0;

    if (loop->registered >= loop->max_callbacks) {
        ov_log_error("Loop is full: %zu sockets and timers registered",
                     loop->registered);
        return 0;
    }

    if (!grow_callbacks_unsafe(loop, fd))
        return 0;

    return loop->callbacks + fd;
}

/*----------------------------------------------------------------------------*/

static void clear_callback_slot_unsafe(Loop *restrict loop,
                                       struct callback *cb) {

    OV_ASSERT(0 != loop);
    OV_ASSERT(0 != cb);

    if (CALLBACK_SLOT_FREE != cb->fd) {
        OV_ASSERT(0 < loop->registered);
        loop->registered--;
    }

    memset(cb, 0, sizeof(struct callback));
    cb->fd = CALLBACK_SLOT_FREE;
}

/*----------------------------------------------------------------------------*/

static bool release_fd_unsafe(Loop *loop, int fd, void **attached_data) {

    OV_ASSERT(0 != loop);

    if (0 > fd)
        return false;

    if (-1 < loop->epoll_fd)
        epoll_ctl(loop->epoll_fd, EPOLL_CTL_DEL, fd, 0);

    struct callback *cb = get_callback_for_fd_unsafe(loop, fd);

    void *data = 0;

    if ((0 == cb) || (fd != cb->fd)) {
        return true;
    }

    data = cb->data;
    clear_callback_slot_unsafe(loop, cb);

    if (0 != attached_data) {
        *attached_data = data;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Waits while the callback for fd (or the timer id) runs in the loop thread,
 * unless called from the loop thread itself (from within a callback), which
 * would wait for itself.
 *
 * Waits for the callback which runs NOW, and MUST be called after the
 * registration was removed, so that there is no next one. It used to wait
 * until no callback for the fd was running, before the registration was
 * removed: a socket which stayed readable was dispatched again before the
 * waiting thread got the lock, without upper bound, and a registration of
 * the same fd made while waiting was removed afterwards.
 *
 * Waiting releases the lock: the tables MUST NOT be used afterwards with
 * anything looked up before. */
static void wait_for_callback_unsafe(Loop *loop, int fd, uint32_t timer) {

    if (!loop->dispatch.running ||
        pthread_equal(pthread_self(), loop->dispatch.thread))
        return;

    const uint64_t sequence = loop->dispatch.sequence;

    while ((sequence == loop->dispatch.sequence) &&
           (((fd >= 0) && (loop->dispatch.fd == fd)) ||
            ((OV_TIMER_INVALID != timer) &&
             (loop->dispatch.timer == timer)))) {
        pthread_cond_wait(&loop->idle, &loop->lock);
    }
}

/*----------------------------------------------------------------------------*/

/* Waits until no callback for fd runs, for callback.set of a registered
 * fd: the callback MAY unset the fd itself, which then is the old
 * registration and not the new one. Releases the lock, see above. */
static void wait_until_idle_unsafe(Loop *loop, int fd) {

    if (!loop->dispatch.running ||
        pthread_equal(pthread_self(), loop->dispatch.thread))
        return;

    while ((fd >= 0) && (loop->dispatch.fd == fd))
        pthread_cond_wait(&loop->idle, &loop->lock);
}

/*----------------------------------------------------------------------------*/

static void callback_done_unsafe(Loop *loop) {

    loop->dispatch.fd = -1;
    loop->dispatch.timer = OV_TIMER_INVALID;
    pthread_cond_broadcast(&loop->idle);
}

/*----------------------------------------------------------------------------*/

static bool callback_for_timer(int fd, uint8_t events, void *data);

// called with loop->lock held
static bool register_fd_with_epoll(
    Loop *loop, int fd, uint32_t events, void *data,
    bool (*callback)(int socket_fd, uint8_t events, void *data)) {

    struct epoll_event ev = {0};

    ev.events = events;

    struct callback *cb = 0;

    if (0 == loop) {
        goto error;
    }

    if (0 == events) {
        ov_log_error("FAILURE callback listening "
                     "without events "
                     "is NOT SUPPORTED.");
        goto error;
    }

    if (0 == callback) {
        ov_log_error("Wont register without callback");
        goto error;
    }

    if (0 > loop->epoll_fd) {
        ov_log_error("Loop does not seem to run? epoll fd not "
                     "set");
        goto error;
    }

    /* If fd is registered, it is replaced: its old callback is neither
     * running nor called afterwards.
     *
     * Waiting releases the lock, so the table MUST NOT be looked at before:
     * the slot used to be looked up first, and when the running callback
     * unset fd and registered another fd into that slot, the registration
     * of the other fd was overwritten after the wait. */
    /* The fd of a timer is a new one, or one which is done: a callback which
     * runs for the same number is of a fd closed meanwhile. The one who sets
     * a timer waited for it, for good if it held a lock the callback wants. */
    if (callback_for_timer != callback)
        wait_until_idle_unsafe(loop, fd);

    /* Re-check socket cap and internal FD guards after wait_until_idle_unsafe()
     * because the lock was released while waiting. */
    if (callback_for_timer != callback) {
        const struct callback *known = get_callback_for_fd_unsafe(loop, fd);

        if (known && (fd == known->fd) &&
            ((callback_for_timer == known->callback) ||
             (read_and_drop == known->callback))) {
            ov_log_error("Cannot overwrite internal loop fd %i", fd);
            goto error;
        }

        const size_t timers = loop->timer_index.used;
        const size_t sockets =
            (loop->registered > timers) ? loop->registered - timers : 0;

        if ((!known || (fd != known->fd)) &&
            (sockets >= loop->config.max.sockets + 2)) {
            ov_log_error("Loop is full: %zu sockets registered", sockets - 2);
            goto error;
        }
    }

    cb = get_slot_for_fd_unsafe(loop, fd);

    if (0 == cb) {
        ov_log_error("Could not register socket %i on loop", fd);
        goto error;
    }

    OV_ASSERT(0 != cb);
    OV_ASSERT((0 > cb->fd) || (fd == cb->fd));

    /* Preserve any prior registration in both cb and epoll if epoll_ctl fails:
     * update epoll BEFORE mutating cb so a failure leaves the prior registration
     * completely intact instead of silently dropping it. */
    const bool had_previous = (-1 < cb->fd);
    const uint32_t next_generation = ++loop->last_generation;

    // fd and registration number, see struct callback
    ev.data.u64 = ((uint64_t)next_generation << 32) | (uint32_t)fd;

    errno = 0;

    if (had_previous) {

        if (epoll_ctl(loop->epoll_fd, EPOLL_CTL_MOD, fd, &ev) == -1) {

            if (ENOENT != errno) {
                char errbuf[128] = {0};
                ov_log_error("Could not change fd %i within epoll: %s", fd,
                             ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
                goto error;
            }

            if (epoll_ctl(loop->epoll_fd, EPOLL_CTL_ADD, fd, &ev) == -1) {
                char errbuf[128] = {0};
                ov_log_error("Could not add fd %i to epoll: %s", fd,
                             ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
                goto error;
            }
        }

    } else {

        if (epoll_ctl(loop->epoll_fd, EPOLL_CTL_ADD, fd, &ev) == -1) {

            if (EEXIST != errno) {
                char errbuf[128] = {0};
                ov_log_error("Could not add fd %i to epoll: %s", fd,
                             ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
                goto error;
            }

            if (epoll_ctl(loop->epoll_fd, EPOLL_CTL_MOD, fd, &ev) == -1) {
                char errbuf[128] = {0};
                ov_log_error("Could not change fd %i within epoll: %s", fd,
                             ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
                goto error;
            }
        }

        loop->registered++;
    }

    cb->fd = fd;
    cb->data = data;
    cb->callback = callback;
    cb->generation = next_generation;

    return true;

error:

    return false;
}

/******************************************************************************
-                               TIMER HANDLING
 ******************************************************************************/

struct timer_data {
    uint32_t magic_bytes;
    uint32_t id;
    void *data;
    bool (*callback)(uint32_t id, void *data);
    uint64_t deadline_usec; // OV_CLOCK_ID, see order_timer_events

    int fd;

    // place within the timer heap, TIMER_NOT_IN_HEAP if it is not there
    size_t heap_pos;

    // the batch it was within last, and its place there
    uint64_t batch;
    size_t batch_slot;
};

#define TIMER_DATA_MAGIC_BYTES 0x54696d65
#define TIMER_NOT_IN_HEAP SIZE_MAX

/*----------------------------------------------------------------------------*/

static struct timer_data *cast_to_timer_data(void *data) {

    if (0 == data)
        return 0;

    if (TIMER_DATA_MAGIC_BYTES != ov_magic_u32(data))
        return 0;

    return (struct timer_data *)data;
}

/*----------------------------------------------------------------------------*/

/* Timer index, see Loop. Linear probing, entries are moved back on
 * removal (no markers for removed entries). */

static size_t timer_index_home(uint32_t id, size_t size) {

    return ((size_t)id * 2654435761u) & (size - 1);
}

/*----------------------------------------------------------------------------*/

static bool timer_index_grow_unsafe(Loop *loop) {

    size_t max_index = SIZE_MAX / sizeof(int);
    if (sizeof(uint32_t) > sizeof(int))
        max_index = SIZE_MAX / sizeof(uint32_t);
    if (loop->timer_index.size > max_index / 2) {
        ov_log_error("Timer index size overflow");
        return false;
    }

    size_t size = (0 == loop->timer_index.size) ? 64 : 2 * loop->timer_index.size;

    uint32_t *ids = calloc(size, sizeof(uint32_t));
    int *fds = calloc(size, sizeof(int));

    if ((0 == ids) || (0 == fds)) {
        free(ids);
        free(fds);
        ov_log_error("Could not grow the timer index");
        return false;
    }

    for (size_t i = 0; i < loop->timer_index.size; ++i) {

        uint32_t id = loop->timer_index.ids[i];

        if (OV_TIMER_INVALID == id)
            continue;

        size_t j = timer_index_home(id, size);

        while (OV_TIMER_INVALID != ids[j])
            j = (j + 1) & (size - 1);

        ids[j] = id;
        fds[j] = loop->timer_index.fds[i];
    }

    free(loop->timer_index.ids);
    free(loop->timer_index.fds);

    loop->timer_index.ids = ids;
    loop->timer_index.fds = fds;
    loop->timer_index.size = size;

    return true;
}

/*----------------------------------------------------------------------------*/

/* Index of id within the timer index, or the size of it */
static size_t timer_index_find_unsafe(Loop *loop, uint32_t id) {

    size_t size = loop->timer_index.size;

    if ((0 == size) || (OV_TIMER_INVALID == id))
        return size;

    for (size_t i = timer_index_home(id, size), n = 0; n < size;
         i = (i + 1) & (size - 1), ++n) {

        if (id == loop->timer_index.ids[i])
            return i;

        if (OV_TIMER_INVALID == loop->timer_index.ids[i])
            return size;
    }

    return size;
}

/*----------------------------------------------------------------------------*/

static bool timer_index_insert_unsafe(Loop *loop, uint32_t id, int fd) {

    OV_ASSERT(OV_TIMER_INVALID != id);

    // at most half of it in use
    if ((2 * (loop->timer_index.used + 1) > loop->timer_index.size) &&
        !timer_index_grow_unsafe(loop))
        return false;

    size_t size = loop->timer_index.size;
    size_t i = timer_index_home(id, size);

    while ((OV_TIMER_INVALID != loop->timer_index.ids[i]) &&
           (id != loop->timer_index.ids[i]))
        i = (i + 1) & (size - 1);

    if (OV_TIMER_INVALID == loop->timer_index.ids[i])
        loop->timer_index.used++;

    loop->timer_index.ids[i] = id;
    loop->timer_index.fds[i] = fd;

    return true;
}

/*----------------------------------------------------------------------------*/

static void timer_index_remove_unsafe(Loop *loop, uint32_t id) {

    size_t size = loop->timer_index.size;
    size_t i = timer_index_find_unsafe(loop, id);

    if (i >= size)
        return;

    /* The entries after it which would not be found any more are moved
     * back into the gap */

    size_t j = i;

    while (true) {

        j = (j + 1) & (size - 1);

        uint32_t next = loop->timer_index.ids[j];

        if (OV_TIMER_INVALID == next)
            break;

        size_t home = timer_index_home(next, size);

        // home cyclically within (i, j]: stays where it is
        bool stays = (i <= j) ? ((i < home) && (home <= j))
                              : ((i < home) || (home <= j));

        if (stays)
            continue;

        loop->timer_index.ids[i] = next;
        loop->timer_index.fds[i] = loop->timer_index.fds[j];
        i = j;
    }

    loop->timer_index.ids[i] = OV_TIMER_INVALID;
    loop->timer_index.fds[i] = -1;
    loop->timer_index.used--;
}

/*----------------------------------------------------------------------------*/

/* Timer heap, see Loop */

static void timer_heap_place_unsafe(Loop *loop, size_t pos,
                                    struct timer_data *tdata) {

    loop->timer_heap.items[pos] = tdata;
    tdata->heap_pos = pos;
}

/*----------------------------------------------------------------------------*/

static void timer_heap_up_unsafe(Loop *loop, size_t pos) {

    struct timer_data *tdata = loop->timer_heap.items[pos];

    while (pos > 0) {

        size_t parent = (pos - 1) / 2;
        struct timer_data *p = loop->timer_heap.items[parent];

        if (p->deadline_usec <= tdata->deadline_usec)
            break;

        timer_heap_place_unsafe(loop, pos, p);
        pos = parent;
    }

    timer_heap_place_unsafe(loop, pos, tdata);
}

/*----------------------------------------------------------------------------*/

static void timer_heap_down_unsafe(Loop *loop, size_t pos) {

    size_t size = loop->timer_heap.size;
    struct timer_data *tdata = loop->timer_heap.items[pos];

    while (true) {

        // (no wrap: pos < size, which is far below SIZE_MAX / 2)
        size_t child = 2 * pos + 1;

        if (child >= size)
            break;

        if ((child + 1 < size) &&
            (loop->timer_heap.items[child + 1]->deadline_usec <
             loop->timer_heap.items[child]->deadline_usec))
            child++;

        if (tdata->deadline_usec <= loop->timer_heap.items[child]->deadline_usec)
            break;

        timer_heap_place_unsafe(loop, pos, loop->timer_heap.items[child]);
        pos = child;
    }

    timer_heap_place_unsafe(loop, pos, tdata);
}

/*----------------------------------------------------------------------------*/

static bool timer_heap_insert_unsafe(Loop *loop, struct timer_data *tdata) {

    OV_ASSERT(TIMER_NOT_IN_HEAP == tdata->heap_pos);

    if (loop->timer_heap.size >= loop->timer_heap.capacity) {

        size_t max = SIZE_MAX / (4 * sizeof(struct timer_data *));
        size_t capacity = (0 == loop->timer_heap.capacity)
                              ? 64
                              : 2 * loop->timer_heap.capacity;

        if (capacity > max) {
            ov_log_error("Timer heap size overflow");
            return false;
        }

        struct timer_data **items = realloc(
            loop->timer_heap.items, capacity * sizeof(struct timer_data *));

        if (0 == items) {
            ov_log_error("Could not grow the timer heap");
            return false;
        }

        loop->timer_heap.items = items;
        loop->timer_heap.capacity = capacity;
    }

    size_t pos = loop->timer_heap.size++;
    timer_heap_place_unsafe(loop, pos, tdata);
    timer_heap_up_unsafe(loop, pos);

    return true;
}

/*----------------------------------------------------------------------------*/

static void timer_heap_remove_unsafe(Loop *loop, struct timer_data *tdata) {

    size_t pos = tdata->heap_pos;

    if ((pos >= loop->timer_heap.size) ||
        (tdata != loop->timer_heap.items[pos]))
        return;

    tdata->heap_pos = TIMER_NOT_IN_HEAP;

    size_t last = --loop->timer_heap.size;

    if (pos == last)
        return;

    struct timer_data *moved = loop->timer_heap.items[last];
    timer_heap_place_unsafe(loop, pos, moved);

    if ((pos > 0) && (moved->deadline_usec <
                      loop->timer_heap.items[(pos - 1) / 2]->deadline_usec)) {
        timer_heap_up_unsafe(loop, pos);
    } else {
        timer_heap_down_unsafe(loop, pos);
    }
}

/*----------------------------------------------------------------------------*/

static bool cache_timer_fd_unsafe(Loop *loop, int fd,
                                  struct timer_data *tdata) {

    OV_ASSERT(0 != loop);
    OV_ASSERT(0 != tdata);
    OV_ASSERT(-1 < fd);

    OV_ASSERT(0 != loop->timers_available.timers);

    size_t current = loop->timers_available.current;

    if (!(current < loop->timers_available.size)) {
        return false;
    }

    loop->timers_available.timers[current].fd = fd;
    loop->timers_available.timers[current].tdata = tdata;

    loop->timers_available.current += 1;

    tdata->data = 0;
    tdata->id = OV_TIMER_INVALID;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool release_timer_fd_unsafe(Loop *loop, int fd, void **userdata) {

    OV_ASSERT(0 != loop);

    if (0 > fd)
        return false;

    struct callback *cb = get_callback_for_fd_unsafe(loop, fd);

    if ((0 == cb) || (0 > cb->fd)) {
        /* timer was not registered - that-s fine */
        return true;
    }

    if (fd != cb->fd) {
        ov_log_error("Tried to unregister non-existent timer %i ", fd);
        return false;
    }

    OV_ASSERT(fd == cb->fd);

    struct timer_data *tdata = cast_to_timer_data(cb->data);
    if (0 == tdata) {

        ov_log_error("Tried to unregister fd %i as timer, which is no timer",
                     fd);

        return false;
    }

    struct itimerspec none = {0};

    if (0 != timerfd_settime(fd, 0, &none, 0)) {
        ov_log_warning("Could not disarm timer %i", fd);
    }

    timer_index_remove_unsafe(loop, tdata->id);
    timer_heap_remove_unsafe(loop, tdata);

    void *vdata = 0;

    release_fd_unsafe(loop, fd, &vdata);

    OV_ASSERT(vdata == tdata);

    if (0 != userdata) {
        *userdata = tdata->data;
    }

    if (!cache_timer_fd_unsafe(loop, fd, tdata)) {

        close(fd);
        free(tdata);

        return true;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Marks timer fds in the callback table. Timers are handled by
 * trigger_callback, which takes the timer out of the tables under the lock
 * before calling the user callback; this used to happen here without any
 * lock, racing with timer_set / timer_unset in other threads. */
static bool callback_for_timer(int fd, uint8_t events, void *data) {

    UNUSED(fd);
    UNUSED(events);
    UNUSED(data);

    OV_ASSERT(0 && "timer callbacks are called by trigger_callback");
    return false;
}

/*----------------------------------------------------------------------------*/

/* Find the fd of the pending timer with id, -1 if there is none.
 * Timers are identified by their callback, never by reading the magic bytes
 * of arbitrary socket userdata. */
static int timer_fd_for_id_unsafe(Loop *loop, uint32_t id) {

    OV_ASSERT(0 != loop);

    size_t i = timer_index_find_unsafe(loop, id);

    if (i >= loop->timer_index.size)
        return -1;

    int fd = loop->timer_index.fds[i];

    struct callback *cb = get_callback_for_fd_unsafe(loop, fd);

    if ((0 == cb) || (callback_for_timer != cb->callback))
        return -1;

    struct timer_data *tdata = cast_to_timer_data(cb->data);

    if ((0 == tdata) || (id != tdata->id))
        return -1;

    return fd;
}

/*----------------------------------------------------------------------------*/

static uint32_t next_timer_id_unsafe(Loop *loop) {

    /* Skip OV_TIMER_INVALID and ids still pending after a wrap around.
     * At most max.timers ids are pending, so this terminates. */
    do {
        loop->last_timer_id++;
    } while ((OV_TIMER_INVALID == loop->last_timer_id) ||
             (-1 < timer_fd_for_id_unsafe(loop, loop->last_timer_id)));

    return loop->last_timer_id;
}

/*----------------------------------------------------------------------------*/

static bool acquire_timer_data_unsafe(Loop *loop, int *fd,
                                      struct timer_data **tdata) {

    OV_ASSERT(0 != loop);
    OV_ASSERT(0 != loop->timers_available.timers);
    OV_ASSERT(0 != fd);
    OV_ASSERT(0 != tdata);

    int tid = -1;

    if (0 > loop->epoll_fd) {
        ov_log_error("Loop does not seem to run? epoll fd not set");
        goto error;
    }

    size_t current_cache_index = loop->timers_available.current;
    if (0 < current_cache_index) {

        loop->timers_available.current -= 1;

        --current_cache_index;

        tid = loop->timers_available.timers[current_cache_index].fd;
        *tdata = loop->timers_available.timers[current_cache_index].tdata;
    }

    if (0 > tid) {

        tid = timerfd_create(OV_CLOCK_ID, TFD_NONBLOCK | TFD_CLOEXEC);

        if (0 > tid) {
            char errbuf[128] = {0};
            ov_log_error("Could not create a timer: %s",
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            goto error;
        }
    }

    *fd = tid;

    if (*tdata == 0) {
        *tdata = calloc(1, sizeof(struct timer_data));
        if (0 == *tdata) {
            *fd = -1;
            goto error;
        }
    }

    OV_ASSERT(0 <= tid);

    return true;

error:

    if (-1 < tid)
        close(tid);

    return false;
}

/******************************************************************************
-                           I/O CALLBACK EXECUTION
 ******************************************************************************/

static bool trigger_callback(Loop *loop, struct epoll_event *ep_event) {

    OV_ASSERT(0 != loop);

    if (0 == ep_event)
        return false;

    int fd = (int)(uint32_t)ep_event->data.u64;
    uint32_t generation = (uint32_t)(ep_event->data.u64 >> 32);

    uint8_t events = 0;
    bool closed = false;

    if (ep_event->events & EPOLLIN) {

        events |= OV_EVENT_IO_IN;
    }

    if (ep_event->events & EPOLLOUT) {

        events |= OV_EVENT_IO_OUT;
    }

    if (ep_event->events & (EPOLLHUP | EPOLLRDHUP)) {

        /* hang up or half close: released below once no input is left */
        events |= OV_EVENT_IO_CLOSE;
        closed = true;
    }

    if (ep_event->events & EPOLLERR) {

        events |= OV_EVENT_IO_ERR;
    }

    if (events == 0)
        return false;

    pthread_mutex_lock(&loop->lock);

    struct callback *cb = get_callback_for_fd_unsafe(loop, fd);

    /* unset (or unset and registered again) after epoll_wait returned the
     * event: not for the current registration */
    if ((0 == cb) || (0 > cb->fd) || (generation != cb->generation) ||
        (0 == cb->callback)) {
        pthread_mutex_unlock(&loop->lock);
        return false;
    }

    if (callback_for_timer == cb->callback) {

        struct timer_data *tdata = cast_to_timer_data(cb->data);
        uint64_t expired_count = 0;

        if (0 == tdata) {
            ov_log_error("Timer callback did not receive valid timer data!");
            release_timer_fd_unsafe(loop, fd, 0);
            pthread_mutex_unlock(&loop->lock);
            return false;
        }

        ssize_t r = 0;
        do {
            r = read(fd, &expired_count, sizeof(expired_count));
        } while ((-1 == r) && (EINTR == errno));

        if (8 != r) {

            bool not_expired =
                (-1 == r) && ((EAGAIN == errno) || (EWOULDBLOCK == errno));

            if (!not_expired) {
                ov_log_error("Could not read expiration counter for timer %i",
                             fd);
                release_timer_fd_unsafe(loop, fd, 0);
            }

            pthread_mutex_unlock(&loop->lock);
            return false;
        }

        if (expired_count != 1) {

            ov_log_warning("Timer %i expired %" PRIu64
                           " times before callback was issued",
                           fd, expired_count);
        }

        bool (*callback)(uint32_t id, void *data) = tdata->callback;
        uint32_t id = tdata->id;
        void *userdata = 0;

        // fired, removed from the tables before calling back
        release_timer_fd_unsafe(loop, fd, &userdata);
        loop->dispatch.timer = id;
        loop->dispatch.sequence++;

        pthread_mutex_unlock(&loop->lock);

        bool retval = false;
        if (0 != callback)
            retval = callback(id, userdata);

        pthread_mutex_lock(&loop->lock);
        callback_done_unsafe(loop);
        pthread_mutex_unlock(&loop->lock);

        return retval;
    }

    bool (*callback)(int, uint8_t, void *) = cb->callback;
    void *data = cb->data;
    loop->dispatch.fd = fd;
    loop->dispatch.sequence++;

    pthread_mutex_unlock(&loop->lock);

    // without the lock, the callback MAY use the loop
    bool retval = callback(fd, events, data);

    pthread_mutex_lock(&loop->lock);

    callback_done_unsafe(loop);

    if (closed) {

        // Verify generation BEFORE touching fd with ioctl (callback may have
        // closed/reused fd).
        cb = get_callback_for_fd_unsafe(loop, fd);
        if (cb && (generation == cb->generation)) {
            bool drained = true;
            if (ep_event->events & EPOLLIN) {
                int avail = 0;
                if ((0 == ioctl(fd, FIONREAD, &avail)) && (avail > 0))
                    drained = false;
            }
            /* Not told to whoever registered it (ov_io still takes it as
             * registered): it closes the socket, or registers it again */
            if (drained)
                release_fd_unsafe(loop, fd, 0);
        }
    }

    pthread_mutex_unlock(&loop->lock);

    return retval;
}

/*----------------------------------------------------------------------------*/

/* (key, tie) of timer a before the one of b, see order_timer_events */
static bool timer_order_before(Loop *loop, uint64_t key_a, size_t tie_a,
                               uint64_t key_b, size_t tie_b) {

    loop->order_work++;
    return (key_a < key_b) || ((key_a == key_b) && (tie_a < tie_b));
}

/*----------------------------------------------------------------------------*/

/* The earliest count timers of the timer heap into chosen, in the order of
 * their deadlines: the heap is walked best first, from its top, so only
 * what is above the last one chosen is looked at (at most 2 * count + 1
 * places of the heap), not all of the timers. */
static size_t earliest_timers_unsafe(Loop *loop, struct timer_data **chosen,
                                     size_t count) {

    struct timer_data **items = loop->timer_heap.items;
    size_t size = loop->timer_heap.size;

    // places of the heap still to look at, a min heap of their own
    size_t open[2 * MAX_NO_READY_EVENTS + 1];
    size_t open_size = 0;
    size_t n = 0;

    if (count > MAX_NO_READY_EVENTS)
        count = MAX_NO_READY_EVENTS;

    if (size > 0)
        open[open_size++] = 0;

    while ((n < count) && (open_size > 0)) {

        size_t top = open[0];
        chosen[n++] = items[top];

        // the top replaced by the last, sifted down
        open[0] = open[--open_size];

        for (size_t p = 0; true;) {

            size_t c = 2 * p + 1;

            if (c >= open_size)
                break;

            if ((c + 1 < open_size) &&
                timer_order_before(loop, items[open[c + 1]]->deadline_usec, 0,
                                   items[open[c]]->deadline_usec, 0))
                c++;

            if (!timer_order_before(loop, items[open[c]]->deadline_usec, 0,
                                    items[open[p]]->deadline_usec, 0))
                break;

            size_t t = open[p];
            open[p] = open[c];
            open[c] = t;
            p = c;
        }

        // its children, each sifted up
        for (size_t k = 1; k <= 2; k++) {

            size_t child = 2 * top + k;

            if ((child >= size) || (open_size >= 2 * MAX_NO_READY_EVENTS + 1))
                continue;

            size_t c = open_size++;
            open[c] = child;

            while (c > 0) {

                size_t p = (c - 1) / 2;

                if (!timer_order_before(loop, items[open[c]]->deadline_usec,
                                        0, items[open[p]]->deadline_usec, 0))
                    break;

                size_t t = open[p];
                open[p] = open[c];
                open[c] = t;
                c = p;
            }
        }
    }

    return n;
}

/*----------------------------------------------------------------------------*/

/* The timers of a batch fire in the order of their deadlines, as with the
 * other loops (poll, kqueue: a heap). epoll returns them in the order they
 * became ready, which is not that order for timers which were due
 * together (a timer moved, or one left over from a batch which was full).
 * Each timer event takes the place of one, the events of sockets keep
 * theirs. Stable: timers of the same deadline as epoll returned them.
 *
 * A batch which is full MAY have left earlier timers behind (in the ready
 * list of epoll, behind the events of the batch). With such a batch, its
 * places of timers are given to the earliest of all pending timers (the
 * timer heap): the ones of the batch among them keep their event, the
 * others get one made here (an expired timer is read by trigger_callback,
 * one which is not does nothing). The timers of the batch which are later
 * stay expired, and are returned again by the next epoll_wait. So the
 * order holds across batches as well.
 *
 * The timers of a batch which was full and are later than one left
 * behind were held back before (no event for them): when the order of
 * epoll differed from the one of the deadlines, the timers were fired
 * one round of epoll_wait after the other, and the earliest one left
 * behind was looked for in all of the pending timers for each batch. */
static void order_timer_events(Loop *loop, struct epoll_event *events,
                               size_t count) {

    size_t pos[MAX_NO_READY_EVENTS];
    uint64_t key[MAX_NO_READY_EVENTS];
    size_t tie[MAX_NO_READY_EVENTS];
    struct epoll_event batch_events[MAX_NO_READY_EVENTS];
    struct epoll_event timer_events[MAX_NO_READY_EVENTS];
    struct timer_data *batch_timers[MAX_NO_READY_EVENTS];
    struct timer_data *chosen[MAX_NO_READY_EVENTS];
    size_t timers = 0;

    const bool full = (count >= MAX_NO_READY_EVENTS);

    if (count > MAX_NO_READY_EVENTS)
        count = MAX_NO_READY_EVENTS;

    pthread_mutex_lock(&loop->lock);

    const uint64_t batch = ++loop->batch;

    for (size_t r = 0; r < count; r++) {

        int fd = (int)(uint32_t)events[r].data.u64;
        uint32_t generation = (uint32_t)(events[r].data.u64 >> 32);

        struct callback *cb = get_callback_for_fd_unsafe(loop, fd);

        if (!cb || (generation != cb->generation) ||
            (callback_for_timer != cb->callback))
            continue;

        struct timer_data *tdata = cast_to_timer_data(cb->data);
        if (!tdata)
            continue;

        tdata->batch = batch;
        tdata->batch_slot = timers;

        pos[timers] = r;
        batch_events[timers] = events[r];
        batch_timers[timers] = tdata;
        timers++;
    }

    size_t chosen_count = 0;

    if (full && (timers > 0))
        chosen_count = earliest_timers_unsafe(loop, chosen, timers);

    if (chosen_count != timers) {

        // the timers of the batch only (or a heap which lacks some)
        for (size_t i = 0; i < timers; i++) {
            key[i] = batch_timers[i]->deadline_usec;
            tie[i] = i;
            timer_events[i] = batch_events[i];
        }

    } else {

        for (size_t i = 0; i < timers; i++) {

            struct timer_data *tdata = chosen[i];
            key[i] = tdata->deadline_usec;

            if (batch == tdata->batch) {

                tie[i] = tdata->batch_slot;
                timer_events[i] = batch_events[tdata->batch_slot];
                continue;
            }

            // (behind the ones of the batch of the same deadline)
            tie[i] = MAX_NO_READY_EVENTS + i;

            struct callback *cb = get_callback_for_fd_unsafe(loop, tdata->fd);
            uint32_t generation = cb ? cb->generation : 0;

            timer_events[i] = (struct epoll_event){
                .events = cb ? EPOLLIN : 0,
                .data.u64 = ((uint64_t)generation << 32) | (uint32_t)tdata->fd};
        }
    }

    // (the chosen ones are in order already, but for the same deadline)
    for (size_t i = 1; i < timers; i++) {

        uint64_t k = key[i];
        size_t t = tie[i];
        struct epoll_event e = timer_events[i];
        size_t j = i;

        while ((j > 0) &&
               timer_order_before(loop, k, t, key[j - 1], tie[j - 1])) {
            key[j] = key[j - 1];
            tie[j] = tie[j - 1];
            timer_events[j] = timer_events[j - 1];
            j--;
        }

        key[j] = k;
        tie[j] = t;
        timer_events[j] = e;
    }

    pthread_mutex_unlock(&loop->lock);

    for (size_t i = 0; i < timers; i++)
        events[pos[i]] = timer_events[i];
}

/*----------------------------------------------------------------------------*/

static int get_rel_timeout_msecs(uint64_t start_usec,
                                 uint64_t rel_timeout_usecs) {

    if (rel_timeout_usecs == OV_RUN_ONCE)
        return 0;

    uint64_t now_usec = ov_time_get_current_time_usecs();

    uint64_t elapsed_usec =
        (now_usec >= start_usec) ? (now_usec - start_usec) : 0;

    if (elapsed_usec >= rel_timeout_usecs)
        return 0;

    uint64_t remaining_usec = rel_timeout_usecs - elapsed_usec;

    /* Round up sub-millisecond remainders so epoll_wait() is not skipped
     * when remaining_usec is in (0, 1000). */
    uint64_t remaining_msec =
        (remaining_usec > (UINT64_MAX - 999ULL))
            ? (UINT64_MAX / 1000ULL)
            : ((remaining_usec + 999ULL) / 1000ULL);

    if (remaining_msec > INT_MAX)
        remaining_msec = INT_MAX;

    return (int)remaining_msec;
}

/*---------------------------------------------------------------------------*/

static bool loop_init(Loop *loop, ov_event_loop_config config) {

    int wakeup_fds[2] = {-1, -1};

    if (!loop)
        goto error;

    if (!memset(loop, 0, sizeof(Loop)))
        goto error;

    loop->epoll_fd = -1;
    loop->wakeup_fd = -1;

    if (!ov_event_loop_set_type(&loop->public, IMPL_POLL_LOOP_TYPE))
        goto error;

    config = ov_event_loop_config_adapt_to_runtime(config);

    if (config.max.sockets < OV_EVENT_LOOP_SOCKETS_MIN) {
        ov_log_error("Eventloop config with less then minimum "
                     "sockets %i",
                     OV_EVENT_LOOP_SOCKETS_MIN);
        goto error;
    }

    loop->config = config;

    if (0 != pthread_mutex_init(&loop->lock, 0)) {
        ov_log_error("Failed to init eventloop lock.");
        goto error;
    }

    if (0 != pthread_cond_init(&loop->idle, 0)) {
        pthread_mutex_destroy(&loop->lock);
        ov_log_error("Failed to init eventloop condition.");
        goto error;
    }

    loop->lock_initialized = true;
    loop->dispatch.fd = -1;
    loop->dispatch.timer = OV_TIMER_INVALID;

    loop->max_callbacks = 2;
    loop->max_callbacks += loop->config.max.sockets;
    loop->max_callbacks += loop->config.max.timers;

    /* Grows with the fds registered: max.sockets and max.timers are the
     * file limit for most of the services, it was allocated for all of
     * them at once */
    loop->callbacks_size = 0;
    loop->callbacks = 0;

    size_t num_timers = loop->config.max.timers;

    /* (idle timerfds kept for reuse only: each is an open file, so a burst
     * of timers left up to 1024 of them open after it) */
    if (num_timers > OV_EVENT_LOOP_LINUX_TIMER_CACHE_MAX)
        num_timers = OV_EVENT_LOOP_LINUX_TIMER_CACHE_MAX;

    loop->timers_available.timers =
        calloc(num_timers, sizeof(struct timer_cache_entry));
    loop->timers_available.current = 0;
    loop->timers_available.size = num_timers;

    if (!grow_callbacks_unsafe(loop, 255) ||
        (0 == loop->timers_available.timers)) {
        ov_log_error("Failed to allocate bytes for callbacks.");
        goto error;
    }

    atomic_store(&loop->running, false);

    loop->public.free = impl_event_loop_linux_free;

    loop->public.is_running = impl_event_loop_linux_is_running;
    loop->public.stop = impl_event_loop_linux_stop;
    loop->public.run = impl_event_loop_linux_run;

    loop->public.callback.set = impl_event_loop_linux_callback_set;
    loop->public.callback.unset = impl_event_loop_linux_callback_unset;

    loop->public.timer.set = impl_event_loop_linux_timer_set;
    loop->public.timer.unset = impl_event_loop_linux_timer_unset;

    loop->epoll_fd = epoll_create1(EPOLL_CLOEXEC);

    if (0 > loop->epoll_fd) {
        ov_log_error("Could not create epoll fd");
        goto error;
    }

    /*
-      Use a wakeup socket pair to ensure a poll wakeup.
     *
-      loop->wakeup is only used to send dummy data to
-      wakeup the poll loop.
     *
     */

    if (0 != socketpair(AF_LOCAL, SOCK_STREAM | SOCK_CLOEXEC, 0, wakeup_fds)) {
        wakeup_fds[0] = -1;
        wakeup_fds[1] = -1;
        goto error;
    }

    int fd0 = wakeup_fds[0];
    int fd1 = wakeup_fds[1];

    if (!impl_event_loop_linux_callback_set((ov_event_loop *)loop, fd0,
                                            OV_EVENT_IO_IN, 0, read_and_drop)) {
        ov_log_error("Could not register wakeup fd");
        goto error;
    }

    if (!impl_event_loop_linux_callback_set((ov_event_loop *)loop, fd1,
                                            OV_EVENT_IO_IN, 0, read_and_drop)) {
        ov_log_error("Could not register wakeup fd");
        goto error;
    }

    atomic_store(&loop->wakeup_fd, fd0);

    loop->public.log_fd = -1;

    return true;

error:

    /* The caller frees loop: freeing it here as well was a double free on
     * every init failure. The timer cache, wakeup fds and lock leaked. */

    if (0 == loop)
        return false;

    for (size_t i = 0; i < 2; ++i) {
        if (-1 < wakeup_fds[i])
            close(wakeup_fds[i]);
    }

    free(loop->callbacks);
    loop->callbacks = 0;
    loop->callbacks_size = 0;
    loop->wakeup_fd = -1;

    free(loop->timers_available.timers);
    loop->timers_available.timers = 0;

    free(loop->timer_index.ids);
    free(loop->timer_index.fds);
    loop->timer_index.ids = 0;
    loop->timer_index.fds = 0;

    free(loop->timer_heap.items);
    loop->timer_heap.items = 0;

    if (-1 < loop->epoll_fd)
        close(loop->epoll_fd);
    loop->epoll_fd = -1;

    if (loop->lock_initialized) {
        pthread_cond_destroy(&loop->idle);
        pthread_mutex_destroy(&loop->lock);
        loop->lock_initialized = false;
    }

    return false;
}

/*---------------------------------------------------------------------------*/

ov_event_loop *ov_event_loop_linux(ov_event_loop_config config) {

    Loop *loop = 0;

    config = ov_event_loop_config_adapt_to_runtime(config);

    if ((config.max.sockets < 1) || (config.max.timers < 1)) {
        ov_log_error("Eventloop config not supported.");
        goto error;
    }

    loop = calloc(1, sizeof(Loop));

    if (0 == loop)
        goto error;

    if (!loop_init(loop, config))
        goto error;

    return (ov_event_loop *)loop;

error:

    if (0 != loop)
        free(loop);

    return 0;
}

/******************************************************************************
-                                    FREE
 ******************************************************************************/

/* The sockets still registered are closed, as ov_event_loop_default does:
 * see the free of ov_event_loop.h */
static void close_all_sockets(Loop *loop) {

    OV_ASSERT(0 != loop);

    // no wakeup any more (by stop from a signal handler)
    atomic_store(&loop->wakeup_fd, -1);

    /* Close cached timers */

    for (size_t i = 0; i < loop->timers_available.current; ++i) {

        int fd = loop->timers_available.timers[i].fd;
        void *tdata = loop->timers_available.timers[i].tdata;

        if (-1 < fd)
            close(fd);

        if (0 != tdata)
            free(tdata);
    }

    /* And prevent caching again */
    loop->timers_available.current = loop->timers_available.size;

    for (size_t i = 0; i < loop->callbacks_size; ++i) {

        int fd = loop->callbacks[i].fd;

        if (0 > fd)
            continue;

        if (callback_for_timer == loop->callbacks[i].callback) {

            release_timer_fd_unsafe(loop, fd, 0);
            continue;
        }

        if (release_fd_unsafe(loop, fd, 0)) {
            close(fd);
        }
    }
}

/*---------------------------------------------------------------------------*/

static ov_event_loop *impl_event_loop_linux_free(ov_event_loop *self) {

    Loop *loop = cast_to_loop(self);
    if (!loop)
        goto error;

    // no signal handler stops this loop any more
    ov_event_loop_forget(self);

    self = 0;

    // MUST NOT be called while the loop runs or other threads use it
    atomic_store(&loop->running, false);

    if (0 != loop->callbacks) {

        close_all_sockets(loop);
        free(loop->callbacks);
        loop->callbacks = 0;
    }

    if (-1 < loop->epoll_fd) {
        close(loop->epoll_fd);
        loop->epoll_fd = -1;
    }

    if (0 != loop->timers_available.timers) {

        free(loop->timers_available.timers);
    }

    free(loop->timer_index.ids);
    free(loop->timer_index.fds);
    free(loop->timer_heap.items);

    OV_ASSERT(0 > loop->epoll_fd);

    if (loop->lock_initialized) {
        pthread_cond_destroy(&loop->idle);
        pthread_mutex_destroy(&loop->lock);
    }

    loop->public.magic_byte = 0;
    loop->public.type = 0;
    free(loop);

    loop = 0;

    return 0;

error:
    return self;
}

/******************************************************************************
-                                RUN CONTROL
 ******************************************************************************/

static bool impl_event_loop_linux_is_running(const ov_event_loop *self) {

    Loop *loop = cast_to_loop(self);
    if (!loop)
        return false;

    return atomic_load(&loop->running);
}

/*----------------------------------------------------------------------------*/

static bool impl_event_loop_linux_stop(ov_event_loop *self) {

    Loop *loop = cast_to_loop(self);
    if (!loop)
        return false;

    // async-signal-safe, no lock
    atomic_store(&loop->stop, true);
    atomic_store(&loop->running, false);

    return wakeup_unsafe(loop);
}

/*---------------------------------------------------------------------------*/

static bool impl_event_loop_linux_run(ov_event_loop *self, uint64_t max_usecs) {

    struct epoll_event ready_events[MAX_NO_READY_EVENTS] = {0};

    Loop *loop = cast_to_loop(self);

    if (0 == loop)
        goto error;

    /* OV_RUN_ONCE is one look at the events which are pending, without
     * waiting. It was run as 1000 usec: with less than 1 ms left when
     * the loop was entered nothing was looked at, otherwise it waited
     * up to 1 ms and MAY have looked several times. */
    const bool once = (OV_RUN_ONCE == max_usecs);

    if (1000 > max_usecs)
        max_usecs = 1000;

    int epfs = loop->epoll_fd;

    if (0 > epfs) {
        ov_log_error("epoll not initialized properly");
        goto error;
    }

    /* One run at a time. A run started within a callback, or by a second
     * thread, used the state of the run in progress: when it returned,
     * the outer run(2 s) ended with it. */

    pthread_mutex_lock(&loop->lock);

    if (loop->dispatch.running) {
        pthread_mutex_unlock(&loop->lock);
        ov_log_error("EVENTLOOP is running, run refused");
        return false;
    }

    loop->dispatch.thread = pthread_self();
    loop->dispatch.running = true;
    atomic_store(&loop->running, true);
    if (atomic_exchange(&loop->stop, false)) {
        atomic_store(&loop->running, false);
        loop->dispatch.running = false;
        pthread_mutex_unlock(&loop->lock);
        return true;
    }
    pthread_mutex_unlock(&loop->lock);

    uint64_t start_usecs = ov_time_get_current_time_usecs();

    bool retry_once = false;
    bool time_is_over = false; // running was set to false by the time, not stop

    do {

        retry_once = false;
        int timeout_msecs = 0;

        if (!once) {

            timeout_msecs = get_rel_timeout_msecs(start_usecs, max_usecs);

            if (0 == timeout_msecs) {
                time_is_over = atomic_exchange(&loop->running, false);
                break;
            }
        }

        int num_ready =
            epoll_wait(epfs, ready_events, MAX_NO_READY_EVENTS, timeout_msecs);

        if (0 > num_ready) {
            if (EINTR == errno) {
                if (once && atomic_load(&loop->running)) {
                    retry_once = true;
                }
                continue;
            }
            char errbuf[128] = {0};
            ov_log_error("I/O error occured: %s\n",
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            goto stopped;
        }

        if (0 <= loop->public.log_fd) {
            dprintf(loop->public.log_fd, "epoll: Ready events: %i\n",
                    num_ready);
        }

        order_timer_events(loop, ready_events, (size_t)num_ready);

        for (size_t r = 0; r < (size_t)num_ready; ++r) {

            // stopped by a callback: the others are left for the next run
            if (!atomic_load(&loop->running))
                break;

            log_epoll_event(loop->public.log_fd, &ready_events[r]);
            trigger_callback(loop, &ready_events[r]);
        }

        if (once)
            atomic_store(&loop->running, false);

    } while (retry_once || atomic_load(&loop->running));

    /* Not if the time was over: a stop() which came at the very end is the one of
     * the next run, as one which comes after the end. It was lost. */
    if (!time_is_over)
        atomic_store(&loop->stop, false);

    pthread_mutex_lock(&loop->lock);
    loop->dispatch.running = false;
    pthread_mutex_unlock(&loop->lock);

    return true;

stopped:

    // is_running() stayed true after a failed run
    atomic_store(&loop->running, false);

    pthread_mutex_lock(&loop->lock);
    loop->dispatch.running = false;
    pthread_mutex_unlock(&loop->lock);

error:

    return false;
}

/******************************************************************************
-                             CALLBACK HANDLING
 ******************************************************************************/

static bool impl_event_loop_linux_callback_set(
    ov_event_loop *self, int fd, uint8_t events, void *data,
    bool (*callback)(int socket_fd, uint8_t events, void *data)) {

    Loop *loop = cast_to_loop(self);

    if (0 == loop)
        goto error;

    /* Sockets only (ov_socket_ensure_nonblocking checks the type). The
     * pending error of the socket was read here (SO_ERROR), which clears
     * it: the error of a connect which failed was lost for the callback.
     *
     * On error the socket stays the caller's, who closes it. It was closed
     * here, and a second time by the caller, which then MAY have been the
     * fd of someone else. A socket which is still registered when the
     * loop is freed is closed by the loop. */
    if ((0 > fd) || !ov_socket_ensure_nonblocking(fd)) {
        ov_log_error("Cannot register fd %i: no socket", fd);
        goto error;
    }

    uint32_t epoll_events = to_epoll_flags(events);

    if (0 == epoll_events)
        goto error;

    pthread_mutex_lock(&loop->lock);

    /* max.sockets on its own, as max.timers: more sockets than configured took
     * the room of the timers (2 are the wakeup sockets of the loop) */
    const struct callback *known = get_callback_for_fd_unsafe(loop, fd);
    const size_t timers = loop->timer_index.used;
    const size_t sockets =
        (loop->registered > timers) ? loop->registered - timers : 0;

    if ((!known || (fd != known->fd)) &&
        (sockets >= loop->config.max.sockets + 2)) {
        ov_log_error("Loop is full: %zu sockets registered", sockets - 2);
        pthread_mutex_unlock(&loop->lock);
        goto error;
    }

    bool ok = register_fd_with_epoll(loop, fd, epoll_events, data, callback);
    pthread_mutex_unlock(&loop->lock);

    return ok;

error:

    return false;
}

/*------------------------------------------------------------------*/

static bool impl_event_loop_linux_callback_unset(ov_event_loop *self, int fd,
                                                 void **userdata) {

    Loop *loop = cast_to_loop(self);

    if (0 == loop)
        goto error;

    if (0 > fd)
        goto error;

    // not registered: no data, the pointer was left as it was
    if (0 != userdata)
        *userdata = 0;

    pthread_mutex_lock(&loop->lock);

    /* A timer fd or internal wakeup fd is no socket of the caller: the fd of
     * a socket which was closed MAY be the one of a timer now, or a caller
     * may pass an internal wakeup fd. Released here, the timer or wakeup
     * channel was broken. Not registered as a caller socket: nothing to do. */
    struct callback *cb = get_callback_for_fd_unsafe(loop, fd);

    if (cb && (fd == cb->fd) &&
        ((callback_for_timer == cb->callback) ||
         (read_and_drop == cb->callback))) {

        pthread_mutex_unlock(&loop->lock);
        ov_log_debug("unset of fd %i ignored: internal loop fd", fd);
        return true;
    }

    /* After unset the callback is neither running nor called again. The
     * registration is removed first, see wait_for_callback_unsafe. */
    bool ok = release_fd_unsafe(loop, fd, userdata);
    wait_for_callback_unsafe(loop, fd, OV_TIMER_INVALID);

    pthread_mutex_unlock(&loop->lock);

    return ok;

error:

    return false;
}

/*------------------------------------------------------------------*/

static uint32_t impl_event_loop_linux_timer_set(ov_event_loop *self,
                                                uint64_t relative_usec, void *data,
                                                bool (*callback)(uint32_t id,
                                                                 void *data)) {
    Loop *loop = cast_to_loop(self);
    int timer_fd = -1;
    struct timer_data *tdata = 0;
    bool registered = false;

    if ((0 == loop) || (0 == callback)) {
        return OV_TIMER_INVALID;
    }

    if (0 == relative_usec) {
        /* Setting 0 would disable timer ... */
        relative_usec = 1;
    }

    pthread_mutex_lock(&loop->lock);

    /* max.timers on its own: sockets and timers share the registrations
     * (max_callbacks), the timers took the room of the sockets */
    if (loop->timer_index.used >= loop->config.max.timers) {
        ov_log_error("Loop is full: %zu timers set", loop->timer_index.used);
        pthread_mutex_unlock(&loop->lock);
        return OV_TIMER_INVALID;
    }

    if (!acquire_timer_data_unsafe(loop, &timer_fd, &tdata) ||
        (0 > timer_fd) || (0 == tdata)) {
        ov_log_error("could not acquire a new timer");
        goto error;
    }

    uint64_t sec = relative_usec / 1000 / 1000;
    uint64_t usec = relative_usec - 1000 * 1000 * sec;

    /* Clamp to signed time_t range so timerfd_settime does not fail with EINVAL
     * for huge relative_usec values (e.g. OV_RUN_MAX). */
    const uint64_t max_sec = (uint64_t)INT_MAX;
    if (sec > max_sec) {
        sec = max_sec;
        usec = 0;
    }

    struct itimerspec tspec = {0};

    tspec.it_value.tv_sec = (time_t)sec;
    tspec.it_value.tv_nsec = (long)(1000 * usec);

    tspec.it_interval.tv_nsec = TIMER_NAGGING_INTERVAL_USEC * 1000;

    // (no wrap: the sum is checked against UINT64_MAX first)
    uint64_t now_usec = ov_time_get_current_time_usecs();

    tdata->deadline_usec = (relative_usec > UINT64_MAX - now_usec)
                               ? UINT64_MAX
                               : now_usec + relative_usec;

    tdata->magic_bytes = TIMER_DATA_MAGIC_BYTES;
    tdata->id = next_timer_id_unsafe(loop);
    tdata->data = data;
    tdata->callback = callback;
    tdata->fd = timer_fd;
    tdata->heap_pos = TIMER_NOT_IN_HEAP;
    tdata->batch = 0;

    if (!register_fd_with_epoll(loop, timer_fd, EPOLLIN, tdata,
                                callback_for_timer)) {

        ov_log_error("Could not register timer fd with epoll");
        goto error;
    }

    registered = true;

    if (!timer_index_insert_unsafe(loop, tdata->id, timer_fd) ||
        !timer_heap_insert_unsafe(loop, tdata))
        goto error;

    if (0 != timerfd_settime(timer_fd, 0, &tspec, 0)) {

        ov_log_error("Could not set time on timer");
        goto error;
    }

    uint32_t id = tdata->id;
    pthread_mutex_unlock(&loop->lock);

    return id;

error:

    if (0 == loop)
        return OV_TIMER_INVALID;

    if (registered) {

        /* release caches fd and tdata for reuse, they must not be closed
         * or freed here */
        release_timer_fd_unsafe(loop, timer_fd, 0);

    } else {

        if (-1 < timer_fd)
            close(timer_fd);

        if (0 != tdata)
            free(tdata);
    }

    pthread_mutex_unlock(&loop->lock);
    return OV_TIMER_INVALID;
}

/*------------------------------------------------------------------*/

static bool impl_event_loop_linux_timer_unset(ov_event_loop *self, uint32_t id,
                                              void **userdata) {

    Loop *loop = cast_to_loop(self);

    if (0 == loop) {
        ov_log_error("called with wrong argument");
        goto error;
    }

    if (OV_TIMER_INVALID == id)
        goto error;

    if (0 != userdata)
        *userdata = 0;

    pthread_mutex_lock(&loop->lock);

    // a firing timer is no longer in the tables, wait until it returned
    wait_for_callback_unsafe(loop, -1, id);

    int fd = timer_fd_for_id_unsafe(loop, id);

    // already fired or unset (or never set): nothing to do
    bool ok = (0 > fd) || release_timer_fd_unsafe(loop, fd, userdata);

    pthread_mutex_unlock(&loop->lock);

    return ok;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

#endif /* linux */