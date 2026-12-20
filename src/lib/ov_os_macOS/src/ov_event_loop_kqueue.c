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
        @file           ov_event_loop_kqueue.c
        @author         Markus Toepfer

        @date           2026-12-10

        @ingroup        ov_event_loop

        @brief          kqueue-based implementation of ov_event_loop for
                        macOS / BSD.

        ------------------------------------------------------------------------
*/
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) ||      \
    defined(__NetBSD__)

#include "../include/ov_event_loop_kqueue.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

/*----------------------------------------------------------------------------*/

static const uint16_t IMPL_KQUEUE_LOOP_TYPE = 0xf002;
static const uint64_t IMPL_TIMER_INVALID_REL = UINT64_MAX;

#define KQUEUE_WAKEUP_IDENT ((uintptr_t)0x57414b45u)
#define KQUEUE_MAX_EVENTS 64
#define KQUEUE_INITIAL_SOCKET_CAP 64
#define KQUEUE_MAX_FD_INDEX 1048576
#define KQUEUE_INITIAL_TIMER_CAP 64
#define KQUEUE_VALID_OV_EVENTS                                                 \
    (OV_EVENT_IO_IN | OV_EVENT_IO_OUT | OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR)

/*----------------------------------------------------------------------------*/

typedef struct {

    int fd; // -1 if slot is unused
    uint8_t events;
    bool has_read;
    bool has_write;
    uintptr_t generation;

    void *data;
    bool (*callback)(int socket_fd, uint8_t events, void *data);

} KqueueSocket;

/*----------------------------------------------------------------------------*/

typedef struct {

    uint32_t id;
    uint64_t absolute_usec;

    void *userdata;
    bool (*callback)(uint32_t id, void *userdata);

} KqueueTimer;

/*----------------------------------------------------------------------------*/

/* Threading: sockets and timers MAY be set and unset from any thread while
 * the loop runs in another one.
 *
 * lock guards sockets, active_sockets, timers, timer_index, last_timer_id,
 * last_generation, and the dispatch state. Callbacks are always invoked
 * without lock held so they MAY set/unset sockets and timers re-entrantly.
 * Unset from another thread waits while that socket's/timer's callback runs:
 * once unset returns, the callback is neither running nor will be called again.
 *
 * running and kq are atomic so stop() is async-signal-safe and never locks. */

typedef struct {

    ov_event_loop public;
    ov_event_loop_config config;

    atomic_bool running;

    /* Stop asked for, maybe before the loop runs: it was lost then, a signal
     * between the setup of a service and its run did not end it */
    atomic_bool stop;
    atomic_int kq;

    pthread_mutex_t lock;
    pthread_cond_t idle;
    bool lock_initialized;

    struct {

        pthread_t thread;
        bool running;
        int socket;      // -1 if no socket callback runs
        uint32_t timer;  // OV_TIMER_INVALID if no timer callback runs
        uint64_t sequence;

    } dispatch;

    KqueueSocket *sockets;
    size_t sockets_cap;
    size_t active_sockets;
    uintptr_t last_generation;

    KqueueTimer *timers;
    size_t timer_cap;
    size_t timer_count;

    struct {

        size_t size; // power of 2
        uint32_t *ids;
        size_t *pos; // heap index for each id

    } timer_index;

    uint32_t last_timer_id;

} KqueueLoop;

/*----------------------------------------------------------------------------*/

static inline KqueueLoop *as_kqueue_loop(const void *x) {

    ov_event_loop *loop = ov_event_loop_cast(x);
    if (!loop || (IMPL_KQUEUE_LOOP_TYPE != loop->type))
        return NULL;

    return (KqueueLoop *)loop;
}

#define AS_KQUEUE_LOOP(x) as_kqueue_loop(x)

/*----------------------------------------------------------------------------*/

static ov_event_loop *impl_kqueue_event_loop_free(ov_event_loop *self);
static bool impl_kqueue_event_loop_is_running(const ov_event_loop *self);
static bool impl_kqueue_event_loop_stop(ov_event_loop *self);
static bool impl_kqueue_event_loop_run(ov_event_loop *self, uint64_t max_usec);

static bool impl_kqueue_event_loop_callback_set(
    ov_event_loop *self, int socket, uint8_t events, void *data,
    bool (*callback)(int socket_fd, uint8_t events, void *data));

static bool impl_kqueue_event_loop_callback_unset(ov_event_loop *self,
                                                  int socket, void **userdata);

static uint32_t
impl_kqueue_event_loop_timer_set(ov_event_loop *self, uint64_t relative_usec,
                                 void *data,
                                 bool (*callback)(uint32_t id, void *data));

static bool impl_kqueue_event_loop_timer_unset(ov_event_loop *self, uint32_t id,
                                               void **userdata);

/*----------------------------------------------------------------------------*/

static bool wakeup_kqueue(KqueueLoop *loop) {

    /* Trigger EVFILT_USER to wake a blocking kevent() call.
     * MUST stay async-signal-safe (called by stop() from signal handlers):
     * no locks, no logging, errno is preserved. */

    int kq = atomic_load(&loop->kq);
    if (kq < 0)
        return false;

    int saved_errno = errno;

    struct kevent kev;
    EV_SET(&kev, KQUEUE_WAKEUP_IDENT, EVFILT_USER, 0, NOTE_TRIGGER, 0, NULL);

    int rc = 0;
    do {
        rc = kevent(kq, &kev, 1, NULL, 0, NULL);
    } while ((-1 == rc) && (EINTR == errno));

    errno = saved_errno;
    return (0 == rc);
}

/*----------------------------------------------------------------------------*/

/* Called with loop->lock held. Waits while the callback currently running
 * for socket (or timer) finishes, unless called from the loop thread itself. */
static void wait_for_callback(KqueueLoop *loop, int socket, uint32_t timer) {

    if (!loop->dispatch.running ||
        pthread_equal(pthread_self(), loop->dispatch.thread))
        return;

    const uint64_t sequence = loop->dispatch.sequence;

    while ((sequence == loop->dispatch.sequence) &&
           (((socket >= 0) && (loop->dispatch.socket == socket)) ||
            ((OV_TIMER_INVALID != timer) &&
             (loop->dispatch.timer == timer)))) {
        pthread_cond_wait(&loop->idle, &loop->lock);
    }
}

/*----------------------------------------------------------------------------*/

/* Called with loop->lock held. Waits until no callback for socket runs, used
 * when replacing an existing socket registration from another thread. */
static void wait_until_idle(KqueueLoop *loop, int socket) {

    if (!loop->dispatch.running ||
        pthread_equal(pthread_self(), loop->dispatch.thread))
        return;

    while ((socket >= 0) && (loop->dispatch.socket == socket))
        pthread_cond_wait(&loop->idle, &loop->lock);
}

/*----------------------------------------------------------------------------*/

/* Called with loop->lock held, right after a callback returned. */
static void callback_done(KqueueLoop *loop) {

    loop->dispatch.socket = -1;
    loop->dispatch.timer = OV_TIMER_INVALID;
    pthread_cond_broadcast(&loop->idle);
}

/*----------------------------------------------------------------------------*/

static bool is_loop_thread_unsafe(const KqueueLoop *loop) {

    return loop->dispatch.running &&
           pthread_equal(pthread_self(), loop->dispatch.thread);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKET TABLE & KQUEUE FILTER MANAGEMENT
 *
 *      ------------------------------------------------------------------------
 */

static bool sockets_ensure_cap_unsafe(KqueueLoop *loop, size_t min_cap) {

    if (min_cap <= loop->sockets_cap)
        return true;

    if (min_cap > KQUEUE_MAX_FD_INDEX)
        return false;

    size_t new_cap =
        (loop->sockets_cap > 0) ? loop->sockets_cap : KQUEUE_INITIAL_SOCKET_CAP;

    while (new_cap < min_cap) {
        if (new_cap > KQUEUE_MAX_FD_INDEX / 2) {
            new_cap = KQUEUE_MAX_FD_INDEX;
            break;
        }
        new_cap *= 2;
    }

    KqueueSocket *grown =
        realloc(loop->sockets, new_cap * sizeof(KqueueSocket));
    if (!grown)
        return false;

    for (size_t i = loop->sockets_cap; i < new_cap; i++) {
        memset(&grown[i], 0, sizeof(KqueueSocket));
        grown[i].fd = -1;
    }

    loop->sockets = grown;
    loop->sockets_cap = new_cap;
    return true;
}

/*----------------------------------------------------------------------------*/

static void kqueue_delete_filter(int kq, int fd, int16_t filter) {

    if ((kq < 0) || (fd < 0))
        return;

    struct kevent kev;
    EV_SET(&kev, (uintptr_t)fd, filter, EV_DELETE, 0, 0, NULL);

    /* Ignore ENOENT / EBADF: kernel already removes filters when fd closed. */
    int rc = 0;
    do {
        rc = kevent(kq, &kev, 1, NULL, 0, NULL);
    } while ((-1 == rc) && (EINTR == errno));
}

/*----------------------------------------------------------------------------*/

static bool kqueue_add_filter(int kq, int fd, int16_t filter,
                              uintptr_t generation, uint16_t extra_flags) {

    if ((kq < 0) || (fd < 0))
        return false;

#ifdef OV_KQUEUE_TEST_FAIL_ADD
    if (OV_KQUEUE_TEST_FAIL_ADD(fd, filter)) {
        errno = ENOMEM;
        return false;
    }
#endif

    struct kevent kev;
    EV_SET(&kev, (uintptr_t)fd, filter,
           (uint16_t)(EV_ADD | EV_ENABLE | extra_flags), 0, 0,
           (void *)generation);

    int rc = 0;
    do {
        rc = kevent(kq, &kev, 1, NULL, 0, NULL);
    } while ((-1 == rc) && (EINTR == errno));

    return (0 == rc);
}

/*----------------------------------------------------------------------------*/

/* Called with loop->lock held. Drops registration and kqueue filters without
 * closing the fd. */
static void release_socket_slot_unsafe(KqueueLoop *loop, int fd) {

    if ((fd < 0) || ((size_t)fd >= loop->sockets_cap))
        return;

    KqueueSocket *slot = &loop->sockets[fd];
    if (slot->fd < 0)
        return;

    int kq = atomic_load(&loop->kq);

    if (slot->has_read)
        kqueue_delete_filter(kq, fd, EVFILT_READ);
    if (slot->has_write)
        kqueue_delete_filter(kq, fd, EVFILT_WRITE);

    slot->fd = -1;
    slot->events = 0;
    slot->has_read = false;
    slot->has_write = false;
    slot->data = NULL;
    slot->callback = NULL;
    slot->generation = ++loop->last_generation;

    if (loop->active_sockets > 0)
        loop->active_sockets--;
}

/*----------------------------------------------------------------------------*/

/* Called with loop->lock held when modifying an existing socket registration
 * fails. Restores the previous working kernel filters and preserves slot; if
 * restoration itself fails (e.g. kqueue or socket closed), releases the slot
 * so the table does not keep a dead registration. */
static void rollback_socket_slot_unsafe(KqueueLoop *loop, int kq, int socket,
                                        bool added_read,
                                        uint16_t attempted_read_flags) {

    KqueueSocket *slot = &loop->sockets[socket];
    bool restored = true;

    if (added_read && !slot->has_read)
        kqueue_delete_filter(kq, socket, EVFILT_READ);

    if (slot->has_read) {
        uint16_t old_read_flags =
            (0 == (slot->events & OV_EVENT_IO_IN)) ? EV_CLEAR : 0;

        /* If EVFILT_READ was reinstalled with a different edge/level mode,
         * remove it before re-adding so the previous EV_CLEAR state applies. */
        if (added_read && (old_read_flags != attempted_read_flags))
            kqueue_delete_filter(kq, socket, EVFILT_READ);

        if (!kqueue_add_filter(kq, socket, EVFILT_READ, slot->generation,
                               old_read_flags)) {
            restored = false;
        }
    }

    if (restored && slot->has_write) {
        if (!kqueue_add_filter(kq, socket, EVFILT_WRITE, slot->generation, 0)) {
            restored = false;
        }
    }

    if (!restored)
        release_socket_slot_unsafe(loop, socket);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      INDEXED MIN-HEAP FOR TIMERS (O(log N) set/unset, O(1) next deadline)
 *
 *      ------------------------------------------------------------------------
 */

static size_t timer_index_home(uint32_t id, size_t size) {

    return ((size_t)id * 2654435761u) & (size - 1);
}

/*----------------------------------------------------------------------------*/

static bool timer_index_grow_unsafe(KqueueLoop *loop) {

    if (loop->timer_index.size > (SIZE_MAX / (2 * sizeof(size_t))))
        return false;

    size_t new_size =
        (0 == loop->timer_index.size) ? 64 : (2 * loop->timer_index.size);

    uint32_t *ids = calloc(new_size, sizeof(uint32_t));
    size_t *pos = calloc(new_size, sizeof(size_t));

    if (!ids || !pos) {
        free(ids);
        free(pos);
        return false;
    }

    for (size_t i = 0; i < loop->timer_index.size; i++) {

        uint32_t id = loop->timer_index.ids[i];
        if (OV_TIMER_INVALID == id)
            continue;

        size_t j = timer_index_home(id, new_size);
        while (OV_TIMER_INVALID != ids[j])
            j = (j + 1) & (new_size - 1);

        ids[j] = id;
        pos[j] = loop->timer_index.pos[i];
    }

    free(loop->timer_index.ids);
    free(loop->timer_index.pos);

    loop->timer_index.ids = ids;
    loop->timer_index.pos = pos;
    loop->timer_index.size = new_size;
    return true;
}

/*----------------------------------------------------------------------------*/

static size_t timer_index_find_slot_unsafe(const KqueueLoop *loop,
                                           uint32_t id) {

    size_t size = loop->timer_index.size;
    if ((0 == size) || (OV_TIMER_INVALID == id))
        return size;

    size_t j = timer_index_home(id, size);
    while (OV_TIMER_INVALID != loop->timer_index.ids[j]) {
        if (id == loop->timer_index.ids[j])
            return j;
        j = (j + 1) & (size - 1);
    }

    return size;
}

/*----------------------------------------------------------------------------*/

static bool timer_index_put_unsafe(KqueueLoop *loop, uint32_t id,
                                   size_t heap_pos) {

    if ((0 == loop->timer_index.size) ||
        (2 * (loop->timer_count + 1) > loop->timer_index.size)) {
        if (!timer_index_grow_unsafe(loop))
            return false;
    }

    size_t mask = loop->timer_index.size - 1;
    size_t j = timer_index_home(id, loop->timer_index.size);
    while (OV_TIMER_INVALID != loop->timer_index.ids[j]) {
        if (id == loop->timer_index.ids[j]) {
            loop->timer_index.pos[j] = heap_pos;
            return true;
        }
        j = (j + 1) & mask;
    }

    loop->timer_index.ids[j] = id;
    loop->timer_index.pos[j] = heap_pos;
    return true;
}

/*----------------------------------------------------------------------------*/

static void timer_index_update_unsafe(KqueueLoop *loop, uint32_t id,
                                      size_t heap_pos) {

    size_t slot = timer_index_find_slot_unsafe(loop, id);
    if (slot < loop->timer_index.size)
        loop->timer_index.pos[slot] = heap_pos;
}

/*----------------------------------------------------------------------------*/

/* Backward-shift deletion: keeps linear probing chains intact without
 * tombstones. */
static void timer_index_del_unsafe(KqueueLoop *loop, uint32_t id) {

    size_t size = loop->timer_index.size;
    size_t slot = timer_index_find_slot_unsafe(loop, id);
    if (slot >= size)
        return;

    size_t mask = size - 1;
    size_t gap = slot;
    size_t cur = (gap + 1) & mask;

    while (OV_TIMER_INVALID != loop->timer_index.ids[cur]) {

        size_t home = timer_index_home(loop->timer_index.ids[cur], size);
        bool between = (gap <= cur) ? ((home > gap) && (home <= cur))
                                    : ((home > gap) || (home <= cur));

        if (!between) {
            loop->timer_index.ids[gap] = loop->timer_index.ids[cur];
            loop->timer_index.pos[gap] = loop->timer_index.pos[cur];
            gap = cur;
        }

        cur = (cur + 1) & mask;
    }

    loop->timer_index.ids[gap] = OV_TIMER_INVALID;
    loop->timer_index.pos[gap] = 0;
}

/*----------------------------------------------------------------------------*/

static void timer_heap_swap_unsafe(KqueueLoop *loop, size_t a, size_t b) {

    if (a == b)
        return;

    KqueueTimer tmp = loop->timers[a];
    loop->timers[a] = loop->timers[b];
    loop->timers[b] = tmp;

    timer_index_update_unsafe(loop, loop->timers[a].id, a);
    timer_index_update_unsafe(loop, loop->timers[b].id, b);
}

/*----------------------------------------------------------------------------*/

static void timer_heap_sift_up_unsafe(KqueueLoop *loop, size_t idx) {

    while (idx > 0) {
        size_t parent = (idx - 1) / 2;
        if (loop->timers[idx].absolute_usec >=
            loop->timers[parent].absolute_usec)
            break;
        timer_heap_swap_unsafe(loop, idx, parent);
        idx = parent;
    }
}

/*----------------------------------------------------------------------------*/

static void timer_heap_sift_down_unsafe(KqueueLoop *loop, size_t idx) {

    while (true) {
        size_t left = 2 * idx + 1;
        size_t right = left + 1;
        size_t smallest = idx;

        if ((left < loop->timer_count) &&
            (loop->timers[left].absolute_usec <
             loop->timers[smallest].absolute_usec)) {
            smallest = left;
        }

        if ((right < loop->timer_count) &&
            (loop->timers[right].absolute_usec <
             loop->timers[smallest].absolute_usec)) {
            smallest = right;
        }

        if (smallest == idx)
            break;

        timer_heap_swap_unsafe(loop, idx, smallest);
        idx = smallest;
    }
}

/*----------------------------------------------------------------------------*/

static bool timer_heap_push_unsafe(KqueueLoop *loop, KqueueTimer timer) {

    if (loop->timer_count >= loop->config.max.timers)
        return false;

    if (loop->timer_count >= loop->timer_cap) {
        if (loop->timer_cap > (SIZE_MAX / (2 * sizeof(KqueueTimer))))
            return false;
        size_t new_cap =
            (loop->timer_cap > 0) ? (loop->timer_cap * 2) : KQUEUE_INITIAL_TIMER_CAP;
        if (new_cap > loop->config.max.timers)
            new_cap = loop->config.max.timers;
        if (new_cap > (SIZE_MAX / sizeof(KqueueTimer)))
            return false;

        KqueueTimer *grown =
            realloc(loop->timers, new_cap * sizeof(KqueueTimer));
        if (!grown)
            return false;

        loop->timers = grown;
        loop->timer_cap = new_cap;
    }

    size_t idx = loop->timer_count;
    if (!timer_index_put_unsafe(loop, timer.id, idx))
        return false;

    loop->timers[idx] = timer;
    loop->timer_count++;
    timer_heap_sift_up_unsafe(loop, idx);
    return true;
}

/*----------------------------------------------------------------------------*/

static void timer_heap_remove_at_unsafe(KqueueLoop *loop, size_t idx) {

    if (idx >= loop->timer_count)
        return;

    uint32_t removed_id = loop->timers[idx].id;
    timer_index_del_unsafe(loop, removed_id);

    loop->timer_count--;

    if (idx < loop->timer_count) {
        loop->timers[idx] = loop->timers[loop->timer_count];
        timer_index_update_unsafe(loop, loop->timers[idx].id, idx);

        if ((idx > 0) && (loop->timers[idx].absolute_usec <
                          loop->timers[(idx - 1) / 2].absolute_usec)) {
            timer_heap_sift_up_unsafe(loop, idx);
        } else {
            timer_heap_sift_down_unsafe(loop, idx);
        }
    }
}

/*----------------------------------------------------------------------------*/

static uint32_t next_timer_id_unsafe(KqueueLoop *loop) {

    do {
        loop->last_timer_id++;
    } while ((OV_TIMER_INVALID == loop->last_timer_id) ||
             (timer_index_find_slot_unsafe(loop, loop->last_timer_id) <
              loop->timer_index.size));

    return loop->last_timer_id;
}

/*----------------------------------------------------------------------------*/

/* Called with loop->lock held.
 * Returns true and populates *out_ts for a finite wait, or false for an
 * unbounded wait (timeout = NULL in kevent()). */
static bool calculate_timeout_unsafe(const KqueueLoop *loop,
                                     uint64_t start_usec, uint64_t max_usec,
                                     uint64_t now_usec,
                                     struct timespec *out_ts) {

    if (max_usec == OV_RUN_ONCE) {
        out_ts->tv_sec = 0;
        out_ts->tv_nsec = 0;
        return true;
    }

    bool has_limit = false;
    uint64_t next_usec = UINT64_MAX;

    if (max_usec != OV_RUN_MAX) {
        uint64_t elapsed =
            (now_usec >= start_usec) ? (now_usec - start_usec) : 0;
        if (elapsed >= max_usec) {
            out_ts->tv_sec = 0;
            out_ts->tv_nsec = 0;
            return true;
        }
        next_usec = max_usec - elapsed;
        has_limit = true;
    }

    if (loop->timer_count > 0) {
        uint64_t earliest = loop->timers[0].absolute_usec;
        if (earliest <= now_usec) {
            out_ts->tv_sec = 0;
            out_ts->tv_nsec = 0;
            return true;
        }
        uint64_t delta = earliest - now_usec;
        if (!has_limit || (delta < next_usec)) {
            next_usec = delta;
            has_limit = true;
        }
    }

    if (!has_limit)
        return false;

    /* macOS kevent() rejects tv_sec > 100000000 with EINVAL; sleep in 24h
     * slices for distant deadlines. */
    const uint64_t max_slice_usec = 86400ULL * 1000000ULL;
    if (next_usec > max_slice_usec)
        next_usec = max_slice_usec;

    out_ts->tv_sec = (time_t)(next_usec / 1000000ULL);
    out_ts->tv_nsec = (long)((next_usec % 1000000ULL) * 1000ULL);
    return true;
}

/*----------------------------------------------------------------------------*/

static void call_timer_callbacks(KqueueLoop *loop) {

    uint64_t now = ov_time_get_current_time_usecs();

    pthread_mutex_lock(&loop->lock);

    while (atomic_load(&loop->running) &&
           (loop->timer_count > 0) &&
           (loop->timers[0].absolute_usec <= now)) {

        KqueueTimer timer = loop->timers[0];
        timer_heap_remove_at_unsafe(loop, 0);

        loop->dispatch.timer = timer.id;
        loop->dispatch.sequence++;

        pthread_mutex_unlock(&loop->lock);

        timer.callback(timer.id, timer.userdata);

        pthread_mutex_lock(&loop->lock);
        callback_done(loop);
    }

    pthread_mutex_unlock(&loop->lock);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LIFECYCLE & PUBLIC INTERFACE IMPLEMENTATION
 *
 *      ------------------------------------------------------------------------
 */

static bool kqueue_loop_init(KqueueLoop *loop, ov_event_loop_config config) {

    if (!loop)
        goto error;

    memset(loop, 0, sizeof(KqueueLoop));
    atomic_init(&loop->running, false);
    atomic_init(&loop->stop, false);
    atomic_init(&loop->kq, -1);

    config = ov_event_loop_config_adapt_to_runtime(config);
    if ((config.max.sockets < 1) || (config.max.timers < 1)) {
        ov_log_error("kqueue eventloop config not supported");
        goto error;
    }

    loop->config = config;

    if (0 != pthread_mutex_init(&loop->lock, NULL))
        goto error;

    if (0 != pthread_cond_init(&loop->idle, NULL)) {
        pthread_mutex_destroy(&loop->lock);
        goto error;
    }
    loop->lock_initialized = true;
    loop->dispatch.socket = -1;
    loop->dispatch.timer = OV_TIMER_INVALID;

    char errbuf[128] = {0};
    int kq = kqueue();
    if (kq < 0) {
        ov_log_error("Failed to create kqueue: %s",
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error;
    }

    if (0 > fcntl(kq, F_SETFD, FD_CLOEXEC)) {
        ov_log_error("Failed to set FD_CLOEXEC on kqueue: %s",
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        close(kq);
        goto error;
    }

    /* Register native EVFILT_USER wakeup event (zero extra FDs). */
    struct kevent wakeup_ev;
    EV_SET(&wakeup_ev, KQUEUE_WAKEUP_IDENT, EVFILT_USER, EV_ADD | EV_CLEAR, 0,
           0, NULL);
    int kq_rc = 0;
    do {
        kq_rc = kevent(kq, &wakeup_ev, 1, NULL, 0, NULL);
    } while ((0 > kq_rc) && (EINTR == errno));
    if (0 != kq_rc) {
        ov_log_error("Failed to register EVFILT_USER on kqueue: %s",
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        close(kq);
        goto error;
    }

    atomic_store(&loop->kq, kq);

    size_t initial_sockets = (config.max.sockets < KQUEUE_INITIAL_SOCKET_CAP)
                                 ? config.max.sockets
                                 : KQUEUE_INITIAL_SOCKET_CAP;
    if (!sockets_ensure_cap_unsafe(loop, initial_sockets))
        goto error;

    loop->public.magic_byte = OV_EVENT_LOOP_MAGIC_BYTE;
    loop->public.type = IMPL_KQUEUE_LOOP_TYPE;
    loop->public.log_fd = -1;

    loop->public.free = impl_kqueue_event_loop_free;
    loop->public.is_running = impl_kqueue_event_loop_is_running;
    loop->public.stop = impl_kqueue_event_loop_stop;
    loop->public.run = impl_kqueue_event_loop_run;

    loop->public.callback.set = impl_kqueue_event_loop_callback_set;
    loop->public.callback.unset = impl_kqueue_event_loop_callback_unset;

    loop->public.timer.set = impl_kqueue_event_loop_timer_set;
    loop->public.timer.unset = impl_kqueue_event_loop_timer_unset;

    ov_log_debug("kqueue eventloop initialized (max sockets %" PRIu32
                 ", max timers %" PRIu32 ")",
                 config.max.sockets, config.max.timers);
    return true;

error:
    if (loop) {
        int kq_err = atomic_exchange(&loop->kq, -1);
        if (kq_err >= 0)
            close(kq_err);

        free(loop->sockets);
        loop->sockets = NULL;
        free(loop->timers);
        loop->timers = NULL;
        free(loop->timer_index.ids);
        loop->timer_index.ids = NULL;
        free(loop->timer_index.pos);
        loop->timer_index.pos = NULL;

        if (loop->lock_initialized) {
            pthread_cond_destroy(&loop->idle);
            pthread_mutex_destroy(&loop->lock);
            loop->lock_initialized = false;
        }
    }
    return false;
}

/*----------------------------------------------------------------------------*/

ov_event_loop *ov_event_loop_kqueue(ov_event_loop_config config) {

    KqueueLoop *loop = calloc(1, sizeof(KqueueLoop));
    if (!loop)
        return NULL;

    if (kqueue_loop_init(loop, config))
        return (ov_event_loop *)loop;

    free(loop);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_event_loop *impl_kqueue_event_loop_free(ov_event_loop *self) {

    if (!self)
        return NULL;

    KqueueLoop *loop = AS_KQUEUE_LOOP(self);
    if (!loop)
        return self;

    ov_event_loop_forget(self);

    atomic_store(&loop->running, false);

    int kq = atomic_exchange(&loop->kq, -1);

    /* Close all sockets still registered with the loop (contract). */
    for (size_t i = 0; i < loop->sockets_cap; i++) {
        if (loop->sockets[i].fd >= 0) {
            close(loop->sockets[i].fd);
            loop->sockets[i].fd = -1;
        }
    }

    if (kq >= 0)
        close(kq);

    if (loop->lock_initialized) {
        pthread_cond_destroy(&loop->idle);
        pthread_mutex_destroy(&loop->lock);
        loop->lock_initialized = false;
    }

    free(loop->sockets);
    free(loop->timers);
    free(loop->timer_index.ids);
    free(loop->timer_index.pos);
    loop->public.magic_byte = 0;
    loop->public.type = 0;
    free(loop);

    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool impl_kqueue_event_loop_is_running(const ov_event_loop *self) {

    KqueueLoop *loop = AS_KQUEUE_LOOP(self);
    if (!loop)
        return false;

    return atomic_load(&loop->running);
}

/*----------------------------------------------------------------------------*/

static bool impl_kqueue_event_loop_stop(ov_event_loop *self) {

    KqueueLoop *loop = AS_KQUEUE_LOOP(self);
    if (!loop)
        return false;

    /* async-signal-safe, no locks */
    atomic_store(&loop->stop, true);
    atomic_store(&loop->running, false);
    return wakeup_kqueue(loop);
}

/*----------------------------------------------------------------------------*/

static bool impl_kqueue_event_loop_run(ov_event_loop *self, uint64_t max_usec) {

    KqueueLoop *loop = AS_KQUEUE_LOOP(self);
    if (!loop)
        return false;

    int kq = atomic_load(&loop->kq);
    if (kq < 0)
        return false;

    /* One run at a time (reject nested or concurrent runs). */
    pthread_mutex_lock(&loop->lock);
    if (loop->dispatch.running) {
        pthread_mutex_unlock(&loop->lock);
        ov_log_error("kqueue EVENTLOOP is running, run refused");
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

    const uint64_t start = ov_time_get_current_time_usecs();
    struct kevent events[KQUEUE_MAX_EVENTS];
    bool retry_once = false;
    bool time_is_over = false; // running was set to false by the time, not stop

    do {
        retry_once = false;
        uint64_t now = ov_time_get_current_time_usecs();
        struct timespec ts = {0};

        pthread_mutex_lock(&loop->lock);
        bool has_ts =
            calculate_timeout_unsafe(loop, start, max_usec, now, &ts);
        pthread_mutex_unlock(&loop->lock);

        int nev = kevent(kq, NULL, 0, events, KQUEUE_MAX_EVENTS,
                         has_ts ? &ts : NULL);
        int kev_err = (nev < 0) ? errno : 0;

        call_timer_callbacks(loop);

        if (nev > 0) {

            for (int i = 0; i < nev; i++) {

                if (!atomic_load(&loop->running))
                    break;

                const struct kevent *ev = &events[i];

                if (EVFILT_USER == ev->filter)
                    continue;

                int fd = (int)ev->ident;
                uintptr_t ev_gen = (uintptr_t)ev->udata;

                pthread_mutex_lock(&loop->lock);

                if ((fd < 0) || ((size_t)fd >= loop->sockets_cap)) {
                    pthread_mutex_unlock(&loop->lock);
                    continue;
                }

                KqueueSocket *slot = &loop->sockets[fd];
                if ((slot->fd != fd) || (slot->generation != ev_gen) ||
                    !slot->callback) {
                    pthread_mutex_unlock(&loop->lock);
                    continue;
                }

                uint8_t ov_events = 0;
                bool hangup = false;

                if (EVFILT_READ == ev->filter) {

                    if (slot->events & OV_EVENT_IO_IN)
                        ov_events |= OV_EVENT_IO_IN;

                    if (ev->flags & EV_EOF) {
                        ov_events |= OV_EVENT_IO_CLOSE;
                        if (0 != ev->fflags)
                            ov_events |= OV_EVENT_IO_ERR;

                        /* Only release on EOF once no buffered bytes remain
                         * (or caller did not ask for IO_IN). */
                        if ((0 == ev->data) || !(slot->events & OV_EVENT_IO_IN))
                            hangup = true;
                    }

                } else if (EVFILT_WRITE == ev->filter) {

                    if (slot->events & OV_EVENT_IO_OUT)
                        ov_events |= OV_EVENT_IO_OUT;

                    if (ev->flags & EV_EOF) {
                        ov_events |= OV_EVENT_IO_CLOSE;
                        if (0 != ev->fflags)
                            ov_events |= OV_EVENT_IO_ERR;

                        if (slot->events & OV_EVENT_IO_IN) {
                            /* Disarm only EVFILT_WRITE so EVFILT_READ can
                             * finish draining buffered peer data without
                             * spinning on write EOF. */
                            struct kevent del_wr;
                            EV_SET(&del_wr, (uintptr_t)fd, EVFILT_WRITE,
                                   EV_DELETE, 0, 0, NULL);
                            while ((-1 ==
                                    kevent(kq, &del_wr, 1, NULL, 0, NULL)) &&
                                   (EINTR == errno)) {
                            }
                            slot->has_write = false;
                            slot->events &= (uint8_t)(~OV_EVENT_IO_OUT);
                        } else {
                            hangup = true;
                        }
                    }
                }

                if (ev->flags & EV_ERROR)
                    ov_events |= OV_EVENT_IO_ERR;

                if (0 == ov_events) {
                    pthread_mutex_unlock(&loop->lock);
                    continue;
                }

                bool (*cb)(int, uint8_t, void *) = slot->callback;
                void *cb_data = slot->data;

                loop->dispatch.socket = fd;
                loop->dispatch.sequence++;

                pthread_mutex_unlock(&loop->lock);

                cb(fd, ov_events, cb_data);

                pthread_mutex_lock(&loop->lock);
                callback_done(loop);

                /* After hangup (EOF with no unread bytes), release the
                 * registration unless the callback already unset or replaced
                 * it, preventing 100% CPU spin. The fd itself stays open. */
                if (hangup && ((size_t)fd < loop->sockets_cap) &&
                    (loop->sockets[fd].fd == fd) &&
                    (loop->sockets[fd].generation == ev_gen)) {
                    release_socket_slot_unsafe(loop, fd);
                }

                pthread_mutex_unlock(&loop->lock);
            }

        } else if (nev < 0) {

            if (EINTR != kev_err) {
                char errbuf[128] = {0};
                ov_log_error("kevent failed errno %i|%s", kev_err,
                             ov_arch_strerror(kev_err, errbuf, sizeof(errbuf)));
                goto error;
            }
            if ((OV_RUN_ONCE == max_usec) && atomic_load(&loop->running)) {
                retry_once = true;
                continue;
            }
        }

        if (OV_RUN_ONCE == max_usec) {
            atomic_store(&loop->running, false);
        } else if (max_usec != OV_RUN_MAX) {
            now = ov_time_get_current_time_usecs();
            if ((now >= start) && (max_usec <= now - start))
                time_is_over = atomic_exchange(&loop->running, false);
        }

    } while (retry_once || atomic_load(&loop->running));

    /* Not if the time was over: a stop() which came at the very end is the one of
     * the next run, as one which comes after the end. It was lost. */
    if (!time_is_over)
        atomic_store(&loop->stop, false);

    pthread_mutex_lock(&loop->lock);
    loop->dispatch.running = false;
    pthread_mutex_unlock(&loop->lock);
    return true;

error:
    atomic_store(&loop->running, false);
    pthread_mutex_lock(&loop->lock);
    loop->dispatch.running = false;
    pthread_mutex_unlock(&loop->lock);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool impl_kqueue_event_loop_callback_set(
    ov_event_loop *self, int socket, uint8_t events, void *data,
    bool (*callback)(int socket_fd, uint8_t events, void *data)) {

    KqueueLoop *loop = AS_KQUEUE_LOOP(self);
    if (!loop || !callback || (socket < 0))
        return false;

    uint8_t valid_events = events & KQUEUE_VALID_OV_EVENTS;
    if (0 == valid_events) {
        ov_log_error("FAILURE callback listening without events is NOT "
                     "SUPPORTED.");
        return false;
    }

    int so_opt = 0;
    socklen_t so_len = sizeof(so_opt);

    /* Validate open socket without consuming SO_ERROR. */
    if (0 != getsockopt(socket, SOL_SOCKET, SO_TYPE, &so_opt, &so_len)) {
        ov_log_error("FAILURE callback listening on invalid socket is NOT "
                     "SUPPORTED.");
        return false;
    }

    if (!ov_socket_ensure_nonblocking(socket))
        return false;

    int kq = atomic_load(&loop->kq);
    if (kq < 0)
        return false;

    /* Decide which kqueue filters are needed. If only CLOSE/ERR are requested,
     * attach EVFILT_READ so EV_EOF / EV_ERROR are still reported. */
    bool want_read = (0 != (valid_events & OV_EVENT_IO_IN)) ||
                     (0 == (valid_events & OV_EVENT_IO_OUT));
    bool want_write = (0 != (valid_events & OV_EVENT_IO_OUT));

    pthread_mutex_lock(&loop->lock);

    if (!sockets_ensure_cap_unsafe(loop, (size_t)socket + 1)) {
        pthread_mutex_unlock(&loop->lock);
        ov_log_error("kqueue EVENTLOOP cannot expand socket table for fd %i",
                     socket);
        return false;
    }

    KqueueSocket *slot = &loop->sockets[socket];
    bool replacing = (slot->fd == socket);

    if (!replacing && (loop->active_sockets >= loop->config.max.sockets)) {
        pthread_mutex_unlock(&loop->lock);
        ov_log_error("kqueue EVENTLOOP out of socket slots");
        return false;
    }

    /* Always wait for any in-flight callback on this fd to finish, even if
     * another thread just unset it before our set call. */
    wait_until_idle(loop, socket);
    slot = &loop->sockets[socket];
    replacing = (slot->fd == socket);
    if (!replacing && (loop->active_sockets >= loop->config.max.sockets)) {
        pthread_mutex_unlock(&loop->lock);
        ov_log_error("kqueue EVENTLOOP out of socket slots");
        return false;
    }

    uintptr_t new_gen = ++loop->last_generation;

    bool added_read = false;
    bool added_write = false;
    uint16_t read_flags = 0;

    if (want_read) {
        /* When caller watches only CLOSE/ERR (not IO_IN), install EVFILT_READ
         * edge-triggered (EV_CLEAR) so incoming peer data without EOF does not
         * cause a 100% CPU busy-spin in kevent(). */
        read_flags = (0 == (valid_events & OV_EVENT_IO_IN)) ? EV_CLEAR : 0;

        /* EV_ADD for a filter which exists keeps its EV_CLEAR as it is. A
         * socket set again with another kind of interest has its filter
         * removed first: from CLOSE only to IO_IN it stayed edge-triggered
         * (data which was not read at once was never reported again), from
         * IO_IN to CLOSE only it stayed level-triggered (unread data kept
         * the loop spinning). */
        bool was_edge = (0 == (slot->events & OV_EVENT_IO_IN));
        bool is_edge = (0 != read_flags);

        if (replacing && slot->has_read && (was_edge != is_edge))
            kqueue_delete_filter(kq, socket, EVFILT_READ);

        if (!kqueue_add_filter(kq, socket, EVFILT_READ, new_gen, read_flags)) {
            int saved_errno = errno;
            if (replacing)
                rollback_socket_slot_unsafe(loop, kq, socket, false,
                                            read_flags);
            pthread_mutex_unlock(&loop->lock);
            char errbuf[128] = {0};
            ov_log_error("kqueue EVFILT_READ failed for fd %i: %s", socket,
                         ov_arch_strerror(saved_errno, errbuf, sizeof(errbuf)));
            return false;
        }
        added_read = true;
    }

    if (want_write) {
        if (!kqueue_add_filter(kq, socket, EVFILT_WRITE, new_gen, 0)) {
            int saved_errno = errno;
            if (replacing) {
                rollback_socket_slot_unsafe(loop, kq, socket, added_read,
                                            read_flags);
            } else if (added_read) {
                kqueue_delete_filter(kq, socket, EVFILT_READ);
            }
            pthread_mutex_unlock(&loop->lock);
            char errbuf[128] = {0};
            ov_log_error("kqueue EVFILT_WRITE failed for fd %i: %s", socket,
                         ov_arch_strerror(saved_errno, errbuf, sizeof(errbuf)));
            return false;
        }
        added_write = true;
    }

    /* Remove old filters no longer needed only after new filters succeed. */
    if (replacing && slot->has_read && !want_read)
        kqueue_delete_filter(kq, socket, EVFILT_READ);
    if (replacing && slot->has_write && !want_write)
        kqueue_delete_filter(kq, socket, EVFILT_WRITE);

    slot->fd = socket;
    slot->events = valid_events;
    slot->has_read = added_read;
    slot->has_write = added_write;
    slot->generation = new_gen;
    slot->data = data;
    slot->callback = callback;

    if (!replacing)
        loop->active_sockets++;

    bool need_wakeup = !is_loop_thread_unsafe(loop);
    pthread_mutex_unlock(&loop->lock);

    if (need_wakeup)
        wakeup_kqueue(loop);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool impl_kqueue_event_loop_callback_unset(ov_event_loop *self,
                                                  int socket, void **userdata) {

    KqueueLoop *loop = AS_KQUEUE_LOOP(self);
    if (!loop || (socket < 0))
        return false;

    if (userdata)
        *userdata = NULL;

    pthread_mutex_lock(&loop->lock);

    if ((size_t)socket < loop->sockets_cap) {
        KqueueSocket *slot = &loop->sockets[socket];
        if (slot->fd == socket) {
            if (userdata)
                *userdata = slot->data;
            release_socket_slot_unsafe(loop, socket);
        }
    }

    /* Wait until any currently running callback for this socket returns. */
    wait_for_callback(loop, socket, OV_TIMER_INVALID);

    bool need_wakeup = !is_loop_thread_unsafe(loop);
    pthread_mutex_unlock(&loop->lock);

    if (need_wakeup)
        wakeup_kqueue(loop);

    return true;
}

/*----------------------------------------------------------------------------*/

static uint32_t
impl_kqueue_event_loop_timer_set(ov_event_loop *self, uint64_t relative_usec,
                                 void *data,
                                 bool (*callback)(uint32_t id, void *data)) {

    KqueueLoop *loop = AS_KQUEUE_LOOP(self);
    if (!loop || !callback || (relative_usec == IMPL_TIMER_INVALID_REL))
        return OV_TIMER_INVALID;

    if (0 == relative_usec)
        relative_usec = 1;

    uint64_t now = ov_time_get_current_time_usecs();
    uint64_t absolute_usec =
        (relative_usec > UINT64_MAX - now) ? UINT64_MAX : (now + relative_usec);

    pthread_mutex_lock(&loop->lock);

    if (loop->timer_count >= loop->config.max.timers) {
        pthread_mutex_unlock(&loop->lock);
        return OV_TIMER_INVALID;
    }

    uint32_t id = next_timer_id_unsafe(loop);

    KqueueTimer timer = {
        .id = id,
        .absolute_usec = absolute_usec,
        .userdata = data,
        .callback = callback,
    };

    if (!timer_heap_push_unsafe(loop, timer)) {
        pthread_mutex_unlock(&loop->lock);
        return OV_TIMER_INVALID;
    }

    /* Wake a blocking kevent() on another thread so it recalculates timeout. */
    bool need_wakeup = !is_loop_thread_unsafe(loop);
    pthread_mutex_unlock(&loop->lock);

    if (need_wakeup)
        wakeup_kqueue(loop);

    return id;
}

/*----------------------------------------------------------------------------*/

static bool impl_kqueue_event_loop_timer_unset(ov_event_loop *self, uint32_t id,
                                               void **userdata) {

    KqueueLoop *loop = AS_KQUEUE_LOOP(self);
    if (!loop || (OV_TIMER_INVALID == id))
        return false;

    if (userdata)
        *userdata = NULL;

    pthread_mutex_lock(&loop->lock);

    /* If the timer is currently firing, wait for its callback to finish. */
    wait_for_callback(loop, -1, id);

    size_t idx_slot = timer_index_find_slot_unsafe(loop, id);
    if (idx_slot < loop->timer_index.size) {
        size_t heap_pos = loop->timer_index.pos[idx_slot];
        if (userdata)
            *userdata = loop->timers[heap_pos].userdata;
        timer_heap_remove_at_unsafe(loop, heap_pos);
    }

    pthread_mutex_unlock(&loop->lock);
    return true;
}

#endif /* kqueue platforms */
