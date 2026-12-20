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
                        connect helper backed by ov_thread_loop.

        ------------------------------------------------------------------------
*/
#include "../include/ov_socket_async.h"
#include "../include/ov_thread_loop.h"
#include "../include/ov_thread_message.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <netdb.h>
#include <ov_arch/ov_arch_socket.h>
#include <ov_base/ov_time.h>
#include <ov_log/ov_log.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ASYNC_DEFAULT_MAX_PENDING 256
#define ASYNC_DEFAULT_THREADS 2
#define ASYNC_DEFAULT_TIMEOUT_MSEC 5000

/*----------------------------------------------------------------------------*/

typedef enum {
    ASYNC_REQ_RESOLVE = OV_THREAD_MESSAGE_START_USER_TYPES + 1,
    ASYNC_REQ_CONNECT
} AsyncReqType;

/*----------------------------------------------------------------------------*/

struct ov_socket_async {
    ov_event_loop *loop;
    ov_thread_loop *threads;
    size_t max_pending;
    atomic_size_t pending;
    atomic_bool stopping;
};

/*----------------------------------------------------------------------------*/

typedef struct {
    ov_thread_message public;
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
} AsyncMsg;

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

    int rc = 0;
    do {
        rc = connect(fd, (const struct sockaddr *)&sa, sa_len);
    } while ((0 != rc) && (EINTR == errno));

    if (0 == rc) {
        if (err_return)
            *err_return = e;
        return fd;
    }

    if (EINPROGRESS == errno) {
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

static ov_thread_message *async_msg_free(ov_thread_message *msg) {

    if (!msg)
        return NULL;

    AsyncMsg *m = (AsyncMsg *)msg;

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
    return NULL;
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

        int rc = 0;
        do {
            rc = connect(fd, cur->ai_addr, cur->ai_addrlen);
        } while ((0 != rc) && (EINTR == errno));

        if (0 == rc) {
            m->err.err = 0;
            break;
        }

        if (EINPROGRESS == errno) {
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

static bool handle_in_thread(ov_thread_loop *tl, ov_thread_message *msg) {

    ov_socket_async *self = ov_thread_loop_get_data(tl);
    AsyncMsg *m = (AsyncMsg *)msg;

    if (!self || !m) {
        ov_thread_message_free(msg);
        return false;
    }

    if (atomic_load(&self->stopping)) {
        ov_thread_message_free(msg);
        return true;
    }

    if (ASYNC_REQ_RESOLVE == msg->type) {
        resolve_worker(m);
    } else if (ASYNC_REQ_CONNECT == msg->type) {
        connect_worker(m, self);
    }

    if (atomic_load(&self->stopping) ||
        !ov_thread_loop_send_message(tl, msg, OV_RECEIVER_EVENT_LOOP)) {
        ov_thread_message_free(msg);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool handle_in_loop(ov_thread_loop *tl, ov_thread_message *msg) {

    ov_socket_async *self = ov_thread_loop_get_data(tl);
    AsyncMsg *m = (AsyncMsg *)msg;

    if (!m)
        return false;

    if (!self || atomic_load(&self->stopping)) {
        ov_thread_message_free(msg);
        return true;
    }

    m->delivered = true;

    /* The request is done for the handle BEFORE its callback is called:
     * the callback MAY free the handle (ov_socket_async_free), and neither
     * the release of the message below nor anything else here touches the
     * handle afterwards. Counted down when the callback returned, it was
     * counted down at a freed handle. */

    if (m->owner) {
        atomic_fetch_sub(&m->owner->pending, 1);
        m->owner = NULL;
    }

    self = NULL;

    if (ASYNC_REQ_RESOLVE == msg->type) {
        if (m->resolve_cb) {
            m->resolve_cb(m->userdata, m->ok, m->ok ? &m->addr : NULL,
                          m->ok ? m->addrlen : 0, m->ok ? m->ip : NULL,
                          m->config.port, m->err);
        }
    } else if (ASYNC_REQ_CONNECT == msg->type) {
        int fd = m->result_socket;
        m->result_socket = -1; /* ownership transfers to callback */
        if (m->connect_cb) {
            m->connect_cb(m->userdata, fd, m->err);
        } else if (fd >= 0) {
            close(fd);
        }
    }

    ov_thread_message_free(msg);
    return true;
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
    self->max_pending = max_pending ? max_pending : ASYNC_DEFAULT_MAX_PENDING;
    atomic_init(&self->pending, 0);
    atomic_init(&self->stopping, false);

    ov_thread_loop_callbacks cbs = {
        .handle_message_in_thread = handle_in_thread,
        .handle_message_in_loop = handle_in_loop,
    };

    self->threads = ov_thread_loop_create(loop, cbs, self);
    if (!self->threads)
        goto error;

    size_t threads = num_threads ? num_threads : ASYNC_DEFAULT_THREADS;
    size_t qcap = self->max_pending + threads + 16;

    ov_thread_loop_config tcfg = {
        .disable_to_loop_queue = false,
        .message_queue_capacity = qcap,
        .lock_timeout_usecs = 100 * 1000,
        .num_threads = threads,
    };

    if (!ov_thread_loop_reconfigure(self->threads, tcfg))
        goto error;

    if (!ov_thread_loop_start_threads(self->threads))
        goto error;

    return self;

error:
    if (self->threads)
        ov_thread_loop_free(self->threads);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_socket_async *ov_socket_async_free(ov_socket_async *self) {

    if (!self)
        return NULL;

    atomic_store(&self->stopping, true);

    if (self->threads) {
        self->threads = ov_thread_loop_free(self->threads);
        if (self->threads)
            return self;
    }

    free(self);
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

    m->public.magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES;
    m->public.type = ASYNC_REQ_RESOLVE;
    m->public.free = async_msg_free;
    m->owner = self;
    memcpy(m->config.host, host, hlen + 1);
    m->config.port = port;
    m->config.type = transport;
    m->preferred_family = preferred_family;
    m->userdata = userdata;
    m->resolve_cb = callback;
    m->cancel_cb = on_cancel;
    m->result_socket = -1;

    if (!ov_thread_loop_send_message(self->threads, (ov_thread_message *)m,
                                     OV_RECEIVER_THREAD)) {
        m->delivered = true; /* caller sees false return, do not fire cancel */
        ov_thread_message_free((ov_thread_message *)m);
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

    m->public.magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES;
    m->public.type = ASYNC_REQ_CONNECT;
    m->public.free = async_msg_free;
    m->owner = self;
    m->config = config;
    m->timeout_msec = timeout_msec;
    m->userdata = userdata;
    m->connect_cb = callback;
    m->cancel_cb = on_cancel;
    m->result_socket = -1;

    if (!ov_thread_loop_send_message(self->threads, (ov_thread_message *)m,
                                     OV_RECEIVER_THREAD)) {
        m->delivered = true;
        ov_thread_message_free((ov_thread_message *)m);
        return false;
    }

    return true;
}
