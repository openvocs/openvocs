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
        @file           ov_io_connection_test.c

        @date           2026-12-10

        Tests of the functions of ov_io_connection.c, in addition to what
        ov_io_test.c tests of them over the interface of ov_io.

        The handlers of the event loop (io_stream, accept_stream), the timer
        callbacks and the thread handlers are called by the test itself
        wherever that is possible: nothing waits for time to pass then.

        ------------------------------------------------------------------------
*/
// as ov_io_connection.c, before the first header
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <ov_base/ov_thread_lock.h>

/* The locks of the io, counted; see check_connect_due_lock */
static bool test_thread_lock(ov_thread_lock *lock);
static bool test_thread_unlock(ov_thread_lock *lock);
#define ov_thread_lock_lock test_thread_lock
#define ov_thread_lock_unlock test_thread_unlock
// a resolver which does not answer, see test_connecting_lookup
#include <netdb.h>
static int test_getaddrinfo(const char *host, const char *port,
                            const struct addrinfo *hints,
                            struct addrinfo **out);
#define getaddrinfo test_getaddrinfo
#include "ov_io_connection.c"
#undef getaddrinfo
#undef ov_thread_lock_lock
#undef ov_thread_lock_unlock
#include <ov_test/testrun.h>

#include <ov_test/ov_test.h>

#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER
 *
 *      ------------------------------------------------------------------------
 */

/* on: the first `first` locks are taken as usual, all others time out, and
 * the io is freed meanwhile */
static struct {
    bool on;
    size_t first;
    size_t locked;
    size_t refused;
    size_t unlocked;
    ov_io *io;
} lock_script;

static bool test_thread_lock(ov_thread_lock *lock) {

    if (!lock_script.on)
        return ov_thread_lock_lock(lock);

    if (lock_script.locked >= lock_script.first) {
        lock_script.refused++;
        atomic_store(&lock_script.io->freeing, true);
        return false;
    }

    lock_script.locked++;
    return ov_thread_lock_lock(lock);
}

static bool test_thread_unlock(ov_thread_lock *lock) {

    if (lock_script.on)
        lock_script.unlocked++;
    return ov_thread_lock_unlock(lock);
}

/*----------------------------------------------------------------------------*/

/* A socketpair whose first socket is the fd at, which is to be free */
static bool socketpair_at(int at, int sp[2]) {

    if (0 != socketpair(AF_UNIX, SOCK_STREAM, 0, sp))
        return false;

    if (sp[1] == at) {
        int other = sp[0];
        sp[0] = sp[1];
        sp[1] = other;
    }

    if (sp[0] != at) {

        if (at != dup2(sp[0], at)) {
            close(sp[0]);
            close(sp[1]);
            return false;
        }

        close(sp[0]);
        sp[0] = at;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

typedef struct record {

    ov_io *io;

    int accepted;
    int closed;
    int connected;
    int io_calls;

    int socket;
    int closed_socket;

    size_t bytes;
    char data[64];

    // what the callbacks are to do
    bool refuse;
    bool close_listener_in_accept;
    bool close_in_io;
    bool reopen_in_io;
    bool close_in_connected;
    int close_on_close;

    // set by reopen_in_io
    int reopened_peer;
    uint64_t reopened_id;

} record;

/*----------------------------------------------------------------------------*/

static bool record_accept(void *userdata, int listener, int socket) {

    record *r = (record *)userdata;
    r->accepted++;
    r->socket = socket;

    if (r->close_listener_in_accept)
        ov_io_close(r->io, listener);

    return !r->refuse;
}

/*----------------------------------------------------------------------------*/

static bool record_io(void *userdata, int socket, const char *domain,
                      const ov_memory_pointer buffer) {

    UNUSED(domain);

    record *r = (record *)userdata;
    r->io_calls++;
    r->socket = socket;
    r->bytes += buffer.length;

    memset(r->data, 0, sizeof(r->data));
    memcpy(r->data, buffer.start,
           (buffer.length < sizeof(r->data) - 1) ? buffer.length
                                                 : sizeof(r->data) - 1);

    if (r->close_in_io)
        ov_io_close(r->io, socket);

    if (r->reopen_in_io) {

        /* The connection is closed, and another one opened which gets the
         * same fd */

        int sp[2] = {-1, -1};

        ov_io_close(r->io, socket);

        if (!socketpair_at(socket, sp))
            return true;

        Connection *conn = connection_create(r->io, sp[0], io_stream);

        r->reopened_peer = sp[1];
        r->reopened_id = conn ? conn->id : 0;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void record_close(void *userdata, int socket) {

    record *r = (record *)userdata;
    r->closed++;
    r->closed_socket = socket;

    if (r->close_on_close > 0) {

        int other = r->close_on_close;
        r->close_on_close = 0;
        ov_io_close(r->io, other);
    }

    return;
}

/*----------------------------------------------------------------------------*/

static void record_connected(void *userdata, int socket) {

    record *r = (record *)userdata;
    r->connected++;
    r->socket = socket;

    if (r->close_in_connected)
        ov_io_close(r->io, socket);

    return;
}

/*----------------------------------------------------------------------------*/

static ov_io_callback record_callbacks(record *r) {

    return (ov_io_callback){.userdata = r,
                            .accept = record_accept,
                            .io = record_io,
                            .close = record_close,
                            .connected = record_connected};
}

/*----------------------------------------------------------------------------*/

static bool tcp_options_set(int socket) {

    int keepalive = 0;
    int nodelay = 0;
    socklen_t len = sizeof(int);
    socklen_t len2 = sizeof(int);

    return (0 == getsockopt(socket, SOL_SOCKET, SO_KEEPALIVE, &keepalive,
                            &len)) &&
           (0 == getsockopt(socket, IPPROTO_TCP, TCP_NODELAY, &nodelay,
                            &len2)) &&
           (0 != keepalive) && (0 != nodelay);
}

/*----------------------------------------------------------------------------*/

static ov_io *io_open(ov_event_loop **loop, ov_io_config config) {

    *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    if (!*loop)
        return NULL;

    config.loop = *loop;
    return ov_io_create(config);
}

/*----------------------------------------------------------------------------*/

/* A connection of the io at one end of a socketpair, which is not registered
 * at the event loop: the test calls its handler. */
static Connection *pair_connection(ov_io *io, record *r, int *peer) {

    int sp[2] = {-1, -1};

    if (0 != socketpair(AF_UNIX, SOCK_STREAM, 0, sp))
        return NULL;

    Connection *conn = NULL;

    if (ov_socket_ensure_nonblocking(sp[0]) &&
        ov_socket_ensure_nonblocking(sp[1]))
        conn = connection_create(io, sp[0], io_stream);

    if (!conn) {
        close(sp[0]);
        close(sp[1]);
        return NULL;
    }

    conn->type = OV_IO_CONNECTION;

    if (r)
        conn->config.callbacks = record_callbacks(r);

    *peer = sp[1];
    return conn;
}

/*----------------------------------------------------------------------------*/

/* As if accepted at a listener from a peer of bucket (and net) */
static bool fake_accepted(Connection *conn, const char *bucket,
                          bool established, uint64_t last_update_usec) {

    if (!ip_bucket_inc(conn->io, bucket))
        return false;

    snprintf(conn->ip_bucket, sizeof(conn->ip_bucket), "%s", bucket);
    conn->counted_ip = true;
    conn->listener = 999;
    conn->established = established;
    conn->last_update_usec = last_update_usec;
    conn->io->accepted_connections++;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool has_connection(ov_io *io, int socket) {

    return NULL != ov_dict_get(io->connections, (void *)(intptr_t)socket);
}

/*----------------------------------------------------------------------------*/

/* true if the other end of a socketpair is closed (seen at once) */
static bool peer_closed(int socket) {

    char buf[16] = {0};
    return 0 == recv(socket, buf, sizeof(buf), MSG_DONTWAIT);
}

/*----------------------------------------------------------------------------*/

/* true if the peer of a TCP socket closed, waits for the FIN */
static bool peer_closed_wait(int socket) {

    struct pollfd pfd = {.fd = socket, .events = POLLIN};

    if (1 != poll(&pfd, 1, 2000))
        return false;

    return peer_closed(socket);
}

/*----------------------------------------------------------------------------*/

static bool wait_readable(int socket) {

    struct pollfd pfd = {.fd = socket, .events = POLLIN};
    return 1 == poll(&pfd, 1, 2000);
}

/*----------------------------------------------------------------------------*/

/* Run the loop until the deferred actions of the io are done */
static bool run_deferred_actions(ov_event_loop *loop, ov_io *io) {

    for (size_t i = 0;
         (i < 2000) && (OV_TIMER_INVALID != io->timer.deferred); i++)
        loop->run(loop, 1000);

    return OV_TIMER_INVALID == io->timer.deferred;
}

/*----------------------------------------------------------------------------*/

static ssize_t drain(int socket, uint8_t *out, size_t size) {

    size_t all = 0;

    while (all < size) {

        ssize_t bytes = recv(socket, out + all, size - all, MSG_DONTWAIT);
        if (bytes <= 0)
            break;

        all += (size_t)bytes;
    }

    return (ssize_t)all;
}

/*----------------------------------------------------------------------------*/

static bool queue_bytes(Connection *conn, const char *string) {

    ov_buffer *buffer = ov_buffer_create(strlen(string));

    if (!buffer || !ov_buffer_set(buffer, string, strlen(string)) ||
        !ov_list_queue_push(conn->io_data.out.queue, buffer)) {
        ov_buffer_free(buffer);
        return false;
    }

    conn->io_data.out.bytes += strlen(string);
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_connection_create(void) {

    /* The test peers write to connections which the io closed */
    signal(SIGPIPE, SIG_IGN);

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    testrun(NULL == connection_create(io, -1, io_stream));
    testrun(0 == ov_dict_count(io->connections));
    testrun(0 == io->connection_counter);

    int peer = -1;
    Connection *conn = pair_connection(io, &data, &peer);
    testrun(conn);

    int socket = conn->socket;
    uint64_t id = conn->id;

    testrun(socket >= 0);
    testrun(1 == id);
    testrun(id == io->connection_counter);
    testrun(io == conn->io);
    testrun(-1 == conn->listener);
    testrun(io_stream == conn->io_data.callback);
    testrun(conn->created_usec == conn->last_update_usec);
    testrun(0 != conn->created_usec);
    testrun(conn->io_data.out.queue);
    testrun(!out_pending(conn));
    testrun(!is_tls(conn));
    testrun(!conn->established);
    testrun(!conn->closing);
    testrun(!conn->io_data.registered);
    testrun(1 == ov_dict_count(io->connections));

    // connection_get: the socket and the id
    testrun(NULL == connection_get(NULL, socket, id));
    testrun(conn == connection_get(io, socket, id));
    testrun(NULL == connection_get(io, socket, id + 1));
    testrun(NULL == connection_get(io, socket, 0));
    testrun(NULL == connection_get(io, socket + 1000, id));
    testrun(NULL == connection_get(io, -1, id));

    conn->io_data.callback = io_stream_ssl;
    testrun(is_tls(conn));
    conn->io_data.callback = io_stream_https;
    testrun(is_tls(conn));
    conn->io_data.callback = io_stream;

    /* A connection for the socket of a connection: the fd was closed by
     * someone else and is the fd of the new one. The old connection is
     * closed (its owner is told), the fd is not. */

    Connection *next = connection_create(io, socket, io_stream);
    testrun(next);
    testrun(2 == next->id);
    testrun(1 == data.closed);
    testrun(socket == data.closed_socket);
    testrun(1 == ov_dict_count(io->connections));
    testrun(NULL == connection_get(io, socket, id));
    testrun(next == connection_get(io, socket, 2));
    testrun(-1 != fcntl(socket, F_GETFD));
    testrun(!peer_closed(peer));

    // the fd is closed with the connection
    testrun(ov_io_close(io, socket));
    testrun(0 == ov_dict_count(io->connections));
    testrun(peer_closed(peer));
    testrun(1 == data.closed);
    close(peer);

    // the id is not used again
    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    testrun(3 == conn->id);
    testrun(NULL == connection_get(io, conn->socket, id));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(2 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int https_closed = 0;
static int https_closed_socket = -1;

static void count_https_close(void *userdata, int socket) {

    if (userdata != &https_closed)
        return;

    https_closed++;
    https_closed_socket = socket;
}

/*----------------------------------------------------------------------------*/

int test_connection_free(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    testrun(NULL == connection_free(NULL));

    // (1) what was counted for an accepted connection is not any more

    int peer = -1;
    Connection *conn = pair_connection(io, &data, &peer);
    testrun(conn);
    int socket = conn->socket;

    testrun(fake_accepted(conn, "192.0.2.1", true, 1));
    testrun(ip_bucket_inc(io, "net:2001:db8:1::/48"));
    snprintf(conn->net_bucket, sizeof(conn->net_bucket), "net:2001:db8:1::/48");

    // another connection of the peer
    testrun(ip_bucket_inc(io, "192.0.2.1"));
    io->accepted_connections++;

    testrun(2 == io->accepted_connections);

    testrun(ov_io_close(io, socket));
    testrun(1 == io->accepted_connections);
    testrun(1 == ip_bucket_count(io, "192.0.2.1"));
    testrun(0 == ip_bucket_count(io, "net:2001:db8:1::/48"));
    testrun(1 == data.closed);
    testrun(socket == data.closed_socket);
    testrun(peer_closed(peer));
    close(peer);

    ip_bucket_dec(io, "192.0.2.1");
    io->accepted_connections = 0;

    // (2) the close callback of HTTPS and the one of the socket config

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    socket = conn->socket;
    conn->https.callbacks.userdata = &https_closed;
    conn->https.callbacks.close = count_https_close;

    testrun(ov_io_close(io, socket));
    testrun(1 == https_closed);
    testrun(socket == https_closed_socket);
    testrun(2 == data.closed);
    testrun(0 == io->accepted_connections);
    close(peer);

    // (3) a client with auto_reconnect is queued for its reconnect

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    socket = conn->socket;
    conn->type = OV_IO_CLIENT_CONNECTION;
    conn->config.auto_reconnect = true;
    conn->config.socket = (ov_socket_configuration){
        .type = TCP, .host = "127.0.0.1", .port = 12345};

    testrun(0 == ov_list_count(io->reconnects.list));
    testrun(ov_io_close(io, socket));
    testrun(3 == data.closed);
    testrun(1 == ov_list_count(io->reconnects.list));

    Reconnect *reconnect = ov_list_get(io->reconnects.list, 1);
    testrun(reconnect);
    testrun(1 == reconnect->serial);
    testrun(12345 == reconnect->config.socket.port);
    testrun(&data == reconnect->config.callbacks.userdata);
    testrun(reconnect->config.auto_reconnect);
    close(peer);

    // (4) a client without is not

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    conn->type = OV_IO_CLIENT_CONNECTION;
    testrun(ov_io_close(io, conn->socket));
    testrun(1 == ov_list_count(io->reconnects.list));
    close(peer);

    // (5) a fd which belongs to someone else is not closed

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    socket = conn->socket;
    conn->fd_stale = true;

    testrun(ov_io_close(io, socket));
    testrun(5 == data.closed);
    testrun(-1 != fcntl(socket, F_GETFD));
    testrun(!peer_closed(peer));
    close(socket);
    close(peer);

    // (6) what was waiting is freed with it (leak checkers)

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    testrun(queue_bytes(conn, "waiting"));
    conn->io_data.out.buffer = ov_buffer_create(10);
    conn->io_data.in.buffer = ov_buffer_create(10);
    conn->websocket.fragments = ov_buffer_create(10);
    testrun(out_pending(conn));
    testrun(ov_io_close(io, conn->socket));
    testrun(6 == data.closed);
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(6 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_defer(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    int peer = -1;
    Connection *conn = pair_connection(io, &data, &peer);
    testrun(conn);
    int socket = conn->socket;

    testrun(!defer(NULL, conn, OV_IO_DEFERRED_CONNECTED));
    testrun(!defer(io, NULL, OV_IO_DEFERRED_CONNECTED));
    testrun(NULL == io->deferred);
    testrun(OV_TIMER_INVALID == io->timer.deferred);

    // nothing is deferred by an io which is freed
    atomic_store(&io->freeing, true);
    testrun(!defer(io, conn, OV_IO_DEFERRED_CONNECTED));
    testrun(OV_TIMER_INVALID == io->timer.deferred);
    atomic_store(&io->freeing, false);

    // (1) the callback is called by the event loop, once

    testrun(defer(io, conn, OV_IO_DEFERRED_CONNECTED));
    testrun(1 == ov_list_count(io->deferred));
    testrun(OV_TIMER_INVALID != io->timer.deferred);
    testrun(0 == data.connected);

    // one timer for all of them
    uint32_t timer = io->timer.deferred;
    testrun(defer(io, conn, OV_IO_DEFERRED_CONNECTED));
    testrun(2 == ov_list_count(io->deferred));
    testrun(timer == io->timer.deferred);

    testrun(run_deferred_actions(loop, io));
    testrun(2 == data.connected);
    testrun(socket == data.socket);
    testrun(NULL == io->deferred);

    // (2) not for a connection which is closing

    testrun(defer(io, conn, OV_IO_DEFERRED_CONNECTED));
    conn->closing = true;
    testrun(run_deferred_actions(loop, io));
    testrun(2 == data.connected);
    conn->closing = false;

    /* (3) not for another connection with the same socket: the one it
     * was deferred for is closed */

    testrun(defer(io, conn, OV_IO_DEFERRED_CONNECTED));
    testrun(defer(io, conn, OV_IO_DEFERRED_CLOSE));

    conn = connection_create(io, socket, io_stream);
    testrun(conn);
    conn->config.callbacks = record_callbacks(&data);
    testrun(1 == data.closed);

    testrun(run_deferred_actions(loop, io));
    testrun(2 == data.connected);
    testrun(1 == data.closed);
    testrun(conn == connection_get(io, socket, conn->id));

    // (4) close_deferred: closed by the event loop, not at once

    close_deferred(NULL, conn);
    close_deferred(io, NULL);
    testrun(!conn->closing);
    testrun(OV_TIMER_INVALID == io->timer.deferred);

    close_deferred(io, conn);
    testrun(conn->closing);
    testrun(conn == connection_get(io, socket, conn->id));
    testrun(1 == data.closed);
    testrun(!peer_closed(peer));
    testrun(1 == ov_list_count(io->deferred));

    // once
    close_deferred(io, conn);
    testrun(1 == ov_list_count(io->deferred));

    testrun(run_deferred_actions(loop, io));
    testrun(!has_connection(io, socket));
    testrun(2 == data.closed);
    testrun(socket == data.closed_socket);
    testrun(peer_closed(peer));
    close(peer);

    /* (5) without the deferred action (the io is freed) the connection is
     * closed by its next event */

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    socket = conn->socket;

    atomic_store(&io->freeing, true);
    close_deferred(io, conn);
    atomic_store(&io->freeing, false);

    testrun(conn->closing);
    testrun(OV_TIMER_INVALID == io->timer.deferred);
    testrun(has_connection(io, socket));

    testrun(4 == send(peer, "data", 4, 0));
    testrun(io_stream(socket, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, socket));
    testrun(3 == data.closed);
    testrun(0 == data.io_calls);
    close(peer);

    // (6) what is deferred when the io is freed is dropped

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    testrun(defer(io, conn, OV_IO_DEFERRED_CONNECTED));

    testrun(NULL == ov_io_free(io));
    testrun(2 == data.connected);
    testrun(4 == data.closed);
    close(peer);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_set_events(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    int peer = -1;
    Connection *conn = pair_connection(io, &data, &peer);
    testrun(conn);
    int socket = conn->socket;

    testrun(!conn->io_data.registered);
    testrun(!conn->io_data.out_enabled);

    testrun(set_events(io, conn, false));
    testrun(conn->io_data.registered);
    testrun(!conn->io_data.out_enabled);

    // the loop calls the handler of the connection for input
    testrun(3 == send(peer, "abc", 3, 0));

    for (size_t i = 0; (i < 2000) && (0 == data.io_calls); i++)
        loop->run(loop, 1000);

    testrun(1 == data.io_calls);
    testrun(socket == data.socket);
    testrun(0 == strcmp("abc", data.data));
    testrun(conn->established);

    // the same again changes nothing
    testrun(set_events(io, conn, false));
    testrun(!conn->io_data.out_enabled);

    /* Outgoing readiness: the handler is called, which has nothing to
     * send and switches it off again */

    testrun(set_events(io, conn, true));
    testrun(conn->io_data.registered);
    testrun(conn->io_data.out_enabled);
    testrun(set_events(io, conn, true));
    testrun(conn->io_data.out_enabled);

    for (size_t i = 0; (i < 2000) && conn->io_data.out_enabled; i++)
        loop->run(loop, 1000);

    testrun(!conn->io_data.out_enabled);
    testrun(conn->io_data.registered);
    testrun(1 == data.io_calls);
    testrun(has_connection(io, socket));

    // a socket the loop cannot watch
    int fd = conn->socket;
    conn->socket = -1;
    testrun(!set_events(io, conn, true));
    testrun(!conn->io_data.out_enabled);
    conn->socket = fd;

    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* One more reconnect with a thread */
static Flight *flight_add(ov_io *io, const void *userdata) {

    Flight *flight = calloc(1, sizeof(Flight));
    if (!flight)
        return NULL;

    atomic_init(&flight->cancelled, false);
    atomic_init(&flight->done, false);
    flight->io = io;
    flight->userdata = userdata;
    flight->next = io->reconnects.flights;
    io->reconnects.flights = flight;
    atomic_fetch_add(&io->reconnects.in_flight, 1);
    return flight;
}

/*----------------------------------------------------------------------------*/

static size_t count_flights(const ov_io *io) {

    size_t count = 0;
    for (const Flight *f = io->reconnects.flights; f; f = f->next)
        count++;

    return count;
}

/*----------------------------------------------------------------------------*/

static Reconnect *reconnect_with_serial(ov_io *io, uint64_t serial) {

    size_t count = ov_list_count(io->reconnects.list);

    for (size_t i = 1; i <= count; i++) {

        Reconnect *item = ov_list_get(io->reconnects.list, i);

        if (item && (serial == item->serial))
            return item;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

int test_reconnect_bookkeeping(void) {

    int a = 0;
    int b = 0;

    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    ov_io_socket_config config_a = {
        .auto_reconnect = true,
        .socket = {.type = TCP, .host = "127.0.0.1", .port = 1001},
        .callbacks.userdata = &a};

    ov_io_socket_config config_b = config_a;
    config_b.socket.port = 1002;
    config_b.callbacks.userdata = &b;

    testrun(!queue_reconnect(NULL, &config_a));
    testrun(!queue_reconnect(io, NULL));
    testrun(0 == ov_list_count(io->reconnects.list));

    atomic_store(&io->freeing, true);
    testrun(!queue_reconnect(io, &config_a));
    atomic_store(&io->freeing, false);
    testrun(0 == ov_list_count(io->reconnects.list));
    testrun(0 == io->reconnects.serial);

    // nothing to reconnect: no message
    testrun(NULL == thread_message_reconnect(io));

    // (1) each reconnect has a serial, in the order they were queued

    testrun(queue_reconnect(io, &config_a));
    testrun(queue_reconnect(io, &config_b));
    testrun(2 == ov_list_count(io->reconnects.list));
    testrun(2 == io->reconnects.serial);

    Reconnect *item = reconnect_with_serial(io, 1);
    testrun(item && (1001 == item->config.socket.port));
    item = reconnect_with_serial(io, 2);
    testrun(item && (1002 == item->config.socket.port));
    testrun(NULL == reconnect_with_serial(io, 3));

    // (2) the lock is busy: tried again with the next timer

    testrun(ov_thread_lock_lock(&io->reconnects.lock));
    testrun(NULL == thread_message_reconnect(io));
    testrun(ov_thread_lock_unlock(&io->reconnects.lock));
    testrun(2 == ov_list_count(io->reconnects.list));
    testrun(0 == atomic_load(&io->reconnects.in_flight));

    // (3) the message for the threads takes all of them, which are in flight

    ThreadMsg *first = (ThreadMsg *)thread_message_reconnect(io);
    testrun(first);
    testrun(OV_IO_THREAD_MSG_RECONNECT == first->public.type);
    testrun(io == first->io);
    testrun(-1 == first->socket);
    testrun(2 == ov_list_count(first->list));
    testrun(io->reconnects.list);
    testrun(0 == ov_list_count(io->reconnects.list));
    testrun(2 == atomic_load(&io->reconnects.in_flight));

    /* (4) cancelled for userdata a: a reconnect in flight is not queued
     * again, a new one is, and one of someone else */

    testrun(2 == count_flights(io));

    // (a queue: the first one is the last of the list)
    Reconnect *item_a = ov_list_get(first->list, 2);
    Reconnect *item_b = ov_list_get(first->list, 1);
    testrun(item_a && item_a->flying && (&a == item_a->flight->userdata));
    testrun(item_b && item_b->flying && (&b == item_b->flight->userdata));

    flights_cancel(NULL, &a);
    flights_cancel(io, &a);

    testrun(flight_cancelled(item_a->flight));
    testrun(!flight_cancelled(item_b->flight));
    testrun(!flight_cancelled(NULL));

    testrun(queue_reconnect_again(io, &config_a, item_a->flight));
    testrun(0 == ov_list_count(io->reconnects.list));
    testrun(2 == io->reconnects.serial);

    testrun(queue_reconnect_again(io, &config_b, item_b->flight));
    testrun(1 == ov_list_count(io->reconnects.list));
    testrun(3 == io->reconnects.serial);

    testrun(queue_reconnect(io, &config_a));
    testrun(queue_reconnect(io, &config_a));
    testrun(3 == ov_list_count(io->reconnects.list));
    testrun(5 == io->reconnects.serial);

    // with a serial of its own each
    item = reconnect_with_serial(io, 3);
    testrun(item && (&b == item->config.callbacks.userdata));
    item = reconnect_with_serial(io, 4);
    testrun(item && (&a == item->config.callbacks.userdata));
    item = reconnect_with_serial(io, 5);
    testrun(item && (&a == item->config.callbacks.userdata));

    testrun(!queue_reconnect_again(NULL, &config_a, NULL));
    testrun(!queue_reconnect_again(io, NULL, NULL));

    // (5) more in flight

    ThreadMsg *second = (ThreadMsg *)thread_message_reconnect(io);
    testrun(second);
    testrun(3 == ov_list_count(second->list));
    testrun(5 == atomic_load(&io->reconnects.in_flight));
    testrun(5 == count_flights(io));
    testrun(NULL == thread_message_reconnect(io));

    /* (6) a message which is freed is not in flight any more. Its flights go
     * with the next one, although something else is still in flight: what was
     * cancelled was kept until nothing was. */

    testrun(NULL == ov_thread_message_free((ov_thread_message *)first));
    testrun(3 == atomic_load(&io->reconnects.in_flight));
    testrun(NULL == thread_message_reconnect(io));
    testrun(3 == count_flights(io));
    testrun(NULL == ov_thread_message_free((ov_thread_message *)second));
    testrun(0 == atomic_load(&io->reconnects.in_flight));

    // nothing in flight: nothing is left
    testrun(NULL == thread_message_reconnect(io));
    testrun(0 == count_flights(io));
    testrun(NULL == io->reconnects.flights);

    // (7) a message with a connected socket closes it

    int sp[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));

    ThreadMsg *connected =
        thread_message_create(io, OV_IO_THREAD_MSG_CONNECTED);
    testrun(connected);
    testrun(OV_THREAD_MESSAGE_MAGIC_BYTES == connected->public.magic_bytes);
    testrun(OV_IO_THREAD_MSG_CONNECTED == connected->public.type);
    testrun(-1 == connected->socket);
    testrun(NULL == connected->list);

    connected->socket = sp[0];
    connected->flight = flight_add(io, &a);
    testrun(1 == atomic_load(&io->reconnects.in_flight));

    testrun(NULL == thread_message_free((ov_thread_message *)connected));
    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(peer_closed(sp[1]));
    close(sp[1]);

    // (8) not a message of the io: not freed

    ov_thread_message other = {.magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES,
                               .type = 1};

    testrun(&other == thread_message_free(&other));
    testrun(NULL == thread_message_free(NULL));

    flight_done(NULL);
    flights_purge(NULL, true);
    testrun(0 == atomic_load(&io->reconnects.in_flight));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* One target as it is connected by the threads */
static Connecting *connecting_create(ov_socket_configuration config) {

    Connecting *entry = calloc(1, sizeof(Connecting));
    Reconnect *item = calloc(1, sizeof(Reconnect));

    if (!entry || !item) {
        free(entry);
        free(item);
        return NULL;
    }

    for (size_t i = 0; i < OV_IO_CONNECT_PARALLEL; i++)
        entry->tries[i].socket = -1;

    item->config.socket = config;
    entry->item = item;
    return entry;
}

/*----------------------------------------------------------------------------*/

static atomic_bool g_resolver_hangs = false;
static atomic_int g_lookups_done = 0;

static int test_getaddrinfo(const char *host, const char *port,
                            const struct addrinfo *hints,
                            struct addrinfo **out) {

    while (atomic_load(&g_resolver_hangs)) usleep(1000);
    int result = getaddrinfo(host, port, hints, out);
    atomic_fetch_add(&g_lookups_done, 1);
    return result;
}

static void *set_freeing(void *data) {

    usleep(50 * 1000);
    atomic_store((atomic_bool *)data, true);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The end of the io does not wait for the resolver */
int test_connecting_lookup(void) {

    ov_socket_configuration config = {.type = TCP, .port = 1234};
    snprintf(config.host, sizeof(config.host), "localhost");

    atomic_bool freeing = false;

    // found
    Connecting *entry = connecting_create(config);
    testrun(entry);
    testrun(connecting_lookup(entry, &freeing));
    testrun(entry->addresses);
    testrun(entry->open == entry->addresses);
    connecting_free(entry);

    // not answered, and the io is freed meanwhile
    entry = connecting_create(config);
    testrun(entry);
    atomic_store(&g_resolver_hangs, true);
    const int done = atomic_load(&g_lookups_done);

    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, set_freeing, &freeing));

    const uint64_t start = ov_time_get_current_time_usecs();
    testrun(!connecting_lookup(entry, &freeing));
    testrun(ov_time_get_current_time_usecs() - start < 2 * 1000 * 1000);
    testrun(!entry->addresses);
    testrun(done == atomic_load(&g_lookups_done));
    connecting_free(entry);
    testrun(0 == pthread_join(thread, NULL));

    // the thread ends once it is answered, and frees what it has
    atomic_store(&g_resolver_hangs, false);
    for (int i = 0; (i < 5000) && (done == atomic_load(&g_lookups_done)); i++)
        usleep(1000);
    testrun(done + 1 == atomic_load(&g_lookups_done));
    usleep(20 * 1000);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int connect_steps(ov_socket_configuration config,
                         uint64_t timeout_usec) {

    Connecting *entry = connecting_create(config);
    if (!entry)
        return -1;

    int socket = -1;
    bool wait =
        (LOCAL == config.type) || connecting_resolve(entry, true);

    while (wait) {
        socket = connecting_step(entry, timeout_usec, &wait);
        if (wait)
            connecting_wait(entry);
    }

    connecting_free(entry);
    return socket;
}

/*----------------------------------------------------------------------------*/

/* A reconnect message for the threads with one config */
static ov_thread_message *reconnect_message(ov_io *io,
                                            ov_io_socket_config config) {

    if (!queue_reconnect(io, &config))
        return NULL;

    return thread_message_reconnect(io);
}

/*----------------------------------------------------------------------------*/

int test_handle_in_thread(void) {

    /* The handler of the threads is called by the test: with one config
     * per message it does not wait. */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    // a port nobody listens at
    ov_io_socket_config config = {
        .auto_reconnect = true,
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"}),
        .callbacks = record_callbacks(&data)};

    testrun(handle_in_thread(NULL, NULL));
    testrun(handle_in_thread(io->tloop, NULL));

    // (1) not connected: queued again

    ov_thread_message *msg = reconnect_message(io, config);
    testrun(msg);
    testrun(1 == atomic_load(&io->reconnects.in_flight));
    testrun(0 == ov_list_count(io->reconnects.list));

    testrun(handle_in_thread(io->tloop, msg));
    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(1 == ov_list_count(io->reconnects.list));

    Reconnect *item = ov_list_get(io->reconnects.list, 1);
    testrun(item);
    testrun(2 == item->serial);
    testrun(config.socket.port == item->config.socket.port);
    testrun(&data == item->config.callbacks.userdata);

    // (2) cancelled meanwhile: not queued again

    msg = thread_message_reconnect(io);
    testrun(msg);
    flights_cancel(io, &data);

    testrun(handle_in_thread(io->tloop, msg));
    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(0 == ov_list_count(io->reconnects.list));

    // (3) without auto_reconnect: not queued again

    config.auto_reconnect = false;
    msg = reconnect_message(io, config);
    testrun(msg);

    testrun(handle_in_thread(io->tloop, msg));
    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(0 == ov_list_count(io->reconnects.list));
    testrun(0 == data.connected);

    // (4) a message which is none for the threads is freed

    ThreadMsg *wrong = thread_message_create(io, OV_IO_THREAD_MSG_CONNECTED);
    testrun(wrong);
    wrong->flight = flight_add(io, &data);
    testrun(1 == atomic_load(&io->reconnects.in_flight));
    testrun(handle_in_thread(io->tloop, (ov_thread_message *)wrong));
    testrun(0 == atomic_load(&io->reconnects.in_flight));

    /* (5) connected: the socket is handed over to the loop, which makes it
     * a connection and calls the callback */

    int server = ov_socket_create(config.socket, false, NULL);
    testrun(-1 != server);

    config.auto_reconnect = true;
    msg = reconnect_message(io, config);
    testrun(msg);

    testrun(handle_in_thread(io->tloop, msg));
    testrun(0 == ov_list_count(io->reconnects.list));
    testrun(0 == data.connected);
    testrun(0 == ov_dict_count(io->connections));

    for (size_t i = 0; (i < 2000) && (0 == data.connected); i++)
        loop->run(loop, 1000);

    testrun(1 == data.connected);
    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(1 == ov_dict_count(io->connections));

    Connection *conn =
        ov_dict_get(io->connections, (void *)(intptr_t)data.socket);
    testrun(conn);
    testrun(OV_IO_CLIENT_CONNECTION == conn->type);
    testrun(conn->established);
    testrun(tcp_options_set(conn->socket));
    testrun(conn->config.auto_reconnect);
    testrun(config.socket.port == conn->config.socket.port);

    testrun(wait_readable(server));
    int accepted = accept(server, NULL, NULL);
    testrun(-1 != accepted);

    close(accepted);
    close(server);

    testrun(NULL == ov_io_free(io));
    testrun(1 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The thread which connects gives up its turn when the io is freed: it
 * unlocked the lock also if it did not get it (it is the one of another
 * thread then) */
int check_connect_due_lock(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    for (size_t first = 0; first < 3; first++) {

        memset(&lock_script, 0, sizeof(lock_script));
        lock_script.io = io;
        lock_script.first = first;
        lock_script.on = true;
        connect_due(io->tloop, io);
        lock_script.on = false;

        // nothing is due: locked twice (start, end) if it may be
        testrun(((first < 2) ? first : 2) == lock_script.locked);
        testrun((first < 2) == (0 < lock_script.refused));
        testrun(lock_script.locked == lock_script.unlocked);

        atomic_store(&io->freeing, false);
        io->reconnects.connector = false;
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ThreadMsg *connected_message(ov_io *io, record *data, int *peer) {

    int sp[2] = {-1, -1};

    if (0 != socketpair(AF_UNIX, SOCK_STREAM, 0, sp))
        return NULL;

    ThreadMsg *msg = thread_message_create(io, OV_IO_THREAD_MSG_CONNECTED);
    if (!msg) {
        close(sp[0]);
        close(sp[1]);
        return NULL;
    }

    Flight *flight = flight_add(io, data);
    if (!flight) {
        close(sp[1]);
        ov_thread_message_free((ov_thread_message *)msg);
        close(sp[0]);
        return NULL;
    }

    msg->socket = sp[0];
    msg->flight = flight;
    msg->config = (ov_io_socket_config){
        .socket = {.type = TCP, .host = "127.0.0.1", .port = 1001},
        .callbacks = record_callbacks(data)};

    *peer = sp[1];
    return msg;
}

/*----------------------------------------------------------------------------*/

int test_handle_in_loop(void) {

    record data = {0};
    ov_event_loop *loop = NULL;
    int peer = -1;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    testrun(handle_in_loop(NULL, NULL));
    testrun(handle_in_loop(io->tloop, NULL));

    // (1) a connected socket becomes a connection of a client

    ThreadMsg *msg = connected_message(io, &data, &peer);
    testrun(msg);
    int socket = msg->socket;

    testrun(handle_in_loop(io->tloop, (ov_thread_message *)msg));
    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(1 == data.connected);
    testrun(socket == data.socket);

    Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);
    testrun(OV_IO_CLIENT_CONNECTION == conn->type);
    testrun(conn->established);
    testrun(conn->io_data.registered);
    testrun(-1 == conn->listener);
    testrun(!peer_closed(peer));

    testrun(ov_io_close(io, socket));
    testrun(1 == data.closed);
    close(peer);

    /* (2) cancelled for its userdata while the thread connected: closed,
     * the callbacks are not called */

    msg = connected_message(io, &data, &peer);
    testrun(msg);
    flights_cancel(io, &data);

    testrun(handle_in_loop(io->tloop, (ov_thread_message *)msg));
    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(1 == data.connected);
    testrun(1 == data.closed);
    testrun(0 == ov_dict_count(io->connections));
    testrun(peer_closed(peer));
    close(peer);

    // a newer one is not cancelled

    msg = connected_message(io, &data, &peer);
    testrun(msg);
    socket = msg->socket;

    testrun(handle_in_loop(io->tloop, (ov_thread_message *)msg));
    testrun(2 == data.connected);
    testrun(has_connection(io, socket));
    testrun(ov_io_close(io, socket));
    close(peer);

    // (3) a message which is none for the loop is freed

    ov_thread_message *reconnect = reconnect_message(
        io, (ov_io_socket_config){.socket = {.type = TCP, .host = "127.0.0.1"},
                                  .callbacks = record_callbacks(&data)});
    testrun(reconnect);
    testrun(1 == atomic_load(&io->reconnects.in_flight));
    testrun(handle_in_loop(io->tloop, reconnect));
    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(2 == data.connected);

    // (4) the io is freed: closed

    msg = connected_message(io, &data, &peer);
    testrun(msg);

    atomic_store(&io->freeing, true);
    testrun(handle_in_loop(io->tloop, (ov_thread_message *)msg));
    atomic_store(&io->freeing, false);

    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(2 == data.connected);
    testrun(0 == ov_dict_count(io->connections));
    testrun(peer_closed(peer));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_run_reconnect(void) {

    /* The timer callback hands the queued reconnects to the threads, and
     * sets the timer again */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    ov_io_socket_config config = {
        .socket = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"}),
        .callbacks = record_callbacks(&data)};

    int server = ov_socket_create(config.socket, false, NULL);
    testrun(-1 != server);

    testrun(queue_reconnect(io, &config));

    // the timer is run by the test
    testrun(OV_TIMER_INVALID != io->timer.reconnects);
    uint32_t timer = io->timer.reconnects;
    testrun(ov_event_loop_timer_unset(loop, timer, NULL));

    testrun(run_reconnect(timer, io));
    testrun(OV_TIMER_INVALID != io->timer.reconnects);
    testrun(0 == ov_list_count(io->reconnects.list));

    for (size_t i = 0; (i < 2000) && (0 == data.connected); i++)
        loop->run(loop, 1000);

    testrun(1 == data.connected);
    testrun(has_connection(io, data.socket));
    testrun(0 == atomic_load(&io->reconnects.in_flight));

    testrun(wait_readable(server));
    int accepted = accept(server, NULL, NULL);
    testrun(-1 != accepted);

    // nothing queued: nothing but the next timer
    timer = io->timer.reconnects;
    testrun(ov_event_loop_timer_unset(loop, timer, NULL));
    testrun(run_reconnect(timer, io));
    testrun(OV_TIMER_INVALID != io->timer.reconnects);
    testrun(0 == atomic_load(&io->reconnects.in_flight));

    close(accepted);
    close(server);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool timed_out(Connection *conn, uint64_t now) {

    struct container1 container = {
        .now = now, .list = ov_list_create((ov_list_config){0})};

    void *key = (void *)(intptr_t)42;

    bool result = check_connection_timeout(key, conn, &container);

    size_t count = ov_list_count(container.list);
    bool is_key = (key == ov_list_pop(container.list));

    ov_list_free(container.list);

    // listed once at most, and nothing but the key
    return result && (1 == count) && is_key;
}

/*----------------------------------------------------------------------------*/

int test_check_connection_timeout(void) {

    /* The checks of an established connection with crafted timestamps
     * (the one of a new connection is tested in ov_io_test.c) */

    ov_io io = {0};
    io.config.limits.timeout_usec = 100;

    // the key is the fd: NULL is fd 0, which is checked as any other
    struct container1 none = {.now = UINT64_MAX,
                              .list = ov_list_create((ov_list_config){0})};
    testrun(none.list);

    Connection old = {.io = &io, .type = OV_IO_CONNECTION, .created_usec = 1};
    testrun(check_connection_timeout(NULL, NULL, &none));
    testrun(0 == ov_list_count(none.list));
    testrun(check_connection_timeout(NULL, &old, &none));
    testrun(1 == ov_list_count(none.list));
    none.list = ov_list_free(none.list);

    // (1) authentication

    io.config.limits.auth_timeout_usec = 1000;

    Connection conn = {.io = &io,
                       .type = OV_IO_CONNECTION,
                       .listener = 5,
                       .socket = 7,
                       .established = true,
                       .created_usec = 5000,
                       .last_update_usec = 5000};

    testrun(!timed_out(&conn, 5000));
    testrun(!timed_out(&conn, 5999));
    testrun(timed_out(&conn, 6000));
    testrun(timed_out(&conn, 900000));

    // the clock was set back
    testrun(!timed_out(&conn, 4000));

    conn.authenticated = true;
    testrun(!timed_out(&conn, 6000));
    testrun(!timed_out(&conn, UINT64_MAX));
    conn.authenticated = false;

    // not accepted at a listener
    conn.listener = -1;
    testrun(!timed_out(&conn, 6000));
    conn.listener = 5;

    // switched off
    io.config.limits.auth_timeout_usec = 0;
    testrun(!timed_out(&conn, UINT64_MAX));

    // (2) idle, but never an authenticated peer

    io.config.limits.idle_timeout_usec = 1000;
    conn.last_update_usec = 7000;

    testrun(!timed_out(&conn, 7000));
    testrun(!timed_out(&conn, 7999));
    testrun(timed_out(&conn, 8000));
    testrun(!timed_out(&conn, 6000));

    conn.authenticated = true;
    testrun(!timed_out(&conn, 8000));
    testrun(!timed_out(&conn, UINT64_MAX));
    conn.authenticated = false;
    testrun(timed_out(&conn, 8000));

    // authenticated by its certificate
    conn.tls.peer_verified = true;
    testrun(!timed_out(&conn, 8000));
    testrun(!timed_out(&conn, UINT64_MAX));
    conn.tls.peer_verified = false;
    testrun(timed_out(&conn, 8000));

    conn.listener = -1;
    testrun(!timed_out(&conn, 8000));
    conn.listener = 5;

    // both at once: listed once
    io.config.limits.auth_timeout_usec = 1000;
    testrun(timed_out(&conn, 9000));
    io.config.limits.auth_timeout_usec = 0;

    io.config.limits.idle_timeout_usec = 0;
    testrun(!timed_out(&conn, UINT64_MAX));

    // (3) the start of a message which is not completed

    io.config.limits.incomplete_timeout_usec = 1000;

    conn.io_data.in.buffer = ov_buffer_create(16);
    testrun(conn.io_data.in.buffer);
    testrun(ov_buffer_set(conn.io_data.in.buffer, "abcd", 4));

    // seen first
    testrun(!timed_out(&conn, 10000));
    testrun(10000 == conn.incomplete.since_usec);
    testrun(!timed_out(&conn, 10999));
    testrun(10000 == conn.incomplete.since_usec);
    testrun(timed_out(&conn, 11000));

    // a message was completed meanwhile: from now on
    conn.messages++;
    testrun(!timed_out(&conn, 11000));
    testrun(11000 == conn.incomplete.since_usec);
    testrun(conn.messages == conn.incomplete.messages);
    testrun(!timed_out(&conn, 11999));
    testrun(timed_out(&conn, 12000));

    // the clock was set back: from now on
    testrun(!timed_out(&conn, 500));
    testrun(500 == conn.incomplete.since_usec);
    testrun(timed_out(&conn, 1500));

    // all of the input is processed: nothing is incomplete
    conn.io_data.in.offset = 4;
    testrun(!timed_out(&conn, 20000));
    testrun(0 == conn.incomplete.since_usec);

    // closing, with output still to be sent: nothing is read any more
    conn.closing = true;
    conn.close_after_flush = true;
    conn.incomplete.since_usec = 1;
    testrun(!incomplete_too_long(&conn, UINT64_MAX / 2));
    testrun(0 == conn.incomplete.since_usec);
    conn.closing = false;
    conn.close_after_flush = false;

    // the rest of it is not
    conn.io_data.in.offset = 3;
    testrun(!timed_out(&conn, 20000));
    testrun(timed_out(&conn, 21000));

    conn.io_data.in.buffer = ov_buffer_free(conn.io_data.in.buffer);
    conn.io_data.in.offset = 0;
    testrun(!timed_out(&conn, 30000));
    testrun(0 == conn.incomplete.since_usec);

    // fragments of a websocket message
    conn.websocket.counter = 1;
    testrun(!timed_out(&conn, 30000));
    testrun(timed_out(&conn, 31000));

    // incomplete and idle: listed once
    io.config.limits.idle_timeout_usec = 1000;
    testrun(timed_out(&conn, 31000));
    io.config.limits.idle_timeout_usec = 0;

    // not for a connection which was not accepted
    conn.listener = -1;
    conn.incomplete.since_usec = 30000;
    testrun(!timed_out(&conn, UINT64_MAX));
    testrun(30000 == conn.incomplete.since_usec);
    conn.listener = 5;

    conn.websocket.counter = 0;
    testrun(!timed_out(&conn, UINT64_MAX));

    // (4) a listener never

    conn.type = OV_IO_LISTENER;
    conn.websocket.counter = 1;
    conn.incomplete.since_usec = 1;
    io.config.limits.idle_timeout_usec = 1;
    io.config.limits.auth_timeout_usec = 1;
    testrun(!timed_out(&conn, UINT64_MAX));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_run_timeout_check(void) {

    /* The timer callback closes what timed out, nothing else, and sets
     * the timer again. The timestamps of the connections are crafted,
     * the callback is called by the test. */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop,
                        (ov_io_config){.limits.timeout_usec = 1000 * 1000,
                                       .limits.idle_timeout_usec =
                                           6 * 1000 * 1000,
                                       .limits.auth_timeout_usec =
                                           10 * 1000 * 1000});
    testrun(io);
    data.io = io;

    const uint64_t now = ov_time_get_current_time_usecs();

    /* (short times: they start with the host, which may run for some minutes
     * only) */
    const uint64_t tenth = 100 * 1000;

    enum {
        NEW,
        NEW_LATE,
        IDLE,
        BUSY,
        CLIENT,
        ANONYMOUS,
        LOGGED_IN,
        LISTENER,
        COUNT
    };

    const bool closed[COUNT] = {
        [NEW_LATE] = true, [IDLE] = true, [ANONYMOUS] = true};

    int peer[COUNT] = {0};
    int socket[COUNT] = {0};
    Connection *conn[COUNT] = {0};

    for (size_t i = 0; i < COUNT; i++) {

        conn[i] = pair_connection(io, &data, &peer[i]);
        testrun(conn[i]);
        socket[i] = conn[i]->socket;
        conn[i]->listener = 999;
        conn[i]->established = true;
    }

    // not established, in time and not
    conn[NEW]->established = false;
    conn[NEW_LATE]->established = false;
    conn[NEW_LATE]->created_usec = now - 11 * tenth;

    // established, idle too long and not
    conn[IDLE]->last_update_usec = now - 61 * tenth;
    conn[BUSY]->last_update_usec = now - 59 * tenth;

    // a client, which is never idle
    conn[CLIENT]->listener = -1;
    conn[CLIENT]->type = OV_IO_CLIENT_CONNECTION;
    conn[CLIENT]->created_usec = now - 500 * tenth;
    conn[CLIENT]->last_update_usec = now - 500 * tenth;

    // not authenticated in time, and authenticated
    conn[ANONYMOUS]->created_usec = now - 101 * tenth;
    conn[LOGGED_IN]->created_usec = now - 101 * tenth;
    conn[LOGGED_IN]->last_update_usec = now - 500 * tenth;
    conn[LOGGED_IN]->authenticated = true;

    conn[LISTENER]->type = OV_IO_LISTENER;
    conn[LISTENER]->listener = -1;
    conn[LISTENER]->established = false;
    conn[LISTENER]->created_usec = now - 500 * tenth;
    conn[LISTENER]->last_update_usec = now - 500 * tenth;

    testrun(OV_TIMER_INVALID != io->timer.timeouts);
    uint32_t timer = io->timer.timeouts;
    testrun(ov_event_loop_timer_unset(loop, timer, NULL));

    testrun(run_timeout_check(timer, io));

    testrun(OV_TIMER_INVALID != io->timer.timeouts);
    testrun(3 == data.closed);
    testrun(COUNT - 3 == ov_dict_count(io->connections));

    for (size_t i = 0; i < COUNT; i++) {

        testrun(closed[i] == !has_connection(io, socket[i]));
        testrun(closed[i] == peer_closed(peer[i]));
    }

    // again: nothing else
    timer = io->timer.timeouts;
    testrun(ov_event_loop_timer_unset(loop, timer, NULL));
    testrun(run_timeout_check(timer, io));
    testrun(3 == data.closed);
    testrun(COUNT - 3 == ov_dict_count(io->connections));

    for (size_t i = 0; i < COUNT; i++)
        close(peer[i]);

    testrun(NULL == ov_io_free(io));
    testrun(COUNT == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ip_buckets(void) {

    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    testrun(0 == ip_bucket_count(NULL, "192.0.2.1"));
    testrun(0 == ip_bucket_count(io, NULL));
    testrun(0 == ip_bucket_count(io, ""));
    testrun(0 == ip_bucket_count(io, "192.0.2.1"));

    testrun(!ip_bucket_inc(NULL, "192.0.2.1"));
    testrun(!ip_bucket_inc(io, NULL));
    testrun(!ip_bucket_inc(io, ""));
    testrun(0 == ov_dict_count(io->ip_counts));

    testrun(ip_bucket_inc(io, "192.0.2.1"));
    testrun(1 == ip_bucket_count(io, "192.0.2.1"));
    testrun(ip_bucket_inc(io, "192.0.2.1"));
    testrun(ip_bucket_inc(io, "192.0.2.2"));
    testrun(2 == ip_bucket_count(io, "192.0.2.1"));
    testrun(1 == ip_bucket_count(io, "192.0.2.2"));
    testrun(0 == ip_bucket_count(io, "192.0.2"));
    testrun(2 == ov_dict_count(io->ip_counts));

    ip_bucket_dec(NULL, "192.0.2.1");
    ip_bucket_dec(io, NULL);
    ip_bucket_dec(io, "");
    ip_bucket_dec(io, "192.0.2.3");
    testrun(2 == ip_bucket_count(io, "192.0.2.1"));
    testrun(2 == ov_dict_count(io->ip_counts));

    ip_bucket_dec(io, "192.0.2.1");
    testrun(1 == ip_bucket_count(io, "192.0.2.1"));

    // the last one: nothing is kept for the peer
    ip_bucket_dec(io, "192.0.2.1");
    testrun(0 == ip_bucket_count(io, "192.0.2.1"));
    testrun(1 == ov_dict_count(io->ip_counts));

    // and not counted below 0
    ip_bucket_dec(io, "192.0.2.1");
    testrun(0 == ip_bucket_count(io, "192.0.2.1"));
    testrun(ip_bucket_inc(io, "192.0.2.1"));
    testrun(1 == ip_bucket_count(io, "192.0.2.1"));

    ip_bucket_dec(io, "192.0.2.1");
    ip_bucket_dec(io, "192.0.2.2");
    testrun(0 == ov_dict_count(io->ip_counts));

    // the names of the buckets: arguments

    struct sockaddr_storage sa = {0};
    struct sockaddr_in *in = (struct sockaddr_in *)&sa;
    in->sin_family = AF_INET;
    testrun(1 == inet_pton(AF_INET, "192.0.2.7", &in->sin_addr));

    char out[64] = {0};

    testrun(!peer_ip_bucket(NULL, out, sizeof(out)));
    testrun(!peer_ip_bucket(&sa, NULL, sizeof(out)));
    testrun(!peer_ip_bucket(&sa, out, INET6_ADDRSTRLEN + 3));
    testrun(peer_ip_bucket(&sa, out, INET6_ADDRSTRLEN + 4));
    testrun(0 == strcmp("192.0.2.7", out));

    testrun(!peer_net_bucket(NULL, out, sizeof(out)));
    testrun(!peer_net_bucket(&sa, NULL, sizeof(out)));
    testrun(!peer_net_bucket(&sa, out, INET6_ADDRSTRLEN + 7));

    // IPv4 and local peers have no network of their own
    snprintf(out, sizeof(out), "old");
    testrun(peer_net_bucket(&sa, out, INET6_ADDRSTRLEN + 8));
    testrun(0 == out[0]);

    sa = (struct sockaddr_storage){.ss_family = AF_UNIX};
    snprintf(out, sizeof(out), "old");
    testrun(peer_net_bucket(&sa, out, sizeof(out)));
    testrun(0 == out[0]);

    // the /64 and the /48 of an IPv6 peer
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&sa;
    sa = (struct sockaddr_storage){0};
    in6->sin6_family = AF_INET6;
    testrun(1 == inet_pton(AF_INET6, "2001:db8:aaaa:bbbb:cccc:dddd:eeee:ffff",
                           &in6->sin6_addr));

    testrun(peer_ip_bucket(&sa, out, sizeof(out)));
    testrun(0 == strcmp("2001:db8:aaaa:bbbb::/64", out));
    testrun(peer_net_bucket(&sa, out, sizeof(out)));
    testrun(0 == strcmp("net:2001:db8:aaaa::/48", out));

    // the network of a connection is its /48, or its IP
    Connection conn = {0};
    snprintf(conn.ip_bucket, sizeof(conn.ip_bucket), "192.0.2.7");
    testrun(0 == strcmp("192.0.2.7", conn_net(&conn)));
    snprintf(conn.net_bucket, sizeof(conn.net_bucket), "net:2001:db8::/48");
    testrun(0 == strcmp("net:2001:db8::/48", conn_net(&conn)));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_evict_order(void) {

    /* Whose connection is given up for a new peer, among established
     * connections (ov_io_test.c: unestablished ones first, none of an
     * authenticated peer, none of a peer with as many as the new one) */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){.limits.max_connections = 5});
    testrun(io);
    data.io = io;

    const char *bucket_a = "198.51.100.1";
    const char *bucket_b = "203.0.113.1";

    int peer_a[3] = {-1, -1, -1};
    int peer_b[2] = {-1, -1};
    int socket_a[3] = {-1, -1, -1};
    int socket_b[2] = {-1, -1};
    Connection *a[3] = {0};
    Connection *b[2] = {0};

    for (size_t i = 0; i < 3; i++) {

        a[i] = pair_connection(io, &data, &peer_a[i]);
        testrun(a[i]);
        socket_a[i] = a[i]->socket;
        testrun(fake_accepted(a[i], bucket_a, true, 100 + i));
    }

    for (size_t i = 0; i < 2; i++) {

        b[i] = pair_connection(io, &data, &peer_b[i]);
        testrun(b[i]);
        socket_b[i] = b[i]->socket;

        // idle for longer than the ones of a
        testrun(fake_accepted(b[i], bucket_b, true, 1 + i));
    }

    testrun(5 == io->accepted_connections);

    /* (1) the peer with the most connections gives one up, the one which
     * is idle for the longest time */

    testrun(evict_for_peer(io, "192.0.2.9", NULL));

    testrun(!has_connection(io, socket_a[0]));
    testrun(has_connection(io, socket_a[1]));
    testrun(has_connection(io, socket_a[2]));
    testrun(has_connection(io, socket_b[0]));
    testrun(has_connection(io, socket_b[1]));
    testrun(peer_closed(peer_a[0]));
    testrun(1 == data.closed);
    testrun(socket_a[0] == data.closed_socket);
    testrun(4 == io->accepted_connections);
    testrun(2 == ip_bucket_count(io, bucket_a));
    testrun(2 == ip_bucket_count(io, bucket_b));

    /* (2) peers with as many connections: the connection which is idle
     * for the longest time. The result is whether there is room for the
     * new connection, which there is not with the limit below. */

    io->config.limits.max_connections = 2;

    testrun(!evict_for_peer(io, "192.0.2.9", ""));

    testrun(!has_connection(io, socket_b[0]));
    testrun(has_connection(io, socket_b[1]));
    testrun(has_connection(io, socket_a[1]));
    testrun(has_connection(io, socket_a[2]));
    testrun(peer_closed(peer_b[0]));
    testrun(2 == data.closed);
    testrun(3 == io->accepted_connections);

    io->config.limits.max_connections = 5;

    // (3) a peer with one connection gets none of a peer with two

    testrun(ip_bucket_inc(io, "192.0.2.9"));
    testrun(!evict_for_peer(io, "192.0.2.9", NULL));
    testrun(2 == data.closed);
    testrun(3 == io->accepted_connections);
    ip_bucket_dec(io, "192.0.2.9");

    /* (4) one which lingers is given up first, also the only one of a peer.
     * It is closed after its time, without an event of the peer. */

    int peer_c[2] = {-1, -1};

    for (size_t i = 0; i < 2; i++) {

        Connection *c = pair_connection(io, &data, &peer_c[i]);
        testrun(c);
        const int socket_c = c->socket;
        testrun(fake_accepted(c, "192.0.2.77", true, 1000));
        c->authenticated = true;
        c->linger = true;
        testrun(linger_start(io, c));
        testrun(OV_TIMER_INVALID != c->timer_id);

        if (0 == i) {
            testrun(evict_for_peer(io, "192.0.2.9", NULL));
        } else {
            const uint64_t start = ov_time_get_current_time_usecs();
            ov_event_loop_run(loop, OV_IO_CLOSE_LINGER_USEC / 2);
            const bool there = has_connection(io, socket_c);

            // (not if the host stood still for as long)
            testrun(there || (ov_time_get_current_time_usecs() - start >=
                              OV_IO_CLOSE_LINGER_USEC * 3 / 4));

            for (size_t n = 0; (n < 100) && has_connection(io, socket_c); n++)
                ov_event_loop_run(loop, OV_IO_CLOSE_LINGER_USEC / 10);
        }

        testrun(!has_connection(io, socket_c));
        testrun(peer_closed(peer_c[i]));
        close(peer_c[i]);
        testrun(3 == io->accepted_connections);
        data.closed = 2;
    }

    /* One which is closed once its output is sent is given up as any other:
     * not the last one of a peer, and none of an authenticated one */

    int peer_d[2] = {-1, -1};
    int socket_d[2] = {-1, -1};

    for (size_t i = 0; i < 2; i++) {

        Connection *d = pair_connection(io, &data, &peer_d[i]);
        testrun(d);
        socket_d[i] = d->socket;
        testrun(fake_accepted(d, "192.0.2.88", true, 50 + i));
        d->closing = true;
        d->close_after_flush = true;
        d->authenticated = (0 == i);
    }

    testrun(evict_for_peer(io, "192.0.2.9", NULL));
    testrun(has_connection(io, socket_d[0]));
    testrun(!has_connection(io, socket_d[1]));
    testrun(peer_closed(peer_d[1]));
    testrun(has_connection(io, socket_a[1]));

    testrun(ov_dict_del(io->connections, (void *)(intptr_t)socket_d[0]));
    testrun(3 == io->accepted_connections);
    for (size_t i = 0; i < 2; i++) close(peer_d[i]);
    data.closed = 2;

    // (5) a connection which is closing is not given up (again)

    a[1]->closing = true;

    testrun(evict_for_peer(io, "192.0.2.9", NULL));
    testrun(has_connection(io, socket_a[1]));
    testrun(!has_connection(io, socket_a[2]));
    testrun(3 == data.closed);
    testrun(2 == io->accepted_connections);
    testrun(1 == ip_bucket_count(io, bucket_a));
    testrun(1 == ip_bucket_count(io, bucket_b));

    // (5) one connection each: nobody gives one up

    a[1]->closing = false;

    testrun(!evict_for_peer(io, "192.0.2.9", NULL));
    testrun(3 == data.closed);
    testrun(2 == io->accepted_connections);

    // (6) connections which were not accepted are none to give up

    b[1]->counted_ip = false;
    testrun(ip_bucket_inc(io, bucket_a));
    testrun(ip_bucket_inc(io, bucket_b));

    testrun(evict_for_peer(io, "192.0.2.9", NULL));
    testrun(!has_connection(io, socket_a[1]));
    testrun(has_connection(io, socket_b[1]));
    testrun(4 == data.closed);

    for (size_t i = 0; i < 3; i++)
        close(peer_a[i]);

    for (size_t i = 0; i < 2; i++)
        close(peer_b[i]);

    testrun(NULL == ov_io_free(io));
    testrun(5 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_io_socket_config listener_config(record *data, const char *host) {

    ov_io_socket_config config = {.callbacks = record_callbacks(data)};

    config.socket.type = TCP;
    snprintf(config.socket.host, sizeof(config.socket.host), "%s", host);
    config.socket = ov_socket_load_dynamic_port(config.socket);

    return config;
}

/*----------------------------------------------------------------------------*/

/* Connect to the listener, the connection waits to be accepted */
static int connect_client(ov_io_socket_config config, int listener) {

    int client = ov_socket_create(config.socket, true, NULL);

    if (-1 == client)
        return -1;

    if (!wait_readable(listener)) {
        close(client);
        return -1;
    }

    return client;
}

/*----------------------------------------------------------------------------*/

int test_accept_stream(void) {

    /* The handler of a listener is called by the test, once a client
     * waits to be accepted */

    record data = {0};
    ov_event_loop *loop = NULL;
    uint64_t no_io = 0;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    ov_io_socket_config config = listener_config(&data, "127.0.0.1");
    config.auto_reconnect = true;

    int listener = ov_io_open_listener(io, config);
    testrun(-1 != listener);

    Connection *listener_conn =
        ov_dict_get(io->connections, (void *)(intptr_t)listener);
    testrun(listener_conn);
    testrun(OV_IO_LISTENER == listener_conn->type);

    testrun(!accept_stream(listener, OV_EVENT_IO_IN, NULL));
    testrun(!accept_stream(listener, OV_EVENT_IO_IN, &no_io));
    testrun(!accept_stream(listener + 1000, OV_EVENT_IO_IN, io));
    testrun(!accept_stream(listener, OV_EVENT_IO_OUT, io));
    testrun(!accept_stream(listener, 0, io));

    // nobody to accept
    testrun(!accept_stream(listener, OV_EVENT_IO_IN, io));
    testrun(0 == data.accepted);
    testrun(1 == ov_dict_count(io->connections));

    // (1) accepted: a connection of the listener, counted for its peer

    int client = connect_client(config, listener);
    testrun(-1 != client);

    testrun(accept_stream(listener, OV_EVENT_IO_IN, io));
    testrun(1 == data.accepted);
    testrun(2 == ov_dict_count(io->connections));

    int socket = data.socket;
    Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);
    testrun(OV_IO_CONNECTION == conn->type);
    testrun(listener == conn->listener);
    testrun(io_stream == conn->io_data.callback);
    testrun(&data == conn->config.callbacks.userdata);
    testrun(!conn->config.auto_reconnect);
    testrun(!conn->established);
    testrun(!conn->authenticated);
    testrun(conn->io_data.registered);
    testrun(!conn->io_data.out_enabled);
    testrun(conn->counted_ip);
    testrun(0 == strcmp("127.0.0.1", conn->ip_bucket));
    testrun(0 == conn->net_bucket[0]);
    testrun(AF_INET == conn->peer.ss_family);
    testrun(FD_CLOEXEC & fcntl(socket, F_GETFD));
    testrun(O_NONBLOCK & fcntl(socket, F_GETFL));
    testrun(1 == io->accepted_connections);
    testrun(1 == ip_bucket_count(io, "127.0.0.1"));
    testrun(conn->id > listener_conn->id);

    /* (2) all connections taken, and nobody with more of them than the
     * new peer would have: refused, nothing is counted for it */

    io->config.limits.max_connections = 1;

    int refused = connect_client(config, listener);
    testrun(-1 != refused);

    testrun(!accept_stream(listener, OV_EVENT_IO_IN, io));
    testrun(1 == data.accepted);
    testrun(0 == data.closed);
    testrun(2 == ov_dict_count(io->connections));
    testrun(1 == io->accepted_connections);
    testrun(1 == ip_bucket_count(io, "127.0.0.1"));
    testrun(peer_closed_wait(refused));
    close(refused);

    io->config.limits.max_connections = 100;

    /* (3) refused by the callback: nothing is counted for it either
     * (ov_io_test.c: the socket is closed) */

    data.refuse = true;

    refused = connect_client(config, listener);
    testrun(-1 != refused);

    testrun(!accept_stream(listener, OV_EVENT_IO_IN, io));
    testrun(2 == data.accepted);
    testrun(2 == ov_dict_count(io->connections));
    testrun(1 == io->accepted_connections);
    testrun(1 == ip_bucket_count(io, "127.0.0.1"));
    testrun(peer_closed_wait(refused));
    close(refused);

    data.refuse = false;

    /* (4) the accept callback closes the listener: the new connection is
     * closed, the listener is not used any more */

    data.close_listener_in_accept = true;

    refused = connect_client(config, listener);
    testrun(-1 != refused);

    testrun(!accept_stream(listener, OV_EVENT_IO_IN, io));
    testrun(3 == data.accepted);
    testrun(!has_connection(io, listener));

    // the close of the listener, and the one of the socket accepted
    testrun(2 == data.closed);
    testrun(data.socket == data.closed_socket);
    testrun(1 == ov_dict_count(io->connections));
    testrun(has_connection(io, socket));
    testrun(1 == io->accepted_connections);
    testrun(1 == ip_bucket_count(io, "127.0.0.1"));
    testrun(peer_closed_wait(refused));
    close(refused);

    data.close_listener_in_accept = false;

    testrun(!accept_stream(listener, OV_EVENT_IO_IN, io));

    /* (5) the close callback of a connection which is given up for the
     * new one closes the listener: the new one is closed */

    config = listener_config(&data, "127.0.0.1");
    listener = ov_io_open_listener(io, config);
    testrun(-1 != listener);

    int second = connect_client(config, listener);
    testrun(-1 != second);
    testrun(accept_stream(listener, OV_EVENT_IO_IN, io));
    testrun(4 == data.accepted);
    testrun(2 == io->accepted_connections);
    testrun(2 == ip_bucket_count(io, "127.0.0.1"));

    // the connections are the ones of another peer, which has all of them
    int accepted[2] = {socket, data.socket};

    for (size_t i = 0; i < 2; i++) {

        conn = ov_dict_get(io->connections, (void *)(intptr_t)accepted[i]);
        testrun(conn);
        ip_bucket_dec(io, conn->ip_bucket);
        snprintf(conn->ip_bucket, sizeof(conn->ip_bucket), "198.51.100.1");
        testrun(ip_bucket_inc(io, conn->ip_bucket));
    }

    io->config.limits.max_connections = 2;
    data.close_on_close = listener;

    refused = connect_client(config, listener);
    testrun(-1 != refused);

    testrun(!accept_stream(listener, OV_EVENT_IO_IN, io));
    testrun(4 == data.accepted);
    testrun(!has_connection(io, listener));

    // one given up, and the listener
    testrun(4 == data.closed);
    testrun(1 == ov_dict_count(io->connections));
    testrun(1 == io->accepted_connections);
    testrun(1 == ip_bucket_count(io, "198.51.100.1"));
    testrun(0 == ip_bucket_count(io, "127.0.0.1"));
    testrun(peer_closed_wait(refused));
    close(refused);

    close(client);
    close(second);

    testrun(NULL == ov_io_free(io));
    testrun(5 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_accept_ipv6(void) {

    /* An IPv6 peer is counted for its /64 and for its /48 */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    ov_io_socket_config config = listener_config(&data, "::1");

    int listener = ov_io_open_listener(io, config);

    if (-1 == listener) {

        testrun_log("no IPv6 at this host - not tested");
        testrun(NULL == ov_io_free(io));
        testrun(NULL == ov_event_loop_free(loop));
        return testrun_log_success();
    }

    const char *bucket = "::/64";
    const char *net = "net:::/48";

    int client[3] = {-1, -1, -1};
    int socket[2] = {-1, -1};

    for (size_t i = 0; i < 2; i++) {

        client[i] = connect_client(config, listener);
        testrun(-1 != client[i]);
        testrun(accept_stream(listener, OV_EVENT_IO_IN, io));
        testrun((int)i + 1 == data.accepted);
        socket[i] = data.socket;

        Connection *conn =
            ov_dict_get(io->connections, (void *)(intptr_t)socket[i]);
        testrun(conn);
        testrun(conn->counted_ip);
        testrun(AF_INET6 == conn->peer.ss_family);
        testrun(0 == strcmp(bucket, conn->ip_bucket));
        testrun(0 == strcmp(net, conn->net_bucket));

        testrun(i + 1 == io->accepted_connections);
        testrun(i + 1 == ip_bucket_count(io, bucket));
        testrun(i + 1 == ip_bucket_count(io, net));
    }

    // no limit for a peer: a third one of the same /64 is accepted as well
    client[2] = connect_client(config, listener);
    testrun(-1 != client[2]);
    testrun(accept_stream(listener, OV_EVENT_IO_IN, io));
    testrun(3 == data.accepted);
    testrun(3 == io->accepted_connections);
    testrun(3 == ip_bucket_count(io, bucket));
    testrun(3 == ip_bucket_count(io, net));

    // a connection which is closed is counted for neither
    testrun(ov_io_close(io, socket[0]));
    testrun(2 == io->accepted_connections);
    testrun(2 == ip_bucket_count(io, bucket));
    testrun(2 == ip_bucket_count(io, net));

    // the listener is closed by an event, and its connections with it
    testrun(accept_stream(listener, OV_EVENT_IO_CLOSE, io));
    testrun(0 == ov_dict_count(io->connections));
    testrun(0 == io->accepted_connections);
    testrun(0 == ov_dict_count(io->ip_counts));
    testrun(4 == data.closed);

    for (size_t i = 0; i < 3; i++)
        close(client[i]);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_close_listener(void) {

    /* The connections of the listener are closed with it, no others */

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    testrun(!close_listener(NULL, 1));
    testrun(!close_listener(io, -1));

    ov_io_socket_config config[2] = {listener_config(&data, "127.0.0.1"),
                                     listener_config(&data, "127.0.0.1")};

    int listener[2] = {-1, -1};
    int client[2][2] = {{-1, -1}, {-1, -1}};
    int socket[2][2] = {{-1, -1}, {-1, -1}};

    for (size_t i = 0; i < 2; i++) {

        listener[i] = ov_io_open_listener(io, config[i]);
        testrun(-1 != listener[i]);

        for (size_t k = 0; k < 2; k++) {

            client[i][k] = connect_client(config[i], listener[i]);
            testrun(-1 != client[i][k]);
            testrun(accept_stream(listener[i], OV_EVENT_IO_IN, io));
            socket[i][k] = data.socket;
        }
    }

    // a client of the io
    int peer = -1;
    Connection *other = pair_connection(io, &data, &peer);
    testrun(other);
    int other_socket = other->socket;

    testrun(4 == data.accepted);
    testrun(4 == io->accepted_connections);
    testrun(7 == ov_dict_count(io->connections));

    // no listener of the io, and none at all
    testrun(close_listener(io, 10000));
    testrun(7 == ov_dict_count(io->connections));
    testrun(0 == data.closed);

    testrun(close_listener(io, listener[0]));

    testrun(3 == data.closed);
    testrun(4 == ov_dict_count(io->connections));
    testrun(2 == io->accepted_connections);
    testrun(2 == ip_bucket_count(io, "127.0.0.1"));

    testrun(!has_connection(io, listener[0]));
    testrun(has_connection(io, listener[1]));
    testrun(has_connection(io, other_socket));

    for (size_t k = 0; k < 2; k++) {

        testrun(!has_connection(io, socket[0][k]));
        testrun(has_connection(io, socket[1][k]));
        testrun(peer_closed_wait(client[0][k]));
        testrun(!peer_closed(client[1][k]));
    }

    // nobody is accepted there any more
    testrun(!accept_stream(listener[0], OV_EVENT_IO_IN, io));
    testrun(-1 == ov_socket_create(config[0].socket, true, NULL));

    // an error at the listener closes it as well
    testrun(accept_stream(listener[1], OV_EVENT_IO_ERR | OV_EVENT_IO_IN, io));
    testrun(6 == data.closed);
    testrun(1 == ov_dict_count(io->connections));
    testrun(has_connection(io, other_socket));
    testrun(0 == io->accepted_connections);
    testrun(0 == ov_dict_count(io->ip_counts));

    for (size_t k = 0; k < 2; k++) {

        testrun(peer_closed_wait(client[1][k]));
        close(client[0][k]);
        close(client[1][k]);
    }

    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(7 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_stream(void) {

    /* The handler of a connection is called by the test */

    record data = {0};
    ov_event_loop *loop = NULL;
    uint64_t no_io = 0;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    int peer = -1;
    Connection *conn = pair_connection(io, &data, &peer);
    testrun(conn);
    int socket = conn->socket;
    uint64_t id = conn->id;

    testrun(!io_stream(socket, OV_EVENT_IO_IN, NULL));
    testrun(!io_stream(socket, OV_EVENT_IO_IN, &no_io));
    testrun(!io_stream(socket + 1000, OV_EVENT_IO_IN, io));

    // (1) input is given to the callback, the connection is established

    conn->last_update_usec = 0;

    testrun(5 == send(peer, "hello", 5, 0));
    testrun(io_stream(socket, OV_EVENT_IO_IN, io));
    testrun(1 == data.io_calls);
    testrun(socket == data.socket);
    testrun(5 == data.bytes);
    testrun(0 == strcmp("hello", data.data));
    testrun(conn->established);
    testrun(conn->last_update_usec >= conn->created_usec);
    testrun(conn == connection_get(io, socket, id));

    // (2) nothing to read is no failure

    testrun(io_stream(socket, OV_EVENT_IO_IN, io));
    testrun(io_stream(socket, 0, io));
    testrun(1 == data.io_calls);
    testrun(conn == connection_get(io, socket, id));
    testrun(0 == data.closed);

    // (3) what is waiting is sent when the socket is writable

    testrun(queue_bytes(conn, "one"));
    testrun(queue_bytes(conn, "two"));
    testrun(set_events(io, conn, true));
    testrun(out_pending(conn));
    testrun(6 == conn->io_data.out.bytes);

    testrun(io_stream(socket, OV_EVENT_IO_OUT, io));

    char in[16] = {0};
    testrun(6 == recv(peer, in, sizeof(in), MSG_DONTWAIT));
    testrun(0 == memcmp("onetwo", in, 6));
    testrun(!out_pending(conn));
    testrun(0 == conn->io_data.out.bytes);
    testrun(!conn->io_data.out_enabled);
    testrun(1 == data.io_calls);

    // (4) what the peer sent before it closed is read first

    testrun(3 == send(peer, "end", 3, 0));
    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(2 == data.io_calls);
    testrun(0 == strcmp("end", data.data));
    testrun(1 == data.closed);
    testrun(socket == data.closed_socket);
    testrun(!has_connection(io, socket));
    testrun(peer_closed(peer));
    close(peer);

    // (5) closed without input

    const uint8_t closing_events[] = {OV_EVENT_IO_CLOSE, OV_EVENT_IO_ERR,
                                      OV_EVENT_IO_CLOSE | OV_EVENT_IO_OUT};

    for (size_t i = 0; i < sizeof(closing_events); i++) {

        conn = pair_connection(io, &data, &peer);
        testrun(conn);
        socket = conn->socket;

        /* (input which is unread at this point is delivered first, see
         * check_close_without_input_event_is_drained) */
        testrun(io_stream(socket, closing_events[i], io));
        testrun(2 == data.io_calls);
        testrun(2 + (int)i == data.closed);
        testrun(!has_connection(io, socket));
        close(peer);
    }

    // (6) closed by the peer

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    socket = conn->socket;

    close(peer);
    testrun(io_stream(socket, OV_EVENT_IO_IN, io));
    testrun(2 == data.io_calls);
    testrun(5 == data.closed);
    testrun(!has_connection(io, socket));

    // (7) the peer is gone when something is to be sent

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(queue_bytes(conn, "nobody"));
    close(peer);
    testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    testrun(6 == data.closed);
    testrun(!has_connection(io, socket));

    // (8) a connection which is closing gets nothing any more

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    socket = conn->socket;
    conn->closing = true;

    testrun(4 == send(peer, "late", 4, 0));
    testrun(io_stream(socket, OV_EVENT_IO_IN, io));
    testrun(2 == data.io_calls);
    testrun(7 == data.closed);
    testrun(!has_connection(io, socket));
    close(peer);

    // (9) the callback closes the connection: closed once

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    socket = conn->socket;
    data.close_in_io = true;

    testrun(4 == send(peer, "data", 4, 0));
    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(3 == data.io_calls);
    testrun(8 == data.closed);
    testrun(!has_connection(io, socket));
    testrun(0 == ov_dict_count(io->connections));
    close(peer);

    data.close_in_io = false;

    /* (10) the callback closes the connection and opens another one, which
     * gets the same fd: that one is not the connection of the event, and
     * not closed for it */

    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    socket = conn->socket;
    id = conn->id;
    data.reopen_in_io = true;

    testrun(4 == send(peer, "data", 4, 0));
    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    data.reopen_in_io = false;

    testrun(4 == data.io_calls);
    testrun(9 == data.closed);
    testrun(peer_closed(peer));
    close(peer);

    testrun(0 != data.reopened_id);
    testrun(id != data.reopened_id);
    testrun(NULL == connection_get(io, socket, id));

    conn = connection_get(io, socket, data.reopened_id);
    testrun(conn);
    testrun(1 == ov_dict_count(io->connections));
    testrun(!conn->established);
    testrun(!peer_closed(data.reopened_peer));

    testrun(ov_io_close(io, socket));
    testrun(peer_closed(data.reopened_peer));
    close(data.reopened_peer);

    testrun(NULL == ov_io_free(io));
    testrun(9 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_send(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    int peer = -1;
    Connection *conn = pair_connection(io, &data, &peer);
    testrun(conn);
    int socket = conn->socket;

    uint8_t in[1024] = {0};

    // (1) nothing to send

    testrun(io_send(io, conn, (ov_memory_pointer){0}));
    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = (uint8_t *)"x", .length = 0}));
    testrun(!conn->established);
    testrun(!conn->io_data.registered);
    testrun(!out_pending(conn));

    testrun(!io_send(io, conn, (ov_memory_pointer){.start = NULL, .length = 3}));
    testrun(!conn->closing);
    testrun(!out_pending(conn));
    testrun(0 == drain(peer, in, sizeof(in)));

    // (2) sent at once, the connection is established by it

    conn->last_update_usec = 0;

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = (uint8_t *)"abc", .length = 3}));
    testrun(3 == drain(peer, in, sizeof(in)));
    testrun(0 == memcmp("abc", in, 3));
    testrun(conn->established);
    testrun(conn->last_update_usec >= conn->created_usec);
    testrun(conn->io_data.registered);
    testrun(!conn->io_data.out_enabled);
    testrun(!out_pending(conn));
    testrun(0 == conn->io_data.out.bytes);

    /* (3) TLS without handshake: queued until the handshake is done,
     * which does not establish the connection */

    conn->established = false;
    conn->io_data.callback = io_stream_ssl;

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = (uint8_t *)"tls", .length = 3}));
    testrun(out_pending(conn));
    testrun(3 == conn->io_data.out.bytes);
    testrun(1 == ov_list_count(conn->io_data.out.queue));
    testrun(!conn->established);
    testrun(!conn->io_data.out_enabled);
    testrun(0 == drain(peer, in, sizeof(in)));

    conn->io_data.callback = io_stream;

    // sent in front of what is sent next
    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = (uint8_t *)"def", .length = 3}));
    testrun(6 == drain(peer, in, sizeof(in)));
    testrun(0 == memcmp("tlsdef", in, 6));
    testrun(0 == conn->io_data.out.bytes);

    // (4) the limit of what is waiting to be sent

    io->config.limits.max_send_queue_bytes = 100;

    uint8_t out[1024] = {0};
    memset(out, 'x', sizeof(out));

    // nothing waiting: a buffer MAY be larger than the limit
    testrun(io_send(io, conn, (ov_memory_pointer){.start = out, .length = 500}));
    testrun(500 == drain(peer, in, sizeof(in)));
    testrun(0 == conn->io_data.out.bytes);
    testrun(!conn->closing);

    // 60 bytes waiting: 40 more are the limit
    conn->io_data.callback = io_stream_ssl;
    testrun(io_send(io, conn, (ov_memory_pointer){.start = out, .length = 60}));
    testrun(io_send(io, conn, (ov_memory_pointer){.start = out, .length = 40}));
    testrun(100 == conn->io_data.out.bytes);
    testrun(!conn->closing);

    // the limit is waiting: nothing more
    testrun(!io_send(io, conn, (ov_memory_pointer){.start = out, .length = 1}));
    testrun(100 == conn->io_data.out.bytes);
    testrun(2 == ov_list_count(conn->io_data.out.queue));

    // the connection is closed for it, but not within the send
    testrun(conn->closing);
    testrun(conn == connection_get(io, socket, conn->id));
    testrun(0 == data.closed);
    testrun(1 == ov_list_count(io->deferred));
    testrun(OV_TIMER_INVALID != io->timer.deferred);

    // nothing is sent by it from here on
    testrun(!io_send(io, conn, (ov_memory_pointer){.start = out, .length = 1}));
    testrun(!io_send(io, conn, (ov_memory_pointer){0}));
    testrun(1 == ov_list_count(io->deferred));

    testrun(run_deferred_actions(loop, io));
    testrun(1 == data.closed);
    testrun(socket == data.closed_socket);
    testrun(!has_connection(io, socket));
    testrun(0 == drain(peer, in, sizeof(in)));
    testrun(peer_closed(peer));
    close(peer);

    // 60 bytes waiting, 41 more are too much
    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    socket = conn->socket;

    conn->io_data.callback = io_stream_ssl;
    testrun(io_send(io, conn, (ov_memory_pointer){.start = out, .length = 60}));
    testrun(!io_send(io, conn, (ov_memory_pointer){.start = out, .length = 41}));
    testrun(60 == conn->io_data.out.bytes);
    testrun(conn->closing);
    testrun(ov_io_close(io, socket));
    testrun(2 == data.closed);
    close(peer);

    // something waiting, and a buffer of more than the limit
    conn = pair_connection(io, &data, &peer);
    testrun(conn);
    socket = conn->socket;

    conn->io_data.callback = io_stream_ssl;
    testrun(io_send(io, conn, (ov_memory_pointer){.start = out, .length = 1}));
    testrun(!io_send(io, conn, (ov_memory_pointer){.start = out, .length = 101}));
    testrun(1 == conn->io_data.out.bytes);
    testrun(conn->closing);

    // the deferred close is for this connection only
    testrun(ov_io_close(io, socket));
    testrun(3 == data.closed);
    close(peer);

    int sp[2] = {-1, -1};
    testrun(socketpair_at(socket, sp));
    testrun(ov_socket_ensure_nonblocking(sp[0]));
    testrun(ov_socket_ensure_nonblocking(sp[1]));
    peer = sp[1];

    conn = connection_create(io, socket, io_stream);
    testrun(conn);
    conn->type = OV_IO_CONNECTION;
    conn->config.callbacks = record_callbacks(&data);

    testrun(run_deferred_actions(loop, io));
    testrun(conn == connection_get(io, socket, conn->id));
    testrun(3 == data.closed);

    /* (5) the peer does not read: what the socket does not take waits,
     * and is sent in order when the socket is writable again */

    io->config.limits.max_send_queue_bytes = OV_IO_DEFAULT_MAX_SEND_QUEUE_BYTES;

    const size_t total = 1024 * 1024;

    uint8_t *message = calloc(1, total);
    uint8_t *received = calloc(1, total);
    testrun(message && received);

    for (size_t i = 0; i < total; i++)
        message[i] = (uint8_t)(i % 251);

    testrun(io_send(io, conn,
                    (ov_memory_pointer){.start = message, .length = total}));

    testrun(out_pending(conn));
    testrun(conn->io_data.out_enabled);
    testrun(!conn->closing);

    size_t got = (size_t)drain(peer, received, total);
    testrun(got > 0);
    testrun(got < total);
    testrun(total - got == conn->io_data.out.bytes);

    for (size_t i = 0; (i < 100000) && (got < total); i++) {

        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
        got += (size_t)drain(peer, received + got, total - got);
        testrun(total - got == conn->io_data.out.bytes);
    }

    testrun(got == total);
    testrun(0 == memcmp(message, received, total));

    // all sent: no more interest in a writable socket
    testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    testrun(!out_pending(conn));
    testrun(0 == conn->io_data.out.bytes);
    testrun(!conn->io_data.out_enabled);
    testrun(conn == connection_get(io, socket, conn->id));

    message = ov_data_pointer_free(message);
    received = ov_data_pointer_free(received);

    /* (6) the peer is gone: the send fails, the connection is closed when
     * the caller returned to the event loop */

    close(peer);

    testrun(!io_send(io, conn,
                     (ov_memory_pointer){.start = (uint8_t *)"abc", .length = 3}));
    testrun(conn->closing);
    testrun(conn == connection_get(io, socket, conn->id));
    testrun(3 == data.closed);

    testrun(run_deferred_actions(loop, io));
    testrun(4 == data.closed);
    testrun(socket == data.closed_socket);
    testrun(!has_connection(io, socket));

    testrun(NULL == ov_io_free(io));
    testrun(4 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_register_client_connection(void) {

    record data = {0};
    ov_event_loop *loop = NULL;

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    ov_io_socket_config config = {
        .socket = {.type = TCP, .host = "127.0.0.1", .port = 1001},
        .callbacks = record_callbacks(&data)};

    int sp[2] = {-1, -1};

    // (1) arguments: nothing is done with the socket

    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    testrun(-1 == register_client_connection(NULL, sp[0], config, false));
    testrun(!peer_closed(sp[1]));
    testrun(-1 == register_client_connection(io, -1, config, false));
    testrun(0 == ov_dict_count(io->connections));

    // (2) a connection of a client, the callback is called at once

    int socket = register_client_connection(io, sp[0], config, false);
    testrun(sp[0] == socket);
    testrun(1 == data.connected);
    testrun(socket == data.socket);

    Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);
    testrun(OV_IO_CLIENT_CONNECTION == conn->type);
    testrun(conn->established);
    testrun(-1 == conn->listener);
    testrun(!conn->counted_ip);
    testrun(io_stream == conn->io_data.callback);
    testrun(conn->io_data.registered);
    testrun(!conn->io_data.out_enabled);
    testrun(1001 == conn->config.socket.port);
    testrun(O_NONBLOCK & fcntl(socket, F_GETFL));
    testrun(0 == io->accepted_connections);

    testrun(ov_io_close(io, socket));
    testrun(1 == data.closed);
    close(sp[1]);

    // (3) or when the caller returned to the event loop

    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    config.socket.type = LOCAL;

    socket = register_client_connection(io, sp[0], config, true);
    testrun(sp[0] == socket);
    testrun(1 == data.connected);
    testrun(has_connection(io, socket));

    testrun(run_deferred_actions(loop, io));
    testrun(2 == data.connected);
    testrun(socket == data.socket);

    testrun(ov_io_close(io, socket));
    testrun(2 == data.closed);
    close(sp[1]);

    config.socket.type = TCP;

    // (4) the callback closes the connection

    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    data.close_in_connected = true;

    testrun(-1 == register_client_connection(io, sp[0], config, false));
    testrun(3 == data.connected);
    testrun(3 == data.closed);
    testrun(0 == ov_dict_count(io->connections));
    testrun(peer_closed(sp[1]));
    close(sp[1]);

    data.close_in_connected = false;

    /* (5) no connection: the socket is closed, and queued for a reconnect
     * if that is configured */

    ov_io_socket_config invalid = config;
    invalid.callbacks.io = NULL;

    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    testrun(-1 == register_client_connection(io, sp[0], invalid, false));
    testrun(peer_closed(sp[1]));
    close(sp[1]);

    invalid = config;
    invalid.socket.type = UDP;

    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    testrun(-1 == register_client_connection(io, sp[0], invalid, false));
    testrun(peer_closed(sp[1]));
    close(sp[1]);

    testrun(3 == data.connected);
    testrun(3 == data.closed);
    testrun(0 == ov_dict_count(io->connections));
    testrun(0 == ov_list_count(io->reconnects.list));

    invalid.auto_reconnect = true;

    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    testrun(-1 == register_client_connection(io, sp[0], invalid, false));
    testrun(peer_closed(sp[1]));
    close(sp[1]);

    testrun(1 == ov_list_count(io->reconnects.list));

    Reconnect *item = ov_list_get(io->reconnects.list, 1);
    testrun(item);
    testrun(UDP == item->config.socket.type);
    testrun(&data == item->config.callbacks.userdata);

    testrun(NULL == ov_io_free(io));
    testrun(3 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_connecting_step(void) {

    ov_socket_configuration config = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    testrun(0 != config.port);

    // without host
    ov_socket_configuration invalid = config;
    invalid.host[0] = 0;
    testrun(-1 == connect_steps(invalid, 1000 * 1000));

    // nobody listens
    testrun(-1 == connect_steps(config, 1000 * 1000));

    int server = ov_socket_create(config, false, NULL);
    testrun(-1 != server);

    int client = connect_steps(config, 1000 * 1000);
    testrun(-1 != client);
    testrun(O_NONBLOCK & fcntl(client, F_GETFL));
    testrun(FD_CLOEXEC & fcntl(client, F_GETFD));

    testrun(wait_readable(server));
    int accepted = accept(server, NULL, NULL);
    testrun(-1 != accepted);

    // connected indeed
    testrun(4 == send(client, "ping", 4, 0));
    testrun(wait_readable(accepted));

    char in[16] = {0};
    testrun(4 == recv(accepted, in, sizeof(in), 0));
    testrun(0 == memcmp("ping", in, 4));

    close(accepted);
    close(client);
    close(server);

    // a local socket nobody listens at
    ov_socket_configuration local = {.type = LOCAL};
    snprintf(local.host, sizeof(local.host), "/tmp/ov_io_connection_test_%i",
             (int)getpid());
    testrun(-1 == connect_steps(local, 1000 * 1000));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_connection_input_compact(void) {

    Connection conn = {0};

    // no input
    conn.io_data.in.offset = 5;
    connection_input_compact(&conn);
    testrun(0 == conn.io_data.in.offset);
    testrun(NULL == conn.io_data.in.buffer);

    // nothing processed
    conn.io_data.in.buffer = ov_buffer_create(16);
    testrun(conn.io_data.in.buffer);
    testrun(ov_buffer_set(conn.io_data.in.buffer, "abcdef", 6));

    connection_input_compact(&conn);
    testrun(conn.io_data.in.buffer);
    testrun(6 == conn.io_data.in.buffer->length);
    testrun(0 == memcmp("abcdef", conn.io_data.in.buffer->start, 6));

    // the rest is moved to the start, nothing is left behind it
    conn.io_data.in.offset = 2;
    connection_input_compact(&conn);
    testrun(0 == conn.io_data.in.offset);
    testrun(conn.io_data.in.buffer);
    testrun(4 == conn.io_data.in.buffer->length);
    testrun(0 == memcmp("cdef\0\0", conn.io_data.in.buffer->start, 6));

    conn.io_data.in.offset = 3;
    connection_input_compact(&conn);
    testrun(1 == conn.io_data.in.buffer->length);
    testrun(0 == memcmp("f\0\0\0", conn.io_data.in.buffer->start, 4));

    // all of it processed
    conn.io_data.in.offset = 1;
    connection_input_compact(&conn);
    testrun(0 == conn.io_data.in.offset);
    testrun(NULL == conn.io_data.in.buffer);

    // an offset behind the input
    conn.io_data.in.buffer = ov_buffer_create(16);
    testrun(conn.io_data.in.buffer);
    testrun(ov_buffer_set(conn.io_data.in.buffer, "abc", 3));
    conn.io_data.in.offset = 4;
    connection_input_compact(&conn);
    testrun(0 == conn.io_data.in.offset);
    testrun(NULL == conn.io_data.in.buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Run the loop for usec, which MAY return earlier from each run */
static void run_loop(ov_event_loop *loop, uint64_t usec) {

    const uint64_t start = ov_time_get_current_time_usecs();

    while (ov_time_get_current_time_usecs() - start < usec)
        loop->run(loop, 10 * 1000);
}

/*----------------------------------------------------------------------------*/

static int accept_waiting(int server) {

    struct pollfd pfd = {.fd = server, .events = POLLIN};

    if (1 != poll(&pfd, 1, 0))
        return -1;

    return accept(server, NULL, NULL);
}

/*----------------------------------------------------------------------------*/

/* A target within this host which does not answer to connects: a listener
 * with a full backlog (Linux), or (macOS, which refuses a connect then) an
 * address of the loopback network nobody has */
struct busy_listener {

    ov_socket_configuration config;
    int server;
    int clients[32];
};

static bool busy_listener_open(struct busy_listener *self) {

    self->config = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    struct sockaddr_in addr = {.sin_family = AF_INET,
                               .sin_port = htons(self->config.port),
                               .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};

    self->server = socket(AF_INET, SOCK_STREAM, 0);
    if ((0 != bind(self->server, (struct sockaddr *)&addr, sizeof(addr))) ||
        (0 != listen(self->server, 1)))
        return false;

    bool busy = false;

#if defined(__APPLE__)
    snprintf(self->config.host, sizeof(self->config.host), "127.0.0.2");
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK + 1);
#endif

    for (size_t i = 0; i < 32; i++) {

        self->clients[i] = -1;
        if (busy)
            continue;

        self->clients[i] = socket(AF_INET, SOCK_STREAM, 0);
        if (!ov_socket_ensure_nonblocking(self->clients[i]))
            return false;

        connect(self->clients[i], (struct sockaddr *)&addr, sizeof(addr));

        struct pollfd pfd = {.fd = self->clients[i], .events = POLLOUT};
        busy = (0 == poll(&pfd, 1, 100));
    }

    return busy;
}

static void busy_listener_close(struct busy_listener *self) {

    for (size_t i = 0; i < 32; i++) {
        if (-1 != self->clients[i])
            close(self->clients[i]);
    }

    close(self->server);
}

/*----------------------------------------------------------------------------*/

int check_connect_timeout(void) {

    // the default, and the one which is configured

    record data = {0};
    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    testrun(5 * 1000 * 1000 == io->config.limits.connect_timeout_usec);
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    ov_value *conf = ov_value_object();
    ov_value *limits = ov_value_object();
    testrun(ov_value_object_set(limits, "connect_timeout_usec",
                                ov_value_int(700000)));
    testrun(ov_value_object_set(conf, "limits", limits));
    ov_io_config config = ov_io_config_from_value(conf);
    testrun(700000 == config.limits.connect_timeout_usec);
    ov_value_free(conf);

    struct busy_listener busy = {0};
    testrun(busy_listener_open(&busy));

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(-1 == connect_steps(busy.config, 700 * 1000));
    uint64_t used = ov_time_get_current_time_usecs() - start;
    testrun(used >= 700 * 1000);
    testrun(used < 10000 * 1000);

    /* A peer which answers late, as one behind a satellite or after a SYN
     * which was lost, is connected */

    io = io_open(&loop,
                 (ov_io_config){.limits.connect_timeout_usec = 20 * 1000000,
                                .limits.reconnect_interval_usec = 3600000000});
    testrun(io);

    ov_io_socket_config client = {.socket = busy.config,
                                  .callbacks = record_callbacks(&data)};
    testrun(queue_reconnect(io, &client));
    kick_reconnect(io);

    run_loop(loop, 600 * 1000);
    testrun(0 == data.connected);

    // still waited for
    testrun(1 == atomic_load(&io->reconnects.in_flight));

#if !defined(__APPLE__)
    for (size_t i = 0; (i < 2000) && (0 == data.connected); i++) {

        int accepted = accept_waiting(busy.server);
        if (-1 != accepted)
            close(accepted);

        loop->run(loop, 10 * 1000);
    }

    testrun(1 == data.connected);
#endif

    // an io is freed without waiting for a connect

    testrun(queue_reconnect(io, &client));
    kick_reconnect(io);
    run_loop(loop, 100 * 1000);

    start = ov_time_get_current_time_usecs();
    testrun(NULL == ov_io_free(io));
    testrun(ov_time_get_current_time_usecs() - start < 10000 * 1000);
    testrun(NULL == ov_event_loop_free(loop));

    busy_listener_close(&busy);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_dead_targets_delay_no_other(void) {

    /* More targets which do not answer than there are threads, some of them
     * handed over on their own, then healthy ones */

    record dead = {0};
    record healthy = {0};

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop,
                        (ov_io_config){.limits.reconnect_interval_usec =
                                           3600000000,
                                       .limits.connect_timeout_usec = 30000000});
    testrun(io);

    struct busy_listener busy = {0};
    testrun(busy_listener_open(&busy));

    ov_io_socket_config config = {.socket = busy.config,
                                  .callbacks = record_callbacks(&dead)};

    const size_t count = 2 * OV_IO_CONNECT_THREADS;

    for (size_t i = 0; i < count; i++) {
        testrun(queue_reconnect(io, &config));
        if (i % 2)
            kick_reconnect(io);
    }

    run_loop(loop, 100 * 1000);

    config.callbacks = record_callbacks(&healthy);
    config.socket = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});
    int server = ov_socket_create(config.socket, false, NULL);
    testrun(-1 != server);

    // an address, and a name which is looked up

    const uint64_t start = ov_time_get_current_time_usecs();

    testrun(queue_reconnect(io, &config));
    snprintf(config.socket.host, sizeof(config.socket.host), "localhost");
    testrun(queue_reconnect(io, &config));
    kick_reconnect(io);

    for (size_t i = 0; (i < 1000) && (2 > healthy.connected); i++)
        loop->run(loop, 10 * 1000);

    testrun(2 == healthy.connected);
    testrun(ov_time_get_current_time_usecs() - start < 10000 * 1000);
    testrun(0 == dead.connected);
    testrun(count == atomic_load(&io->reconnects.in_flight));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    close(server);
    busy_listener_close(&busy);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An IPv4 address of this host which is none of the loopback */
static bool own_address(char *out, size_t size) {

    struct ifaddrs *all = NULL;
    bool found = false;

    if (0 != getifaddrs(&all))
        return false;

    for (struct ifaddrs *i = all; i && !found; i = i->ifa_next) {

        if (!i->ifa_addr || (AF_INET != i->ifa_addr->sa_family) ||
            (i->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT)) ||
            !(i->ifa_flags & IFF_UP))
            continue;

        struct sockaddr_in in = {0};
        memcpy(&in, i->ifa_addr, sizeof(in));
        found = (NULL != inet_ntop(AF_INET, &in.sin_addr, out,
                                   (socklen_t)size));
    }

    freeifaddrs(all);
    return found;
}

/*----------------------------------------------------------------------------*/

/* Whether a plain connect to the listener server at config is answered
 * within 2 s. A host firewall may drop or refuse connects to an address of
 * the host other than the loopback (EACCES, ECONNREFUSED, EHOSTUNREACH,
 * ENETUNREACH, no answer). The connection probed is accepted and closed. */
static bool own_address_reachable(ov_socket_configuration config, int server) {

    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_port = htons(config.port)};
    if (1 != inet_pton(AF_INET, config.host, &sa.sin_addr))
        return false;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (0 > fd)
        return false;

    int flags = fcntl(fd, F_GETFL);
    bool ok = (0 <= flags) && (0 == fcntl(fd, F_SETFL, flags | O_NONBLOCK));

    int result = ok ? connect(fd, (struct sockaddr *)&sa, sizeof(sa)) : -1;
    int err = (0 == result) ? 0 : errno;

    if (ok && (0 != result) && (EINPROGRESS == err)) {

        struct pollfd pfd = {.fd = fd, .events = POLLOUT};
        socklen_t len = sizeof(err);

        if ((1 != poll(&pfd, 1, 2000)) ||
            (0 != getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len)))
            err = ETIMEDOUT;
    }

    ok = ok && (0 == err);
    if (!ok) {
        char errbuf[128] = {0};
        testrun_log("connect to %s:%u failed: %s", config.host,
                    (unsigned)config.port,
                    ov_arch_strerror(err, errbuf, sizeof(errbuf)));
    }

    close(fd);

    if (ok) {
        // the probe, refused or not by now
        struct pollfd pfd = {.fd = server, .events = POLLIN};
        if (1 == poll(&pfd, 1, 1000)) {
            int accepted = accept(server, NULL, NULL);
            if (0 <= accepted)
                close(accepted);
        }
    }

    return ok;
}

/*----------------------------------------------------------------------------*/

int check_open_remote_address_at_once(void) {

    // not tried within the call, but handed to the threads at once

    bool at_once = false;
    ov_socket_configuration config = {
        .type = TCP, .host = "192.0.2.1", .port = 9};
    testrun(-1 == connect_nonblocking_fast(config, &at_once));
    testrun(at_once);

    snprintf(config.host, sizeof(config.host), "some.host.invalid");
    at_once = false;
    testrun(-1 == connect_nonblocking_fast(config, &at_once));
    testrun(at_once);

    // the own host refused it: tried again with the interval
    config = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});
    testrun(-1 == connect_nonblocking_fast(config, &at_once));
    testrun(!at_once);

    char address[INET_ADDRSTRLEN] = {0};
    if (!own_address(address, sizeof(address))) {
        testrun_log("no address but the loopback, rest of the test skipped");
        return testrun_log_success();
    }

    record data = {0};
    ov_event_loop *loop = NULL;
    ov_io *io = io_open(
        &loop, (ov_io_config){.limits.reconnect_interval_usec = 3600000000});
    testrun(io);

    config = (ov_socket_configuration){.type = TCP};
    snprintf(config.host, sizeof(config.host), "%s", address);
    config = ov_socket_load_dynamic_port(config);
    int server = ov_socket_create(config, false, NULL);
    testrun(-1 != server);

    // behind a firewall of the host, which drops or refuses it
    if (!own_address_reachable(config, server)) {
        testrun_log("%s not reachable from this host (firewall?), rest of "
                    "the test skipped",
                    address);
        close(server);
        testrun(NULL == ov_io_free(io));
        testrun(NULL == ov_event_loop_free(loop));
        return testrun_log_success();
    }

    testrun(-1 == ov_io_open_connection(
                      io, (ov_io_socket_config){
                              .socket = config,
                              .callbacks = record_callbacks(&data)}));

    for (size_t i = 0; (i < 1000) && (0 == data.connected); i++)
        loop->run(loop, 10 * 1000);

    testrun(1 == data.connected);

    // the peer sees this connection only
    int accepted = accept_waiting(server);
    testrun(-1 != accepted);
    testrun(-1 == accept_waiting(server));

    close(accepted);
    close(server);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

static bool queue_block(Connection *conn, size_t size) {

    ov_buffer *buffer = ov_buffer_create(size);

    if (!buffer)
        return false;

    memset(buffer->start, 'a', size);
    buffer->length = size;

    if (!ov_list_queue_push(conn->io_data.out.queue, buffer)) {
        ov_buffer_free(buffer);
        return false;
    }

    conn->io_data.out.bytes += size;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool nothing_to_read(int socket) {

    char c = 0;
    errno = 0;

    return (-1 == recv(socket, &c, 1, MSG_PEEK | MSG_DONTWAIT)) &&
           ((EAGAIN == errno) || (EWOULDBLOCK == errno));
}

/*----------------------------------------------------------------------------*/

int check_close_after_flush_input(void) {

    /* A connection that is closed once its output is sent did not read
     * any more. Input of a peer which did not take the output left the
     * socket readable: the loop called the handler without a pause, each
     * call counted as activity, and so no timeout ever closed it. */

    const size_t size = 4 * 1024 * 1024;

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    record r = {0};
    int peer = -1;

    Connection *conn = pair_connection(io, &r, &peer);
    testrun(conn);

    const int socket = conn->socket;
    conn->established = true;

    // more than the socket takes
    testrun(queue_block(conn, size));

    uint64_t before = ov_time_get_current_time_usecs();
    conn->last_update_usec = 0;

    close_after_flush(io, conn);
    testrun(conn->closing);
    testrun(conn->close_after_flush);
    testrun(out_pending(conn));

    // the flush starts now
    testrun(conn->last_update_usec >= before);

    // the socket takes what fits, which is activity (see
    // check_close_after_flush_progress), then nothing
    for (size_t i = 0; i < 10000; i++) {

        const size_t left = conn->io_data.out.bytes;
        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));

        if (left == conn->io_data.out.bytes)
            break;
    }

    testrun(out_pending(conn));

    // input of the peer is taken, and is no activity
    conn->last_update_usec = 7;
    testrun(4 == send(peer, "junk", 4, 0));
    testrun(wait_readable(socket));

    testrun(io_stream(socket, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, socket));
    testrun(nothing_to_read(socket));
    testrun(7 == conn->last_update_usec);
    testrun(0 == r.io_calls);

    // the peer has OV_IO_CLOSE_FLUSH_TIMEOUT_USEC to take the output
    testrun(!timed_out(conn, 7 + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC - 1));
    testrun(timed_out(conn, 7 + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC));

    // ... which is not the case for a connection that is not flushed
    conn->close_after_flush = false;
    conn->closing = false;
    testrun(!timed_out(conn, 7 + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC));
    conn->close_after_flush = true;
    conn->closing = true;

    // a peer which reads gets all of it, then the connection is closed
    size_t received = 0;
    uint8_t *buffer = calloc(1, size);
    testrun(buffer);

    for (size_t i = 0; (i < 100000) && has_connection(io, socket); i++) {

        ssize_t bytes = drain(peer, buffer, size);
        testrun(bytes >= 0);
        received += (size_t)bytes;

        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    }

    testrun(!has_connection(io, socket));
    received += (size_t)drain(peer, buffer, size);
    testrun(size == received);
    testrun(peer_closed(peer));

    free(buffer);
    close(peer);

    // (a peer which is done sending: check_close_after_flush_half_close)

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool queue_pattern(Connection *conn, size_t size) {

    ov_buffer *buffer = ov_buffer_create(size);

    if (!buffer)
        return false;

    for (size_t i = 0; i < size; i++)
        buffer->start[i] = (uint8_t)(i % 251);

    buffer->length = size;

    if (!ov_list_queue_push(conn->io_data.out.queue, buffer)) {
        ov_buffer_free(buffer);
        return false;
    }

    conn->io_data.out.bytes += size;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool is_pattern(const uint8_t *buffer, size_t size) {

    for (size_t i = 0; i < size; i++) {

        if (buffer[i] != (uint8_t)(i % 251))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* The socket takes a part of the output of the tests only, whatever the
 * default of the system is */
static bool small_send_buffer(int socket) {

    int size = 4096;
    return 0 == setsockopt(socket, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
}

/*----------------------------------------------------------------------------*/

static size_t counted_calls = 0;

static bool counted_io_stream(int socket, uint8_t events, void *data) {

    counted_calls++;
    return io_stream(socket, events, data);
}

/*----------------------------------------------------------------------------*/

typedef struct responder {

    ov_io *io;
    size_t size;
    int calls;

} responder;

/*----------------------------------------------------------------------------*/

/* Answers input with output which is sent before the close, as HTTP does
 * for a request with "Connection: close" */
static bool respond_and_close(void *userdata, int socket, const char *domain,
                              const ov_memory_pointer buffer) {

    UNUSED(domain);
    UNUSED(buffer);

    responder *r = (responder *)userdata;
    r->calls++;

    Connection *conn = ov_dict_get(r->io->connections, (void *)(intptr_t)socket);

    if (conn && queue_pattern(conn, r->size))
        close_after_flush(r->io, conn);

    return true;
}

/*----------------------------------------------------------------------------*/

int check_close_after_flush_half_close(void) {

    /* A peer which is done sending (shutdown of its write side) reads
     * still. The end of its input closed the connection with output left:
     * a response larger than the socket takes at once was cut off. */

    signal(SIGPIPE, SIG_IGN);

    const size_t size = 2 * 1024 * 1024;

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    uint8_t *buffer = calloc(1, size);
    testrun(buffer);

    record r = {0};
    int peer = -1;

    // (1) the events of a loop which reports the end of input as input

    Connection *conn = pair_connection(io, &r, &peer);
    testrun(conn);

    int socket = conn->socket;
    testrun(small_send_buffer(socket));

    testrun(queue_pattern(conn, size));
    close_after_flush(io, conn);
    testrun(out_pending(conn));
    testrun(conn->io_data.out_enabled);
    testrun(!conn->io_data.in_disabled);
    testrun(!conn->io_data.in_eof);

    testrun(4 == send(peer, "tail", 4, 0));
    testrun(0 == shutdown(peer, SHUT_WR));
    testrun(wait_readable(socket));

    // the rest of its input, then the end of it: the flush goes on
    for (size_t i = 0; (i < 3) && !conn->io_data.in_eof; i++) {

        testrun(io_stream(socket, OV_EVENT_IO_IN, io));
        testrun(has_connection(io, socket));
    }

    testrun(conn->io_data.in_eof);
    testrun(0 == r.closed);
    testrun(0 == r.io_calls);
    testrun(out_pending(conn));

    // input is not watched any more, output is
    testrun(conn->io_data.in_disabled);
    testrun(conn->io_data.out_enabled);
    testrun(conn->io_data.registered);

    // an event for input which was on its way
    testrun(io_stream(socket, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, socket));

    size_t received = 0;

    for (size_t i = 0; (i < 100000) && has_connection(io, socket); i++) {

        ssize_t bytes = drain(peer, buffer + received, size - received);
        testrun(bytes >= 0);
        received += (size_t)bytes;

        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    }

    // all of it, then closed
    testrun(!has_connection(io, socket));
    testrun(1 == r.closed);
    received += (size_t)drain(peer, buffer + received, size - received);
    testrun(size == received);
    testrun(is_pattern(buffer, size));
    testrun(peer_closed(peer));

    close(peer);

    /* (2) the events of a loop which reports the end of input as a close
     * too (kqueue). A peer which is gone is closed when the write fails. */

    conn = pair_connection(io, &r, &peer);
    testrun(conn);

    socket = conn->socket;
    testrun(small_send_buffer(socket));

    testrun(queue_pattern(conn, size));
    close_after_flush(io, conn);

    testrun(0 == shutdown(peer, SHUT_WR));
    testrun(wait_readable(socket));

    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(has_connection(io, socket));
    testrun(conn->io_data.in_eof);
    testrun(conn->io_data.in_disabled);
    testrun(out_pending(conn));
    testrun(1 == r.closed);

    close(peer);

    testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    testrun(!has_connection(io, socket));
    testrun(2 == r.closed);

    // ... or when the loop reports a close without input

    uint8_t gone[] = {OV_EVENT_IO_CLOSE, OV_EVENT_IO_OUT | OV_EVENT_IO_CLOSE,
                      OV_EVENT_IO_ERR, OV_EVENT_IO_IN | OV_EVENT_IO_ERR};

    for (size_t i = 0; i < sizeof(gone); i++) {

        conn = pair_connection(io, &r, &peer);
        testrun(conn);

        socket = conn->socket;
        testrun(small_send_buffer(socket));

        testrun(queue_pattern(conn, size));
        close_after_flush(io, conn);

        testrun(0 == shutdown(peer, SHUT_WR));
        testrun(wait_readable(socket));

        if (i < 2) {
            testrun(io_stream(socket, OV_EVENT_IO_IN, io));
            testrun(has_connection(io, socket));
            testrun(conn->io_data.in_eof);
        }

        testrun(io_stream(socket, gone[i], io));
        testrun(!has_connection(io, socket));
        testrun(3 + (int)i == r.closed);

        close(peer);
    }

    /* (3) a request and the end of the input with one event, which is a
     * close for some loops: answered, and the answer is sent */

    responder resp = {.io = io, .size = size};

    conn = pair_connection(io, NULL, &peer);
    testrun(conn);

    socket = conn->socket;
    testrun(small_send_buffer(socket));
    conn->config.callbacks =
        (ov_io_callback){.userdata = &resp, .io = respond_and_close};

    testrun(7 == send(peer, "request", 7, 0));
    testrun(0 == shutdown(peer, SHUT_WR));
    testrun(wait_readable(socket));

    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(1 == resp.calls);
    testrun(has_connection(io, socket));
    testrun(conn->close_after_flush);
    testrun(out_pending(conn));

    // the end of the input was looked for, as the loop MAY not tell again
    testrun(conn->io_data.in_eof);
    testrun(conn->io_data.in_disabled);

    received = 0;
    memset(buffer, 0, size);

    for (size_t i = 0; (i < 100000) && has_connection(io, socket); i++) {

        ssize_t bytes = drain(peer, buffer + received, size - received);
        testrun(bytes >= 0);
        received += (size_t)bytes;

        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    }

    testrun(!has_connection(io, socket));
    received += (size_t)drain(peer, buffer + received, size - received);
    testrun(size == received);
    testrun(is_pattern(buffer, size));
    testrun(peer_closed(peer));
    testrun(1 == resp.calls);

    close(peer);

    // ... but not for a peer which is gone

    conn = pair_connection(io, NULL, &peer);
    testrun(conn);

    socket = conn->socket;
    conn->config.callbacks =
        (ov_io_callback){.userdata = &resp, .io = respond_and_close};

    testrun(7 == send(peer, "request", 7, 0));
    close(peer);

    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(2 == resp.calls);
    testrun(!has_connection(io, socket));

    /* (4) the same with the event loop. A socket whose peer is done
     * sending is readable forever: the handler is not called again and
     * again while the peer does not read. */

    conn = pair_connection(io, NULL, &peer);
    testrun(conn);

    socket = conn->socket;
    testrun(small_send_buffer(socket));
    conn->config.callbacks =
        (ov_io_callback){.userdata = &resp, .io = respond_and_close};
    conn->io_data.callback = counted_io_stream;

    counted_calls = 0;
    testrun(set_events(io, conn, false));

    testrun(7 == send(peer, "request", 7, 0));
    testrun(0 == shutdown(peer, SHUT_WR));

    for (size_t i = 0; i < 200; i++)
        loop->run(loop, 1000);

    testrun(3 == resp.calls);
    testrun(has_connection(io, socket));
    testrun(conn->io_data.in_eof);
    testrun(conn->io_data.in_disabled);
    testrun(out_pending(conn));
    testrun(counted_calls > 0);
    testrun(counted_calls < 10);

    received = 0;
    memset(buffer, 0, size);

    for (size_t i = 0; (i < 100000) && has_connection(io, socket); i++) {

        ssize_t bytes = drain(peer, buffer + received, size - received);
        testrun(bytes >= 0);
        received += (size_t)bytes;

        loop->run(loop, 1000);
    }

    testrun(!has_connection(io, socket));
    received += (size_t)drain(peer, buffer + received, size - received);
    testrun(size == received);
    testrun(is_pattern(buffer, size));
    testrun(peer_closed(peer));
    testrun(3 == resp.calls);

    close(peer);
    free(buffer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_close_after_flush_progress(void) {

    /* The time a flush before the close has was counted from its start: a
     * peer which reads, but slowly, was cut off as one which does not
     * read at all. It counts from the last output the socket took. */

    const size_t size = 2 * 1024 * 1024;

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    uint8_t *buffer = calloc(1, size);
    testrun(buffer);

    record r = {0};
    int peer = -1;

    Connection *conn = pair_connection(io, &r, &peer);
    testrun(conn);

    const int socket = conn->socket;
    testrun(small_send_buffer(socket));
    conn->established = true;

    testrun(queue_pattern(conn, size));
    close_after_flush(io, conn);
    testrun(out_pending(conn));

    // a peer which reads a bit from time to time, the last time long ago

    size_t received = 0;

    for (size_t step = 0; step < 20; step++) {

        const uint64_t before = ov_time_get_current_time_usecs();
        const size_t left = conn->io_data.out.bytes;

        conn->last_update_usec = 7;
        testrun(timed_out(conn, before));

        for (size_t i = 0;
             (i < 10000) && (left == conn->io_data.out.bytes); i++) {

            ssize_t bytes = recv(peer, buffer + received, 1000, MSG_DONTWAIT);
            if (bytes > 0)
                received += (size_t)bytes;

            testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
            testrun(has_connection(io, socket));
        }

        // output went out: the time starts again
        testrun(conn->io_data.out.bytes < left);
        testrun(conn->last_update_usec >= before);
        testrun(!timed_out(conn, ov_time_get_current_time_usecs()));

        const uint64_t last = conn->last_update_usec;
        testrun(!timed_out(conn, last + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC - 1));
        testrun(timed_out(conn, last + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC));
    }

    testrun(out_pending(conn));
    testrun(received < size);

    // it stops reading: the socket takes what fits, then nothing

    for (size_t i = 0; i < 10000; i++) {

        const size_t left = conn->io_data.out.bytes;
        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));

        if (left == conn->io_data.out.bytes)
            break;
    }

    conn->last_update_usec = 11;

    // events without output are no activity
    testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    testrun(4 == send(peer, "junk", 4, 0));
    testrun(wait_readable(socket));
    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_OUT, io));
    testrun(has_connection(io, socket));
    testrun(11 == conn->last_update_usec);

    testrun(!timed_out(conn, 11 + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC - 1));
    testrun(timed_out(conn, 11 + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC));

    // the same for a peer which is done sending
    testrun(0 == shutdown(peer, SHUT_WR));
    testrun(wait_readable(socket));
    testrun(io_stream(socket, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, socket));
    testrun(conn->io_data.in_eof);
    testrun(11 == conn->last_update_usec);
    testrun(timed_out(conn, 11 + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC));

    // dropped by the check of the io
    testrun(0 == r.closed);
    testrun(run_timeout_check(io->timer.timeouts, io));
    testrun(!has_connection(io, socket));
    testrun(1 == r.closed);

    close(peer);
    free(buffer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_stream_and_bucket_details(void) {

    signal(SIGPIPE, SIG_IGN);

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    /* (1) the bucket of an IPv4 peer which is seen as IPv6 (a socket for
     * both) is the one of its IPv4 address, without a network */

    struct sockaddr_storage sa = {0};
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&sa;
    in6->sin6_family = AF_INET6;
    testrun(1 == inet_pton(AF_INET6, "::ffff:192.0.2.7", &in6->sin6_addr));

    char out[64] = {0};
    testrun(peer_ip_bucket(&sa, out, sizeof(out)));
    testrun(0 == strcmp("192.0.2.7", out));

    snprintf(out, sizeof(out), "old");
    testrun(peer_net_bucket(&sa, out, sizeof(out)));
    testrun(0 == out[0]);

    // local peers share one bucket
    sa = (struct sockaddr_storage){.ss_family = AF_UNIX};
    testrun(peer_ip_bucket(&sa, out, sizeof(out)));
    testrun(0 == strcmp("local", out));

    // the IPv6 loopback and the address of all zeros
    sa = (struct sockaddr_storage){0};
    in6->sin6_family = AF_INET6;
    testrun(1 == inet_pton(AF_INET6, "::1", &in6->sin6_addr));
    testrun(peer_ip_bucket(&sa, out, sizeof(out)));
    testrun(0 == strcmp("::/64", out));
    testrun(peer_net_bucket(&sa, out, sizeof(out)));
    testrun(0 == strcmp("net:::/48", out));

    /* (2) input of a connection without a callback for it is taken */

    record r = {0};
    int peer = -1;

    Connection *conn = pair_connection(io, NULL, &peer);
    testrun(conn);
    int socket = conn->socket;
    testrun(NULL == conn->config.callbacks.io);
    testrun(!conn->established);

    testrun(5 == send(peer, "hello", 5, 0));
    testrun(wait_readable(socket));
    testrun(io_stream(socket, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, socket));
    testrun(conn->established);
    testrun(nothing_to_read(socket));

    // readable without input: nothing happens
    uint64_t updated = conn->last_update_usec;
    testrun(io_stream(socket, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, socket));
    testrun(conn->last_update_usec >= updated);

    // what the peer sent before it closed is taken as well, then closed
    testrun(4 == send(peer, "last", 4, 0));
    close(peer);
    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(!has_connection(io, socket));

    /* (3) output for a peer which is gone: closed with the event */

    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(queue_bytes(conn, "nobody reads this"));
    close(peer);

    testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    testrun(!has_connection(io, socket));
    testrun(1 == r.closed);
    testrun(socket == r.closed_socket);
    testrun(0 == r.io_calls);

    /* (4) close after flush */

    close_after_flush(NULL, NULL);
    close_after_flush(io, NULL);

    // nothing to flush: closed by the loop, as a deferred close is
    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;

    close_after_flush(NULL, conn);
    testrun(!conn->closing);

    testrun(!out_pending(conn));
    close_after_flush(io, conn);
    testrun(conn->closing);
    testrun(!conn->close_after_flush);
    testrun(has_connection(io, socket));
    testrun(1 == r.closed);

    testrun(run_deferred_actions(loop, io));
    testrun(!has_connection(io, socket));
    testrun(2 == r.closed);
    testrun(peer_closed(peer));
    close(peer);

    // a connection which is closing already stays as it is
    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(queue_block(conn, 1024 * 1024));
    conn->closing = true;
    conn->last_update_usec = 7;
    close_after_flush(io, conn);
    testrun(!conn->close_after_flush);
    testrun(7 == conn->last_update_usec);

    // ... and is closed with its next event, the output is dropped
    testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    testrun(!has_connection(io, socket));
    testrun(3 == r.closed);
    testrun(peer_closed(peer));
    close(peer);

    // the socket fails during the flush: closed, whatever is left
    uint8_t events[] = {OV_EVENT_IO_CLOSE, OV_EVENT_IO_ERR,
                        OV_EVENT_IO_OUT | OV_EVENT_IO_ERR,
                        OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE};

    for (size_t i = 0; i < sizeof(events); i++) {

        conn = pair_connection(io, &r, &peer);
        testrun(conn);
        socket = conn->socket;

        testrun(queue_block(conn, 1024 * 1024));
        close_after_flush(io, conn);
        testrun(conn->close_after_flush);
        testrun(has_connection(io, socket));

        testrun(io_stream(socket, events[i], io));
        testrun(!has_connection(io, socket));
        testrun(4 + (int)i == r.closed);

        // nothing of the output was sent for it
        testrun(peer_closed(peer));
        close(peer);
    }

    // the peer is gone during the flush: closed
    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(queue_block(conn, 1024 * 1024));
    close_after_flush(io, conn);
    testrun(conn->close_after_flush);
    close(peer);

    testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    testrun(!has_connection(io, socket));
    testrun(8 == r.closed);
    testrun(0 == r.io_calls);

    // output which fits the socket: sent with the first event, then closed
    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(queue_bytes(conn, "goodbye"));
    close_after_flush(io, conn);
    testrun(conn->closing);
    testrun(conn->close_after_flush);
    testrun(has_connection(io, socket));

    // nothing is sent any more
    testrun(!io_send(io, conn,
                     (ov_memory_pointer){.start = (uint8_t *)"more",
                                         .length = 4}));

    testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    testrun(!has_connection(io, socket));
    testrun(9 == r.closed);

    uint8_t in[32] = {0};
    testrun(7 == drain(peer, in, sizeof(in)));
    testrun(0 == memcmp("goodbye", in, 7));
    testrun(peer_closed(peer));
    close(peer);

    /* (5) events of what is no connection */

    testrun(!io_stream(54321, OV_EVENT_IO_IN, io));
    testrun(!io_stream(54321, OV_EVENT_IO_IN, NULL));
    testrun(!io_stream(54321, OV_EVENT_IO_IN, &r));

    testrun(NULL == ov_io_free(io));
    testrun(9 == r.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint32_t timer_set_none(ov_event_loop *self, uint64_t relative_usec,
                               void *data,
                               bool (*callback)(uint32_t id, void *data)) {

    UNUSED(self);
    UNUSED(relative_usec);
    UNUSED(data);
    UNUSED(callback);
    return OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

static bool callback_set_none(ov_event_loop *self, int socket, uint8_t events,
                              void *userdata,
                              bool (*callback)(int socket_fd, uint8_t events,
                                               void *userdata)) {

    UNUSED(self);
    UNUSED(socket);
    UNUSED(events);
    UNUSED(userdata);
    UNUSED(callback);
    return false;
}

/*----------------------------------------------------------------------------*/

static int websocket_close_calls = 0;

static void websocket_close_counter(void *userdata, int socket) {

    UNUSED(userdata);
    UNUSED(socket);
    websocket_close_calls++;
}

/*----------------------------------------------------------------------------*/

int check_deferred_and_free_details(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    record r = {0};
    int peer = -1;

    /* (1) deferred actions */

    testrun(!run_deferred(0, NULL));
    testrun(!run_deferred(0, &r));

    Connection *conn = pair_connection(io, &r, &peer);
    testrun(conn);
    int socket = conn->socket;

    // an action which is none leaves the connection as it is
    testrun(defer(io, conn, (DeferredAction)99));
    testrun(run_deferred_actions(loop, io));
    testrun(has_connection(io, socket));
    testrun(0 == r.connected);
    testrun(0 == r.closed);

    // connected is not told to a connection which is closing
    conn->closing = true;
    testrun(defer(io, conn, OV_IO_DEFERRED_CONNECTED));
    testrun(run_deferred_actions(loop, io));
    testrun(0 == r.connected);
    conn->closing = false;

    // ... or which has no callback for it
    conn->config.callbacks.connected = NULL;
    testrun(defer(io, conn, OV_IO_DEFERRED_CONNECTED));
    testrun(run_deferred_actions(loop, io));
    testrun(0 == r.connected);
    testrun(has_connection(io, socket));

    conn->config.callbacks.connected = record_connected;
    testrun(defer(io, conn, OV_IO_DEFERRED_CONNECTED));
    testrun(run_deferred_actions(loop, io));
    testrun(1 == r.connected);
    testrun(socket == r.socket);

    // no timer for the deferred actions: not deferred
    uint32_t (*timer_set)(ov_event_loop *, uint64_t, void *,
                          bool (*)(uint32_t, void *)) = loop->timer.set;

    testrun(OV_TIMER_INVALID == io->timer.deferred);
    loop->timer.set = timer_set_none;
    testrun(!defer(io, conn, OV_IO_DEFERRED_CLOSE));
    testrun(OV_TIMER_INVALID == io->timer.deferred);

    /* ... and not kept either: an action which was reported as not
     * deferred was done with the next timer all the same (the read of a
     * connection which was read at once instead, a close of one which
     * was closed otherwise) */
    testrun(0 == ov_list_count(io->deferred));

    testrun(4 == send(peer, "data", 4, 0));
    testrun(!defer_input(io, conn, OV_EVENT_IO_IN));
    testrun(!conn->io_data.in_deferred);
    testrun(0 == ov_list_count(io->deferred));
    loop->timer.set = timer_set;

    testrun(has_connection(io, socket));
    testrun(0 == r.closed);

    testrun(defer(io, conn, OV_IO_DEFERRED_CONNECTED));
    testrun(1 == ov_list_count(io->deferred));
    testrun(run_deferred_actions(loop, io));
    testrun(has_connection(io, socket));
    testrun(0 == r.closed);
    testrun(0 == r.io_calls);
    testrun(2 == r.connected);

    // (taken here: a close with unread input is a reset for the peer)
    char input[4] = {0};
    testrun(4 == recv(socket, input, sizeof(input), 0));

    // with a timer again it is done
    testrun(defer(io, conn, OV_IO_DEFERRED_CLOSE));
    testrun(OV_TIMER_INVALID != io->timer.deferred);
    testrun(run_deferred_actions(loop, io));
    testrun(!has_connection(io, socket));
    testrun(1 == r.closed);
    testrun(peer_closed(peer));
    close(peer);

    /* (2) output to flush, but no events of the loop for it: closed
     * without the flush */

    r = (record){0};
    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(queue_bytes(conn, "not sent"));

    bool (*callback_set)(ov_event_loop *, int, uint8_t, void *,
                         bool (*)(int, uint8_t, void *)) = loop->callback.set;

    loop->callback.set = callback_set_none;
    testrun(!set_events(io, conn, true));
    close_after_flush(io, conn);
    loop->callback.set = callback_set;

    testrun(conn->closing);
    testrun(!conn->close_after_flush);
    testrun(!conn->io_data.registered);
    testrun(has_connection(io, socket));
    testrun(run_deferred_actions(loop, io));
    testrun(!has_connection(io, socket));
    testrun(1 == r.closed);
    testrun(peer_closed(peer));
    close(peer);

    /* (3) a connection which has no io (any more) is freed without it:
     * the close callback is called and the socket closed, but nothing is
     * counted down or queued for a reconnect */

    r = (record){0};
    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(ip_bucket_inc(io, "192.0.2.1"));
    snprintf(conn->ip_bucket, sizeof(conn->ip_bucket), "192.0.2.1");
    conn->counted_ip = true;
    io->accepted_connections = 1;
    conn->type = OV_IO_WEBSOCKET_CONNECTION;
    conn->config.auto_reconnect = true;
    conn->timer_id = 77;

    testrun(conn ==
            ov_dict_remove(io->connections, (void *)(intptr_t)socket));
    conn->io = NULL;

    testrun(NULL == connection_free(conn));
    testrun(1 == r.closed);
    testrun(socket == r.closed_socket);
    testrun(peer_closed(peer));
    testrun(1 == io->accepted_connections);
    testrun(1 == ip_bucket_count(io, "192.0.2.1"));
    testrun(ov_list_is_empty(io->reconnects.list));
    close(peer);

    ip_bucket_dec(io, "192.0.2.1");
    testrun(0 == ip_bucket_count(io, "192.0.2.1"));
    io->accepted_connections = 0;

    testrun(NULL == connection_free(NULL));

    /* (4) a counted connection of an io which counts none: the count
     * stays 0. Not a client: no reconnect in spite of auto_reconnect. */

    r = (record){0};
    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(fake_accepted(conn, "192.0.2.2", true, 0));
    snprintf(conn->net_bucket, sizeof(conn->net_bucket), "net:192.0.2.2");
    testrun(ip_bucket_inc(io, conn->net_bucket));
    io->accepted_connections = 0;
    conn->config.auto_reconnect = true;

    testrun(ov_io_close(io, socket));
    testrun(0 == io->accepted_connections);
    testrun(0 == ip_bucket_count(io, "192.0.2.2"));
    testrun(0 == ip_bucket_count(io, "net:192.0.2.2"));
    testrun(1 == r.closed);
    testrun(ov_list_is_empty(io->reconnects.list));
    testrun(peer_closed(peer));
    close(peer);

    /* (5) a connection without socket: the callbacks are called, no
     * socket is closed */

    r = (record){0};
    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(conn ==
            ov_dict_remove(io->connections, (void *)(intptr_t)socket));
    conn->socket = -1;
    testrun(NULL == connection_free(conn));
    testrun(1 == r.closed);
    testrun(-1 == r.closed_socket);
    testrun(!peer_closed(peer));
    close(socket);
    testrun(peer_closed(peer));
    close(peer);

    /* (6) the close of a websocket is told to the callback of its domain
     * and uri, if there is one */

    r = (record){0};
    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;
    snprintf(conn->domain, sizeof(conn->domain), "fake.test");
    snprintf(conn->uri, sizeof(conn->uri), "/events");

    ov_domain *fake = calloc(1, sizeof(ov_domain));
    testrun(fake);
    memcpy(fake->config.name.start, "fake.test", 9);
    fake->config.name.length = 9;

    websocket_close_calls = 0;

    // no websocket
    testrun(0 == io->domain.size);
    websocket_closed(io, conn);
    websocket_closed(NULL, conn);

    // no domain of that name
    conn->type = OV_IO_WEBSOCKET_CONNECTION;
    websocket_closed(NULL, conn);
    websocket_closed(io, conn);
    testrun(0 == websocket_close_calls);

    // a domain without callbacks
    io->domain.array = fake;
    io->domain.size = 1;
    testrun(fake == ov_io_get_domain(io, "fake.test"));
    websocket_closed(io, conn);
    testrun(0 == websocket_close_calls);

    // a callback of another uri, then one of the uri of the connection
    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = ov_data_pointer_free;
    fake->event_handler.uri = ov_dict_create(d_config);
    testrun(fake->event_handler.uri);

    Callback *cb = calloc(1, sizeof(Callback));
    testrun(cb);
    cb->close = websocket_close_counter;
    testrun(ov_dict_set(fake->event_handler.uri, ov_string_dup("/other"), cb,
                        NULL));
    websocket_closed(io, conn);
    testrun(0 == websocket_close_calls);

    cb = calloc(1, sizeof(Callback));
    testrun(cb);
    testrun(ov_dict_set(fake->event_handler.uri, ov_string_dup("/events"), cb,
                        NULL));
    websocket_closed(io, conn);
    testrun(0 == websocket_close_calls);

    cb->close = websocket_close_counter;
    websocket_closed(io, conn);
    testrun(1 == websocket_close_calls);

    // called once with the close of the connection
    testrun(ov_io_close(io, socket));
    testrun(2 == websocket_close_calls);
    testrun(1 == r.closed);
    testrun(peer_closed(peer));
    close(peer);

    fake->event_handler.uri = ov_dict_free(fake->event_handler.uri);
    io->domain.array = NULL;
    io->domain.size = 0;
    free(fake);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_timeout_listener_and_bucket_arguments(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    record r = {0};
    int peer = -1;

    Connection *conn = pair_connection(io, &r, &peer);
    testrun(conn);
    int socket = conn->socket;
    void *key = (void *)(intptr_t)socket;

    /* (1) what is to be dropped is noted with socket and id */

    struct container1 container = {
        .list = ov_list_create((ov_list_config){0}),
        .targets = ov_list_create(
            (ov_list_config){.item.free = ov_data_pointer_free})};
    testrun(container.list);
    testrun(container.targets);

    container_push_drop(NULL, key, conn);
    testrun(0 == ov_list_count(container.list));
    testrun(0 == ov_list_count(container.targets));

    // without connection the key only
    container_push_drop(&container, key, NULL);
    testrun(1 == ov_list_count(container.list));
    testrun(0 == ov_list_count(container.targets));

    container_push_drop(&container, key, conn);
    testrun(2 == ov_list_count(container.list));
    testrun(1 == ov_list_count(container.targets));

    DropTarget *target = ov_list_get(container.targets, 1);
    testrun(target);
    testrun(socket == target->socket);
    testrun(conn->id == target->id);

    // nothing to note it in
    struct container1 none = {0};
    container_push_drop(&none, key, conn);
    testrun(NULL == none.list);
    testrun(NULL == none.targets);

    /* (2) drop_connection drops the connection of socket and id only */

    testrun(!drop_connection(target, NULL));
    testrun(!drop_connection(target, &r));
    testrun(!drop_connection(NULL, io));
    testrun(has_connection(io, socket));

    DropTarget other = {.socket = socket, .id = conn->id + 1};
    testrun(drop_connection(&other, io));
    testrun(has_connection(io, socket));
    testrun(0 == r.closed);

    /* (3) the time to flush counts for a connection which is closed
     * after its flush only, and from the start of the flush on */

    conn->established = true;
    conn->closing = true;
    conn->close_after_flush = false;
    conn->last_update_usec = 1000;
    conn->created_usec = 1000;

    // (one which is closed without a flush is closed whatever the time
    // is, see check_close_without_deferred_action)
    testrun(timed_out(conn, 1000 + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC));
    testrun(timed_out(conn, 0));

    conn->close_after_flush = true;
    testrun(timed_out(conn, 1000 + OV_IO_CLOSE_FLUSH_TIMEOUT_USEC));
    testrun(!timed_out(conn, 999));
    testrun(!timed_out(conn, 0));

    conn->closing = false;
    conn->close_after_flush = false;

    // no connection, no check
    container.now = UINT64_MAX;
    testrun(check_connection_timeout(NULL, NULL, &container));
    testrun(2 == ov_list_count(container.list));

    /* (4) connections of a listener */

    container.listener = 4711;
    conn->listener = 4711;
    testrun(search_listener(NULL, NULL, &container));
    testrun(2 == ov_list_count(container.list));
    testrun(search_listener(key, conn, &container));
    testrun(3 == ov_list_count(container.list));
    testrun(2 == ov_list_count(container.targets));
    conn->listener = 4712;
    testrun(search_listener(key, conn, &container));
    testrun(3 == ov_list_count(container.list));

    testrun(drop_connection(target, io));
    testrun(!has_connection(io, socket));
    testrun(1 == r.closed);
    testrun(peer_closed(peer));
    close(peer);

    // dropped once
    testrun(drop_connection(target, io));
    testrun(1 == r.closed);

    container.list = ov_list_free(container.list);
    container.targets = ov_list_free(container.targets);

    // a listener which is none: nothing is closed
    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(!close_listener(NULL, socket));
    testrun(!close_listener(io, -1));
    testrun(close_listener(io, 54321));
    testrun(has_connection(io, socket));
    testrun(1 == r.closed);

    /* (5) the counters of the peers */

    testrun(0 == ip_bucket_count(NULL, "192.0.2.1"));
    testrun(0 == ip_bucket_count(io, NULL));
    testrun(0 == ip_bucket_count(io, ""));
    testrun(!ip_bucket_inc(NULL, "192.0.2.1"));
    testrun(!ip_bucket_inc(io, NULL));
    testrun(!ip_bucket_inc(io, ""));
    testrun(0 == ov_dict_count(io->ip_counts));

    testrun(ip_bucket_inc(io, "192.0.2.1"));
    testrun(1 == ip_bucket_count(io, "192.0.2.1"));

    ip_bucket_dec(NULL, "192.0.2.1");
    ip_bucket_dec(io, NULL);
    ip_bucket_dec(io, "");
    ip_bucket_dec(io, "192.0.2.99");
    testrun(1 == ip_bucket_count(io, "192.0.2.1"));

    // an io without counters
    ov_dict *counts = io->ip_counts;
    io->ip_counts = NULL;
    testrun(0 == ip_bucket_count(io, "192.0.2.1"));
    testrun(!ip_bucket_inc(io, "192.0.2.1"));
    ip_bucket_dec(io, "192.0.2.1");
    io->ip_counts = counts;
    testrun(1 == ip_bucket_count(io, "192.0.2.1"));

    ip_bucket_dec(io, "192.0.2.1");
    testrun(0 == ov_dict_count(io->ip_counts));

    // buckets need a peer and space for an address
    struct sockaddr_storage sa = {.ss_family = AF_INET};
    char out[64] = {0};
    testrun(!peer_ip_bucket(NULL, out, sizeof(out)));
    testrun(!peer_ip_bucket(&sa, NULL, sizeof(out)));
    testrun(!peer_ip_bucket(&sa, out, 8));
    testrun(!peer_net_bucket(NULL, out, sizeof(out)));
    testrun(!peer_net_bucket(&sa, NULL, sizeof(out)));
    testrun(!peer_net_bucket(&sa, out, 8));
    testrun(peer_ip_bucket(&sa, out, sizeof(out)));
    testrun(0 == strcmp("0.0.0.0", out));

    /* (6) who is given up for a new peer: NULL is no connection
     * (as a key it is fd 0) */

    testrun(fake_accepted(conn, "192.0.2.3", false, 5));
    struct evict_search search = {.io = io,
                                  .min_count = 0,
                                  .last_update_usec = UINT64_MAX,
                                  .socket = -1};
    testrun(find_evictable(NULL, NULL, &search));
    testrun(-1 == search.socket);
    testrun(find_evictable((void *)(intptr_t)socket, conn, &search));
    testrun(socket == search.socket);
    testrun(conn->id == search.id);

    /* (7) a connected socket of a thread for an io which is freed is
     * closed with its message, and so is a reconnect without list */

    int peer2 = -1;
    record r2 = {0};
    ThreadMsg *msg = connected_message(io, &r2, &peer2);
    testrun(msg);
    testrun(1 == atomic_load(&io->reconnects.in_flight));

    atomic_store(&io->freeing, true);
    testrun(handle_in_loop(io->tloop, (ov_thread_message *)msg));
    atomic_store(&io->freeing, false);

    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(1 == ov_dict_count(io->connections));
    testrun(0 == r2.connected);
    testrun(peer_closed(peer2));
    close(peer2);

    msg = thread_message_create(io, OV_IO_THREAD_MSG_RECONNECT);
    testrun(msg);
    testrun(NULL == msg->list);
    testrun(handle_in_thread(io->tloop, (ov_thread_message *)msg));
    testrun(0 == atomic_load(&io->reconnects.in_flight));
    testrun(ov_list_is_empty(io->reconnects.list));

    /* (8) a client without connected callback is a connection at once */

    int sp[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, sp));

    ov_io_socket_config config = {
        .socket = {.type = TCP, .host = "127.0.0.1", .port = 1001},
        .callbacks = record_callbacks(&r2)};
    config.callbacks.connected = NULL;

    testrun(sp[0] == register_client_connection(io, sp[0], config, true));
    testrun(has_connection(io, sp[0]));
    testrun(NULL == io->deferred);
    testrun(OV_TIMER_INVALID == io->timer.deferred);
    testrun(0 == r2.connected);

    Connection *client = ov_dict_get(io->connections, (void *)(intptr_t)sp[0]);
    testrun(client);
    testrun(OV_IO_CLIENT_CONNECTION == client->type);
    testrun(client->established);

    /* (9) an empty buffer in the queue is skipped by the flush */

    ov_buffer *empty = ov_buffer_create(8);
    testrun(empty);
    empty->length = 0;
    testrun(ov_list_queue_push(client->io_data.out.queue, empty));
    testrun(queue_bytes(client, "data"));
    testrun(out_pending(client));
    testrun(stream_flush(io, client));
    testrun(!out_pending(client));
    testrun(0 == client->io_data.out.bytes);

    uint8_t in[16] = {0};
    testrun(4 == drain(sp[1], in, sizeof(in)));
    testrun(0 == memcmp("data", in, 4));

    testrun(NULL == ov_io_free(io));
    testrun(peer_closed(sp[1]));
    testrun(peer_closed(peer));
    close(sp[1]);
    close(peer);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A connected pair of TCP sockets (nonblocking), a socketpair is never
 * reset by its peer */
static bool tcp_pair(int *one, int *two) {

    ov_socket_configuration config = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int server = ov_socket_create(config, false, NULL);
    if (-1 == server)
        return false;

    int client = ov_socket_create(config, true, NULL);
    int accepted = -1;

    if ((-1 != client) && wait_readable(server))
        accepted = accept(server, NULL, NULL);

    close(server);

    if ((-1 == client) || (-1 == accepted) ||
        !ov_socket_ensure_nonblocking(client) ||
        !ov_socket_ensure_nonblocking(accepted)) {

        if (-1 != client)
            close(client);
        if (-1 != accepted)
            close(accepted);
        return false;
    }

    *one = accepted;
    *two = client;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Close with a reset in place of a FIN */
static bool reset_peer(int peer) {

    struct linger hard = {.l_onoff = 1, .l_linger = 0};

    if (0 != setsockopt(peer, SOL_SOCKET, SO_LINGER, &hard, sizeof(hard)))
        return false;

    return 0 == close(peer);
}

/*----------------------------------------------------------------------------*/

int check_reset_connections_and_unbounded_connect(void) {

    signal(SIGPIPE, SIG_IGN);

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    record r = {0};
    int fd = -1;
    int peer = -1;

    /* (1) a connection which is reset by its peer is closed with its
     * input event, nothing is delivered */

    testrun(tcp_pair(&fd, &peer));
    Connection *conn = connection_create(io, fd, io_stream);
    testrun(conn);
    conn->type = OV_IO_CONNECTION;
    conn->config.callbacks = record_callbacks(&r);

    // readable without input: nothing happens
    testrun(io_stream(fd, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, fd));
    testrun(0 == r.io_calls);

    testrun(reset_peer(peer));
    testrun(wait_readable(fd));
    testrun(io_stream(fd, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, fd));
    testrun(1 == r.closed);
    testrun(fd == r.closed_socket);
    testrun(0 == r.io_calls);

    /* (2) ... and so is one which is closed after its flush */

    r = (record){0};
    testrun(tcp_pair(&fd, &peer));
    conn = connection_create(io, fd, io_stream);
    testrun(conn);
    conn->type = OV_IO_CONNECTION;
    conn->config.callbacks = record_callbacks(&r);

    int small = 4096;
    testrun(0 == setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &small, sizeof(small)));
    testrun(0 ==
            setsockopt(peer, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small)));

    testrun(queue_block(conn, 32 * 1024 * 1024));
    close_after_flush(io, conn);
    testrun(conn->closing);
    testrun(conn->close_after_flush);

    // no input of the peer: the flush goes on
    testrun(io_stream(fd, OV_EVENT_IO_IN, io));
    testrun(has_connection(io, fd));
    testrun(out_pending(conn));
    testrun(0 == r.closed);

    testrun(reset_peer(peer));
    testrun(wait_readable(fd));
    testrun(io_stream(fd, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, fd));
    testrun(1 == r.closed);
    testrun(0 == r.io_calls);

    /* (3) to be closed after a flush, but nothing left to flush: closed
     * with the next event */

    r = (record){0};
    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    fd = conn->socket;
    conn->closing = true;
    conn->close_after_flush = true;
    testrun(!out_pending(conn));
    testrun(io_stream(fd, OV_EVENT_IO_OUT, io));
    testrun(!has_connection(io, fd));
    testrun(1 == r.closed);
    testrun(peer_closed(peer));
    close(peer);

    /* (4) a reconnect which was in flight is queued again unless it was
     * cancelled */

    Flight flight = {.io = io, .userdata = &r};
    Flight cancelled = {.io = io, .userdata = &r};
    atomic_store(&cancelled.cancelled, true);

    ov_io_socket_config config = {
        .socket = {.type = TCP, .host = "127.0.0.1", .port = 1001},
        .callbacks = record_callbacks(&r),
        .auto_reconnect = true};

    testrun(queue_reconnect_again(io, &config, &cancelled));
    testrun(ov_list_is_empty(io->reconnects.list));
    testrun(queue_reconnect_again(io, &config, &flight));
    testrun(1 == ov_list_count(io->reconnects.list));
    testrun(queue_reconnect_again(io, &config, NULL));
    testrun(2 == ov_list_count(io->reconnects.list));

    testrun(!queue_reconnect_again(NULL, &config, NULL));
    testrun(!queue_reconnect_again(io, NULL, NULL));
    testrun(2 == ov_list_count(io->reconnects.list));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    /* (5) a connect as the threads do it */

    ov_socket_configuration socket_config = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    int server = ov_socket_create(socket_config, false, NULL);
    testrun(-1 != server);

    int client = connect_steps(socket_config, 1000 * 1000);
    testrun(-1 != client);
    testrun(O_NONBLOCK & fcntl(client, F_GETFL));

    testrun(wait_readable(server));
    int accepted = accept(server, NULL, NULL);
    testrun(-1 != accepted);

    testrun(4 == send(client, "ping", 4, 0));
    testrun(wait_readable(accepted));
    char in[16] = {0};
    testrun(4 == recv(accepted, in, sizeof(in), 0));
    testrun(0 == memcmp("ping", in, 4));

    close(accepted);
    close(client);
    close(server);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Answers input with output, the connection stays open (keep-alive) */
static bool respond_only(void *userdata, int socket, const char *domain,
                         const ov_memory_pointer buffer) {

    UNUSED(domain);
    UNUSED(buffer);

    responder *r = (responder *)userdata;
    r->calls++;

    Connection *conn = ov_dict_get(r->io->connections, (void *)(intptr_t)socket);

    if (conn)
        queue_pattern(conn, r->size);

    return true;
}

/*----------------------------------------------------------------------------*/

int check_half_close_with_output_pending(void) {

    /* A peer which is done sending (shutdown of its write side) while
     * output for it waits, on a connection which is NOT about to be
     * closed (a keep-alive response, a file): the end of its input closed
     * the connection at once and the rest of the output was lost. */

    signal(SIGPIPE, SIG_IGN);

    const size_t size = 2 * 1024 * 1024;

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    uint8_t *buffer = calloc(1, size);
    testrun(buffer);

    record r = {0};
    int peer = -1;

    // the end of the input as input, and as input with a close (kqueue)
    uint8_t events[] = {OV_EVENT_IO_IN, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE};

    for (size_t n = 0; n < sizeof(events); n++) {

        Connection *conn = pair_connection(io, &r, &peer);
        testrun(conn);

        int socket = conn->socket;
        testrun(small_send_buffer(socket));
        testrun(queue_pattern(conn, size));
        testrun(set_events(io, conn, true));
        testrun(!conn->closing);

        testrun(0 == shutdown(peer, SHUT_WR));
        testrun(wait_readable(socket));

        testrun(io_stream(socket, events[n], io));

        // open still, to be closed once the output is sent
        testrun(has_connection(io, socket));
        testrun((int)n == r.closed);
        testrun(conn->closing);
        testrun(conn->close_after_flush);
        testrun(conn->io_data.in_eof);
        testrun(conn->io_data.in_disabled);
        testrun(conn->io_data.out_enabled);
        testrun(out_pending(conn));

        size_t received = 0;
        memset(buffer, 0, size);

        for (size_t i = 0; (i < 100000) && has_connection(io, socket); i++) {

            ssize_t bytes = drain(peer, buffer + received, size - received);
            testrun(bytes >= 0);
            received += (size_t)bytes;

            testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
        }

        testrun(!has_connection(io, socket));
        testrun((int)n + 1 == r.closed);
        received += (size_t)drain(peer, buffer + received, size - received);
        testrun(size == received);
        testrun(is_pattern(buffer, size));
        testrun(peer_closed(peer));

        close(peer);
    }

    // nothing to send: closed at once, as before

    Connection *conn = pair_connection(io, &r, &peer);
    testrun(conn);
    int socket = conn->socket;

    testrun(0 == shutdown(peer, SHUT_WR));
    testrun(wait_readable(socket));
    testrun(io_stream(socket, OV_EVENT_IO_IN, io));
    testrun(!has_connection(io, socket));
    testrun(3 == r.closed);
    close(peer);

    // an error is no half close

    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(small_send_buffer(socket));
    testrun(queue_pattern(conn, size));

    testrun(0 == shutdown(peer, SHUT_WR));
    testrun(wait_readable(socket));
    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_ERR, io));
    testrun(!has_connection(io, socket));
    testrun(4 == r.closed);
    close(peer);

    /* A request and the end of the input with one event (a close for some
     * loops), answered without a close of the connection: the answer is
     * sent */

    responder resp = {.io = io, .size = size};

    conn = pair_connection(io, NULL, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(small_send_buffer(socket));
    conn->config.callbacks =
        (ov_io_callback){.userdata = &resp, .io = respond_only};

    testrun(7 == send(peer, "request", 7, 0));
    testrun(0 == shutdown(peer, SHUT_WR));
    testrun(wait_readable(socket));

    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(1 == resp.calls);
    testrun(has_connection(io, socket));
    testrun(conn->close_after_flush);
    testrun(conn->io_data.in_eof);
    testrun(out_pending(conn));

    size_t received = 0;
    memset(buffer, 0, size);

    for (size_t i = 0; (i < 100000) && has_connection(io, socket); i++) {

        ssize_t bytes = drain(peer, buffer + received, size - received);
        testrun(bytes >= 0);
        received += (size_t)bytes;

        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    }

    testrun(!has_connection(io, socket));
    received += (size_t)drain(peer, buffer + received, size - received);
    testrun(size == received);
    testrun(is_pattern(buffer, size));
    testrun(1 == resp.calls);
    close(peer);

    // ... but not for a peer which is gone

    conn = pair_connection(io, NULL, &peer);
    testrun(conn);
    socket = conn->socket;
    conn->config.callbacks =
        (ov_io_callback){.userdata = &resp, .io = respond_only};

    testrun(7 == send(peer, "request", 7, 0));
    close(peer);

    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(2 == resp.calls);
    testrun(!has_connection(io, socket));

    free(buffer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_close_after_flush_total_limit(void) {

    /* Each byte the socket took gave the flush before a close another
     * OV_IO_CLOSE_FLUSH_TIMEOUT_USEC: a peer which takes one byte from time
     * to time kept the connection (and its output) for as long as it
     * liked. The whole flush has a limit too, which grows with the amount
     * to send. */

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    record r = {0};
    int peer = -1;

    Connection *conn = pair_connection(io, &r, &peer);
    testrun(conn);
    conn->established = true;

    testrun(0 == conn->flush_deadline_usec);
    testrun(queue_block(conn, 10));

    uint64_t before = ov_time_get_current_time_usecs();
    close_after_flush(io, conn);
    uint64_t after = ov_time_get_current_time_usecs();

    testrun(conn->close_after_flush);
    testrun(conn->flush_deadline_usec >= before + OV_IO_CLOSE_FLUSH_TOTAL_USEC);
    testrun(conn->flush_deadline_usec <= after + OV_IO_CLOSE_FLUSH_TOTAL_USEC);

    // the peer takes a byte just before each check: no end without a limit
    const uint64_t deadline = conn->flush_deadline_usec;

    conn->last_update_usec = deadline - 2;
    testrun(!timed_out(conn, deadline - 1));

    conn->last_update_usec = deadline - 1;
    testrun(timed_out(conn, deadline));

    conn->last_update_usec = deadline + 10;
    testrun(timed_out(conn, deadline + 11));

    // not for a connection which is not flushed
    conn->closing = false;
    conn->close_after_flush = false;
    testrun(!timed_out(conn, deadline + 11));

    close(peer);

    // more to send, more time: a second for each OV_IO_CLOSE_FLUSH_MIN_RATE

    conn = pair_connection(io, &r, &peer);
    testrun(conn);

    testrun(queue_block(conn, 3 * OV_IO_CLOSE_FLUSH_MIN_RATE));
    conn->io_data.file_stream.active = true;
    conn->io_data.file_stream.fd = -1;
    conn->io_data.file_stream.remaining = 7 * OV_IO_CLOSE_FLUSH_MIN_RATE;

    before = ov_time_get_current_time_usecs();
    close_after_flush(io, conn);
    after = ov_time_get_current_time_usecs();

    const uint64_t more = OV_IO_CLOSE_FLUSH_TOTAL_USEC + 10 * 1000 * 1000;
    testrun(conn->flush_deadline_usec >= before + more);
    testrun(conn->flush_deadline_usec <= after + more);

    conn->io_data.file_stream.active = false;
    conn->io_data.file_stream.remaining = 0;
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Collects the input of a connection */
typedef struct collector {

    ov_io *io;

    uint8_t *data;
    size_t size;
    size_t bytes;

    int calls;
    int closed;

    // what the callback is to do
    bool close_in_io;
    size_t respond;

} collector;

/*----------------------------------------------------------------------------*/

static bool collect_io(void *userdata, int socket, const char *domain,
                       const ov_memory_pointer buffer) {

    UNUSED(domain);

    collector *c = (collector *)userdata;
    c->calls++;

    // (no subtraction: bytes never exceeds size)
    if ((c->bytes <= c->size) && (buffer.length <= c->size - c->bytes))
        memcpy(c->data + c->bytes, buffer.start, buffer.length);

    c->bytes += buffer.length;

    if (c->respond > 0) {

        Connection *conn =
            ov_dict_get(c->io->connections, (void *)(intptr_t)socket);

        if (conn)
            queue_pattern(conn, c->respond);

        c->respond = 0;
    }

    if (c->close_in_io)
        ov_io_close(c->io, socket);

    return true;
}

/*----------------------------------------------------------------------------*/

static void collect_close(void *userdata, int socket) {

    UNUSED(socket);

    collector *c = (collector *)userdata;
    c->closed++;
}

/*----------------------------------------------------------------------------*/

/* Best effort: the tests which use it hold for any size of the buffers */
static void large_buffers(int socket) {

    int size = 1024 * 1024;
    setsockopt(socket, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
    setsockopt(socket, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
}

/*----------------------------------------------------------------------------*/

/* Sends as much of size bytes of the pattern as the socket takes at once.
 * @returns the number of bytes taken */
static size_t send_pattern(int socket, size_t size) {

    uint8_t chunk[4096];
    size_t sent = 0;

    while (sent < size) {

        size_t len = size - sent;
        if (len > sizeof(chunk))
            len = sizeof(chunk);

        for (size_t i = 0; i < len; i++)
            chunk[i] = (uint8_t)((sent + i) % 251);

        ssize_t bytes = send(socket, chunk, len, 0);
        if (bytes <= 0)
            break;

        sent += (size_t)bytes;
    }

    return sent;
}

/*----------------------------------------------------------------------------*/

int check_input_with_close_is_delivered(void) {

    /* The end of a peer which sent more than one read takes
     * (OV_IO_STREAM_BUFFER), reported together with the input (kqueue,
     * poll of macOS): the first OV_IO_STREAM_BUFFER bytes were delivered,
     * the rest was lost with the close. */

    signal(SIGPIPE, SIG_IGN);

    const size_t size = 300 * 1024;

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    uint8_t *buffer = calloc(1, size);
    testrun(buffer);

    collector c = {.io = io, .data = buffer, .size = size};
    const ov_io_callback callbacks = {
        .userdata = &c, .io = collect_io, .close = collect_close};

    int peer = -1;

    /* (1) all of it, then the close. Sizes around what one read takes
     * too: the end of the input is found by the read which follows. */

    const size_t sizes[] = {size, OV_IO_STREAM_BUFFER - 1, OV_IO_STREAM_BUFFER,
                            OV_IO_STREAM_BUFFER + 1, 1};

    for (size_t n = 0; n < sizeof(sizes) / sizeof(sizes[0]); n++) {

        Connection *conn = pair_connection(io, NULL, &peer);
        testrun(conn);
        conn->config.callbacks = callbacks;
        int socket = conn->socket;

        large_buffers(socket);
        large_buffers(peer);

        c.bytes = 0;
        c.calls = 0;
        c.closed = 0;
        memset(buffer, 0, size);

        // (a socketpair: what is sent is there at once)
        size_t sent = send_pattern(peer, sizes[n]);
        testrun(sent > 0);
        close(peer);

        testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));

        testrun(!has_connection(io, socket));
        testrun(1 == c.closed);
        testrun(sent == c.bytes);
        testrun(is_pattern(buffer, sent));
    }

    /* (2) the peer is done sending, but reads: all of its input is
     * delivered, then the answer is sent to it */

    Connection *conn = pair_connection(io, NULL, &peer);
    testrun(conn);
    conn->config.callbacks = callbacks;
    int socket = conn->socket;

    large_buffers(socket);
    large_buffers(peer);

    c.bytes = 0;
    c.calls = 0;
    c.closed = 0;
    c.respond = 1000;
    memset(buffer, 0, size);

    size_t sent = send_pattern(peer, size);
    testrun(sent > 0);
    testrun(0 == shutdown(peer, SHUT_WR));

    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));

    testrun(sent == c.bytes);
    testrun(is_pattern(buffer, sent));

    for (size_t i = 0; (i < 1000) && has_connection(io, socket); i++)
        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));

    testrun(!has_connection(io, socket));
    testrun(1 == c.closed);
    testrun(sent == c.bytes);

    uint8_t answer[1001] = {0};
    testrun(1000 == drain(peer, answer, sizeof(answer)));
    testrun(is_pattern(answer, 1000));
    testrun(peer_closed(peer));
    close(peer);

    /* (3) a connection which is closed by its callback gets no more
     * input */

    conn = pair_connection(io, NULL, &peer);
    testrun(conn);
    conn->config.callbacks = callbacks;
    socket = conn->socket;

    large_buffers(socket);
    large_buffers(peer);

    c.bytes = 0;
    c.calls = 0;
    c.closed = 0;
    c.close_in_io = true;

    sent = send_pattern(peer, size);
    testrun(sent > 0);
    close(peer);

    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(1 == c.calls);
    testrun(1 == c.closed);
    testrun(!has_connection(io, socket));

    /* (4) ... and neither does one which is closed once its output is
     * sent: the rest of the input is taken, but not delivered */

    c.close_in_io = false;

    conn = pair_connection(io, NULL, &peer);
    testrun(conn);
    conn->config.callbacks = callbacks;
    socket = conn->socket;

    large_buffers(socket);
    large_buffers(peer);
    testrun(queue_pattern(conn, 1000));
    close_after_flush(io, conn);
    testrun(conn->close_after_flush);

    c.bytes = 0;
    c.calls = 0;
    c.closed = 0;

    sent = send_pattern(peer, size);
    testrun(sent > 0);
    testrun(0 == shutdown(peer, SHUT_WR));

    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));

    for (size_t i = 0; (i < 1000) && has_connection(io, socket); i++)
        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));

    testrun(!has_connection(io, socket));
    testrun(0 == c.calls);
    testrun(0 == c.bytes);
    testrun(1 == c.closed);
    testrun(1000 == drain(peer, answer, sizeof(answer)));
    testrun(is_pattern(answer, 1000));
    close(peer);

    free(buffer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_close_without_deferred_action(void) {

    /* A connection which is to be closed, but neither the loop takes its
     * events nor is there a timer for the deferred close (the loop is out
     * of timers): nothing was left to close it, with no event of its
     * socket it stayed for good. The check of the timeouts closes it. */

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    record r = {0};
    int peer = -1;

    uint32_t (*timer_set)(ov_event_loop *, uint64_t, void *,
                          bool (*)(uint32_t, void *)) = loop->timer.set;
    bool (*callback_set)(ov_event_loop *, int, uint8_t, void *,
                         bool (*)(int, uint8_t, void *)) = loop->callback.set;

    /* (0) close after the flush, no events: no flush, and no timer
     * (1) close after the flush with nothing to flush, no timer
     * (2) close after the flush at the end of the input, no events and no
     *     timer
     * (3) deferred close, no timer */

    for (int n = 0; n < 4; n++) {

        Connection *conn = pair_connection(io, &r, &peer);
        testrun(conn);
        int socket = conn->socket;

        // (established and not accepted: no other timeout holds for it)
        conn->established = true;

        if (1 != n)
            testrun(queue_bytes(conn, "not sent"));

        testrun(!timed_out(conn, ov_time_get_current_time_usecs()));

        loop->timer.set = timer_set_none;

        if ((0 == n) || (2 == n))
            loop->callback.set = callback_set_none;

        switch (n) {

        case 2:
            testrun(0 == shutdown(peer, SHUT_WR));
            testrun(wait_readable(socket));
            testrun(io_stream(socket, OV_EVENT_IO_IN, io));
            testrun(conn->io_data.in_eof);
            break;

        case 3:
            close_deferred(io, conn);
            break;

        default:
            close_after_flush(io, conn);
            break;
        }

        loop->timer.set = timer_set;
        loop->callback.set = callback_set;

        // closing, but nothing is there to close it
        testrun(has_connection(io, socket));
        testrun(conn->closing);
        testrun(!conn->close_after_flush);
        testrun(OV_TIMER_INVALID == io->timer.deferred);
        testrun(n == r.closed);

        testrun(timed_out(conn, ov_time_get_current_time_usecs()));

        testrun(run_timeout_check(io->timer.timeouts, io));
        testrun(!has_connection(io, socket));
        testrun(n + 1 == r.closed);
        testrun(peer_closed(peer));
        close(peer);
    }

    // a connection which is flushed before its close is not closed by this

    Connection *conn = pair_connection(io, &r, &peer);
    testrun(conn);
    int socket = conn->socket;
    conn->established = true;
    testrun(queue_bytes(conn, "to be sent"));
    close_after_flush(io, conn);
    testrun(conn->closing);
    testrun(conn->close_after_flush);
    testrun(!timed_out(conn, ov_time_get_current_time_usecs()));

    testrun(run_timeout_check(io->timer.timeouts, io));
    testrun(has_connection(io, socket));
    testrun(4 == r.closed);

    /* What was left of the deferred actions above is of connections
     * which are gone: done with the next one, without any harm */

    testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    testrun(!has_connection(io, socket));
    testrun(5 == r.closed);
    close(peer);

    conn = pair_connection(io, &r, &peer);
    testrun(conn);
    socket = conn->socket;
    close_deferred(io, conn);
    testrun(run_deferred_actions(loop, io));
    testrun(!has_connection(io, socket));
    testrun(6 == r.closed);
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_close_without_input_event_is_drained(void) {

    /* A loop MAY report the end of a peer by an event of its own without
     * IN, while input is unread still: kqueue reports the end of the write
     * side as OUT|CLOSE, the event of the read filter comes behind it (or
     * not at all once the connection is closed). Closed at once, what the
     * peer sent before its end was lost. */

    signal(SIGPIPE, SIG_IGN);

    const size_t size = 300 * 1024;

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);

    uint8_t *buffer = calloc(1, size);
    testrun(buffer);

    collector c = {.io = io, .data = buffer, .size = size};
    const ov_io_callback callbacks = {
        .userdata = &c, .io = collect_io, .close = collect_close};

    const uint8_t events[] = {OV_EVENT_IO_OUT | OV_EVENT_IO_CLOSE,
                              OV_EVENT_IO_CLOSE,
                              OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR,
                              OV_EVENT_IO_ERR};

    /* (1) the event as the handler gets it */

    for (size_t n = 0; n < sizeof(events) / sizeof(events[0]); n++) {

        int peer = -1;
        Connection *conn = pair_connection(io, NULL, &peer);
        testrun(conn);
        conn->config.callbacks = callbacks;
        int socket = conn->socket;

        large_buffers(socket);
        large_buffers(peer);

        c.bytes = 0;
        c.calls = 0;
        c.closed = 0;
        memset(buffer, 0, size);

        size_t sent = send_pattern(peer, size);
        testrun(sent > 0);
        close(peer);

        testrun(io_stream(socket, events[n], io));

        testrun(!has_connection(io, socket));
        testrun(1 == c.closed);
        testrun(sent == c.bytes);
        testrun(is_pattern(buffer, sent));
    }

    /* (2) with the loop: output waits (the peer does not read), so the
     * connection is registered for IN, OUT and CLOSE when the peer sends
     * and closes */

    for (size_t n = 0; n < 20; n++) {

        int peer = -1;
        Connection *conn = pair_connection(io, NULL, &peer);
        testrun(conn);
        conn->config.callbacks = callbacks;
        int socket = conn->socket;

        testrun(small_send_buffer(socket));
        testrun(queue_pattern(conn, 1024 * 1024));
        testrun(set_events(io, conn, true));

        loop->run(loop, 1000);
        testrun(has_connection(io, socket));
        testrun(out_pending(conn));
        testrun(conn->io_data.out_enabled);

        c.bytes = 0;
        c.calls = 0;
        c.closed = 0;
        memset(buffer, 0, size);

        size_t sent = send_pattern(peer, size);
        testrun(sent > 0);
        close(peer);

        for (size_t i = 0; (i < 2000) && has_connection(io, socket); i++)
            loop->run(loop, 1000);

        testrun(!has_connection(io, socket));
        testrun(1 == c.closed);
        testrun(sent == c.bytes);
        testrun(is_pattern(buffer, sent));
    }

    free(buffer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Input of another connection: notes how far the first one was */
typedef struct other_input {

    const collector *first;

    int calls;
    int first_closed;

} other_input;

/*----------------------------------------------------------------------------*/

static bool other_io(void *userdata, int socket, const char *domain,
                     const ov_memory_pointer buffer) {

    UNUSED(socket);
    UNUSED(domain);
    UNUSED(buffer);

    other_input *o = (other_input *)userdata;

    if (0 == o->calls)
        o->first_closed = o->first->closed;

    o->calls++;
    return true;
}

/*----------------------------------------------------------------------------*/

int check_input_budget(void) {

    /* A peer which filled the socket and closed: one event read all of it
     * (see check_input_with_close_is_delivered), with a call of the
     * callback for each read, while the other connections of the loop
     * waited. At most input_budget calls for one event, the rest is read
     * by a deferred action: all of it is delivered, then the close. */

    signal(SIGPIPE, SIG_IGN);

    const size_t size = 300 * 1024;

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    testrun(OV_IO_INPUT_BUDGET == io->input_budget);

    io->input_budget = 1;

    uint8_t *buffer = calloc(1, size);
    testrun(buffer);

    collector c = {.io = io, .data = buffer, .size = size};
    const ov_io_callback callbacks = {
        .userdata = &c, .io = collect_io, .close = collect_close};

    /* (0) the event as the handler gets it
     * (1) with the loop, and a connection which sent a little at the same
     *     time: served before the first one is done */

    for (size_t n = 0; n < 2; n++) {

        int peer = -1;
        Connection *conn = pair_connection(io, NULL, &peer);
        testrun(conn);
        conn->config.callbacks = callbacks;
        int socket = conn->socket;

        large_buffers(socket);
        large_buffers(peer);

        int other_peer = -1;
        other_input o = {.first = &c};
        Connection *other = NULL;

        if (1 == n) {

            other = pair_connection(io, NULL, &other_peer);
            testrun(other);
            other->config.callbacks =
                (ov_io_callback){.userdata = &o, .io = other_io};

            testrun(set_events(io, conn, false));
            testrun(set_events(io, other, false));
        }

        c.bytes = 0;
        c.calls = 0;
        c.closed = 0;
        memset(buffer, 0, size);

        size_t sent = send_pattern(peer, size);
        testrun(sent > 0);
        close(peer);

        if (0 == n) {

            testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));

            // one read, the rest is deferred
            testrun(has_connection(io, socket));
            testrun(1 == c.calls);
            testrun(0 == c.closed);

        } else {

            testrun(1 == send(other_peer, "x", 1, 0));
        }

        for (size_t i = 0; (i < 2000) && has_connection(io, socket); i++)
            loop->run(loop, 1000);

        testrun(!has_connection(io, socket));
        testrun(1 == c.closed);
        testrun(sent == c.bytes);
        testrun(is_pattern(buffer, sent));

        if (1 == n) {

            for (size_t i = 0; (i < 100) && (0 == o.calls); i++)
                loop->run(loop, 1000);

            testrun(1 == o.calls);
            testrun(0 == o.first_closed);

            testrun(ov_io_close(io, other->socket));
            close(other_peer);
        }
    }

    free(buffer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A connection whose peer sent more than one read takes and closed (its
 * write side): the first read is delivered, the rest is deferred. */
static Connection *deferred_read_connection(ov_io *io, collector *c,
                                            int *peer) {

    Connection *conn = pair_connection(io, NULL, peer);

    if (!conn)
        return NULL;

    conn->config.callbacks = (ov_io_callback){
        .userdata = c, .io = collect_io, .close = collect_close};

    int size = 1024 * 1024;
    setsockopt(conn->socket, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
    setsockopt(*peer, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));

    if ((0 == send_pattern(*peer, 300 * 1024)) ||
        (0 != shutdown(*peer, SHUT_WR)))
        return NULL;

    c->calls = 0;
    c->bytes = 0;
    c->closed = 0;

    if (!io_stream(conn->socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io))
        return NULL;

    if ((1 != c->calls) || !conn->io_data.in_deferred ||
        (1 != ov_list_count(io->deferred)))
        return NULL;

    return conn;
}

/*----------------------------------------------------------------------------*/

int check_deferred_input_state(void) {

    /* The deferred read of the rest of the input replayed the events it
     * was queued with. A connection which was to be closed once its
     * output is sent in the meantime, and whose peer was found done
     * sending, took the replayed close as the end of the peer: closed
     * with the rest of the answer unsent. */

    signal(SIGPIPE, SIG_IGN);

    const size_t size = 4 * 1024 * 1024;

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    io->input_budget = 1;

    uint8_t *buffer = calloc(1, size);
    testrun(buffer);

    collector c = {.io = io, .data = buffer, .size = size};

    // (1) closed before the deferred read: nothing is read any more

    int peer = -1;
    Connection *conn = deferred_read_connection(io, &c, &peer);
    testrun(conn);
    int socket = conn->socket;

    testrun(ov_io_close(io, socket));
    testrun(1 == c.closed);
    testrun(run_deferred_actions(loop, io));
    testrun(1 == c.calls);
    testrun(1 == c.closed);
    close(peer);

    /* (2) ... and another connection which got the fd (and has input) is
     * not read by it */

    conn = deferred_read_connection(io, &c, &peer);
    testrun(conn);
    socket = conn->socket;
    testrun(ov_io_close(io, socket));
    close(peer);

    int sp[2] = {-1, -1};
    testrun(socketpair_at(socket, sp));
    testrun(ov_socket_ensure_nonblocking(sp[0]));
    record r = {0};
    conn = connection_create(io, sp[0], io_stream);
    testrun(conn);
    conn->config.callbacks = record_callbacks(&r);
    testrun(4 == send(sp[1], "data", 4, 0));

    testrun(run_deferred_actions(loop, io));
    testrun(0 == r.io_calls);
    testrun(1 == c.calls);
    testrun(ov_io_close(io, socket));
    close(sp[1]);

    /* (3) to be closed once its output is sent, and the end of the input
     * of the peer found by an event before the deferred read: the output
     * is sent all the same */

    conn = deferred_read_connection(io, &c, &peer);
    testrun(conn);
    socket = conn->socket;

    // more than the sockets take
    testrun(queue_block(conn, size));
    close_after_flush(io, conn);
    testrun(conn->closing && conn->close_after_flush);

    testrun(io_stream(socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE, io));
    testrun(has_connection(io, socket));
    testrun(conn->io_data.in_eof);
    testrun(out_pending(conn));

    testrun(run_deferred_actions(loop, io));
    testrun(has_connection(io, socket));
    testrun(0 == c.closed);

    size_t received = 0;

    for (size_t i = 0; (i < 100000) && has_connection(io, socket); i++) {

        ssize_t bytes = drain(peer, buffer, size);
        testrun(bytes >= 0);
        received += (size_t)bytes;

        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    }

    testrun(!has_connection(io, socket));
    received += (size_t)drain(peer, buffer, size);
    testrun(size == received);
    testrun(1 == c.closed);
    close(peer);

    free(buffer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_track_b_connection_hardening(void) {

    signal(SIGPIPE, SIG_IGN);

    record data = {0};
    ov_event_loop *loop = NULL;

    /* (1) Listener FD-reuse safety: closing a new listener reusing an old
     *     listener FD MUST NOT close connections accepted by the old listener */

    ov_io *io = io_open(&loop, (ov_io_config){0});
    testrun(io);
    data.io = io;

    int peer_old = -1;
    int peer_new = -1;
    Connection *old_accepted = pair_connection(io, &data, &peer_old);
    Connection *new_accepted = pair_connection(io, &data, &peer_new);
    testrun(old_accepted && new_accepted);

    int listener_sp[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, listener_sp));
    Connection *new_listener = connection_create(io, listener_sp[0], accept_stream);
    testrun(new_listener);
    new_listener->type = OV_IO_LISTENER;

    // Both connections reference the same listener FD, but different listener_id
    old_accepted->listener = listener_sp[0];
    old_accepted->listener_id = new_listener->id - 1;
    new_accepted->listener = listener_sp[0];
    new_accepted->listener_id = new_listener->id;

    int old_fd = old_accepted->socket;
    int new_fd = new_accepted->socket;

    testrun(close_listener(io, listener_sp[0]));
    testrun(!has_connection(io, listener_sp[0]));
    testrun(!has_connection(io, new_fd));
    testrun(has_connection(io, old_fd)); // old listener's connection preserved!
    testrun(peer_closed(peer_new));
    testrun(!peer_closed(peer_old));

    testrun(ov_io_close(io, old_fd));
    close(peer_old);
    close(peer_new);
    close(listener_sp[1]);

    /* (2) Linger byte cap: lingering connection closes immediately once
     *     OV_IO_CLOSE_LINGER_MAX_BYTES have been discarded */

    int lpeer = -1;
    Connection *lconn = pair_connection(io, &data, &lpeer);
    testrun(lconn);
    lconn->linger = true;
    testrun(linger_start(io, lconn));
    testrun(1 == io->lingering_connections);

    uint8_t junk[32768];
    memset(junk, 'A', sizeof(junk));
    bool still_lingering = true;
    for (size_t i = 0; i < 64 && still_lingering; i++) {
        (void)send(lpeer, junk, sizeof(junk), MSG_DONTWAIT);
        still_lingering = linger_event(lconn, OV_EVENT_IO_IN);
    }
    testrun(!still_lingering);
    testrun(lconn->linger_bytes >= OV_IO_CLOSE_LINGER_MAX_BYTES);
    testrun(ov_io_close(io, lconn->socket));
    testrun(0 == io->lingering_connections);
    close(lpeer);

    /* (3) Global send buffer budget (max_total_buffer_bytes) across connections */

    io->config.limits.max_send_queue_bytes = 1024;
    io->config.limits.max_total_buffer_bytes = 150;

    int bp1 = -1, bp2 = -1;
    Connection *bc1 = pair_connection(io, &data, &bp1);
    Connection *bc2 = pair_connection(io, &data, &bp2);
    testrun(bc1 && bc2);
    // Keep as unhandshaked TLS so sends stay queued in out.queue
    bc1->io_data.callback = io_stream_ssl;
    bc2->io_data.callback = io_stream_ssl;

    uint8_t payload[100];
    memset(payload, 'B', sizeof(payload));

    testrun(io_send(io, bc1, (ov_memory_pointer){payload, 100}));
    testrun(100 == io->total_out_bytes);
    testrun(io_send(io, bc2, (ov_memory_pointer){payload, 50}));
    testrun(150 == io->total_out_bytes);
    // Next byte exceeds global budget 150 even though bc2 is well under per-conn 1024
    testrun(!io_send(io, bc2, (ov_memory_pointer){payload, 1}));
    testrun(bc2->closing);

    testrun(ov_io_close(io, bc1->socket));
    testrun(ov_io_close(io, bc2->socket));
    testrun(0 == io->total_out_bytes);
    close(bp1);
    close(bp2);

    io->config.limits.max_total_buffer_bytes =
        OV_IO_DEFAULT_MAX_TOTAL_BUFFER_BYTES;

    /* (4) peer_verified exempt from auth_timeout_usec and eviction;
     *     LOCAL Unix domain sockets exempt from external eviction */

    int ep1 = -1, ep2 = -1;
    Connection *ec1 = pair_connection(io, &data, &ep1);
    Connection *ec2 = pair_connection(io, &data, &ep2);
    testrun(ec1 && ec2);
    testrun(fake_accepted(ec1, "198.51.100.5", true, 100));
    testrun(fake_accepted(ec2, "198.51.100.5", true, 101));
    ec1->tls.peer_verified = true;
    ec2->tls.peer_verified = true;

    io->config.limits.auth_timeout_usec = 1000;
    ec1->created_usec = 100;
    testrun(!timed_out(ec1, 5000)); // peer_verified exempt from auth_timeout_usec
    io->config.limits.auth_timeout_usec = 0;

    // Neither peer_verified connection may be evicted
    testrun(!evict_for_peer(io, "203.0.113.9", NULL));

    testrun(ov_io_close(io, ec1->socket));
    testrun(ov_io_close(io, ec2->socket));
    close(ep1);
    close(ep2);

    // LOCAL socket exempt from external eviction
    int lp1 = -1, lp2 = -1;
    Connection *lc1 = pair_connection(io, &data, &lp1);
    Connection *lc2 = pair_connection(io, &data, &lp2);
    testrun(lc1 && lc2);
    testrun(fake_accepted(lc1, "local", false, 100));
    testrun(fake_accepted(lc2, "local", false, 101));
    lc1->config.socket.type = LOCAL;
    lc2->config.socket.type = LOCAL;
    lc1->peer.ss_family = AF_UNIX;
    lc2->peer.ss_family = AF_UNIX;

    testrun(!evict_for_peer(io, "198.51.100.99", NULL));
    testrun(2 == io->accepted_connections);

    testrun(ov_io_close(io, lc1->socket));
    testrun(ov_io_close(io, lc2->socket));
    close(lp1);
    close(lp2);

    /* (5) Auto-reconnect exponential backoff */

    io->config.limits.reconnect_interval_usec = 100000;
    ov_io_socket_config rcfg = {
        .auto_reconnect = true,
        .socket = {.type = TCP, .host = "127.0.0.1", .port = 1},
        .callbacks = record_callbacks(&data)};
    testrun(queue_reconnect_backoff(io, &rcfg, 0, 2, 0));
    testrun(1 == ov_list_count(io->reconnects.list));
    Reconnect *ritem = ov_list_get(io->reconnects.list, 1);
    testrun(ritem && (2 == ritem->failures));
    testrun(ritem->next_try_usec > ov_time_get_current_time_usecs());
    // Respecting backoff returns NULL while next_try_usec is in the future
    testrun(NULL == thread_message_reconnect_due(io, true));
    testrun(1 == ov_list_count(io->reconnects.list));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_io_connection", test_connection_create, test_connection_free,
            test_defer, test_set_events, test_reconnect_bookkeeping,
            test_handle_in_thread, check_connect_due_lock, test_handle_in_loop, test_run_reconnect,
            test_check_connection_timeout, test_run_timeout_check,
            test_ip_buckets, test_evict_order, test_accept_stream,
            test_accept_ipv6, test_close_listener, test_io_stream,
            test_io_send, test_register_client_connection,
            test_connecting_step, test_connecting_lookup,
            test_connection_input_compact,
            check_close_after_flush_input,
            check_close_after_flush_half_close,
            check_close_after_flush_progress,
            check_half_close_with_output_pending,
            check_close_after_flush_total_limit,
            check_input_with_close_is_delivered,
            check_close_without_input_event_is_drained,
            check_input_budget,
            check_deferred_input_state,
            check_close_without_deferred_action,
            check_stream_and_bucket_details,
            check_deferred_and_free_details,
            check_timeout_listener_and_bucket_arguments,
            check_reset_connections_and_unbounded_connect,
            check_connect_timeout, check_dead_targets_delay_no_other,
            test_track_b_connection_hardening,
            check_open_remote_address_at_once);
