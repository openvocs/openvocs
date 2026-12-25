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
        @file           ov_event_loop.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-12-17

        @ingroup        ov_event_loop

        @brief          Implementation of ov_event_loop common functions.


        ------------------------------------------------------------------------
*/

#if defined(__APPLE__)
#include <sys/syslimits.h>
#endif

#include "../include/ov_event_loop.h"

#include <ov_base/ov_utils.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdatomic.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/time.h>

#include <ov_base/ov_constants.h>

// include default implementation
#include "../include/ov_event_loop_poll.h"

#define IMPL_RECONNECT_MAGIC_BYTES 0xbbaa

/*----------------------------------------------------------------------------*/

static _Atomic(ov_event_loop *) g_event_loop = NULL;
static _Atomic uint32_t g_sighandler_active = 0;

/*----------------------------------------------------------------------------*/

static bool register_loop(ov_event_loop *loop) {

    if (0 == loop) {
        ov_log_error("Got 0 pointer");
        goto error;
    }

    ov_event_loop *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(
            &g_event_loop, &expected, loop, memory_order_seq_cst,
            memory_order_seq_cst)) {
        ov_log_critical("Another event loop already there");
        goto error;
    }

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static void accept_containers_purge_loop(ov_event_loop *loop);

void ov_event_loop_forget(ov_event_loop *loop) {

    if (0 == loop)
        return;

    accept_containers_purge_loop(loop);

    ov_event_loop *expected = loop;
    if (atomic_compare_exchange_strong_explicit(
            &g_event_loop, &expected, NULL, memory_order_seq_cst,
            memory_order_seq_cst)) {
        while (0 != atomic_load_explicit(&g_sighandler_active,
                                         memory_order_seq_cst)) {
        }
    }
}

/*----------------------------------------------------------------------------*/

static bool unregister_event_loop(ov_event_loop *loop) {

    ov_event_loop *cur =
        atomic_load_explicit(&g_event_loop, memory_order_seq_cst);

    if ((NULL != cur) && (cur != loop)) {

        ov_log_error("Not unregistering loop - another loop was registered");
        goto error;
    }

    if (cur == loop) {
        if (atomic_compare_exchange_strong_explicit(
                &g_event_loop, &cur, NULL, memory_order_seq_cst,
                memory_order_seq_cst)) {
            while (0 != atomic_load_explicit(&g_sighandler_active,
                                             memory_order_seq_cst)) {
            }
        }
    }

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static void event_loop_stop_sighandler(int signum) {

    UNUSED(signum);

    atomic_fetch_add_explicit(&g_sighandler_active, 1, memory_order_seq_cst);

    ov_event_loop *loop =
        atomic_load_explicit(&g_event_loop, memory_order_seq_cst);
    if (loop && loop->stop)
        loop->stop(loop);

    atomic_fetch_sub_explicit(&g_sighandler_active, 1, memory_order_seq_cst);
}

/*----------------------------------------------------------------------------*/

bool ov_event_loop_run(ov_event_loop *self, uint64_t max_runtime_usec) {

    if (0 == self) {
        return false;
    } else {
        return self->run(self, max_runtime_usec);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_event_loop_stop(ov_event_loop *self) {

    if (0 == self) {
        return false;
    } else {

        OV_ASSERT(0 != self->stop);
        return self->stop(self);
    }
}

/*---------------------------------------------------------------------------*/

ov_event_loop *ov_event_loop_cast(const void *self) {

    if (!self)
        return NULL;

    const ov_event_loop *loop = self;
    if (loop->magic_byte != OV_EVENT_LOOP_MAGIC_BYTE)
        return NULL;

    return (ov_event_loop *)loop;
}

/*----------------------------------------------------------------------------*/

bool ov_event_loop_setup_signals(ov_event_loop *loop) {

    if (!register_loop(loop)) {
        return false;
    }

    struct sigaction ignore = {
        .sa_handler = SIG_IGN,
        .sa_flags = 0,
    };
    sigemptyset(&ignore.sa_mask);

    sigaction(SIGPIPE, &ignore, 0);

    struct sigaction stop_event_loop = {
        .sa_handler = event_loop_stop_sighandler,
    };
    sigemptyset(&stop_event_loop.sa_mask);

    /* SIGTERM as well: the signal systemd (and kill) stop services with.
     * It ended the process at once, without anything being closed. */
    sigaction(SIGINT, &stop_event_loop, 0);
    sigaction(SIGTERM, &stop_event_loop, 0);

    return true;
}

/*---------------------------------------------------------------------------*/

bool ov_event_loop_set_type(ov_event_loop *self, uint16_t type) {

    if (!self)
        return false;

    self->magic_byte = OV_EVENT_LOOP_MAGIC_BYTE;
    self->type = type;

    return true;
}

/*---------------------------------------------------------------------------*/

ov_event_loop_config ov_event_loop_config_default(void) {

    ov_event_loop_config config = {

        .max.sockets = OV_EVENT_LOOP_MAX_SOCKETS_DEFAULT,
        .max.timers = OV_EVENT_LOOP_MAX_TIMERS_DEFAULT};

    return config;
}

/*---------------------------------------------------------------------------*/

void *ov_event_loop_free(void *eventloop) {

    ov_event_loop *loop = ov_event_loop_cast(eventloop);

    if (!loop) {
        return eventloop;
    }

    if (!loop->free) {
        ov_log_error("eventloop free not found");
        return eventloop;
    }

    unregister_event_loop(loop);

    void *res = loop->free(loop);
    if (NULL == res)
        accept_containers_purge_loop(loop);
    return res;
}

/*----------------------------------------------------------------------------*/

uint32_t ov_event_loop_timer_set(ov_event_loop *self, uint64_t relative_usec,
                                 void *data,
                                 bool (*callback)(uint32_t id, void *data)) {

    if (0 == self) {
        return OV_TIMER_INVALID;
    } else {
        return self->timer.set(self, relative_usec, data, callback);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_event_loop_timer_unset(ov_event_loop *self, uint32_t id,
                               void **userdata) {

    if (0 == self) {
        return false;
    } else {
        return self->timer.unset(self, id, userdata);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_event_loop_set(ov_event_loop *self, int sfd, uint8_t events,
                       void *userdata,
                       bool (*callback)(int socket_fd, uint8_t events,
                                        void *userdata)) {

    if (ov_cond_valid(-1 < sfd,
                      "Cannot set callback on socket fd: Invalid fd") &&
        ov_ptr_valid(self, "Cannot set callback on event loop: Invalid loop")) {

        return self->callback.set(self, sfd, events, userdata, callback);

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_event_loop_unset(ov_event_loop *self, int socket, void **userdata) {

    if (ov_ptr_valid(self,
                     "Cannot remove callback on event loop: Invalid loop")) {

        return self->callback.unset(self, socket, userdata);

    } else {

        return false;
    }
}

/*---------------------------------------------------------------------------*/

ov_event_loop *ov_event_loop_default(ov_event_loop_config config) {

    return ov_event_loop_poll(config);
}

/*---------------------------------------------------------------------------*/

ov_event_loop_config
ov_event_loop_config_adapt_to_runtime(ov_event_loop_config config) {

    // Extend the config to DEFAULT in case of 0 to MIN
    if (config.max.sockets == 0)
        config.max.sockets = OV_EVENT_LOOP_SOCKETS_MIN;

    if (config.max.timers == 0)
        config.max.timers = OV_EVENT_LOOP_TIMERS_MIN;

    struct rlimit limit = {0};
    bool have_limit = false;

    // Limit config to system MAX

    if (0 == getrlimit(RLIMIT_NOFILE, &limit)) {
        have_limit = true;
    } else {
        ov_log_error("Failed to get system limit"
                     " of open files errno %i",
                     errno);
    }

    if (have_limit && (limit.rlim_cur != RLIM_INFINITY)) {

        if (config.max.sockets > limit.rlim_cur) {
            config.max.sockets = (uint32_t)limit.rlim_cur;
            ov_log_notice("Limited max sockets to system limit "
                          "of files open %" PRIu32,
                          config.max.sockets);
        }
    }

#if defined(__APPLE__)

    /* poll() of macOS fails (EINVAL) with more than OPEN_MAX fds, which a
     * raised soft limit exceeds: each service ended right after its start
     * then. The poll loop polls 2 slots more than max.sockets (its wakeup
     * sockets). */

    if (config.max.sockets > OPEN_MAX - 2) {

        config.max.sockets = OPEN_MAX - 2;
        ov_log_notice("Limited max sockets to OPEN_MAX %" PRIu32,
                      config.max.sockets);
    }

#endif

    /* Whatever the limit of files is (none at all, or millions): each
     * loop holds memory for each timer, the poll loop allocates all of
     * them at once */
    if (config.max.timers > OV_EVENT_LOOP_TIMERS_MAX) {
        config.max.timers = OV_EVENT_LOOP_TIMERS_MAX;
        ov_log_notice("Limited max timers to %" PRIu32, config.max.timers);
    }

    if (have_limit && (limit.rlim_cur != RLIM_INFINITY)) {

        if (config.max.timers > limit.rlim_cur) {
            config.max.timers = (uint32_t)limit.rlim_cur;
            ov_log_notice("Limited max timers to system limit "
                          "of signals pending %" PRIu32,
                          config.max.timers);
        }
    }

    /*

    TBD check for TIMER_MAX limit

    // Limit to max timers
    if (config.max.timers > TIMER_MAX){
            config.max.timers = TIMER_MAX;
                    ov_log_notice(  "Limited max timers to system limit "
                                    "of TIMER_MAX %jd",
                            config.max.timers);
    }
    */
    return config;
}

/*---------------------------------------------------------------------------*/

struct accept_container {

    struct accept_container *next;
    ov_event_loop *loop;
    int socket;
    uint8_t events;
    void *data;
    bool (*callback)(int socket, uint8_t events, void *data);
};

static pthread_mutex_t g_accept_containers_lock = PTHREAD_MUTEX_INITIALIZER;
static struct accept_container *g_accept_containers = NULL;

static void accept_container_register(struct accept_container *c) {

    if (!c)
        return;
    pthread_mutex_lock(&g_accept_containers_lock);
    c->next = g_accept_containers;
    g_accept_containers = c;
    pthread_mutex_unlock(&g_accept_containers_lock);
}

static void accept_containers_purge_loop(ov_event_loop *loop) {

    if (!loop)
        return;

    struct accept_container *to_free = NULL;

    pthread_mutex_lock(&g_accept_containers_lock);
    struct accept_container **pp = &g_accept_containers;
    while (*pp) {
        if ((*pp)->loop == loop) {
            struct accept_container *cur = *pp;
            *pp = cur->next;
            cur->next = to_free;
            to_free = cur;
        } else {
            pp = &(*pp)->next;
        }
    }
    pthread_mutex_unlock(&g_accept_containers_lock);

    while (to_free) {
        struct accept_container *next = to_free->next;
        free(to_free);
        to_free = next;
    }
}

static void accept_container_remove_slot(ov_event_loop *loop, int socket) {

    struct accept_container *found = NULL;

    pthread_mutex_lock(&g_accept_containers_lock);
    struct accept_container **pp = &g_accept_containers;
    while (*pp) {
        if (((*pp)->loop == loop) && ((*pp)->socket == socket)) {
            found = *pp;
            *pp = found->next;
            found->next = NULL;
            break;
        }
        pp = &(*pp)->next;
    }
    pthread_mutex_unlock(&g_accept_containers_lock);

    if (found)
        free(found);
}

/*---------------------------------------------------------------------------*/

static void *accept_container_free(void *data) {

    if (!data)
        return NULL;

    bool tracked = false;
    pthread_mutex_lock(&g_accept_containers_lock);
    struct accept_container **pp = &g_accept_containers;
    while (*pp) {
        if (*pp == data) {
            *pp = (*pp)->next;
            tracked = true;
            break;
        }
        pp = &(*pp)->next;
    }
    pthread_mutex_unlock(&g_accept_containers_lock);

    if (tracked)
        free(data);
    return NULL;
}

/*---------------------------------------------------------------------------*/

/* A file descriptor kept in reserve, see accept_without_descriptor. */
static pthread_mutex_t g_spare_fd_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_spare_fd = -1;

static void open_spare_fd(void) {

    pthread_mutex_lock(&g_spare_fd_lock);
    if (-1 == g_spare_fd)
        g_spare_fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    pthread_mutex_unlock(&g_spare_fd_lock);
}

void ov_event_loop_reserve_spare_fd(void) { open_spare_fd(); }

/*---------------------------------------------------------------------------*/

/**
 * accept failed as the process (EMFILE) or the system (ENFILE) is out of
 * file descriptors. The connection stays in the queue of the listener, which
 * stays readable: this callback was called again at once, over and over, as
 * long as no descriptor got free.
 *
 * The descriptor kept in reserve is given up to accept the connection and
 * close it. The peer sees a closed connection instead of one which hangs.
 */
static void accept_without_descriptor(int socket_fd) {

    pthread_mutex_lock(&g_spare_fd_lock);

    if (-1 == g_spare_fd) {
        pthread_mutex_unlock(&g_spare_fd_lock);
        return;
    }

    close(g_spare_fd);
    g_spare_fd = -1;

    int nfd = accept(socket_fd, 0, 0);

    if (-1 < nfd)
        close(nfd);

    g_spare_fd = open("/dev/null", O_RDONLY | O_CLOEXEC);

    pthread_mutex_unlock(&g_spare_fd_lock);

    ov_log_error("Out of file descriptors: closed a connection at socket %i",
                 socket_fd);
}

void ov_event_loop_drain_emfile_accept(int socket_fd) {
    accept_without_descriptor(socket_fd);
}

/*---------------------------------------------------------------------------*/

static bool accept_callback(int socket_fd, uint8_t events, void *data) {

    // -1: the error path closes nfd, which was 0 (stdin) before accept
    int nfd = -1;

    struct accept_container *container = (struct accept_container *)data;
    if (!container)
        goto error;

    ov_event_loop *loop = container->loop;

    if (!loop)
        goto error;

    // (0 is a descriptor like any other, of a process without stdin)
    if (socket_fd < 0)
        goto error;

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {

        void *userdata = NULL;

        if (!loop->callback.unset(loop, socket_fd, &userdata)) {
            ov_log_error("Failed to unset accept callback");
            goto error;
        }

        accept_container_free(userdata);

        return true;
    }

    // accept MUST have some incoming IO
    if (!(events & OV_EVENT_IO_IN))
        goto error;

    struct sockaddr_storage remote_sa = {0};
    struct sockaddr_storage local_sa = {0};
    // struct sockaddr_un un_sa;

    socklen_t remote_sa_len = sizeof(remote_sa);

    char local_ip[OV_HOST_NAME_MAX] = {0};
    char remote_ip[OV_HOST_NAME_MAX] = {0};

    uint16_t local_port = 0;
    uint16_t remote_port = 0;

    // get local SA
    if (!ov_socket_get_sockaddr_storage(socket_fd, &local_sa, NULL, NULL))
        goto error;

    nfd = accept(socket_fd, (struct sockaddr *)&remote_sa, &remote_sa_len);

    if ((nfd < 0) && ((EMFILE == errno) || (ENFILE == errno))) {

        accept_without_descriptor(socket_fd);
        return true;
    }

    // (no connection is handed on to a process which is started)
    if (0 <= nfd)
        fcntl(nfd, F_SETFD, FD_CLOEXEC);

    // parse debug logging data
    switch (local_sa.ss_family) {

    case AF_INET:
    case AF_INET6:

        if (!ov_socket_parse_sockaddr_storage(&local_sa, local_ip,
                                              OV_HOST_NAME_MAX, &local_port)) {
            ov_log_error("Failed to parse data "
                         "from socket fd %i",
                         socket_fd);
            goto error;
        }

        if (nfd < 0)
            break;

        if (!ov_socket_parse_sockaddr_storage(&remote_sa, remote_ip,
                                              OV_HOST_NAME_MAX, &remote_port)) {
            ov_log_error("Failed to parse data "
                         "from socket fd %i",
                         nfd);
            goto error;
        }

        break;

    case AF_UNIX:

        break;

    default:
        ov_log_error("Family %i not supported", local_sa.ss_family);
        goto error;
    }

    if (nfd < 0) {

        ov_log_error("Failed to accept at socket %i", socket_fd);
        goto error;
    }

    if (!ov_socket_ensure_nonblocking(nfd))
        goto error;

    if (local_ip[0] != 0) {

        ov_log_debug("accepted at socket fd %i | "
                     "LOCAL %s:%i REMOTE %s:%i | "
                     "new connection fd %i",
                     socket_fd, local_ip, local_port, remote_ip, remote_port,
                     nfd);

    } else {

        ov_log_debug("accepted at socket fd %i | "
                     "new connection fd %i",
                     socket_fd, nfd);
    }

    if (!loop->callback.set(loop, nfd, container->events, container->data,
                            container->callback))
        goto error;

    return true;

error:
    if (nfd > -1)
        close(nfd);
    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_event_add_default_connection_accept(
    ov_event_loop *loop, int socket, uint8_t events, void *data,
    bool (*callback)(int connection_socket, uint8_t connection_events,
                     void *data)) {

    struct accept_container *container = NULL;

    if (!loop || !callback || (events == 0))
        goto error;

    int so_opt;
    socklen_t so_len = sizeof(so_opt);

    // check if socket is without error
    if (0 != getsockopt(socket, SOL_SOCKET, SO_ERROR, &so_opt, &so_len))
        goto error;

    // check if socket is streaming socket
    if (0 != getsockopt(socket, SOL_SOCKET, SO_TYPE, &so_opt, &so_len))
        goto error;

    if (so_opt != SOCK_STREAM) {
        ov_log_error("accept applied to non streaming socket!");
        goto error;
    }

    container = calloc(1, sizeof(struct accept_container));

    if (!container)
        goto error;

    // for the day the process runs out of file descriptors
    open_spare_fd();

    container->loop = loop;
    container->socket = socket;
    container->events = events;
    container->data = data;
    container->callback = callback;

    if (!loop->callback.set(
            loop, socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR,
            container, accept_callback)) {
        goto error;
    }

    accept_container_remove_slot(loop, socket);
    accept_container_register(container);

    return true;
error:
    if (container)
        free(container);

    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_event_remove_default_connection_accept(ov_event_loop *self, int s) {

    if (!self)
        return false;

    void *userdata = NULL;

    bool result = self->callback.unset(self, s, &userdata);

    if (userdata)
        accept_container_free(userdata);
    return result;
}

/*---------------------------------------------------------------------------*/

ov_event_loop_config
ov_event_loop_config_from_value(const ov_value *value) {

    ov_event_loop_config config = {0};

    if (!value)
        goto error;

    const ov_value *obj = ov_value_object_get(value, OV_EVENT_LOOP_KEY);
    if (!obj)
        obj = value;

    double sockets = ov_value_get_number(
        ov_value_object_get(obj, OV_EVENT_LOOP_KEY_MAX_SOCKETS));

    double timers = ov_value_get_number(
        ov_value_object_get(obj, OV_EVENT_LOOP_KEY_MAX_TIMERS));

    if (!isfinite(sockets) || (sockets < 0) || (sockets > UINT32_MAX))
        goto error;

    if (!isfinite(timers) || (timers < 0) || (timers > UINT32_MAX))
        goto error;

    config.max.sockets = (uint32_t)sockets;
    config.max.timers = (uint32_t)timers;

    return config;
error:
    // (else it cannot be told from an empty one)
    if (value)
        ov_log_error("config of the event loop broken: max sockets or timers "
                     "out of range - the defaults are used");
    return (ov_event_loop_config){0};
}

/*---------------------------------------------------------------------------*/

ov_value *ov_event_loop_config_to_value(ov_event_loop_config config) {

    ov_value *val = NULL;
    ov_value *out = ov_value_object();
    if (!out)
        goto error;

    val = ov_value_number(config.max.timers);
    if (!ov_value_object_set(out, OV_EVENT_LOOP_KEY_MAX_TIMERS, val))
        goto error;

    val = ov_value_number(config.max.sockets);
    if (!ov_value_object_set(out, OV_EVENT_LOOP_KEY_MAX_SOCKETS, val))
        goto error;

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}
