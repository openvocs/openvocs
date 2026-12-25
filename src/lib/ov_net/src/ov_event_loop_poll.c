/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_event_loop_poll.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-12-17

        @ingroup        ov_event_loop_poll

        @brief          Implementation of a poll based eventloop.


        ------------------------------------------------------------------------
*/

#include "../include/ov_event_loop_poll.h"
#include <ov_base/ov_dict.h>

#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <errno.h>
#include <fcntl.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_arch_socket.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/ioctl.h>
#include <time.h>

static const uint16_t IMPL_POLL_LOOP_TYPE = 0x0001;
/* The peer is done sending. Hidden by the headers of Linux without
 * _GNU_SOURCE; others (macOS) report POLLHUP then. */
#if defined(POLLRDHUP)
#define IMPL_POLLRDHUP POLLRDHUP
#elif defined(__linux__) && defined(__sparc__)
#define IMPL_POLLRDHUP 0x800
#elif defined(__linux__)
#define IMPL_POLLRDHUP 0x2000
#else
#define IMPL_POLLRDHUP 0
#endif

#define IMPL_SOCKETS_MIN 10
#define IMPL_TIMERS_MIN 10

/*---------------------------------------------------------------------------*/

typedef struct {

    uint32_t size;
    struct pollfd array[];

} PollFdArray;

/*---------------------------------------------------------------------------*/

typedef struct {

    uint8_t events;
    bool (*func)(int, uint8_t, void *);
    void *data;

} DataSocket;

/*---------------------------------------------------------------------------*/

typedef struct {

    bool enabled;
    uint32_t id;
    uint64_t absolute_usec;

    void *userdata;
    bool (*callback)(uint32_t id, void *userdata);

} DataTimer;

/*---------------------------------------------------------------------------*/

/* Threading: sockets and timers MAY be set and unset from any thread while
 * the loop runs in another one (wakeup_poll makes a blocking poll pick them
 * up). The tables below used to be written by those threads while the loop
 * thread read them without synchronisation, e.g. calling a new callback with
 * the old data pointer.
 *
 * lock guards fds, cb, generation, last_timer_id and the dispatch state.
 * The loop thread polls a copy (polled) without holding the lock, and calls
 * callbacks without the lock, so callbacks MAY set and unset sockets and
 * timers. Unset from another thread waits while the callback runs: when it
 * returns, the callback is not running and will not be called, so the
 * socket MAY be closed and the data freed. running is atomic, stop() is
 * called from signal handlers and MUST NOT lock. */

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

    // dispatch state, the thread running the loop and its current callback
    struct {

        pthread_t thread;
        bool running;
        int socket;    // -1 if no socket callback runs
        uint32_t timer; // OV_TIMER_INVALID if no timer callback runs

        // number of the callback started last, see wait_for_callback
        uint64_t sequence;

    } dispatch;

    uint32_t fd_cap;
    uint32_t active_cap;
    uint32_t active_count;

    struct pollfd *fds;
    int32_t *fd_to_active;

    // dense active descriptors polled on each run iteration (0..active_count-1)
    struct pollfd *active_fds;
    uint64_t *active_gen;

    // loop thread only: the fds polled, and their generation when copied
    struct pollfd *polled;
    uint64_t *polled_generation;

    /* Changed whenever a socket slot is set or unset, so an event polled
     * for a socket that was unset (and maybe set again with the same fd
     * number) is not delivered to the new callback. */
    uint64_t *generation;

    int wakeup[2];

    struct {

        DataSocket *socket;
        DataTimer *timer; // binary min-heap in [0..timer_count-1]

    } cb;

    uint32_t timer_count;

    // O(1) open-addressing map from timer id -> heap index in cb.timer
    struct {
        size_t size;
        uint32_t *ids;
        uint32_t *pos;
    } timer_index;

    /* Timer ids are not slot indexes: a stale id (of a timer which fired or
     * was unset) must not match a newer timer reusing the slot. */
    uint32_t last_timer_id;

} PollLoop;

/*---------------------------------------------------------------------------*/

#define AS_POLL_LOOP(x)                                                        \
    (((ov_event_loop_cast(x) != 0) &&                                          \
      (IMPL_POLL_LOOP_TYPE == ((ov_event_loop *)x)->type))                     \
         ? (PollLoop *)(x)                                                     \
         : 0)

static bool flags_ov_to_poll(uint8_t *ov_flag, short *poll_event);

static bool close_all_sockets(PollLoop *loop);

static bool just_read_empty(int socket, uint8_t events, void *data);

#define IMPL_FD_CAP_MAX (1024U * 1024U)

/*---------------------------------------------------------------------------*/

// called with loop->lock held (or during init)
static bool ensure_fd_capacity_locked(PollLoop *loop, int fd) {

    if (!loop || fd < 0)
        return false;

    if ((uint32_t)fd < loop->fd_cap)
        return true;

    if ((uint32_t)fd >= IMPL_FD_CAP_MAX)
        return false;

    uint32_t new_cap = loop->fd_cap ? loop->fd_cap : IMPL_SOCKETS_MIN;
    while (new_cap <= (uint32_t)fd) {
        if (new_cap >= IMPL_FD_CAP_MAX / 2) {
            new_cap = IMPL_FD_CAP_MAX;
            break;
        }
        new_cap *= 2;
    }

    if (new_cap <= (uint32_t)fd)
        return false;

    struct pollfd *new_fds = calloc(new_cap, sizeof(struct pollfd));
    int32_t *new_map = calloc(new_cap, sizeof(int32_t));
    uint64_t *new_gen = calloc(new_cap, sizeof(uint64_t));
    DataSocket *new_cb = calloc(new_cap, sizeof(DataSocket));

    if (!new_fds || !new_map || !new_gen || !new_cb) {
        free(new_fds);
        free(new_map);
        free(new_gen);
        free(new_cb);
        return false;
    }

    if (loop->fd_cap > 0) {
        memcpy(new_fds, loop->fds, loop->fd_cap * sizeof(struct pollfd));
        memcpy(new_map, loop->fd_to_active, loop->fd_cap * sizeof(int32_t));
        memcpy(new_gen, loop->generation, loop->fd_cap * sizeof(uint64_t));
        memcpy(new_cb, loop->cb.socket, loop->fd_cap * sizeof(DataSocket));
    }

    for (uint32_t i = loop->fd_cap; i < new_cap; i++) {
        new_fds[i].fd = -1;
        new_map[i] = -1;
    }

    free(loop->fds);
    free(loop->fd_to_active);
    free(loop->generation);
    free(loop->cb.socket);

    loop->fds = new_fds;
    loop->fd_to_active = new_map;
    loop->generation = new_gen;
    loop->cb.socket = new_cb;
    loop->fd_cap = new_cap;

    return true;
}

/*---------------------------------------------------------------------------*/

// called with loop->lock held (or during init)
static bool active_set_locked(PollLoop *loop, int fd, short poll_event) {

    if (!loop || fd < 0 || (uint32_t)fd >= loop->fd_cap)
        return false;

    int32_t idx = loop->fd_to_active[fd];
    if (idx < 0) {
        if (loop->active_count >= loop->active_cap)
            return false;
        idx = (int32_t)loop->active_count++;
        loop->fd_to_active[fd] = idx;
    }

    loop->active_fds[idx].fd = fd;
    loop->active_fds[idx].events = poll_event;
    loop->active_fds[idx].revents = 0;
    loop->active_gen[idx] = loop->generation[fd];
    return true;
}

/*---------------------------------------------------------------------------*/

// called with loop->lock held
static void active_remove_locked(PollLoop *loop, int fd) {

    if (!loop || fd < 0 || (uint32_t)fd >= loop->fd_cap)
        return;

    int32_t idx = loop->fd_to_active[fd];
    if (idx < 0)
        return;

    uint32_t last = loop->active_count - 1;
    if ((uint32_t)idx != last) {
        loop->active_fds[idx] = loop->active_fds[last];
        loop->active_gen[idx] = loop->active_gen[last];
        int moved_fd = loop->active_fds[idx].fd;
        if (moved_fd >= 0 && (uint32_t)moved_fd < loop->fd_cap)
            loop->fd_to_active[moved_fd] = idx;
    }

    loop->active_fds[last] = (struct pollfd){.fd = -1};
    loop->active_gen[last] = 0;
    loop->active_count = last;
    loop->fd_to_active[fd] = -1;
}

/*---------------------------------------------------------------------------*/

static bool set_nonblocking(int fd) {

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return false;

    return 0 == fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

/*---------------------------------------------------------------------------*/

static bool wakeup_poll(PollLoop *loop) {

    /* Wake up a poll() blocking in the loop thread, e.g. to make it pick
     * up sockets or timers set from another thread, or to stop it.
     *
     * MUST stay async-signal-safe, as it is called by stop() from the
     * SIGINT handler: no logging, errno is preserved.
     *
     * The wakeup sockets are non-blocking. EAGAIN means the socket buffer
     * is full, i.e. wakeup data is already pending and poll() will return
     * anyway. */

    int fd = loop->wakeup[0];
    if (fd < 0)
        return false;

    int saved_errno = errno;
    ssize_t r = -1;

    do {
        r = send(fd, "w", 1, 0);
    } while ((r == -1) && (errno == EINTR));

    bool ok = (r == 1) || (errno == EAGAIN) || (errno == EWOULDBLOCK);

    errno = saved_errno;
    return ok;
}

/*---------------------------------------------------------------------------*/

static bool poll_loop_init(PollLoop *loop, ov_event_loop_config config);
static ov_event_loop *impl_poll_event_loop_free(ov_event_loop *self);

static bool impl_poll_event_loop_is_running(const ov_event_loop *self);
static bool impl_poll_event_loop_stop(ov_event_loop *self);
static bool impl_poll_event_loop_run(ov_event_loop *self, uint64_t max_runtime);

static bool impl_poll_event_loop_callback_set(
    ov_event_loop *self, int socket_fd, uint8_t events, void *data,
    bool (*callback)(int socket_fd, uint8_t events, void *data));

static bool impl_poll_event_loop_callback_unset(ov_event_loop *self,
                                                int socket_fd, void **userdata);

static uint32_t
impl_poll_event_loop_timer_set(ov_event_loop *self, uint64_t relative_usec,
                               void *data,
                               bool (*callback)(uint32_t id, void *data));

static bool impl_poll_event_loop_timer_unset(ov_event_loop *self, uint32_t id,
                                             void **userdata);

/*---------------------------------------------------------------------------*/

bool flags_ov_to_poll(uint8_t *ov_flag, short *poll_event) {

    if (!ov_flag || !poll_event)
        goto error;

    short flag = 0;

    if (*ov_flag & OV_EVENT_IO_IN) {
        /* (no POLLPRI: nobody reads urgent data, which was reported again
         * with each pass) */
        flag |= POLLIN;
    }

    if (*ov_flag & OV_EVENT_IO_OUT) {
        flag |= POLLOUT;
    }

    if (*ov_flag & OV_EVENT_IO_CLOSE) {
        flag |= POLLHUP;
    }

    if (*ov_flag & OV_EVENT_IO_ERR) {
        flag |= POLLERR;
    }

    /* A peer which is done sending (half close) is a CLOSE as well, for the
     * same registrations as with the epoll and kqueue loops */
    if ((*ov_flag & OV_EVENT_IO_IN) ||
        (!(*ov_flag & OV_EVENT_IO_OUT) &&
         (*ov_flag & (OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR)))) {
        flag |= IMPL_POLLRDHUP;
    }

    *poll_event = flag;
    return true;

error:
    return false;
}

/*---------------------------------------------------------------------------*/

bool poll_loop_init(PollLoop *loop, ov_event_loop_config config) {

    if (!loop)
        goto error;

    if (!memset(loop, 0, sizeof(PollLoop)))
        goto error;

    // not 0 (stdin), the error path closes valid wakeup fds
    loop->wakeup[0] = -1;
    loop->wakeup[1] = -1;

    if (!ov_event_loop_set_type(&loop->public, IMPL_POLL_LOOP_TYPE))
        goto error;

    /* The public minimum (OV_EVENT_LOOP_SOCKETS_MIN / _TIMERS_MIN) is
     * below what this loop needs for itself (sockets are slots by fd
     * number, the wakeup pair included): a config which is valid by the
     * header is raised to the minimum of the implementation, and not
     * refused. So each loop of each platform takes the same configs. */

    if (config.max.sockets < IMPL_SOCKETS_MIN)
        config.max.sockets = IMPL_SOCKETS_MIN;

    if (config.max.timers < IMPL_TIMERS_MIN)
        config.max.timers = IMPL_TIMERS_MIN;

    config = ov_event_loop_config_adapt_to_runtime(config);

    if (config.max.sockets < IMPL_SOCKETS_MIN) {
        ov_log_error("Eventloop config with less then minimum sockets "
                     "%i",
                     IMPL_SOCKETS_MIN);
        goto error;
    }

    uint64_t size = 0;

    loop->config = config;

    if (0 != pthread_mutex_init(&loop->lock, NULL)) {
        ov_log_error("Failed to init eventloop lock.");
        goto error;
    }

    if (0 != pthread_cond_init(&loop->idle, NULL)) {
        pthread_mutex_destroy(&loop->lock);
        ov_log_error("Failed to init eventloop condition.");
        goto error;
    }

    loop->lock_initialized = true;
    loop->dispatch.socket = -1;
    loop->dispatch.timer = OV_TIMER_INVALID;

    /* Reserve two extra active slots for the internal wakeup socketpair so
     * callers always get config.max.sockets usable slots. */
    loop->active_cap = (loop->config.max.sockets <= UINT32_MAX - 2)
                           ? (loop->config.max.sockets + 2)
                           : loop->config.max.sockets;

    loop->active_fds = calloc(loop->active_cap, sizeof(struct pollfd));
    loop->active_gen = calloc(loop->active_cap, sizeof(uint64_t));
    loop->polled = calloc(loop->active_cap, sizeof(struct pollfd));
    loop->polled_generation = calloc(loop->active_cap, sizeof(uint64_t));

    if (!loop->active_fds || !loop->active_gen || !loop->polled ||
        !loop->polled_generation) {
        ov_log_error("Failed to allocate bytes"
                     " for poll state.");
        goto error;
    }

    for (uint32_t i = 0; i < loop->active_cap; i++) {
        loop->active_fds[i].fd = -1;
    }

    if (!ensure_fd_capacity_locked(loop, (int)(loop->config.max.sockets - 1))) {
        ov_log_error("Failed to allocate bytes"
                     " for poll fds.");
        goto error;
    }

    loop->cb.timer = calloc(loop->config.max.timers, sizeof(DataTimer));
    if (!loop->cb.timer) {
        ov_log_error("Failed to allocate bytes"
                     " for timer callbacks.");
        goto error;
    }

    size_t idx_size = 64;
    while ((idx_size < (size_t)loop->config.max.timers * 2) &&
           (idx_size <= (SIZE_MAX / 2) / sizeof(uint32_t))) {
        idx_size *= 2;
    }
    loop->timer_index.size = idx_size;
    loop->timer_index.ids = calloc(idx_size, sizeof(uint32_t));
    loop->timer_index.pos = calloc(idx_size, sizeof(uint32_t));
    if (!loop->timer_index.ids || !loop->timer_index.pos) {
        ov_log_error("Failed to allocate bytes"
                     " for timer index.");
        goto error;
    }

    size = loop->fd_cap * (sizeof(struct pollfd) + sizeof(int32_t) +
                           sizeof(uint64_t) + sizeof(DataSocket)) +
           2 * loop->active_cap * (sizeof(struct pollfd) + sizeof(uint64_t)) +
           loop->config.max.timers * sizeof(DataTimer) +
           2 * loop->timer_index.size * sizeof(uint32_t) + sizeof(PollLoop);

    ov_log_debug("Eventloop allocated  %" PRIu64 " bytes", size);

    // init timer callback array
    for (uint32_t i = 0; i < loop->config.max.timers; i++) {
        loop->cb.timer[i].enabled = false;
    }

    // set custom variables
    atomic_store(&loop->running, false);

    // set impl functions
    loop->public.free = impl_poll_event_loop_free;

    loop->public.is_running = impl_poll_event_loop_is_running;
    loop->public.stop = impl_poll_event_loop_stop;
    loop->public.run = impl_poll_event_loop_run;

    loop->public.callback.set = impl_poll_event_loop_callback_set;
    loop->public.callback.unset = impl_poll_event_loop_callback_unset;

    loop->public.timer.set = impl_poll_event_loop_timer_set;
    loop->public.timer.unset = impl_poll_event_loop_timer_unset;

    /*
     *      Use a wakeup socket pair to ensure a poll wakeup.
     *
     *      loop->wakeup is only used to send dummy data to
     *      wakeup the poll loop.
     *
     */

    if (0 != ov_arch_socketpair_cloexec(AF_UNIX, SOCK_STREAM, 0, loop->wakeup)) {
        loop->wakeup[0] = -1;
        loop->wakeup[1] = -1;
        goto error;
    }

    if (!set_nonblocking(loop->wakeup[0]) ||
        !set_nonblocking(loop->wakeup[1])) {
        ov_log_error("Cannot create eventloop, failed to set wakeup "
                     "sockets non-blocking");
        goto error;
    }

    if (!ensure_fd_capacity_locked(loop, loop->wakeup[0]) ||
        !ensure_fd_capacity_locked(loop, loop->wakeup[1])) {
        ov_log_error("Cannot create eventloop, failed to grow fd table for "
                     "wakeup sockets (%i, %i)",
                     loop->wakeup[0], loop->wakeup[1]);
        goto error;
    }

    loop->fds[loop->wakeup[0]].fd = loop->wakeup[0];
    loop->fds[loop->wakeup[1]].fd = loop->wakeup[1];
    loop->fds[loop->wakeup[0]].events = POLLIN | POLLERR;
    loop->fds[loop->wakeup[1]].events = POLLIN | POLLERR;

    loop->cb.socket[loop->wakeup[0]].events = OV_EVENT_IO_IN;
    loop->cb.socket[loop->wakeup[0]].data = loop;
    loop->cb.socket[loop->wakeup[0]].func = just_read_empty;
    loop->cb.socket[loop->wakeup[1]].events = OV_EVENT_IO_IN;
    loop->cb.socket[loop->wakeup[1]].data = loop;
    loop->cb.socket[loop->wakeup[1]].func = just_read_empty;

    if (!active_set_locked(loop, loop->wakeup[0], POLLIN | POLLERR) ||
        !active_set_locked(loop, loop->wakeup[1], POLLIN | POLLERR)) {
        goto error;
    }

    return true;

error:
    /* The wakeup socket pair used to leak if setting it up failed, e.g.
     * when the fds exceed config.max.sockets. */
    for (size_t i = 0; loop && (i < 2); i++) {
        if (-1 < loop->wakeup[i]) {
            close(loop->wakeup[i]);
            loop->wakeup[i] = -1;
        }
    }

    if (loop && loop->fds) {
        free(loop->fds);
        loop->fds = NULL;
    }

    if (loop) {
        free(loop->fd_to_active);
        loop->fd_to_active = NULL;
        free(loop->active_fds);
        loop->active_fds = NULL;
        free(loop->active_gen);
        loop->active_gen = NULL;
        free(loop->polled);
        loop->polled = NULL;
        free(loop->generation);
        loop->generation = NULL;
        free(loop->polled_generation);
        loop->polled_generation = NULL;
    }

    if (loop && loop->lock_initialized) {
        pthread_cond_destroy(&loop->idle);
        pthread_mutex_destroy(&loop->lock);
        loop->lock_initialized = false;
    }

    if (loop && loop->cb.socket) {
        free(loop->cb.socket);
        loop->cb.socket = NULL;
    }

    if (loop && loop->cb.timer) {
        free(loop->cb.timer);
        loop->cb.timer = NULL;
    }

    if (loop) {
        free(loop->timer_index.ids);
        loop->timer_index.ids = NULL;
        free(loop->timer_index.pos);
        loop->timer_index.pos = NULL;
        loop->timer_index.size = 0;
    }

    return false;
}

/*---------------------------------------------------------------------------*/

ov_event_loop *ov_event_loop_poll(ov_event_loop_config config) {

    if (0 == config.max.sockets)
        config.max.sockets = IMPL_SOCKETS_MIN;

    if (0 == config.max.timers)
        config.max.timers = IMPL_TIMERS_MIN;

    config = ov_event_loop_config_adapt_to_runtime(config);

    if ((config.max.sockets < 1) || (config.max.timers < 1)) {
        ov_log_error("Eventloop config not supported.");
        goto error;
    }

    PollLoop *loop = calloc(1, sizeof(PollLoop));
    if (!loop)
        goto error;

    if (poll_loop_init(loop, config)) {
        return (ov_event_loop *)loop;
    }

    free(loop);
error:
    return NULL;
}

/*---------------------------------------------------------------------------*/

bool close_all_sockets(PollLoop *loop) {

    if (!loop || !loop->fds)
        return false;

    /* Invalidate wakeup handles before closing FDs so any late wakeup_poll()
     * cannot write to a recycled descriptor. */
    loop->wakeup[0] = -1;
    loop->wakeup[1] = -1;

    for (uint32_t i = 0; i < loop->fd_cap; i++) {

        if (loop->fds[i].fd != -1) {
            close(loop->fds[i].fd);
            loop->fds[i].fd = -1;
            if (loop->fd_to_active)
                loop->fd_to_active[i] = -1;
        }
    }

    loop->active_count = 0;

    return true;
}

/*---------------------------------------------------------------------------*/

ov_event_loop *impl_poll_event_loop_free(ov_event_loop *self) {

    PollLoop *loop = AS_POLL_LOOP(self);
    if (!loop)
        goto error;

    // no signal handler stops this loop any more
    ov_event_loop_forget(self);

    // MUST NOT be called while the loop runs or other threads use it
    atomic_store(&loop->running, false);
    close_all_sockets(loop);

    if (loop->fds)
        loop->fds = ov_data_pointer_free(loop->fds);

    free(loop->fd_to_active);
    free(loop->active_fds);
    free(loop->active_gen);
    free(loop->polled);
    free(loop->generation);
    free(loop->polled_generation);

    if (loop->lock_initialized) {
        pthread_cond_destroy(&loop->idle);
        pthread_mutex_destroy(&loop->lock);
    }

    if (loop->cb.socket)
        loop->cb.socket = ov_data_pointer_free(loop->cb.socket);

    if (loop->cb.timer)
        loop->cb.timer = ov_data_pointer_free(loop->cb.timer);

    free(loop->timer_index.ids);
    free(loop->timer_index.pos);

    loop->public.magic_byte = 0;
    loop->public.type = 0;
    free(loop);
    return NULL;
error:
    return self;
}

/*---------------------------------------------------------------------------*/

bool impl_poll_event_loop_is_running(const ov_event_loop *self) {

    PollLoop *loop = AS_POLL_LOOP(self);
    if (!loop)
        return false;

    return atomic_load(&loop->running);
}

/*----------------------------------------------------------------------------*/

bool impl_poll_event_loop_stop(ov_event_loop *self) {

    PollLoop *loop = AS_POLL_LOOP(self);
    if (!loop)
        return false;

    // async-signal-safe, no lock
    atomic_store(&loop->stop, true);
    atomic_store(&loop->running, false);

    // wakeup poll eventloop
    return wakeup_poll(loop);
}

/*---------------------------------------------------------------------------*/

/* Called with loop->lock held. Waits while the callback for socket (or the
 * timer id) runs in the loop thread, unless called from the loop thread
 * itself (from within a callback), which would wait for itself.
 *
 * Waits for the callback which runs NOW, and MUST be called after the
 * registration was removed, so that there is no next one. It used to wait
 * until no callback for the socket was running, before the registration
 * was removed: a socket which stayed readable was dispatched again before
 * the waiting thread got the lock, without upper bound, and a registration
 * of the same fd made while waiting was removed afterwards. */
static void wait_for_callback(PollLoop *loop, int socket, uint32_t timer) {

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

/*---------------------------------------------------------------------------*/

/* Called with loop->lock held. Waits until no callback for socket runs, for
 * callback.set of a registered socket: the callback MAY unset the socket
 * itself, which then is the old registration and not the new one. */
static void wait_until_idle(PollLoop *loop, int socket) {

    if (!loop->dispatch.running ||
        pthread_equal(pthread_self(), loop->dispatch.thread))
        return;

    while ((socket >= 0) && (loop->dispatch.socket == socket))
        pthread_cond_wait(&loop->idle, &loop->lock);
}

/*---------------------------------------------------------------------------*/

// called with loop->lock held, after a callback returned
static void callback_done(PollLoop *loop) {

    loop->dispatch.socket = -1;
    loop->dispatch.timer = OV_TIMER_INVALID;
    pthread_cond_broadcast(&loop->idle);
}

/*---------------------------------------------------------------------------*/

// called with loop->lock held
/* Drops the registration of a socket from within the loop, the lock is
 * held. The socket is not closed. */
static void release_socket_slot(PollLoop *loop, uint64_t i) {

    if (i >= loop->fd_cap)
        return;

    active_remove_locked(loop, (int)i);
    loop->fds[i].fd = -1;
    loop->fds[i].events = 0;
    loop->cb.socket[i].events = 0;
    loop->cb.socket[i].data = NULL;
    loop->cb.socket[i].func = NULL;
    loop->generation[i]++;
}

/*----------------------------------------------------------------------------*/

static int calculate_timeout_msec(PollLoop *loop, uint64_t start_usec,
                                  uint64_t max_usec, uint64_t now_usec) {

    if (max_usec == OV_RUN_ONCE)
        return 0;

    uint64_t elapsed = (now_usec >= start_usec) ? (now_usec - start_usec) : 0;
    if (elapsed >= max_usec)
        return 0;

    uint64_t remaining = max_usec - elapsed;
    if (remaining > INT_MAX)
        remaining = INT_MAX;

    uint64_t next_usec = remaining;

    if ((loop->timer_count > 0) && loop->cb.timer && loop->cb.timer[0].enabled) {

        uint64_t earliest = loop->cb.timer[0].absolute_usec;
        if (earliest <= now_usec)
            return 0;

        uint64_t next_elapse = earliest - now_usec;
        if (next_elapse < next_usec)
            next_usec = next_elapse;
    }

    /* Avoid 100% CPU busy-spin during the final 1..999 usec before a timer
     * or run deadline expires. */
    if (next_usec < 1000)
        return 1;

    /* poll() is left once a second at least. A wakeup which could not be
     * sent (see wakeup_poll) was lost for good otherwise: a socket set or
     * a stop from another thread was not noticed before the next event or
     * the end of the run, which for OV_RUN_MAX is never. */
    if (next_usec > 1000 * 1000)
        return 1000;

    return (int)(next_usec / 1000);
}

/*---------------------------------------------------------------------------*/

static void timer_heap_remove_at(PollLoop *loop, uint32_t pos);

static void call_timer_callbacks(PollLoop *loop) {

    OV_ASSERT(loop);
    if (!loop)
        return;

    uint64_t now = ov_time_get_current_time_usecs();

    pthread_mutex_lock(&loop->lock);

    while ((loop->timer_count > 0) && loop->cb.timer &&
           loop->cb.timer[0].enabled &&
           (now >= loop->cb.timer[0].absolute_usec) &&
           !atomic_load(&loop->stop)) {

        /* Release the slot BEFORE calling back. The callback may set a new
         * timer (which may reuse this slot) or unset timers; clearing the
         * slot afterwards would erase such a new timer. */
        DataTimer timer = loop->cb.timer[0];
        timer_heap_remove_at(loop, 0);
        loop->dispatch.timer = timer.id;
        loop->dispatch.sequence++;

        pthread_mutex_unlock(&loop->lock);

        // without the lock, the callback MAY use the loop
        timer.callback(timer.id, timer.userdata);

        pthread_mutex_lock(&loop->lock);
        callback_done(loop);
    }

    pthread_mutex_unlock(&loop->lock);

    return;
}

/*---------------------------------------------------------------------------*/

bool impl_poll_event_loop_run(ov_event_loop *self, uint64_t max) {

    PollLoop *loop = AS_POLL_LOOP(self);
    if (!loop || !loop->cb.socket || !loop->cb.timer || !loop->fds)
        goto error;

    uint64_t event = 0;
    int timeout = 0, result = 0;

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
    atomic_store(&loop->running, (max != OV_RUN_ONCE));
    if (atomic_exchange(&loop->stop, false)) {
        atomic_store(&loop->running, false);
        loop->dispatch.running = false;
        pthread_mutex_unlock(&loop->lock);
        return true;
    }
    pthread_mutex_unlock(&loop->lock);

    uint64_t start = ov_time_get_current_time_usecs();
    uint64_t now = 0;
    bool time_is_over = false; // running was set to false by the time, not stop

    errno = 0;
    do {
        now = ov_time_get_current_time_usecs();

        /* Poll a dense copy of active descriptors: other threads change
         * loop->active_fds while poll blocks, and MUST NOT wait for it. */
        pthread_mutex_lock(&loop->lock);
        timeout = calculate_timeout_msec(loop, start, max, now);
        size_t count = loop->active_count;
        if (count > 0) {
            memcpy(loop->polled, loop->active_fds,
                   count * sizeof(struct pollfd));
            memcpy(loop->polled_generation, loop->active_gen,
                   count * sizeof(uint64_t));
        }
        pthread_mutex_unlock(&loop->lock);

        result = poll(loop->polled, (nfds_t)count, timeout);

        // the timer callbacks change errno
        const int poll_errno = (result < 0) ? errno : 0;
        call_timer_callbacks(loop);

        if (result > 0) {

            for (size_t idx = 0; idx < count; idx++) {

                if (atomic_load(&loop->stop))
                    break;

                short revents = loop->polled[idx].revents;
                if (0 == revents)
                    continue;

                int fd = loop->polled[idx].fd;
                if (fd < 0)
                    continue;

                uint64_t polled_gen = loop->polled_generation[idx];

                if (revents & POLLNVAL) {

                    /* The fd was closed, but is still registered. poll
                     * returns at once for it, every time, and there is
                     * no event to hand to the callback: the loop used to
                     * spin with 100 % CPU. The registration is dropped,
                     * as epoll does for a closed fd. */

                    pthread_mutex_lock(&loop->lock);

                    if (((uint32_t)fd < loop->fd_cap) &&
                        (loop->generation[fd] == polled_gen))
                        release_socket_slot(loop, (uint64_t)fd);

                    pthread_mutex_unlock(&loop->lock);
                    continue;
                }

                // POLL to OV EVENTS
                event = 0;

                if (revents & POLLIN) {

                    event |= OV_EVENT_IO_IN;
                }

                if (revents & POLLOUT) {

                    event |= OV_EVENT_IO_OUT;
                }

                if (revents & (POLLHUP | IMPL_POLLRDHUP)) {

                    event |= OV_EVENT_IO_CLOSE;
                }

                if (revents & POLLERR) {

                    event |= OV_EVENT_IO_ERR;
                }

                // check if event interest is set
                if (event == 0)
                    continue;

                /* Callback and data as one consistent pair, and only if the
                 * socket was not unset (or set again) since it was polled. */
                pthread_mutex_lock(&loop->lock);
                bool current = ((uint32_t)fd < loop->fd_cap) &&
                               (loop->generation[fd] == polled_gen);
                DataSocket cb =
                    current ? loop->cb.socket[fd] : (DataSocket){0};
                if (current && cb.func) {
                    loop->dispatch.socket = fd;
                    loop->dispatch.sequence++;
                }
                pthread_mutex_unlock(&loop->lock);

                if (!current || !cb.func)
                    continue;

                // without the lock, the callback MAY use the loop
                cb.func(fd, (uint8_t)event, cb.data);

                pthread_mutex_lock(&loop->lock);
                callback_done(loop);

                /* After a hang up, poll reports POLLHUP on every pass: a
                 * callback which did not unset the socket was called again
                 * and again with 100 % CPU. As the Linux epoll loop does,
                 * the registration is released after the callback, unless
                 * the callback unset (and maybe set again) the socket, or
                 * left a part of the input unread: the rest is reported
                 * with the next pass. The socket is not closed, it stays
                 * the caller's. */
                if ((revents & (POLLHUP | IMPL_POLLRDHUP)) &&
                    ((uint32_t)fd < loop->fd_cap) &&
                    (loop->generation[fd] == polled_gen)) {

                    int unread = 0;

                    if (!(revents & POLLIN) ||
                        (0 != ioctl(fd, FIONREAD, &unread)) || (unread <= 0))
                        release_socket_slot(loop, (uint64_t)fd);
                }

                pthread_mutex_unlock(&loop->lock);
            }

        } else if (result < 0) {

            /* Interrupted by a signal: not an error. Fall through to
             * re-check running (e.g. stop() from the SIGINT handler) and
             * the maximum runtime. */

            if (EINTR != poll_errno) {

                char errbuf[128] = {0};
                ov_log_error("Could not run poll errno %i|%s", poll_errno,
                             ov_arch_strerror(poll_errno, errbuf,
                                              sizeof(errbuf)));
                goto error;
            }
        }

        now = ov_time_get_current_time_usecs();
        if ((max != OV_RUN_ONCE) && (now >= start) && (max <= now - start))
            time_is_over = atomic_exchange(&loop->running, false);

    } while (atomic_load(&loop->running));

    /* Not if the time was over: a stop() which came at the very end is the one of
     * the next run, as one which comes after the end. It was lost. */
    if (!time_is_over)
        atomic_store(&loop->stop, false);

    pthread_mutex_lock(&loop->lock);
    loop->dispatch.running = false;
    pthread_mutex_unlock(&loop->lock);

    return true;
error:
    if (loop && loop->lock_initialized) {

        // is_running() stayed true after a failed run
        atomic_store(&loop->running, false);

        pthread_mutex_lock(&loop->lock);
        loop->dispatch.running = false;
        pthread_mutex_unlock(&loop->lock);
    }
    return false;
}

/*------------------------------------------------------------------*/

bool impl_poll_event_loop_callback_set(
    ov_event_loop *self, int socket, uint8_t events, void *data,
    bool (*callback)(int socket_fd, uint8_t events, void *data)) {

    PollLoop *loop = AS_POLL_LOOP(self);
    if (!loop || !callback)
        goto error;

    short poll_event = 0;
    if (!flags_ov_to_poll(&events, &poll_event))
        goto error;

    int so_opt = 0;
    socklen_t so_len = sizeof(so_opt);

    /* Validate that fd is an open socket without reading SO_ERROR (which clears
     * pending asynchronous connect() errors). */
    if (0 != getsockopt(socket, SOL_SOCKET, SO_TYPE, &so_opt, &so_len)) {
        ov_log_error("FAILURE callback listening "
                     "on invalid socket "
                     "is NOT SUPPORTED.");
        goto error;
    }

    if (0 == poll_event) {
        ov_log_error("FAILURE callback listening "
                     "without events "
                     "is NOT SUPPORTED.");
        goto error;
    }

    if (socket < 0) {
        ov_log_error("EVENTLOOP invalid socket fd");
        goto error;
    }

    /* The socket is the socket of the caller, who closes it. It was
     * closed here, and a second time by the caller, which then MAY have
     * been the fd of someone else. */
    if (!ov_socket_ensure_nonblocking(socket))
        goto error;

    pthread_mutex_lock(&loop->lock);

    if ((socket == loop->wakeup[0]) || (socket == loop->wakeup[1])) {
        pthread_mutex_unlock(&loop->lock);
        ov_log_error("EVENTLOOP refusing internal wakeup fd %i", socket);
        goto error;
    }

    /* Wait unconditionally while any callback for this socket is still in
     * flight (even if that callback already called unset() and cleared func). */
    wait_until_idle(loop, socket);

    bool already_registered =
        ((uint32_t)socket < loop->fd_cap) && (loop->fd_to_active[socket] >= 0);

    if (!already_registered && (loop->active_count >= loop->active_cap)) {
        pthread_mutex_unlock(&loop->lock);
        ov_log_error("EVENTLOOP out of socket slots");
        goto error;
    }

    if (!ensure_fd_capacity_locked(loop, socket)) {
        pthread_mutex_unlock(&loop->lock);
        ov_log_error("EVENTLOOP failed to grow fd table for socket %i", socket);
        goto error;
    }

    // ensure the socket is set as listener fd
    loop->fds[socket].fd = socket;

    // activate poll listening for events
    loop->fds[socket].events = poll_event;

    // activate callback data for event
    loop->cb.socket[socket].events = events;
    loop->cb.socket[socket].data = data;
    loop->cb.socket[socket].func = callback;
    loop->generation[socket]++;

    if (!active_set_locked(loop, socket, poll_event)) {
        release_socket_slot(loop, (uint64_t)socket);
        pthread_mutex_unlock(&loop->lock);
        ov_log_error("EVENTLOOP out of socket slots");
        goto error;
    }

    pthread_mutex_unlock(&loop->lock);

    /*
     *      FORCE the anouncement of the new
     *      callback over the wakeup trigger.
     *
     *      This will allow to add new callbacks
     *      to a blocking poll runnnig within a
     *      different thread.
     *
     */

    wakeup_poll(loop);
    return true;
error:
    return false;
}

/*------------------------------------------------------------------*/

bool impl_poll_event_loop_callback_unset(ov_event_loop *self, int socket,
                                         void **userdata) {

    PollLoop *loop = AS_POLL_LOOP(self);
    if (!loop || !loop->cb.socket || socket < 0)
        goto error;

    pthread_mutex_lock(&loop->lock);

    if ((socket == loop->wakeup[0]) || (socket == loop->wakeup[1])) {
        pthread_mutex_unlock(&loop->lock);
        ov_log_error("EVENTLOOP refusing unset on internal wakeup fd %i",
                     socket);
        goto error;
    }

    if ((uint32_t)socket >= loop->fd_cap) {
        if (userdata)
            *userdata = NULL;
        pthread_mutex_unlock(&loop->lock);
        return true;
    }

    if (userdata)
        *userdata = loop->cb.socket[socket].data;

    active_remove_locked(loop, socket);

    // close poll listening at the socket
    loop->fds[socket].fd = -1;

    // deactivate poll listening
    loop->fds[socket].events = 0;

    // deactivate callback data
    loop->cb.socket[socket].events = 0;
    loop->cb.socket[socket].data = NULL;
    loop->cb.socket[socket].func = NULL;
    loop->generation[socket]++;

    /* After unset the callback is neither running nor called again. The
     * registration is removed first, see wait_for_callback. */
    wait_for_callback(loop, socket, OV_TIMER_INVALID);

    pthread_mutex_unlock(&loop->lock);

    /*
     *      FORCE the anouncement of the new
     *      callback over the wakeup trigger.
     *
     *      This will allow to add unset callbacks
     *      to a blocking poll runnnig within a
     *      different thread.
     */
    wakeup_poll(loop);
    return true;

error:
    return false;
}

/*------------------------------------------------------------------*/

static size_t timer_index_home(uint32_t id, size_t size) {
    return ((size_t)id * 2654435761u) & (size - 1);
}

static bool timer_index_find(const PollLoop *loop, uint32_t id,
                             uint32_t *out_pos) {

    if (!loop || (OV_TIMER_INVALID == id) || !loop->timer_index.ids ||
        (0 == loop->timer_index.size))
        return false;

    size_t mask = loop->timer_index.size - 1;
    size_t j = timer_index_home(id, loop->timer_index.size);

    for (size_t step = 0; step < loop->timer_index.size; step++) {
        uint32_t cur = loop->timer_index.ids[j];
        if (OV_TIMER_INVALID == cur)
            return false;
        if (cur == id) {
            if (out_pos)
                *out_pos = loop->timer_index.pos[j];
            return true;
        }
        j = (j + 1) & mask;
    }

    return false;
}

static void timer_index_set(PollLoop *loop, uint32_t id, uint32_t pos) {

    size_t mask = loop->timer_index.size - 1;
    size_t j = timer_index_home(id, loop->timer_index.size);

    for (size_t step = 0; step < loop->timer_index.size; step++) {
        uint32_t cur = loop->timer_index.ids[j];
        if ((OV_TIMER_INVALID == cur) || (cur == id)) {
            loop->timer_index.ids[j] = id;
            loop->timer_index.pos[j] = pos;
            return;
        }
        j = (j + 1) & mask;
    }
}

static void timer_index_remove(PollLoop *loop, uint32_t id) {

    size_t size = loop->timer_index.size;
    size_t mask = size - 1;
    size_t j = timer_index_home(id, size);

    for (size_t step = 0; step < size; step++) {
        uint32_t cur = loop->timer_index.ids[j];
        if (OV_TIMER_INVALID == cur)
            return;
        if (cur == id)
            break;
        j = (j + 1) & mask;
    }

    if (loop->timer_index.ids[j] != id)
        return;

    /* Backward-shift deletion: keeps probe chains intact with no tombstones. */
    size_t hole = j;
    size_t next = (hole + 1) & mask;
    while (OV_TIMER_INVALID != loop->timer_index.ids[next]) {
        size_t home = timer_index_home(loop->timer_index.ids[next], size);
        size_t dist_next = (next - home) & mask;
        size_t dist_hole = (next - hole) & mask;
        if (dist_next >= dist_hole) {
            loop->timer_index.ids[hole] = loop->timer_index.ids[next];
            loop->timer_index.pos[hole] = loop->timer_index.pos[next];
            hole = next;
        }
        next = (next + 1) & mask;
    }
    loop->timer_index.ids[hole] = OV_TIMER_INVALID;
    loop->timer_index.pos[hole] = 0;
}

static void timer_heap_swap(PollLoop *loop, uint32_t a, uint32_t b) {

    DataTimer tmp = loop->cb.timer[a];
    loop->cb.timer[a] = loop->cb.timer[b];
    loop->cb.timer[b] = tmp;

    timer_index_set(loop, loop->cb.timer[a].id, a);
    timer_index_set(loop, loop->cb.timer[b].id, b);
}

static void timer_heap_sift_up(PollLoop *loop, uint32_t i) {

    while (i > 0) {
        uint32_t parent = (i - 1) / 2;
        if (loop->cb.timer[i].absolute_usec >=
            loop->cb.timer[parent].absolute_usec)
            break;
        timer_heap_swap(loop, i, parent);
        i = parent;
    }
}

static void timer_heap_sift_down(PollLoop *loop, uint32_t i) {

    while (true) {
        uint32_t left = 2 * i + 1;
        uint32_t right = left + 1;
        uint32_t smallest = i;

        if ((left < loop->timer_count) &&
            (loop->cb.timer[left].absolute_usec <
             loop->cb.timer[smallest].absolute_usec))
            smallest = left;

        if ((right < loop->timer_count) &&
            (loop->cb.timer[right].absolute_usec <
             loop->cb.timer[smallest].absolute_usec))
            smallest = right;

        if (smallest == i)
            break;

        timer_heap_swap(loop, i, smallest);
        i = smallest;
    }
}

static void timer_heap_remove_at(PollLoop *loop, uint32_t pos) {

    if (!loop || (pos >= loop->timer_count))
        return;

    uint32_t removed_id = loop->cb.timer[pos].id;
    uint32_t last = loop->timer_count - 1;

    if (pos != last) {
        loop->cb.timer[pos] = loop->cb.timer[last];
        timer_index_set(loop, loop->cb.timer[pos].id, pos);
    }

    memset(&loop->cb.timer[last], 0, sizeof(DataTimer));
    loop->timer_count = last;
    timer_index_remove(loop, removed_id);

    if (pos < loop->timer_count) {
        timer_heap_sift_up(loop, pos);
        timer_heap_sift_down(loop, pos);
    }
}

/*---------------------------------------------------------------------------*/

// called with loop->lock held
static DataTimer *find_timer(PollLoop *loop, uint32_t id) {

    uint32_t pos = 0;
    if (!loop || !loop->cb.timer || !timer_index_find(loop, id, &pos) ||
        (pos >= loop->timer_count))
        return NULL;

    return &loop->cb.timer[pos];
}

/*---------------------------------------------------------------------------*/

// called with loop->lock held
static uint32_t next_timer_id(PollLoop *loop) {

    /* Called with a free slot available, so at most max.timers - 1 ids are
     * in use and this terminates. Skip OV_TIMER_INVALID and ids still in
     * use after a wrap around. */
    do {
        loop->last_timer_id++;
    } while ((OV_TIMER_INVALID == loop->last_timer_id) ||
             find_timer(loop, loop->last_timer_id));

    return loop->last_timer_id;
}

/*---------------------------------------------------------------------------*/

uint32_t impl_poll_event_loop_timer_set(ov_event_loop *self,
                                        uint64_t relative_usec, void *data,
                                        bool (*callback)(uint32_t id,
                                                         void *data)) {

    PollLoop *loop = AS_POLL_LOOP(self);
    if (!loop || !loop->cb.timer || !callback)
        goto error;

    uint64_t now = ov_time_get_current_time_usecs();

    if (0 == relative_usec)
        relative_usec = 1;

    pthread_mutex_lock(&loop->lock);

    if (loop->timer_count >= loop->config.max.timers) {
        pthread_mutex_unlock(&loop->lock);
        goto error;
    }

    uint32_t id = next_timer_id(loop);
    uint32_t pos = loop->timer_count++;
    DataTimer *timer = &loop->cb.timer[pos];

    timer->enabled = true;
    timer->id = id;
    // no overflow for a timer which is practically never
    timer->absolute_usec =
        (relative_usec > UINT64_MAX - now) ? UINT64_MAX : now + relative_usec;
    timer->userdata = data;
    timer->callback = callback;

    timer_index_set(loop, id, pos);
    timer_heap_sift_up(loop, pos);

    pthread_mutex_unlock(&loop->lock);

    /*
     *      FORCE the anouncement of the new
     *      callback over the wakeup trigger.
     *
     *      This will allow to add new callbacks
     *      to a blocking poll runnig within a
     *      different thread.
     */

    wakeup_poll(loop);

    return id;
error:
    return OV_TIMER_INVALID;
}

/*------------------------------------------------------------------*/

bool impl_poll_event_loop_timer_unset(ov_event_loop *self, uint32_t id,
                                      void **userdata) {

    PollLoop *loop = AS_POLL_LOOP(self);
    if (!loop || !loop->cb.timer || (id == 0))
        goto error;

    if (userdata)
        *userdata = NULL;

    pthread_mutex_lock(&loop->lock);

    // a firing timer is no longer in its slot, wait until it returned
    wait_for_callback(loop, -1, id);

    uint32_t pos = 0;
    if (!timer_index_find(loop, id, &pos) || (pos >= loop->timer_count)) {
        pthread_mutex_unlock(&loop->lock);
        return true;
    }

    if (userdata)
        *userdata = loop->cb.timer[pos].userdata;

    timer_heap_remove_at(loop, pos);

    pthread_mutex_unlock(&loop->lock);

    /*
     *      FORCE the anouncement of the new
     *      callback over the wakeup trigger.
     *
     *      This will allow to add new callbacks
     *      to a blocking poll runnnig within a
     *      different thread.
     */

    wakeup_poll(loop);

    return true;
error:
    return false;
}

/*---------------------------------------------------------------------------*/

bool just_read_empty(int socket, uint8_t events, void *data) {

    if (socket < 0 || !events || !data)
        goto error;

    char buf[100];
    ssize_t bytes = read(socket, buf, 100);
    (void)bytes;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/
