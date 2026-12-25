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
        @file           ov_socket_async.c
        @author         Spacecomms GmbH

        @date           2026-12-11

        @ingroup        ov_socket

        @brief          Non-blocking asynchronous DNS resolution and socket
                        connect helper with non-blocking teardown (bounded
                        worker join + safe detach for hung resolver threads).

        ------------------------------------------------------------------------
*/
#include "../include/ov_socket_async.h"
#include "../include/ov_thread_pool.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <netdb.h>
#include <ov_arch/ov_arch_pthread.h>
#include <ov_arch/ov_arch_socket.h>
#include <ov_base/ov_time.h>
#include <ov_log/ov_log.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define ASYNC_DEFAULT_MAX_PENDING 256
#define ASYNC_DEFAULT_THREADS 2
#define ASYNC_DEFAULT_TIMEOUT_MSEC 5000
#define ASYNC_FREE_JOIN_WAIT_MSEC 50

/*----------------------------------------------------------------------------*/

typedef enum {
    ASYNC_REQ_RESOLVE = 1,
    ASYNC_REQ_CONNECT
} AsyncReqType;

/*----------------------------------------------------------------------------*/

typedef struct AsyncMsg AsyncMsg;

struct AsyncMsg {
    AsyncMsg *next;
    AsyncReqType type;
    ov_socket_async *owner;

    ov_socket_configuration config;
    int preferred_family;
    uint32_t timeout_msec;

    void *userdata;
    ov_socket_async_resolve_cb resolve_cb;
    ov_socket_async_connect_cb connect_cb;
    ov_socket_async_cancel_cb cancel_cb;

    bool ok;
    bool delivered;
    struct sockaddr_storage addr;
    socklen_t addrlen;
    char ip[OV_HOST_NAME_MAX];
    int result_socket;
    ov_socket_error err;
};

/*----------------------------------------------------------------------------*/

typedef struct {
    pthread_t tid;
    bool created;
    bool exited;
    ov_socket_async *owner;
    AsyncMsg *active_msg;
} AsyncWorker;

/*----------------------------------------------------------------------------*/

struct ov_socket_async {
    ov_event_loop *loop;
    int notify_fds[2];

    pthread_mutex_t lock;
    pthread_cond_t work_cond;
    pthread_cond_t done_cond;

    AsyncMsg *in_head;
    AsyncMsg *in_tail;
    AsyncMsg *out_head;
    AsyncMsg *out_tail;
    AsyncMsg *cancel_head;

    AsyncWorker *workers;
    size_t num_workers;
    size_t alive_workers;

    size_t max_pending;
    atomic_size_t pending;
    atomic_bool stopping;

    bool owner_gone;
    bool notify_pending;
    bool *in_cb_freed;
    AsyncMsg **in_cb_batch;

    /* Optional test hook: artificial worker delay before running request */
    uint32_t test_worker_delay_msec;
};

/*----------------------------------------------------------------------------*/

bool ov_socket_resolve_numeric(const char *host, uint16_t port,
                               struct sockaddr_storage *sa, socklen_t *sa_len,
                               char *ip_out, size_t ip_out_size) {

    if (!host || (0 == host[0]))
        return false;

    char cleaned[OV_HOST_NAME_MAX] = {0};
    size_t len = strnlen(host, sizeof(cleaned));
    if ((0 == len) || (len >= sizeof(cleaned)))
        return false;

    const char *src = host;
    if ((len > 2) && ('[' == host[0]) && (']' == host[len - 1])) {
        src = host + 1;
        len -= 2;
    }

    memcpy(cleaned, src, len);
    cleaned[len] = 0;

    struct sockaddr_storage local_sa = {0};
    socklen_t local_len = 0;
    struct in_addr v4 = {0};
    struct in6_addr v6 = {0};

    if (1 == inet_pton(AF_INET, cleaned, &v4)) {
        struct sockaddr_in *in = (struct sockaddr_in *)&local_sa;
        in->sin_family = AF_INET;
        in->sin_port = htons(port);
        in->sin_addr = v4;
        local_len = sizeof(struct sockaddr_in);
        if (ip_out && (ip_out_size > 0)) {
            if (!inet_ntop(AF_INET, &v4, ip_out, (socklen_t)ip_out_size))
                return false;
        }
    } else if (1 == inet_pton(AF_INET6, cleaned, &v6)) {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&local_sa;
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons(port);
        in6->sin6_addr = v6;
        local_len = sizeof(struct sockaddr_in6);
        if (ip_out && (ip_out_size > 0)) {
            if (!inet_ntop(AF_INET6, &v6, ip_out, (socklen_t)ip_out_size))
                return false;
        }
    } else {
        return false;
    }

    if (sa)
        *sa = local_sa;
    if (sa_len)
        *sa_len = local_len;

    return true;
}

/*----------------------------------------------------------------------------*/

int ov_socket_take_error(int fd) {

    int error = 0;
    socklen_t len = sizeof(error);

    if (0 != getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len))
        return errno;

    return error;
}

/*----------------------------------------------------------------------------*/

int ov_socket_connect_nonblocking_literal(ov_socket_configuration config,
                                          bool *in_progress,
                                          ov_socket_error *err_return) {

    ov_socket_error e = {0};
    int fd = -1;

    if (in_progress)
        *in_progress = false;

    int socktype = 0;
    switch (config.type) {
    case TCP:
    case TLS:
        socktype = SOCK_STREAM;
        break;
    case UDP:
    case DTLS:
        socktype = SOCK_DGRAM;
        break;
    default:
        e.err = EINVAL;
        goto error;
    }

    struct sockaddr_storage sa = {0};
    socklen_t sa_len = 0;

    if (!ov_socket_resolve_numeric(config.host, config.port, &sa, &sa_len, NULL,
                                   0)) {
        e.gai = EAI_NONAME;
        goto error;
    }

    fd = ov_arch_socket_cloexec(sa.ss_family, socktype, 0);
    if (fd < 0) {
        e.err = errno;
        goto error;
    }

    if (!ov_socket_ensure_nonblocking(fd)) {
        e.err = errno;
        goto error;
    }

    /* Non-blocking connect(): on EINTR the kernel continues the handshake
     * asynchronously; retrying connect() violates POSIX (returns EALREADY). */
    int rc = connect(fd, (const struct sockaddr *)&sa, sa_len);

    if (0 == rc) {
        if (err_return)
            *err_return = e;
        return fd;
    }

    if ((EINPROGRESS == errno) || (EINTR == errno)) {
        if (in_progress)
            *in_progress = true;
        if (err_return)
            *err_return = e;
        return fd;
    }

    e.err = errno;

error:
    if (fd >= 0)
        close(fd);
    if (err_return)
        *err_return = e;
    return -1;
}

/*----------------------------------------------------------------------------*/

static void async_msg_free(AsyncMsg *m) {

    if (!m)
        return;

    if (m->result_socket >= 0) {
        close(m->result_socket);
        m->result_socket = -1;
    }

    if (!m->delivered && m->cancel_cb) {
        m->delivered = true;
        m->cancel_cb(m->userdata);
    }

    if (m->owner) {
        atomic_fetch_sub(&m->owner->pending, 1);
        m->owner = NULL;
    }

    free(m);
}

/*----------------------------------------------------------------------------*/

static void async_msg_list_cancel(AsyncMsg *head, bool detach_owner) {

    while (head) {
        AsyncMsg *next = head->next;
        head->next = NULL;
        if (detach_owner)
            head->owner = NULL;
        async_msg_free(head);
        head = next;
    }
}

/*----------------------------------------------------------------------------*/

static void async_destroy(ov_socket_async *self) {

    if (!self)
        return;

    if (self->notify_fds[0] >= 0) {
        close(self->notify_fds[0]);
        self->notify_fds[0] = -1;
    }
    if (self->notify_fds[1] >= 0) {
        close(self->notify_fds[1]);
        self->notify_fds[1] = -1;
    }

    pthread_cond_destroy(&self->done_cond);
    pthread_cond_destroy(&self->work_cond);
    pthread_mutex_destroy(&self->lock);
    free(self->workers);
    free(self);
}

/*----------------------------------------------------------------------------*/

static bool resolve_worker(AsyncMsg *m) {

    char portstr[8] = {0};
    snprintf(portstr, sizeof(portstr), "%" PRIu16, m->config.port);

    if (ov_socket_resolve_numeric(m->config.host, m->config.port, &m->addr,
                                  &m->addrlen, m->ip, sizeof(m->ip))) {
        m->ok = true;
        return true;
    }

    struct addrinfo hints = {0};
    struct addrinfo *res = NULL;

    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = ((UDP == m->config.type) || (DTLS == m->config.type))
                            ? SOCK_DGRAM
                            : SOCK_STREAM;

    m->err.gai = getaddrinfo(m->config.host, portstr, &hints, &res);
    if ((0 != m->err.gai) || !res) {
        if (res)
            freeaddrinfo(res);
        m->ok = false;
        return true;
    }

    const struct addrinfo *chosen = res;
    if (AF_UNSPEC != m->preferred_family) {
        for (const struct addrinfo *it = res; it; it = it->ai_next) {
            if (it->ai_family == m->preferred_family) {
                chosen = it;
                break;
            }
        }
    }

    if (chosen->ai_addr &&
        (chosen->ai_addrlen <= sizeof(struct sockaddr_storage))) {
        memcpy(&m->addr, chosen->ai_addr, chosen->ai_addrlen);
        m->addrlen = chosen->ai_addrlen;
        uint16_t parsed_port = 0;
        if (ov_socket_parse_sockaddr_storage(&m->addr, m->ip, sizeof(m->ip),
                                             &parsed_port)) {
            m->ok = true;
        }
    }

    freeaddrinfo(res);
    return true;
}

/*----------------------------------------------------------------------------*/

/* The queue of a server may be full: a blocking connect waited for it without
 * any end on Linux, longer than the timeout and the stop of the threads. */
static bool connect_local(AsyncMsg *m, ov_socket_async *self) {

    const uint32_t timeout_msec =
        m->timeout_msec ? m->timeout_msec : ASYNC_DEFAULT_TIMEOUT_MSEC;

    const uint64_t deadline = ov_time_get_current_time_usecs() +
                              (uint64_t)timeout_msec * 1000ULL;

    while (!atomic_load(&self->stopping)) {

        m->err = (ov_socket_error){0};
        m->result_socket =
            ov_socket_connect_nonblocking_local(m->config.host, &m->err);

        if (m->result_socket >= 0) {
            m->ok = true;
            break;
        }

        if ((EAGAIN != m->err.err) && (EINTR != m->err.err))
            break;

        if (ov_time_get_current_time_usecs() >= deadline) {
            m->err.err = ETIMEDOUT;
            break;
        }

        (void)poll(NULL, 0, 20);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool connect_worker(AsyncMsg *m, ov_socket_async *self) {

    if (LOCAL == m->config.type)
        return connect_local(m, self);

    char portstr[8] = {0};
    snprintf(portstr, sizeof(portstr), "%" PRIu16, m->config.port);

    struct addrinfo hints = {0};
    struct addrinfo *res = NULL;

    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = ((UDP == m->config.type) || (DTLS == m->config.type))
                            ? SOCK_DGRAM
                            : SOCK_STREAM;
    hints.ai_flags = AI_NUMERICHOST;

    m->err.gai = getaddrinfo(m->config.host, portstr, &hints, &res);
    if (0 != m->err.gai) {
        hints.ai_flags = 0;
        m->err.gai = getaddrinfo(m->config.host, portstr, &hints, &res);
    }

    if ((0 != m->err.gai) || !res) {
        if (res)
            freeaddrinfo(res);
        return true;
    }

    uint32_t timeout_msec =
        m->timeout_msec ? m->timeout_msec : ASYNC_DEFAULT_TIMEOUT_MSEC;

    int fd = -1;
    for (struct addrinfo *cur = res; cur; cur = cur->ai_next) {

        if (atomic_load(&self->stopping))
            break;

        fd = ov_arch_socket_cloexec(cur->ai_family, cur->ai_socktype,
                                    cur->ai_protocol);
        if (fd < 0) {
            m->err.err = errno;
            continue;
        }

        if (!ov_socket_ensure_nonblocking(fd)) {
            m->err.err = errno;
            close(fd);
            fd = -1;
            continue;
        }

        /* On EINTR the kernel continues the connect asynchronously; poll for
         * POLLOUT + SO_ERROR instead of calling connect() a second time. */
        int rc = connect(fd, cur->ai_addr, cur->ai_addrlen);

        if (0 == rc) {
            m->err.err = 0;
            break;
        }

        if ((EINPROGRESS == errno) || (EINTR == errno)) {
            struct pollfd pfd = {.fd = fd, .events = POLLOUT};
            uint64_t deadline = ov_time_get_current_time_usecs() +
                                (uint64_t)timeout_msec * 1000ULL;
            int pr = -1;

            while (!atomic_load(&self->stopping)) {
                uint64_t now = ov_time_get_current_time_usecs();
                if (now >= deadline) {
                    pr = 0;
                    break;
                }
                uint64_t rem_ms = (deadline - now + 999ULL) / 1000ULL;
                /* Wake periodically to observe stopping promptly. */
                if (rem_ms > 200ULL)
                    rem_ms = 200ULL;
                pr = poll(&pfd, 1, (int)rem_ms);
                if (pr < 0) {
                    if (EINTR == errno)
                        continue;
                    break;
                }
                if (pr > 0)
                    break;
            }

            if (1 == pr) {
                int so_error = -1;
                socklen_t len = sizeof(so_error);
                if ((0 == getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error,
                                     &len)) &&
                    (0 == so_error)) {
                    m->err.err = 0;
                    break;
                }
                m->err.err = (so_error > 0) ? so_error : ECONNREFUSED;
            } else if (0 == pr) {
                m->err.err = ETIMEDOUT;
            } else {
                m->err.err = errno;
            }
        } else {
            m->err.err = errno;
        }

        close(fd);
        fd = -1;
    }

    freeaddrinfo(res);

    if ((fd >= 0) && !atomic_load(&self->stopping)) {
        m->result_socket = fd;
        m->ok = true;
    } else if (fd >= 0) {
        close(fd);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void *worker_main(void *arg) {

    AsyncWorker *w = arg;
    ov_socket_async *self = w->owner;

    for (;;) {
        pthread_mutex_lock(&self->lock);
        while (!self->in_head && !atomic_load(&self->stopping)) {
            pthread_cond_wait(&self->work_cond, &self->lock);
        }

        if (atomic_load(&self->stopping)) {
            pthread_mutex_unlock(&self->lock);
            break;
        }

        AsyncMsg *m = self->in_head;
        self->in_head = m->next;
        if (!self->in_head)
            self->in_tail = NULL;
        m->next = NULL;
        w->active_msg = m;

        uint32_t delay_ms = self->test_worker_delay_msec;
        pthread_mutex_unlock(&self->lock);

        if (delay_ms > 0)
            (void)poll(NULL, 0, (int)delay_ms);

        if (!atomic_load(&self->stopping)) {
            if (ASYNC_REQ_RESOLVE == m->type)
                resolve_worker(m);
            else if (ASYNC_REQ_CONNECT == m->type)
                connect_worker(m, self);
        }

        bool free_here = false;
        pthread_mutex_lock(&self->lock);
        w->active_msg = NULL;
        if (!atomic_load(&self->stopping) && !self->owner_gone) {
            if (self->out_tail)
                self->out_tail->next = m;
            else
                self->out_head = m;
            self->out_tail = m;

            if (!self->notify_pending && (self->notify_fds[1] >= 0)) {
                uint8_t byte = 1;
                ssize_t wr = 0;
                int flags = MSG_DONTWAIT;
#if defined(MSG_NOSIGNAL)
                flags |= MSG_NOSIGNAL;
#endif
                do {
                    wr = send(self->notify_fds[1], &byte, 1, flags);
                } while ((-1 == wr) && (EINTR == errno));
                if (1 == wr)
                    self->notify_pending = true;
            }
        } else if (!self->owner_gone) {
            /* Owner is inside ov_socket_async_free(): defer cancellation to
             * the caller's thread so cancel_cb never runs on a worker thread. */
            m->next = self->cancel_head;
            self->cancel_head = m;
        } else {
            /* Owner already cancelled active_msg on the caller thread before
             * detaching; only close any result socket and free m here. */
            free_here = true;
        }
        pthread_mutex_unlock(&self->lock);

        if (free_here)
            async_msg_free(m);
    }

    bool should_destroy = false;
    pthread_mutex_lock(&self->lock);
    w->exited = true;
    self->alive_workers--;
    pthread_cond_signal(&self->done_cond);
    if ((0 == self->alive_workers) && self->owner_gone)
        should_destroy = true;
    pthread_mutex_unlock(&self->lock);

    if (should_destroy)
        async_destroy(self);

    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool on_notify_readable(int fd, uint8_t events, void *userdata) {

    (void)events;

    ov_socket_async *self = userdata;
    if (!self)
        return false;

    /* Drain wakeup socket and steal completed batch under lock. */
    pthread_mutex_lock(&self->lock);
    uint8_t drain[64];
    for (;;) {
        ssize_t r = recv(fd, drain, sizeof(drain), MSG_DONTWAIT);
        if (r > 0)
            continue;
        if ((-1 == r) && (EINTR == errno))
            continue;
        break;
    }
    self->notify_pending = false;

    AsyncMsg *batch = self->out_head;
    self->out_head = NULL;
    self->out_tail = NULL;
    pthread_mutex_unlock(&self->lock);

    while (batch) {
        AsyncMsg *m = batch;
        batch = m->next;
        m->next = NULL;

        if (atomic_load(&self->stopping)) {
            async_msg_free(m);
            continue;
        }

        m->delivered = true;

        /* Count down BEFORE invoking the callback: the callback MAY call
         * ov_socket_async_free(self), after which self must not be touched. */
        if (m->owner) {
            atomic_fetch_sub(&m->owner->pending, 1);
            m->owner = NULL;
        }

        bool freed = false;
        self->in_cb_freed = &freed;
        self->in_cb_batch = &batch;

        if (ASYNC_REQ_RESOLVE == m->type) {
            if (m->resolve_cb) {
                m->resolve_cb(m->userdata, m->ok, m->ok ? &m->addr : NULL,
                              m->ok ? m->addrlen : 0, m->ok ? m->ip : NULL,
                              m->config.port, m->err);
            }
        } else if (ASYNC_REQ_CONNECT == m->type) {
            int sock = m->result_socket;
            m->result_socket = -1; /* ownership transfers to callback */
            if (m->connect_cb) {
                m->connect_cb(m->userdata, sock, m->err);
            } else if (sock >= 0) {
                close(sock);
            }
        }

        async_msg_free(m);

        if (freed) {
            /* self was freed inside the callback; ov_socket_async_free()
             * already stole and cancelled any remaining messages in batch
             * before returning to the caller. */
            return true;
        }

        self->in_cb_freed = NULL;
        self->in_cb_batch = NULL;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool create_nonblocking_socketpair(int fds[2]) {

    fds[0] = -1;
    fds[1] = -1;

    if (0 != socketpair(AF_UNIX, SOCK_STREAM, 0, fds))
        return false;

    for (int i = 0; i < 2; i++) {
        int fdflags = fcntl(fds[i], F_GETFD, 0);
        if ((fdflags < 0) ||
            (0 != fcntl(fds[i], F_SETFD, fdflags | FD_CLOEXEC)))
            goto error;

        int fl = fcntl(fds[i], F_GETFL, 0);
        if ((fl < 0) || (0 != fcntl(fds[i], F_SETFL, fl | O_NONBLOCK)))
            goto error;

#if defined(SO_NOSIGPIPE)
        int one = 1;
        (void)setsockopt(fds[i], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    }

    return true;

error:
    if (fds[0] >= 0)
        close(fds[0]);
    if (fds[1] >= 0)
        close(fds[1]);
    fds[0] = -1;
    fds[1] = -1;
    return false;
}

/*----------------------------------------------------------------------------*/

ov_socket_async *ov_socket_async_create(ov_event_loop *loop, size_t max_pending,
                                        size_t num_threads) {

    if (!loop)
        return NULL;

    ov_socket_async *self = calloc(1, sizeof(ov_socket_async));
    if (!self)
        return NULL;

    self->loop = loop;
    self->notify_fds[0] = -1;
    self->notify_fds[1] = -1;
    self->max_pending = max_pending ? max_pending : ASYNC_DEFAULT_MAX_PENDING;
    atomic_init(&self->pending, 0);
    atomic_init(&self->stopping, false);

    size_t threads = num_threads ? num_threads : ASYNC_DEFAULT_THREADS;
    if (threads > OV_THREAD_POOL_MAX_THREADS)
        threads = OV_THREAD_POOL_MAX_THREADS;

    if (0 != pthread_mutex_init(&self->lock, NULL)) {
        free(self);
        return NULL;
    }
    if (0 != pthread_cond_init(&self->work_cond, NULL)) {
        pthread_mutex_destroy(&self->lock);
        free(self);
        return NULL;
    }
    if (0 != ov_arch_pthread_cond_init(&self->done_cond)) {
        pthread_cond_destroy(&self->work_cond);
        pthread_mutex_destroy(&self->lock);
        free(self);
        return NULL;
    }

    if (!create_nonblocking_socketpair(self->notify_fds))
        goto error;

    self->workers = calloc(threads, sizeof(AsyncWorker));
    if (!self->workers)
        goto error;
    self->num_workers = threads;

    if (!loop->callback.set(loop, self->notify_fds[0], OV_EVENT_IO_IN, self,
                            on_notify_readable))
        goto error;

    pthread_mutex_lock(&self->lock);
    for (size_t i = 0; i < threads; i++) {
        self->workers[i].owner = self;
        // signals are for the threads of the service
        sigset_t all;
        sigset_t old;
        sigfillset(&all);
        pthread_sigmask(SIG_SETMASK, &all, &old);
        const int failed = pthread_create(&self->workers[i].tid, NULL,
                                          worker_main, &self->workers[i]);
        pthread_sigmask(SIG_SETMASK, &old, NULL);

        if (0 != failed) {
            pthread_mutex_unlock(&self->lock);
            goto error_stop;
        }
        self->workers[i].created = true;
        self->alive_workers++;
    }
    pthread_mutex_unlock(&self->lock);

    return self;

error_stop:
    ov_socket_async_free(self);
    return NULL;

error:
    async_destroy(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_socket_async *ov_socket_async_free(ov_socket_async *self) {

    if (!self)
        return NULL;

    atomic_store(&self->stopping, true);

    AsyncMsg *cancel_batch = NULL;
    if (self->in_cb_freed) {
        *self->in_cb_freed = true;
        self->in_cb_freed = NULL;
    }
    if (self->in_cb_batch) {
        cancel_batch = *self->in_cb_batch;
        *self->in_cb_batch = NULL;
        self->in_cb_batch = NULL;
    }

    /* Detach from event loop immediately so the caller may free loop right
     * after ov_socket_async_free() returns, even if a worker is detached. */
    if (self->loop && (self->notify_fds[0] >= 0)) {
        self->loop->callback.unset(self->loop, self->notify_fds[0], NULL);
    }
    self->loop = NULL;

    pthread_mutex_lock(&self->lock);
    AsyncMsg *cancel_in = self->in_head;
    self->in_head = NULL;
    self->in_tail = NULL;
    AsyncMsg *cancel_out = self->out_head;
    self->out_head = NULL;
    self->out_tail = NULL;
    pthread_cond_broadcast(&self->work_cond);
    pthread_mutex_unlock(&self->lock);

    /* Cancel queued, undelivered, and in-flight batch requests outside the lock
     * so all cancel callbacks complete before ov_socket_async_free() returns. */
    async_msg_list_cancel(cancel_batch, false);
    async_msg_list_cancel(cancel_in, false);
    async_msg_list_cancel(cancel_out, false);

    /* Wait briefly (on monotonic clock) for idle/finishing workers to exit. */
    struct timespec start_ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &start_ts);
    const uint64_t wait_usec = (uint64_t)ASYNC_FREE_JOIN_WAIT_MSEC * 1000ULL;

    pthread_mutex_lock(&self->lock);
    while (self->alive_workers > 0) {
        struct timespec now_ts = {0};
        clock_gettime(CLOCK_MONOTONIC, &now_ts);
        uint64_t elapsed_usec = 0;
        int64_t dsec = (int64_t)now_ts.tv_sec - (int64_t)start_ts.tv_sec;
        int64_t dnsec = (int64_t)now_ts.tv_nsec - (int64_t)start_ts.tv_nsec;
        if (dsec >= (int64_t)(wait_usec / 1000000ULL + 2)) {
            elapsed_usec = wait_usec;
        } else {
            int64_t elapsed_signed = dsec * 1000000LL + dnsec / 1000LL;
            if (elapsed_signed > 0)
                elapsed_usec = (uint64_t)elapsed_signed;
        }
        if (elapsed_usec >= wait_usec)
            break;

        int rc = ov_arch_pthread_cond_wait_usec(
            &self->done_cond, &self->lock, wait_usec - elapsed_usec);
        if ((0 != rc) && (EINTR != rc))
            break;
    }

    AsyncMsg *cancel_late = self->cancel_head;
    self->cancel_head = NULL;

    if (0 == self->alive_workers) {
        pthread_mutex_unlock(&self->lock);
        async_msg_list_cancel(cancel_late, false);
        for (size_t i = 0; i < self->num_workers; i++) {
            if (self->workers[i].created)
                pthread_join(self->workers[i].tid, NULL);
        }
        async_destroy(self);
        return NULL;
    }

    /* At least one worker is still blocked (e.g. inside getaddrinfo): capture
     * any in-flight cancel callbacks synchronously so they run on the caller's
     * thread before ov_socket_async_free() returns, then detach all workers
     * and hand ownership of self to the last exiting worker. */
    typedef struct {
        ov_socket_async_cancel_cb cb;
        void *userdata;
    } PendingCancel;

    PendingCancel inflight[OV_THREAD_POOL_MAX_THREADS];
    size_t inflight_count = 0;

    for (size_t i = 0; i < self->num_workers; i++) {
        AsyncMsg *m = self->workers[i].active_msg;
        if (m && !m->delivered) {
            m->delivered = true;
            if (m->cancel_cb && (inflight_count < OV_THREAD_POOL_MAX_THREADS)) {
                inflight[inflight_count].cb = m->cancel_cb;
                inflight[inflight_count].userdata = m->userdata;
                inflight_count++;
            }
            m->cancel_cb = NULL;
        }
        if (self->workers[i].created)
            pthread_detach(self->workers[i].tid);
    }
    /* Messages finished inside the join window are cancelled below, after
     * the unlock. Settle their pending count here and detach them from self:
     * async_msg_free() must not touch self once the last worker may have
     * freed it. */
    for (AsyncMsg *m = cancel_late; m; m = m->next) {
        if (m->owner) {
            atomic_fetch_sub(&self->pending, 1);
            m->owner = NULL;
        }
    }

    /* self belongs to the last worker from the unlock on: it may be freed
     * at once, so nothing of it is read after that */
    const size_t detached_workers = self->alive_workers;
    self->owner_gone = true;
    pthread_mutex_unlock(&self->lock);

    /* Never touch self after unlocking once owner_gone is true. */
    async_msg_list_cancel(cancel_late, true);
    for (size_t i = 0; i < inflight_count; i++) {
        inflight[i].cb(inflight[i].userdata);
    }

    ov_log_warning("ov_socket_async_free: detached %zu busy resolver worker(s) "
                   "to avoid blocking event loop",
                   detached_workers);

    return NULL;
}

/*----------------------------------------------------------------------------*/

size_t ov_socket_async_pending(const ov_socket_async *self) {

    if (!self)
        return 0;

    return atomic_load(&self->pending);
}

/*----------------------------------------------------------------------------*/

static bool reserve_slot(ov_socket_async *self) {

    size_t cur = atomic_load(&self->pending);
    while (cur < self->max_pending) {
        if (atomic_compare_exchange_weak(&self->pending, &cur, cur + 1))
            return true;
    }
    return false;
}

/*----------------------------------------------------------------------------*/

static bool enqueue_request(ov_socket_async *self, AsyncMsg *m) {

    pthread_mutex_lock(&self->lock);
    if (atomic_load(&self->stopping) || self->owner_gone) {
        pthread_mutex_unlock(&self->lock);
        return false;
    }

    if (self->in_tail)
        self->in_tail->next = m;
    else
        self->in_head = m;
    self->in_tail = m;

    pthread_cond_signal(&self->work_cond);
    pthread_mutex_unlock(&self->lock);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_socket_async_resolve(ov_socket_async *self, const char *host,
                             uint16_t port, ov_socket_transport transport,
                             int preferred_family, void *userdata,
                             ov_socket_async_resolve_cb callback,
                             ov_socket_async_cancel_cb on_cancel) {

    if (!self || !host || (0 == host[0]) || !callback)
        return false;

    if (atomic_load(&self->stopping))
        return false;

    size_t hlen = strnlen(host, OV_HOST_NAME_MAX);
    if ((0 == hlen) || (hlen >= OV_HOST_NAME_MAX))
        return false;

    if (!reserve_slot(self))
        return false;

    AsyncMsg *m = calloc(1, sizeof(AsyncMsg));
    if (!m) {
        atomic_fetch_sub(&self->pending, 1);
        return false;
    }

    m->type = ASYNC_REQ_RESOLVE;
    m->owner = self;
    memcpy(m->config.host, host, hlen + 1);
    m->config.port = port;
    m->config.type = transport;
    m->preferred_family = preferred_family;
    m->userdata = userdata;
    m->resolve_cb = callback;
    m->cancel_cb = on_cancel;
    m->result_socket = -1;

    if (!enqueue_request(self, m)) {
        m->delivered = true; /* caller sees false return, do not fire cancel */
        async_msg_free(m);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_socket_async_connect(ov_socket_async *self,
                             ov_socket_configuration config,
                             uint32_t timeout_msec, void *userdata,
                             ov_socket_async_connect_cb callback,
                             ov_socket_async_cancel_cb on_cancel) {

    if (!self || !callback || (0 == config.host[0]))
        return false;

    if (atomic_load(&self->stopping))
        return false;

    switch (config.type) {
    case TCP:
    case TLS:
    case UDP:
    case DTLS:
    case LOCAL:
        break;
    default:
        return false;
    }

    if (!memchr(config.host, 0, sizeof(config.host)))
        return false;

    if (!reserve_slot(self))
        return false;

    AsyncMsg *m = calloc(1, sizeof(AsyncMsg));
    if (!m) {
        atomic_fetch_sub(&self->pending, 1);
        return false;
    }

    m->type = ASYNC_REQ_CONNECT;
    m->owner = self;
    m->config = config;
    m->timeout_msec = timeout_msec;
    m->userdata = userdata;
    m->connect_cb = callback;
    m->cancel_cb = on_cancel;
    m->result_socket = -1;

    if (!enqueue_request(self, m)) {
        m->delivered = true;
        async_msg_free(m);
        return false;
    }

    return true;
}
