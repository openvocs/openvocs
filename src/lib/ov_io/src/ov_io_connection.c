/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)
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
*/
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "ov_io_internal.h"

/*----------------------------------------------------------------------------*/

static void set_socket_nosigpipe(int fd) {
#ifdef SO_NOSIGPIPE
    if (fd >= 0) {
        int on = 1;
        (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
    }
#else
    UNUSED(fd);
#endif
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void io_out_bytes_sync(ov_io *self, Connection *conn) {

    if (!self || !conn)
        return;

    size_t cur = conn->io_data.out.bytes;
    size_t prev = conn->io_data.out.accounted_bytes;

    if (cur > prev) {
        self->total_out_bytes += (cur - prev);
    } else if (prev > cur) {
        size_t delta = prev - cur;
        self->total_out_bytes =
            (self->total_out_bytes > delta) ? (self->total_out_bytes - delta) : 0;
    }

    conn->io_data.out.accounted_bytes = cur;
}

/*----------------------------------------------------------------------------*/

static bool recompute_out_bytes_cb(const void *key, void *val, void *data) {

    UNUSED(key); // the fd, 0 is one

    Connection *conn = (Connection *)val;
    size_t *sum = (size_t *)data;
    if (!conn || !sum)
        return true;

    conn->io_data.out.accounted_bytes = conn->io_data.out.bytes;
    *sum += conn->io_data.out.bytes;
    return true;
}

/*----------------------------------------------------------------------------*/

static void io_out_bytes_recompute(ov_io *self) {

    if (!self || !self->connections)
        return;

    size_t sum = 0;
    ov_dict_for_each(self->connections, &sum, recompute_out_bytes_cb);
    self->total_out_bytes = sum;
}

/*----------------------------------------------------------------------------*/

static bool reconnects_lock_acquire(ov_io *io) {

    if (!io)
        return false;

    for (size_t attempt = 0; attempt < 5; attempt++) {
        if (ov_thread_lock_lock(&io->reconnects.lock))
            return true;
        if (atomic_load(&io->freeing))
            return false;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL Connection *connection_get(ov_io *self, int socket, uint64_t id) {

    // freed by a callback: nothing is done with its connections any more
    if (!self || self->free_requested)
        return NULL;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);

    if (!conn || (conn->id != id))
        return NULL;

    return conn;
}

/*----------------------------------------------------------------------------*/

static bool run_deferred(uint32_t timer, void *data) {

    UNUSED(timer);

    ov_io *self = ov_io_cast(data);
    if (!self)
        return false;

    self->timer.deferred = OV_TIMER_INVALID;
    timers_retry(self);

    /* What the callbacks below defer is done with the next timer */

    ov_list *list = self->deferred;
    self->deferred = NULL;

    io_enter_scope(self);

    struct deferred *item = ov_list_queue_pop(list);

    while (item) {

        if (self->free_requested) {
            item = ov_data_pointer_free(item);
            break;
        }

        Connection *conn = connection_get(self, item->socket, item->id);

        if (conn) {

            switch (item->action) {

            case OV_IO_DEFERRED_CLOSE:

                ov_dict_del(self->connections, (void *)(intptr_t)item->socket);
                break;

            case OV_IO_DEFERRED_CONNECTED:

                if (!conn->closing && conn->config.callbacks.connected)
                    conn->config.callbacks.connected(
                        conn->config.callbacks.userdata, item->socket);
                break;

            case OV_IO_DEFERRED_READ:

                /* The handler as for the event it stopped at: it reads
                 * on, closes, or defers again (see OV_IO_INPUT_BUDGET) */
                conn->io_data.in_deferred = false;

                /* Not for one which is closing by now: its input is not
                 * wanted any more, and the events it was deferred with
                 * are stale. Replayed, a close of the peer which was
                 * found meanwhile (the peer is done sending, but reads)
                 * closed a flush with the rest of the output unsent. The
                 * flush goes on with the events of the loop, a close
                 * without a flush is deferred as well. */
                /* Nor for one which is paused: it reads on once its output
                 * is sent, and is told about a close again then. */
                if (!conn->closing && !conn->io_data.in_paused &&
                    conn->io_data.callback)
                    conn->io_data.callback(item->socket, item->events, self);
                break;
            }
        }

        item = ov_data_pointer_free(item);
        item = ov_list_queue_pop(list);
    }

    list = ov_list_free(list);
    io_leave_scope(self);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool defer_with_events(ov_io *self, Connection *conn,
                              DeferredAction action, uint8_t events) {

    struct deferred *item = NULL;

    if (!self || !conn || atomic_load(&self->freeing))
        goto error;

    if (!self->deferred)
        self->deferred =
            ov_list_create((ov_list_config){.item.free = ov_data_pointer_free});

    item = calloc(1, sizeof(struct deferred));
    if (!item || !self->deferred)
        goto error;

    item->socket = conn->socket;
    item->id = conn->id;
    item->action = action;
    item->events = events;

    /* The timer first: an action queued without one was reported as not
     * deferred, and done all the same with the timer of a later one (a
     * read of a connection which was read at once instead). A timer
     * without the action finds nothing to do. */
    if (OV_TIMER_INVALID == self->timer.deferred)
        self->timer.deferred =
            ov_event_loop_timer_set(self->config.loop, 1, self, run_deferred);

    if (OV_TIMER_INVALID == self->timer.deferred) {
        ov_log_error("failed to set the timer for deferred actions");
        goto error;
    }

    if (!ov_list_queue_push(self->deferred, item))
        goto error;

    return true;
error:
    ov_data_pointer_free(item);
    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool defer(ov_io *self, Connection *conn, DeferredAction action) {

    return defer_with_events(self, conn, action, 0);
}

/*----------------------------------------------------------------------------*/

/* The input callback of conn was called OV_IO_INPUT_BUDGET times for one
 * event: the rest of the input is read once the other connections had
 * their turn, by the handler of conn called with events again.
 *
 * @returns true if the handler is to return now; false if the rest could
 * not be deferred (no timer left): then it is read now, as nothing MAY
 * tell about it later (a loop MAY report a close once only). */
OV_IO_INTERNAL bool defer_input(ov_io *self, Connection *conn,
                                uint8_t events) {

    if (!self || !conn)
        return false;

    // one is enough: it reads all of it, or defers again
    if (conn->io_data.in_deferred)
        return true;

    events &= (OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR);
    events |= OV_EVENT_IO_IN;

    if (!defer_with_events(self, conn, OV_IO_DEFERRED_READ, events))
        return false;

    conn->io_data.in_deferred = true;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Close a connection from within a function which is called by the user of
 * the io (ov_io_send): the connection is closed, and its close callback
 * called, when the caller returned to the event loop. Closed at once, the
 * close callback ran within the send of the caller, which then went on with
 * what the callback had freed. */
OV_IO_INTERNAL void close_deferred(ov_io *self, Connection *conn) {

    if (!self || !conn || conn->closing)
        return;

    /* Without the deferred action the connection is closed by its next
     * event, see io_stream and tls_event */

    conn->closing = true;
    conn->close_after_flush = false;
    self->evict_gen++;
    defer(self, conn, OV_IO_DEFERRED_CLOSE);
    return;
}

/*----------------------------------------------------------------------------*/

/* Graceful close: stop accepting new input or outbound writes, flush any
 * already-queued outbound bytes (e.g. HTTP Connection: close response body or
 * WebSocket Close frame), and close as soon as the queue drains. */
OV_IO_INTERNAL void close_after_flush(ov_io *self, Connection *conn) {

    if (!self || !conn || conn->closing)
        return;

    conn->closing = true;
    conn->close_after_flush = true;
    self->evict_gen++;

    // the input is taken (and dropped) during the flush
    conn->io_data.in_paused = false;

    // from here on the time since the last output the socket took counts,
    // see check_connection_timeout
    conn->last_update_usec = ov_time_get_current_time_usecs();

    // ... and the time the whole flush has, by the amount to send
    uint64_t waiting = conn->io_data.out.bytes;
    if (conn->io_data.file_stream.active)
        waiting += conn->io_data.file_stream.remaining;

    conn->flush_deadline_usec =
        conn->last_update_usec + OV_IO_CLOSE_FLUSH_TOTAL_USEC +
        (waiting / OV_IO_CLOSE_FLUSH_MIN_RATE) * 1000 * 1000;

    if (!out_pending(conn) && linger_start(self, conn))
        return;

    if (!out_pending(conn) || !set_events(self, conn, true)) {
        conn->close_after_flush = false;
        defer(self, conn, OV_IO_DEFERRED_CLOSE);
    }
}

/*----------------------------------------------------------------------------*/

/* The peer had its time to read the answer, see linger_start */
static bool linger_expired(uint32_t timer, void *data) {

    Connection *conn = (Connection *)data;
    OV_ASSERT(timer == conn->timer_id);
    UNUSED(timer);

    conn->timer_id = OV_TIMER_INVALID;
    ov_dict_del(conn->io->connections, (void *)(intptr_t)conn->socket);
    return true;
}

/*----------------------------------------------------------------------------*/

/* All is sent to a peer whose request was refused (conn->linger), which may be
 * sending the rest of it: a socket closed with unread input is reset, and the
 * peer loses the answer it did not read yet. So the peer gets the end of the
 * output, and what it sends is dropped until it closes, for a short time.
 *
 * @returns false if the connection is to be closed now */
OV_IO_INTERNAL bool linger_start(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    if (!conn->linger || conn->lingering || conn->fd_stale ||
        conn->io_data.in_eof)
        return false;

    if (conn->tls.ssl) {
        if (conn->tls.handshaked)
            SSL_shutdown(conn->tls.ssl);
        ERR_clear_error();
    }

    if (0 != shutdown(conn->socket, SHUT_WR))
        return false;

    conn->lingering = true;
    conn->linger_bytes = 0;
    self->lingering_connections++;
    self->evict_gen++;
    conn->closing = true;
    conn->close_after_flush = true;
    conn->io_data.in_paused = false;
    conn->last_update_usec = ov_time_get_current_time_usecs();
    conn->flush_deadline_usec =
        conn->last_update_usec + OV_IO_CLOSE_LINGER_USEC;

    /* A peer which sends nothing has no event, and the check of all
     * connections is up to timeout_usec away (it is left to it, if there is no
     * timer). The timer is unset with the connection. */
    if (OV_TIMER_INVALID == conn->timer_id)
        conn->timer_id = ov_event_loop_timer_set(
            self->config.loop, OV_IO_CLOSE_LINGER_USEC, conn, linger_expired);

    return set_events(self, conn, false);
}

/*----------------------------------------------------------------------------*/

/* An event of a connection which lingers: the input is dropped as it is, TLS
 * is done with it.
 *
 * @returns false if the connection is to be closed now */
OV_IO_INTERNAL bool linger_event(Connection *conn, uint8_t events) {

    OV_ASSERT(conn);

    if (events & OV_EVENT_IO_ERR)
        return false;

    for (size_t i = 0; i < 16; i++) {

        uint8_t discard[16384];

        ssize_t bytes = recv(conn->socket, discard, sizeof(discard), 0);

        if (bytes > 0) {
            conn->linger_bytes += (size_t)bytes;
            if (conn->linger_bytes >= OV_IO_CLOSE_LINGER_MAX_BYTES)
                return false;
            continue;
        }

        if (0 == bytes)
            return false;

        if ((EAGAIN != errno) && (EWOULDBLOCK != errno) && (EINTR != errno))
            return false;

        break;
    }

    return ov_time_get_current_time_usecs() < conn->flush_deadline_usec;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool set_events(ov_io *self, Connection *conn, bool out) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    io_out_bytes_sync(self, conn);

    /* A peer which is done sending leaves the socket readable forever: a
     * loop which is asked for input called the handler again and again
     * while the rest of the output waits for the peer. */
    const bool in = !conn->io_data.in_eof && !conn->io_data.in_paused;

    if (conn->io_data.registered && (conn->io_data.out_enabled == out) &&
        (conn->io_data.in_disabled == !in))
        return true;

    /* ... and so did one which is asked for a close: for some (poll of
     * macOS) the end of the input is a close, reported with each pass. A
     * peer which is gone is found by the write, or by an error. */
    uint8_t events = OV_EVENT_IO_ERR;

    if (in)
        events |= OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE;

    if (out)
        events |= OV_EVENT_IO_OUT;

    ov_event_loop *loop = self->config.loop;

    if (!loop->callback.set(loop, conn->socket, events, self,
                            conn->io_data.callback))
        return false;

    conn->io_data.registered = true;
    conn->io_data.out_enabled = out;
    conn->io_data.in_disabled = !in;
    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool input_pause(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    conn->io_data.in_paused = true;
    return set_events(self, conn, true);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool input_resume(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    conn->io_data.in_paused = false;
    return set_events(self, conn, out_pending(conn));
}

/*----------------------------------------------------------------------------*/

static void flight_done(Flight *flight) {

    if (!flight)
        return;

    if (flight->io)
        atomic_fetch_sub(&flight->io->reconnects.in_flight, 1);

    // the last use of it here, the loop frees it
    atomic_store(&flight->done, true);
}

/*----------------------------------------------------------------------------*/

static bool flight_cancelled(const Flight *flight) {

    return flight && atomic_load(&flight->cancelled);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void flights_cancel(ov_io *self, const void *userdata) {

    if (!self)
        return;

    for (Flight *item = self->reconnects.flights; item; item = item->next)
        if (item->userdata == userdata)
            atomic_store(&item->cancelled, true);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void flights_purge(ov_io *self, bool all) {

    if (!self)
        return;

    Flight **link = &self->reconnects.flights;

    while (*link) {

        Flight *item = *link;

        if (!all && !atomic_load(&item->done)) {
            link = &item->next;
            continue;
        }

        *link = item->next;
        free(item);
    }
}

/*----------------------------------------------------------------------------*/

static Reconnect *reconnect_create(const ov_io_socket_config *config) {

    Reconnect *self = calloc(1, sizeof(Reconnect));
    if (!self)
        return NULL;

    self->flight = calloc(1, sizeof(Flight));
    if (!self->flight)
        return ov_data_pointer_free(self);

    atomic_init(&self->flight->cancelled, false);
    atomic_init(&self->flight->done, false);
    self->flight->userdata = config->callbacks.userdata;
    self->config = *config;
    return self;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void *reconnect_free(void *self) {

    Reconnect *item = self;

    if (!item)
        return NULL;

    if (item->flying)
        flight_done(item->flight);
    else
        free(item->flight);

    return ov_data_pointer_free(item);
}

/*----------------------------------------------------------------------------*/

/* By the thread of the loop: item is with a thread from here on */
static void reconnect_fly(ov_io *self, Reconnect *item) {

    item->flight->io = self;
    item->flight->next = self->reconnects.flights;
    self->reconnects.flights = item->flight;
    item->flying = true;
    atomic_fetch_add(&self->reconnects.in_flight, 1);
}

/*----------------------------------------------------------------------------*/

/* flight NULL: a new reconnect, any other: a reconnect which was in flight
 * and is to be tried again, if it was not cancelled.
 * failures > 0 applies exponential backoff + jitter capped at
 * max(reconnect_interval_usec, OV_IO_RECONNECT_BACKOFF_MAX_USEC). */
static bool queue_reconnect_backoff(ov_io *self,
                                    const ov_io_socket_config *config,
                                    const Flight *flight, uint32_t failures,
                                    uint64_t override_next_try_usec) {

    Reconnect *conf = NULL;

    if (!self || !config || atomic_load(&self->freeing))
        goto error;

    conf = reconnect_create(config);
    if (!conf)
        goto error;

    conf->failures = failures;

    if (0 != override_next_try_usec) {
        conf->next_try_usec = override_next_try_usec;
    } else if (failures > 0) {
        uint64_t base = self->config.limits.reconnect_interval_usec;
        uint64_t cap = (base > OV_IO_RECONNECT_BACKOFF_MAX_USEC)
                           ? base
                           : OV_IO_RECONNECT_BACKOFF_MAX_USEC;
        uint32_t shift = (failures > 10) ? 10 : failures;
        uint64_t delay = base;
        for (uint32_t i = 0; i < shift; i++) {
            if (delay >= cap / 2) {
                delay = cap;
                break;
            }
            delay *= 2;
        }
        if (delay > cap)
            delay = cap;

        uint64_t now = ov_time_get_current_time_usecs();
        uint64_t mix = now ^ ((uint64_t)(uintptr_t)conf * 2654435761ULL) ^
                       ((uint64_t)failures * 2246822519ULL);
        uint64_t jitter = ((delay / 8) * (mix & 7ULL)) / 7ULL;
        conf->next_try_usec = now + delay + jitter;
    }

    if (!reconnects_lock_acquire(self))
        goto error;

    bool pushed = true;

    // (with the lock, see flights_cancel)
    if (flight_cancelled(flight)) {

        conf = reconnect_free(conf);

    } else {

        conf->serial = ++self->reconnects.serial;
        pushed = ov_list_queue_push(self->reconnects.list, conf);
    }

    ov_thread_lock_unlock(&self->reconnects.lock);

    if (!pushed)
        goto error;

    return true;
error:
    conf = reconnect_free(conf);
    if (self && config && !atomic_load(&self->freeing))
        ov_log_error("failed to enable reconnect to %s:%i", config->socket.host,
                     config->socket.port);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool queue_reconnect_again(ov_io *self,
                                  const ov_io_socket_config *config,
                                  const Flight *flight) {

    return queue_reconnect_backoff(self, config, flight, 0, 0);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool queue_reconnect(ov_io *self, const ov_io_socket_config *config) {

    return queue_reconnect_again(self, config, NULL);
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      PEER EVENTS (ov_io_subscribe_peers)
 *
 *      ------------------------------------------------------------------------
 */

const char *ov_io_peer_reason_name(ov_io_peer_reason reason) {

    switch (reason) {
    case OV_IO_PEER_REASON_NONE:
        return "none";
    case OV_IO_PEER_REASON_CONNECTION_LIMIT:
        return "connection_limit";
    case OV_IO_PEER_REASON_IP_LIMIT:
        return "ip_limit";
    case OV_IO_PEER_REASON_EVICTED:
        return "evicted";
    case OV_IO_PEER_REASON_HANDSHAKE_TIMEOUT:
        return "handshake_timeout";
    case OV_IO_PEER_REASON_INCOMPLETE_TIMEOUT:
        return "incomplete_timeout";
    case OV_IO_PEER_REASON_AUTH_TIMEOUT:
        return "auth_timeout";
    case OV_IO_PEER_REASON_IDLE:
        return "idle";
    case OV_IO_PEER_REASON_SLOW_READER:
        return "slow_reader";
    case OV_IO_PEER_REASON_TOO_LARGE:
        return "too_large";
    case OV_IO_PEER_REASON_PROTOCOL:
        return "protocol";
    case OV_IO_PEER_REASON_TLS:
        return "tls";
    }

    return "unknown";
}

/*----------------------------------------------------------------------------*/

bool ov_io_subscribe_peers(ov_io *self, void *userdata,
                           void (*callback)(void *userdata,
                                            const ov_io_peer_event *event)) {

    if (!ov_io_cast(self) || !callback) return false;

    for (size_t i = 0; i < OV_IO_PEER_SUBSCRIBERS_MAX; i++) {

        if (self->peer_subscribers[i].callback) continue;

        self->peer_subscribers[i].userdata = userdata;
        self->peer_subscribers[i].callback = callback;
        return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_io_unsubscribe_peers(ov_io *self, void *userdata,
                             void (*callback)(void *userdata,
                                              const ov_io_peer_event *event)) {

    if (!ov_io_cast(self) || !callback) return false;

    for (size_t i = 0; i < OV_IO_PEER_SUBSCRIBERS_MAX; i++) {

        if ((self->peer_subscribers[i].callback != callback) ||
            (self->peer_subscribers[i].userdata != userdata))
            continue;

        self->peer_subscribers[i].userdata = NULL;
        self->peer_subscribers[i].callback = NULL;
        return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void peer_reason(Connection *conn, ov_io_peer_reason reason) {

    // the first cause counts: closing for it MAY end in a timeout
    if (conn && (OV_IO_PEER_REASON_NONE == conn->peer_reason))
        conn->peer_reason = reason;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void peer_tell(ov_io *self, ov_io_peer_event_type type,
                              const Connection *conn,
                              const struct sockaddr_storage *peer,
                              ov_io_peer_reason reason) {

    if (!self) return;

    size_t subscribers = 0;
    for (size_t i = 0; i < OV_IO_PEER_SUBSCRIBERS_MAX; i++)
        if (self->peer_subscribers[i].callback) subscribers++;

    if (0 == subscribers) return;

    if (conn) peer = &conn->peer;

    // peers of networks only, not of local sockets
    if (!peer ||
        ((AF_INET != peer->ss_family) && (AF_INET6 != peer->ss_family)))
        return;

    ov_socket_configuration address = {0};
    if (!ov_socket_config_from_sockaddr_storage(peer, &address, NULL)) return;

    ov_io_peer_event event = {
        .type = type,
        .reason = conn ? conn->peer_reason : reason,
        .host = address.host,
        .port = address.port,
        .socket = conn ? conn->socket : -1,
    };

    if (conn && (OV_IO_PEER_CLOSED == type)) {
        uint64_t now = ov_time_get_current_time_usecs();
        event.authenticated = conn->authenticated || conn->tls.peer_verified;
        event.duration_usec =
            (now > conn->created_usec) ? now - conn->created_usec : 0;
    }

    /* The ones subscribed now: a callback which (un)subscribes changes the
     * next event, not this one. One gone meanwhile is not called. */
    struct {
        void *userdata;
        void (*callback)(void *userdata, const ov_io_peer_event *event);
    } now[OV_IO_PEER_SUBSCRIBERS_MAX] = {0};

    for (size_t i = 0; i < OV_IO_PEER_SUBSCRIBERS_MAX; i++) {
        now[i].userdata = self->peer_subscribers[i].userdata;
        now[i].callback = self->peer_subscribers[i].callback;
    }

    for (size_t i = 0; i < OV_IO_PEER_SUBSCRIBERS_MAX; i++) {

        if (!now[i].callback ||
            (now[i].callback != self->peer_subscribers[i].callback) ||
            (now[i].userdata != self->peer_subscribers[i].userdata))
            continue;

        now[i].callback(now[i].userdata, &event);
    }
}

/*----------------------------------------------------------------------------*/

/* Tell whoever gets the events of the websocket that it is closed */
static void websocket_closed(ov_io *io, Connection *conn) {

    if (!io || (OV_IO_WEBSOCKET_CONNECTION != conn->type))
        return;

    ov_domain *domain = ov_io_get_domain(io, conn->domain);
    if (!domain || !domain->event_handler.uri)
        return;

    Callback *cb = ov_dict_get(domain->event_handler.uri, conn->uri);

    if (cb && cb->close)
        cb->close(cb->userdata, conn->socket);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void closing_forget_userdata(ov_io *self, const void *userdata) {

    if (!self || !userdata)
        return;

    for (Connection *conn = self->in_close; conn; conn = conn->in_close_next) {

        if (conn->config.callbacks.userdata == userdata) {
            conn->config.auto_reconnect = false;
            conn->config.callbacks = (ov_io_callback){0};
        }

        if (conn->https.callbacks.userdata == userdata)
            memset(&conn->https.callbacks, 0, sizeof(conn->https.callbacks));
    }
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool closing_forget_reconnect(ov_io *self, int socket) {

    if (!self || (socket < 0))
        return false;

    for (Connection *conn = self->in_close; conn; conn = conn->in_close_next) {

        // (an outer one had the same fd, which is closed by now)
        if (conn->socket == socket) {
            conn->config.auto_reconnect = false;
            return true;
        }
    }

    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void *connection_free(void *self) {

    if (!self)
        return NULL;
    Connection *conn = (Connection *)self;
    ov_io *io = conn->io;

    conn->closing = true;

    if (io) {
        timers_retry(io);
        conn->io_data.out.bytes = 0;
        io_out_bytes_sync(io, conn);

        if (conn->lingering) {
            if (io->lingering_connections > 0)
                io->lingering_connections--;
            conn->lingering = false;
            io->evict_gen++;
        }

        if (conn->counted_ip) {
            // (not of one which failed before it was accepted)
            if (conn->peer_accepted && !atomic_load(&io->freeing))
                peer_tell(io, OV_IO_PEER_CLOSED, conn, NULL,
                          OV_IO_PEER_REASON_NONE);
            if (io->accepted_connections > 0)
                io->accepted_connections--;
            ip_bucket_dec(io, conn->ip_bucket);
            if (conn->net_bucket[0])
                ip_bucket_dec(io, conn->net_bucket);
            conn->counted_ip = false;
            io->evict_gen++;
        }

        if (conn->timer_id != OV_TIMER_INVALID) {
            ov_event_loop_timer_unset(io->config.loop, conn->timer_id, NULL);
            conn->timer_id = OV_TIMER_INVALID;
        }
    }

    connection_file_stream_close(conn);

    /* Whatever is kept for the socket elsewhere: the next connection with
     * this fd got the start of an unfinished JSON value of this one. */

    int sock = conn->socket;

    if (io && (-1 != sock))
        io_json_buffer_drop(io->json_io_buffer, sock);

    /* Release TLS, event loop registration, and the underlying FD BEFORE
     * invoking user close callbacks so the port/FD is freed first and we never
     * touch io->config.loop after a callback may have requested ov_io_free. */

    if (conn->tls.ssl) {
        if (!conn->fd_stale && !conn->lingering && conn->tls.handshaked) {
            SSL_shutdown(conn->tls.ssl);
            ERR_clear_error();
        }
        SSL_free(conn->tls.ssl);
        conn->tls.ssl = NULL;
    }

    if (conn->tls.ctx) {
        SSL_CTX_free(conn->tls.ctx);
        conn->tls.ctx = NULL;
    }

    if ((-1 != conn->socket) && !conn->fd_stale) {

        if (io)
            ov_event_loop_unset(io->config.loop, conn->socket, NULL);

        close(conn->socket);
    }

    ov_thread_lock_clear(&conn->lock);

    io_enter_scope(io);

    /* Each of the callbacks MAY tear down the userdata of the others, or its
     * own (ov_io_close_userdata), which takes them out of conn */
    if (io) {
        conn->in_close_next = io->in_close;
        io->in_close = conn;
    }

    websocket_closed(io, conn);

    if (conn->https.callbacks.close) {

        conn->https.callbacks.close(conn->https.callbacks.userdata, sock);
    }

    if (conn->config.callbacks.close) {

        conn->config.callbacks.close(conn->config.callbacks.userdata, sock);
    }

    // (nested ones are done, conn is the first)
    if (io)
        io->in_close = conn->in_close_next;

    conn->socket = -1;

    /* Clients only: a connection accepted at a listener has a copy of the
     * config of the listener. */

    if (io && !atomic_load(&io->freeing) && conn->config.auto_reconnect &&
        (OV_IO_CLIENT_CONNECTION == conn->type))
        queue_reconnect(io, &conn->config);

    conn->io_data.in.buffer = ov_buffer_free(conn->io_data.in.buffer);
    conn->io_data.out.buffer = ov_buffer_free(conn->io_data.out.buffer);
    conn->io_data.out.queue = ov_list_free(conn->io_data.out.queue);
    conn->io_data.file_stream.behind =
        ov_list_free(conn->io_data.file_stream.behind);
    conn->websocket.fragments = ov_buffer_free(conn->websocket.fragments);

    conn = ov_data_pointer_free(conn);

    io_leave_scope(io);
    return NULL;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL Connection *connection_create(ov_io *self, int socket,
    bool (*callback)(int socket, uint8_t events, void *userdata)){

    OV_ASSERT(self);
    OV_ASSERT(callback);

    Connection *conn = NULL;

    if ((socket < 0) || atomic_load(&self->freeing))
        goto error;

    conn = calloc(1, sizeof(Connection));
    if (!conn)
        goto error;

    if (!ov_thread_lock_init(&conn->lock,
        self->config.limits.threadlock_timeout_usec)){
        conn = ov_data_pointer_free(conn);
        goto error;
    }

    timers_retry(self);

    conn->socket = socket;
    conn->listener = -1;
    conn->io = self;
    conn->id = ++self->connection_counter;
    conn->created_usec = ov_time_get_current_time_usecs();
    conn->last_update_usec = conn->created_usec;
    conn->io_data.callback = callback;
    /* (a vector moves all of its items with each one queued: a peer which
     * does not read, but lets us answer, kept the loop busy with it) */
    conn->io_data.out.queue = ov_linked_list_create((ov_list_config){
        .item.free = ov_buffer_free});

    if (!conn->io_data.out.queue)
        goto unregistered;

    /* A connection with this socket is left only if someone else closed
     * the fd. It MUST NOT close the fd again, which is the new socket. */

    Connection *old = ov_dict_remove(self->connections, (void *)(intptr_t)socket);
    bool had_old = (NULL != old);

    if (old) {

        ov_log_error("socket %i was closed without ov_io_close", socket);
        old->fd_stale = true;
        old = connection_free(old);
    }

    if (!ov_dict_set(self->connections, (void *)(intptr_t)socket, conn, NULL)) {
        if (had_old)
            ov_event_loop_unset(self->config.loop, socket, NULL);
        goto unregistered;
    }

    return conn;

unregistered:

    /* Not a connection yet: neither close callbacks nor a close of the
     * socket, which is the socket of the caller. */

    ov_thread_lock_clear(&conn->lock);
    conn->io_data.out.queue = ov_list_free(conn->io_data.out.queue);
    conn = ov_data_pointer_free(conn);
error:
    return NULL;

}

/*----------------------------------------------------------------------------*/

static ov_thread_message *thread_message_free(ov_thread_message *msg){

    if (!msg) goto error;

    if ((msg->type != OV_IO_THREAD_MSG_RECONNECT) &&
        (msg->type != OV_IO_THREAD_MSG_RESOLVE) &&
        (msg->type != OV_IO_THREAD_MSG_CONNECTED))
        goto error;

    ThreadMsg *in = (ThreadMsg*)msg;

    // whatever is within the message is not in flight any more
    flight_done(in->flight);
    in->flight = NULL;

    in->list = ov_list_free(in->list);

    // connected, but never handed over to the loop
    if (-1 != in->socket)
        close(in->socket);

    in = ov_data_pointer_free(in);
    return NULL;

error:
    return msg;
}

/*----------------------------------------------------------------------------*/

static ThreadMsg *thread_message_create(ov_io *io, int type) {

    ThreadMsg *msg = calloc(1, sizeof(ThreadMsg));
    if (!msg)
        return NULL;

    msg->public.magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES;
    msg->public.type = type;
    msg->public.free = thread_message_free;
    msg->socket = -1;
    msg->io = io;

    return msg;
}

/*----------------------------------------------------------------------------*/

static ov_thread_message *thread_message_reconnect_due(ov_io *self,
                                                       bool respect_backoff) {

    ThreadMsg *msg = NULL;
    ov_list *list = NULL;

    if (!ov_thread_lock_try_lock(&self->reconnects.lock))
        return NULL;

    flights_purge(self, false);

    // nothing to reconnect is the common case
    if (ov_list_is_empty(self->reconnects.list))
        goto done;

    msg = thread_message_create(self, OV_IO_THREAD_MSG_RECONNECT);
    list = ov_list_create((ov_list_config){.item.free = reconnect_free});

    if (!msg || !list) {

        // tried again with the next timer
        msg = ov_data_pointer_free(msg);
        list = ov_list_free(list);
        goto done;
    }

    if (!respect_backoff) {

        msg->list = self->reconnects.list;
        self->reconnects.list = list;

    } else {

        ov_list *due = ov_list_create(
            (ov_list_config){.item.free = reconnect_free});
        if (!due) {
            msg = ov_data_pointer_free(msg);
            list = ov_list_free(list);
            goto done;
        }

        const uint64_t now = ov_time_get_current_time_usecs();
        Reconnect *item = ov_list_queue_pop(self->reconnects.list);

        while (item) {

            if ((0 == item->next_try_usec) || (now >= item->next_try_usec)) {
                if (!ov_list_queue_push(due, item))
                    item = reconnect_free(item);
            } else {
                if (!ov_list_queue_push(list, item))
                    item = reconnect_free(item);
            }

            item = ov_list_queue_pop(self->reconnects.list);
        }

        ov_list_free(self->reconnects.list);
        self->reconnects.list = list;

        if (ov_list_is_empty(due)) {
            due = ov_list_free(due);
            msg = ov_data_pointer_free(msg);
            goto done;
        }

        msg->list = due;
    }

    for (size_t i = 1, count = ov_list_count(msg->list); i <= count; i++)
        reconnect_fly(self, ov_list_get(msg->list, i));

done:
    ov_thread_lock_unlock(&self->reconnects.lock);
    return (ov_thread_message *)msg;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL ov_thread_message *thread_message_reconnect(ov_io *self) {

    return thread_message_reconnect_due(self, false);
}

/*----------------------------------------------------------------------------*/

/* An accepted connection which holds the start of a message (HTTP message,
 * websocket message, JSON value) is to complete a message within
 * limits.incomplete_timeout_usec. Sampled each timeout_usec: what holds
 * the start of a message at two checks without a message completed in
 * between is incomplete since the first of them. A connection which is
 * busy with whole messages is never closed by this, one which sends a few
 * bytes now and then, never to finish its message, is. */
static bool incomplete_too_long(Connection *conn, uint64_t now) {

    if (-1 == conn->listener)
        return false;

    /* What waits here is held back by the io, not by the peer. Of one which is
     * closing nothing is read any more, it has limits of its own. */
    if (conn->io_data.in_paused || conn->closing) {
        conn->incomplete.since_usec = 0;
        return false;
    }

    ov_io *io = conn->io;

    bool pending =
        (conn->io_data.in.buffer &&
         (conn->io_data.in.buffer->length > conn->io_data.in.offset)) ||
        (NULL != conn->websocket.fragments) ||
        (conn->websocket.counter > 0) ||
        io_json_buffer_pending(io->json_io_buffer, conn->socket);

    if (!pending) {
        conn->incomplete.since_usec = 0;
        return false;
    }

    if ((0 == conn->incomplete.since_usec) ||
        (conn->messages != conn->incomplete.messages) ||
        (now < conn->incomplete.since_usec)) {

        conn->incomplete.since_usec = now;
        conn->incomplete.messages = conn->messages;
        return false;
    }

    if (now - conn->incomplete.since_usec <
        io->config.limits.incomplete_timeout_usec)
        return false;

    ov_log_info("%s closing %i: no message completed for %" PRIu64 " ms",
                io->config.name, conn->socket,
                (now - conn->incomplete.since_usec) / 1000);

    return true;
}

/*----------------------------------------------------------------------------*/

static void container_push_drop(struct container1 *container, const void *key,
                                const Connection *conn) {

    if (!container)
        return;

    if (container->list)
        ov_list_push(container->list, (void *)key);

    if (container->targets && conn) {
        DropTarget *target = calloc(1, sizeof(DropTarget));
        if (!target)
            return;
        target->socket = (int)(intptr_t)key;
        target->id = conn->id;
        if (!ov_list_push(container->targets, target))
            free(target);
    }
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool check_connection_timeout(const void *key, void *val, void *data) {

    /* A connection has config.limits.timeout_usec to become established:
     *
     *  accepted TCP / local    first input (or first ov_io_send)
     *  accepted TLS            TLS handshake done
     *  accepted HTTPS          TLS handshake done and first HTTP request read
     *  outgoing TLS            TLS handshake done
     *
     * A listener and an outgoing TCP / local connection are established
     * from the start. This was a check for "no event since the connection
     * was created", done by a comparison of two readings of the clock: it
     * did not hold for each idle connection, and never again for a peer
     * which sent one byte of its handshake. */

    UNUSED(key); // the fd, 0 is one
    if (!val)
        return true;
    Connection *conn = (Connection *)val;
    struct container1 *container = (struct container1 *)data;

    if (conn->type == OV_IO_LISTENER) return true;

    /* A connection which is to be closed without a flush is closed by a
     * deferred action, or by its next event. If the action could not be
     * deferred (no timer of the loop left) and no event comes (the peer
     * is idle, or the loop did not take the socket), nothing was left to
     * close it. One with its action still to come is closed here as
     * well, a moment earlier. */
    if (conn->closing && !conn->close_after_flush) {
        container_push_drop(container, key, conn);
        return true;
    }

    /* A connection which is closed once its output is sent: closed if the
     * socket took nothing for OV_IO_CLOSE_FLUSH_TIMEOUT_USEC (the flush
     * sets last_update_usec with each write, nothing else does). Without
     * a limit a peer which does not read kept it open for as long as it
     * liked, with a limit for the whole flush a peer which reads slowly
     * lost the rest. */
    if (conn->closing && conn->close_after_flush &&
        (container->now >= conn->last_update_usec) &&
        ((container->now - conn->last_update_usec) >=
         OV_IO_CLOSE_FLUSH_TIMEOUT_USEC)) {
        ov_log_info("%s closing connection %i: output not taken by the peer",
                    conn->io->config.name, conn->socket);
        peer_reason(conn, OV_IO_PEER_REASON_SLOW_READER);
        container_push_drop(container, key, conn);
        return true;
    }

    /* ... or if the whole flush took too long: each byte the socket takes
     * starts the time above again, a peer which takes one from time to
     * time kept the connection for as long as it liked. */
    if (conn->closing && conn->close_after_flush &&
        (0 != conn->flush_deadline_usec) &&
        (container->now >= conn->flush_deadline_usec)) {
        ov_log_info("%s closing connection %i: output taken too slowly by "
                    "the peer",
                    conn->io->config.name, conn->socket);
        peer_reason(conn, OV_IO_PEER_REASON_SLOW_READER);
        container_push_drop(container, key, conn);
        return true;
    }

    // its output is being sent: the limits of it are the ones above
    if (conn->closing && conn->established) return true;

    if (conn->established) {
        if (incomplete_too_long(conn, container->now)) {
            peer_reason(conn, OV_IO_PEER_REASON_INCOMPLETE_TIMEOUT);
            container_push_drop(container, key, conn);
            return true;
        }
        /* Slow-reader protection for non-closing established accepted
         * connections with queued output or an active file stream. */
        if (!conn->closing && (-1 != conn->listener)) {
            if (conn->io_data.file_stream.active ||
                (conn->io_data.out.bytes > 0)) {
                size_t file_rem = conn->io_data.file_stream.active
                                      ? conn->io_data.file_stream.remaining
                                      : 0;
                if ((0 == conn->out_stall_since_usec) ||
                    (container->now < conn->out_stall_since_usec) ||
                    (conn->io_data.out.bytes < conn->out_stall_bytes) ||
                    (conn->io_data.file_stream.active &&
                     (file_rem < conn->out_stall_file_remaining))) {
                    conn->out_stall_since_usec = container->now;
                    conn->out_stall_bytes = conn->io_data.out.bytes;
                    conn->out_stall_file_remaining = file_rem;
                } else {
                    uint64_t stall_limit = 0;
                    if (conn->io_data.file_stream.active) {
                        stall_limit = conn->io->config.limits.timeout_usec;
                        if (stall_limit < 30000000ULL)
                            stall_limit = 30000000ULL;
                    } else {
                        stall_limit = conn->io->config.limits.idle_timeout_usec;
                    }
                    if ((stall_limit > 0) &&
                        ((container->now - conn->out_stall_since_usec) >=
                         stall_limit)) {
                        ov_log_info(
                            "%s closing stalled connection %i after %" PRIu64
                            " ms",
                            conn->io->config.name, conn->socket,
                            (container->now - conn->out_stall_since_usec) /
                                1000);
                        peer_reason(conn, OV_IO_PEER_REASON_SLOW_READER);
                        container_push_drop(container, key, conn);
                        return true;
                    }
                }
            } else {
                conn->out_stall_since_usec = 0;
            }
        }
        if ((-1 != conn->listener) && !conn->authenticated &&
            !conn->tls.peer_verified &&
            (conn->io->config.limits.auth_timeout_usec > 0) &&
            (container->now >= conn->created_usec) &&
            ((container->now - conn->created_usec) >=
             conn->io->config.limits.auth_timeout_usec)) {
            ov_log_info("%s closing connection %i: not authenticated after "
                        "%" PRIu64 " ms",
                        conn->io->config.name, conn->socket,
                        (container->now - conn->created_usec) / 1000);
            peer_reason(conn, OV_IO_PEER_REASON_AUTH_TIMEOUT);
            container_push_drop(container, key, conn);
            return true;
        }
        /* Never a peer which is authenticated: a user who only listens,
         * or a service with nothing to tell, is silent for hours. */
        if ((-1 != conn->listener) && !conn->authenticated &&
            !conn->tls.peer_verified &&
            (conn->io->config.limits.idle_timeout_usec > 0) &&
            (container->now >= conn->last_update_usec) &&
            ((container->now - conn->last_update_usec) >=
             conn->io->config.limits.idle_timeout_usec)) {
            ov_log_info("%s closing idle connection %i after %" PRIu64 " ms",
                        conn->io->config.name, conn->socket,
                        (container->now - conn->last_update_usec) / 1000);
            peer_reason(conn, OV_IO_PEER_REASON_IDLE);
            container_push_drop(container, key, conn);
        }
        return true;
    }

    if (container->now < conn->created_usec) return true;

    if (container->now - conn->created_usec >=
        conn->io->config.limits.timeout_usec){

        peer_reason(conn, OV_IO_PEER_REASON_HANDSHAKE_TIMEOUT);
        container_push_drop(container, key, conn);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool drop_connection(void *val, void *data) {

    ov_io *self = ov_io_cast(data);
    DropTarget *target = (DropTarget *)val;

    if (!self || !target)
        return false;

    if (self->free_requested)
        return true;

    /* Verify the connection identity before deleting: a close callback of an
     * earlier entry may have closed and reused this socket FD for a new
     * connection. */
    if (!connection_get(self, target->socket, target->id))
        return true;

    return ov_dict_del(self->connections, (void *)(intptr_t)target->socket);
}

/*----------------------------------------------------------------------------*/

/* The interval of the reconnects with up to an eighth of it added: the clients
 * of a server which was restarted lost their connections at the same time, and
 * MAY have been started at the same time too. */
OV_IO_INTERNAL uint64_t reconnect_interval(const ov_io *self) {

    const uint64_t interval = self->config.limits.reconnect_interval_usec;

    uint64_t number = 0;
    if (!ov_random_bytes_with_zeros((uint8_t *)&number, sizeof(number)))
        number = ov_time_get_current_time_usecs();

    if (interval > UINT64_MAX / 2)
        return interval;

    return interval + number % (interval / 8 + 1);
}

/*----------------------------------------------------------------------------*/

/* Set the timers for timeouts and reconnects which are not set. One which
 * could not be set (all of the loop are taken) was lost for good: no timeouts,
 * or no reconnects any more. It is set again by the other one, or by
 * timers_retry. */
static void timers_ensure(ov_io *self) {

    if (!self || atomic_load(&self->freeing))
        return;

    if (OV_TIMER_INVALID == self->timer.timeouts)
        self->timer.timeouts = ov_event_loop_timer_set(
            self->config.loop, self->config.limits.timeout_usec, self,
            run_timeout_check);

    if (OV_TIMER_INVALID == self->timer.reconnects)
        self->timer.reconnects = ov_event_loop_timer_set(
            self->config.loop, reconnect_interval(self), self, run_reconnect);

    if ((OV_TIMER_INVALID != self->timer.timeouts) &&
        (OV_TIMER_INVALID != self->timer.reconnects)) {
        self->timer.lost_usec = 0;
        return;
    }

    // told once, not with each try
    if (0 == self->timer.lost_usec)
        ov_log_error("%s could not set the timer for timeouts or reconnects, "
                     "tried again later",
                     self->config.name);

    self->timer.lost_usec = ov_time_get_current_time_usecs();
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void timers_retry(ov_io *self) {

    if (!self || (0 == self->timer.lost_usec))
        return;

    const uint64_t now = ov_time_get_current_time_usecs();

    if ((now >= self->timer.lost_usec) &&
        (now - self->timer.lost_usec < OV_IO_TIMERS_RETRY_USEC))
        return;

    timers_ensure(self);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool run_timeout_check(uint32_t timer, void *data) {

    ov_io *self = ov_io_cast(data);
    OV_ASSERT(timer == self->timer.timeouts);
    self->timer.timeouts = OV_TIMER_INVALID;

    uint64_t now = ov_time_get_current_time_usecs();

    timers_ensure(self);
    io_certificates_check(self);

    struct container1 container = (struct container1){
        .now = now,
        .targets = ov_list_create(
            (ov_list_config){.item.free = ov_data_pointer_free})};

    io_enter_scope(self);

    ov_dict_for_each(self->connections, &container, check_connection_timeout);

    ov_list_for_each(container.targets, self, drop_connection);

    container.targets = ov_list_free(container.targets);

    io_leave_scope(self);
    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void kick_reconnect(ov_io *self) {

    if (!self || atomic_load(&self->freeing))
        return;

    ov_thread_message *msg = thread_message_reconnect_due(self, true);

    if (msg &&
        !ov_thread_loop_send_message(self->tloop, msg, OV_RECEIVER_THREAD)) {

        /* Not sent (queue full): put configs back so the next timer tries. */

        ThreadMsg *in = (ThreadMsg *)msg;

        Reconnect *item = ov_list_queue_pop(in->list);

        while (item) {

            queue_reconnect_backoff(self, &item->config, item->flight,
                                    item->failures, item->next_try_usec);
            item = reconnect_free(item);
            item = ov_list_queue_pop(in->list);
        }

        msg = ov_thread_message_free(msg);
    }
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool run_reconnect(uint32_t timer, void *data) {

    ov_io *self = ov_io_cast(data);
    OV_ASSERT(timer == self->timer.reconnects);
    self->timer.reconnects = OV_TIMER_INVALID;

    kick_reconnect(self);

    timers_ensure(self);
    return true;
}

/*----------------------------------------------------------------------------*/

static Connecting *connecting_free(Connecting *self) {

    if (!self)
        return NULL;

    for (size_t i = 0; i < OV_IO_CONNECT_PARALLEL; i++) {
        if (-1 != self->tries[i].socket)
            close(self->tries[i].socket);
    }

    if (self->addresses)
        freeaddrinfo(self->addresses);

    // (not in flight any more)
    self->item = reconnect_free(self->item);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void connecting_list_free(Connecting *list) {

    while (list) {

        Connecting *next = list->next;
        connecting_free(list);
        list = next;
    }
}

/*----------------------------------------------------------------------------*/

static void connecting_append(Connecting **list, Connecting *entry) {

    while (*list)
        list = &(*list)->next;

    *list = entry;
}

/*----------------------------------------------------------------------------*/

/* To be called when the threads are stopped */
OV_IO_INTERNAL void connecting_clear(ov_io *self) {

    if (!self)
        return;

    connecting_list_free(self->reconnects.names);
    connecting_list_free(self->reconnects.due);
    self->reconnects.names = NULL;
    self->reconnects.due = NULL;
}

/*----------------------------------------------------------------------------*/

/* The addresses of the host of entry, numeric: only if it is an address, this
 * does not block.
 *
 * @returns false if there are none */
static bool connecting_resolve(Connecting *entry, bool numeric) {

    const ov_socket_configuration *config = &entry->item->config.socket;

    char port[6] = {0};
    snprintf(port, sizeof(port), "%u", (unsigned)config->port);

    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = numeric ? AI_NUMERICHOST : 0;

    if (0 != getaddrinfo(config->host, port, &hints, &entry->addresses)) {
        entry->addresses = NULL;
        return false;
    }

    entry->open = entry->addresses;
    return (NULL != entry->open);
}

/*----------------------------------------------------------------------------*/

/* A host name looked up by a thread of its own, as getaddrinfo may block for
 * as long as the resolver tries, and cannot be cancelled. Freed by whoever is
 * the last to use it. */
typedef struct Lookup {

    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool done;
    bool left; // nobody waits any more

    char host[OV_HOST_NAME_MAX];
    char port[6];
    struct addrinfo *addresses;

} Lookup;

#define LOOKUP_WAIT_USEC (100 * 1000)

/*----------------------------------------------------------------------------*/

static void lookup_free(Lookup *self) {

    if (self->addresses) freeaddrinfo(self->addresses);
    pthread_cond_destroy(&self->cond);
    pthread_mutex_destroy(&self->lock);
    free(self);
}

/*----------------------------------------------------------------------------*/

static void *lookup_run(void *data) {

    Lookup *self = data;

    const struct addrinfo hints = {.ai_family = AF_UNSPEC,
                                   .ai_socktype = SOCK_STREAM};
    struct addrinfo *addresses = NULL;

    if (0 != getaddrinfo(self->host, self->port, &hints, &addresses))
        addresses = NULL;

    pthread_mutex_lock(&self->lock);
    self->addresses = addresses;
    self->done = true;
    const bool left = self->left;
    pthread_cond_signal(&self->cond);
    pthread_mutex_unlock(&self->lock);

    if (left) lookup_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static Lookup *lookup_start(const ov_socket_configuration *config) {

    Lookup *self = calloc(1, sizeof(Lookup));
    if (!self) return NULL;

    if (0 != pthread_mutex_init(&self->lock, NULL)) {
        free(self);
        return NULL;
    }

    if (0 != ov_arch_pthread_cond_init(&self->cond)) {
        pthread_mutex_destroy(&self->lock);
        free(self);
        return NULL;
    }

    snprintf(self->host, sizeof(self->host), "%s", config->host);
    snprintf(self->port, sizeof(self->port), "%u", (unsigned)config->port);

    // signals are for the threads which are there already
    sigset_t all, old;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);

    pthread_t thread;
    const bool ok = (0 == pthread_create(&thread, NULL, lookup_run, self));
    if (ok) pthread_detach(thread);

    pthread_sigmask(SIG_SETMASK, &old, NULL);

    if (ok) return self;

    lookup_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The addresses of the host of entry, looked up. Blocks, but for as long as the
 * io is not freed only: its end waited for the resolver.
 *
 * @returns false if there are none */
static bool connecting_lookup(Connecting *entry, const atomic_bool *freeing) {

    Lookup *lookup = lookup_start(&entry->item->config.socket);

    // no thread: by this one
    if (!lookup) return connecting_resolve(entry, false);

    pthread_mutex_lock(&lookup->lock);

    while (!lookup->done && !atomic_load(freeing))
        ov_arch_pthread_cond_wait_usec(&lookup->cond, &lookup->lock,
                                       LOOKUP_WAIT_USEC);

    const bool done = lookup->done;
    lookup->left = !done;

    if (done) {
        entry->addresses = lookup->addresses;
        lookup->addresses = NULL;
    }

    pthread_mutex_unlock(&lookup->lock);

    // else it is of the thread
    if (done) lookup_free(lookup);

    entry->open = entry->addresses;
    return NULL != entry->open;
}

/*----------------------------------------------------------------------------*/

/* Go on with the connects of entry, without waiting.
 *
 * @returns the connected socket, -1 if it is to be called again (wait is
 * true), or if the connection failed (wait is false) */
static int connecting_step(Connecting *entry, uint64_t timeout_usec,
                           bool *wait) {

    const ov_socket_configuration *config = &entry->item->config.socket;
    const uint64_t now = ov_time_get_current_time_usecs();

    *wait = false;

    if (LOCAL == config->type) {

        ov_socket_error error = {0};
        int local = ov_socket_connect_nonblocking_local(config->host, &error);

        if (-1 != local) {
            set_socket_nosigpipe(local);
            return local;
        }

        if (0 == entry->deadline_usec)
            entry->deadline_usec = now + timeout_usec;

        // the backlog of the peer is full
        *wait = (EAGAIN == error.err) && (now < entry->deadline_usec);
        return -1;
    }

    size_t waiting = 0;

    for (size_t i = 0; i < OV_IO_CONNECT_PARALLEL; i++) {

        int socket = entry->tries[i].socket;
        if (-1 == socket)
            continue;

        struct pollfd pfd = {.fd = socket, .events = POLLOUT};
        int ready = poll(&pfd, 1, 0);

        if (1 == ready) {

            int so_error = -1;
            socklen_t len = sizeof(so_error);

            if ((0 == getsockopt(socket, SOL_SOCKET, SO_ERROR, &so_error,
                                 &len)) &&
                (0 == so_error)) {
                entry->tries[i].socket = -1;
                return socket;
            }

        } else if (now < entry->tries[i].deadline_usec) {

            waiting++;
            continue;
        }

        // refused or not answered: the next address is tried at once
        close(socket);
        entry->tries[i].socket = -1;
        entry->open_usec = now;
    }

    while (entry->open && (waiting < OV_IO_CONNECT_PARALLEL) &&
           ((0 == waiting) || (now >= entry->open_usec))) {

        const struct addrinfo *address = entry->open;
        entry->open = address->ai_next;

        int socket = ov_arch_socket_cloexec(
            address->ai_family, address->ai_socktype, address->ai_protocol);

        if (socket < 0)
            continue;

        set_socket_nosigpipe(socket);

        if (ov_socket_ensure_nonblocking(socket)) {

            if (0 == connect(socket, address->ai_addr, address->ai_addrlen))
                return socket;

            if ((EINPROGRESS == errno) || (EINTR == errno)) {

                size_t i = 0;
                while (-1 != entry->tries[i].socket)
                    i++;

                entry->tries[i].socket = socket;
                entry->tries[i].deadline_usec = now + timeout_usec;
                entry->open_usec = now + OV_IO_CONNECT_NEXT_USEC;
                waiting++;
                continue;
            }
        }

        close(socket);
    }

    *wait = (0 < waiting);
    return -1;
}

/*----------------------------------------------------------------------------*/

/* Hand the connected socket over to the loop, or (socket -1) try again with
 * the next timer. Frees entry. */
static void connecting_done(ov_thread_loop *self, ov_io *io, Connecting *entry,
                            int socket) {

    const ov_io_socket_config *config = &entry->item->config;

    bool handed_over = false;

    if (socket < 0) {

        ov_log_error("reconnect attempt to %s:%i failed", config->socket.host,
                     config->socket.port);

    } else {

        ov_log_debug("reconnected to %s:%i", config->socket.host,
                     config->socket.port);

        ThreadMsg *out = thread_message_create(io, OV_IO_THREAD_MSG_CONNECTED);

        if (out) {

            out->socket = socket;
            out->config = *config;
            out->flight = entry->item->flight;
            entry->item->flight = NULL;

            if (ov_thread_loop_send_message(self, (ov_thread_message *)out,
                                            OV_RECEIVER_EVENT_LOOP)) {

                // the loop is the owner of socket and config now,
                // in flight until the loop is done with the message
                handed_over = true;

            } else {

                entry->item->flight = out->flight;
                out->flight = NULL;
                out->socket = -1;
                out = ov_data_pointer_free(out);
            }
        }

        if (!handed_over)
            close(socket);
    }

    // tried again with exponential backoff, if not cancelled meanwhile
    if (!handed_over && config->auto_reconnect)
        queue_reconnect_backoff(io, config, entry->item->flight,
                                entry->item->failures + 1, 0);

    connecting_free(entry);
}

/*----------------------------------------------------------------------------*/

/* Wait until one of the connects MAY go on, or for a slice */
static void connecting_wait(const Connecting *active) {

    struct pollfd fds[64];
    nfds_t count = 0;

    for (; active; active = active->next) {
        for (size_t i = 0; i < OV_IO_CONNECT_PARALLEL; i++) {

            if ((-1 == active->tries[i].socket) ||
                (count >= sizeof(fds) / sizeof(fds[0])))
                continue;

            fds[count++] = (struct pollfd){.fd = active->tries[i].socket,
                                           .events = POLLOUT};
        }
    }

    poll(fds, count, OV_IO_CONNECT_SLICE_MSEC);
}

/*----------------------------------------------------------------------------*/

/* Connect all which are due, at the same time: one which does not answer
 * delays no other. Done by one thread, which takes the ones which become due
 * meanwhile as well. */
static void connect_due(ov_thread_loop *self, ov_io *io) {

    Connecting *active = NULL;

    if (!reconnects_lock_acquire(io))
        return;

    const bool other = io->reconnects.connector;
    io->reconnects.connector = true;

    ov_thread_lock_unlock(&io->reconnects.lock);

    if (other)
        return;

    bool connector_held = true;

    while (true) {

        if (!reconnects_lock_acquire(io))
            break;

        connecting_append(&active, io->reconnects.due);
        io->reconnects.due = NULL;

        const bool done = !active || atomic_load(&io->freeing);
        if (done) {
            io->reconnects.connector = false;
            connector_held = false;
        }

        ov_thread_lock_unlock(&io->reconnects.lock);

        if (done)
            break;

        Connecting **link = &active;

        while (*link) {

            Connecting *entry = *link;
            bool wait = false;

            int socket = connecting_step(
                entry, io->config.limits.connect_timeout_usec, &wait);

            if (wait) {
                link = &entry->next;
                continue;
            }

            *link = entry->next;
            entry->next = NULL;
            connecting_done(self, io, entry, socket);
        }

        if (active)
            connecting_wait(active);
    }

    if (connector_held) {

        bool locked = ov_thread_lock_lock(&io->reconnects.lock);
        while (!locked && !atomic_load(&io->freeing))
            locked = ov_thread_lock_lock(&io->reconnects.lock);

        /* Not locked: the io is freed, nobody connects any more, and the
         * lock is the one of somebody else */
        if (locked) {
            io->reconnects.connector = false;
            ov_thread_lock_unlock(&io->reconnects.lock);
        }
    }

    while (active) {
        Connecting *entry = active;
        active = entry->next;
        entry->next = NULL;

        if (atomic_load(&io->freeing))
            connecting_free(entry);
        else
            connecting_done(self, io, entry, -1);
    }
}

/*----------------------------------------------------------------------------*/

/* Look up host names until there are none left. Each one found is due. */
static void resolve_names(ov_thread_loop *self, ov_io *io) {

    bool decremented = false;

    while (true) {

        if (!reconnects_lock_acquire(io))
            break;

        Connecting *entry =
            atomic_load(&io->freeing) ? NULL : io->reconnects.names;
        bool cancelled = false;

        if (entry) {
            io->reconnects.names = entry->next;
            entry->next = NULL;
            cancelled = flight_cancelled(entry->item->flight);
        } else {
            if (io->reconnects.resolvers > 0)
                io->reconnects.resolvers--;
            decremented = true;
        }

        ov_thread_lock_unlock(&io->reconnects.lock);

        if (!entry)
            return;

        if (cancelled) {
            connecting_free(entry);
            continue;
        }

        if (!connecting_lookup(entry, &io->freeing)) {
            connecting_done(self, io, entry, -1);
            continue;
        }

        if (!reconnects_lock_acquire(io)) {
            connecting_done(self, io, entry, -1);
            continue;
        }

        connecting_append(&io->reconnects.due, entry);
        ov_thread_lock_unlock(&io->reconnects.lock);

        // connected by another thread, this one goes on with the names
        ov_thread_message *msg = (ov_thread_message *)thread_message_create(
            io, OV_IO_THREAD_MSG_RECONNECT);

        if (!msg || !ov_thread_loop_send_message(self, msg,
                                                 OV_RECEIVER_THREAD)) {
            msg = ov_thread_message_free(msg);
            connect_due(self, io);
        }
    }

    if (!decremented) {
        while (!ov_thread_lock_lock(&io->reconnects.lock)) {
            if (atomic_load(&io->freeing))
                return;
        }
        if (io->reconnects.resolvers > 0)
            io->reconnects.resolvers--;
        ov_thread_lock_unlock(&io->reconnects.lock);
    }
}

/*----------------------------------------------------------------------------*/

/* Take one target of a message */
static void connecting_start(ov_thread_loop *self, ov_io *io,
                             Reconnect *item) {

    Connecting *entry = calloc(1, sizeof(Connecting));

    if (!entry) {

        if (item->config.auto_reconnect)
            queue_reconnect_backoff(io, &item->config, item->flight,
                                    item->failures + 1, 0);

        reconnect_free(item);
        return;
    }

    entry->item = item;
    for (size_t i = 0; i < OV_IO_CONNECT_PARALLEL; i++)
        entry->tries[i].socket = -1;

    const bool host = (0 != item->config.socket.host[0]);

    if (!host || !reconnects_lock_acquire(io)) {
        connecting_done(self, io, entry, -1);
        return;
    }

    if (atomic_load(&io->freeing) || flight_cancelled(item->flight)) {
        ov_thread_lock_unlock(&io->reconnects.lock);
        connecting_free(entry);
        return;
    }

    ov_thread_lock_unlock(&io->reconnects.lock);

    const bool due = (LOCAL == item->config.socket.type) ||
                     connecting_resolve(entry, true);

    if (!reconnects_lock_acquire(io)) {
        connecting_done(self, io, entry, -1);
        return;
    }

    if (atomic_load(&io->freeing) || flight_cancelled(item->flight)) {
        ov_thread_lock_unlock(&io->reconnects.lock);
        connecting_free(entry);
        return;
    }

    bool resolver = false;

    if (due) {

        connecting_append(&io->reconnects.due, entry);

    } else {

        connecting_append(&io->reconnects.names, entry);

        resolver = (io->reconnects.resolvers < OV_IO_RESOLVE_THREADS);
        if (resolver)
            io->reconnects.resolvers++;
    }

    ov_thread_lock_unlock(&io->reconnects.lock);

    if (!resolver)
        return;

    ov_thread_message *msg =
        (ov_thread_message *)thread_message_create(io,
                                                   OV_IO_THREAD_MSG_RESOLVE);

    if (!msg || !ov_thread_loop_send_message(self, msg, OV_RECEIVER_THREAD)) {
        msg = ov_thread_message_free(msg);
        resolve_names(self, io);
    }
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool handle_in_thread(ov_thread_loop *self, ov_thread_message *msg) {

    /* Runs in a thread of the pool, which connects the sockets (a host name
     * which is looked up MAY block) and does nothing else. The connection is
     * created, registered and announced by the thread of the event loop, see
     * handle_in_loop: io->connections, the event loop registration and the
     * callbacks of the user are used by the thread of the loop only. */

    if (!self || !msg)
        goto error;

    if ((msg->type != OV_IO_THREAD_MSG_RECONNECT) &&
        (msg->type != OV_IO_THREAD_MSG_RESOLVE))
        goto error;

    ov_io *io = ov_thread_loop_get_data(self);
    if (!io)
        goto error;

    if (msg->type == OV_IO_THREAD_MSG_RESOLVE) {
        resolve_names(self, io);
        goto error;
    }

    ThreadMsg *in = (ThreadMsg *)msg;
    Reconnect *item = ov_list_queue_pop(in->list);

    while (item) {

        connecting_start(self, io, item);
        item = ov_list_queue_pop(in->list);
    }

    connect_due(self, io);

error:
    msg = ov_thread_message_free(msg);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool handle_in_loop(ov_thread_loop *self, ov_thread_message *msg) {

    if (!self || !msg)
        goto error;

    if (msg->type != OV_IO_THREAD_MSG_CONNECTED)
        goto error;

    ThreadMsg *in = (ThreadMsg *)msg;

    ov_io *io = ov_io_cast(ov_thread_loop_get_data(self));
    if (!io || atomic_load(&io->freeing))
        goto error;

    /* Closed for its userdata (ov_io_close_userdata) while the thread
     * connected: the userdata may be gone, the socket is closed with the
     * message. */

    if (flight_cancelled(in->flight))
        goto error;

    int socket = in->socket;
    in->socket = -1;

    register_client_connection(io, socket, in->config, false);

error:
    msg = ov_thread_message_free(msg);
    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL ov_thread_loop *start_connect_thread(ov_event_loop *loop,
                                            ov_io *manager) {
    return ov_thread_loop_create(
        loop,
        (ov_thread_loop_callbacks){
            .handle_message_in_thread = handle_in_thread,
            .handle_message_in_loop = handle_in_loop,
        },
        manager);
}

/*----------------------------------------------------------------------------*/

static bool search_listener(const void *key, void *val, void *data) {

    if (!val)
        return true;
    Connection *conn = (Connection *)val;
    struct container1 *container = (struct container1 *)data;

    if ((conn->listener == container->listener) &&
        ((0 == container->listener_id) ||
         (conn->listener_id == container->listener_id)))
        container_push_drop(container, key, conn);

    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool close_listener(ov_io *self, int socket) {

    if (!self || (socket < 0))
        goto error;

    Connection *listener =
        ov_dict_get(self->connections, (void *)(intptr_t)socket);
    uint64_t listener_id = listener ? listener->id : 0;

    struct container1 container = (struct container1){
        .now = 0,
        .listener = socket,
        .listener_id = listener_id,
        .targets = ov_list_create(
            (ov_list_config){.item.free = ov_data_pointer_free})};

    io_enter_scope(self);

    ov_dict_for_each(self->connections, &container, search_listener);

    ov_list_for_each(container.targets, self, drop_connection);

    container.targets = ov_list_free(container.targets);

    if (!self->free_requested &&
        ((0 == listener_id) || connection_get(self, socket, listener_id)))
        ov_dict_del(self->connections, (void *)(intptr_t)socket);

    io_leave_scope(self);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void connection_file_stream_close(Connection *conn) {

    if (!conn || !conn->io_data.file_stream.active)
        return;

    if (conn->io_data.file_stream.fd >= 0)
        close(conn->io_data.file_stream.fd);

    conn->io_data.file_stream.fd = -1;
    conn->io_data.file_stream.offset = 0;
    conn->io_data.file_stream.remaining = 0;
    conn->io_data.file_stream.active = false;
    conn->io_data.file_stream.header_queued = false;

    /* What was sent while the file was streamed follows the file: its last
     * chunk is queued already. (The bytes are counted in out.bytes.) */

    ov_buffer *waiting = NULL;
    bool transfer_failed = false;

    while ((waiting = ov_list_queue_pop(conn->io_data.file_stream.behind))) {

        if (!conn->io_data.out.queue ||
            !ov_list_queue_push(conn->io_data.out.queue, waiting)) {
            waiting = ov_buffer_free(waiting);
            transfer_failed = true;
        }
    }

    if (transfer_failed && conn->io && !conn->closing)
        close_deferred(conn->io, conn);
}

/*----------------------------------------------------------------------------*/

/* Read the next chunk of an attached static-file stream into the outbound
 * queue. Returns 1 if a chunk was queued, 0 if no more data (or budget
 * exhausted), or -1 on I/O / OOM error. */
OV_IO_INTERNAL int connection_file_stream_pump(Connection *conn,
                                               size_t *budget) {

    if (!conn || !conn->io_data.file_stream.active)
        return 0;

    if (0 == conn->io_data.file_stream.remaining) {
        connection_file_stream_close(conn);
        return 0;
    }

    if (budget && (0 == *budget))
        return 0;

    size_t chunk = conn->io_data.file_stream.remaining;
    if (chunk > OV_IO_HTTP_STREAM_CHUNK)
        chunk = OV_IO_HTTP_STREAM_CHUNK;
    if (budget && (chunk > *budget))
        chunk = *budget;

    ov_buffer *buf = ov_buffer_create(chunk);
    if (!buf) {
        connection_file_stream_close(conn);
        return -1;
    }

    size_t done = 0;
    while (done < chunk) {
        ssize_t got = pread(conn->io_data.file_stream.fd, buf->start + done,
                            chunk - done,
                            conn->io_data.file_stream.offset + (off_t)done);
        if (got < 0) {
            if (EINTR == errno)
                continue;
            buf = ov_buffer_free(buf);
            connection_file_stream_close(conn);
            return -1;
        }
        if (0 == got) {
            /* File shrank unexpectedly while streaming: abort connection so
             * the peer does not receive a silently truncated body. */
            buf = ov_buffer_free(buf);
            connection_file_stream_close(conn);
            return -1;
        }
        done += (size_t)got;
    }

    buf->length = done;
    if (!ov_list_queue_push(conn->io_data.out.queue, buf)) {
        buf = ov_buffer_free(buf);
        connection_file_stream_close(conn);
        return -1;
    }

    conn->io_data.out.bytes += done;
    io_out_bytes_sync(conn->io, conn);
    conn->io_data.file_stream.offset += (off_t)done;
    conn->io_data.file_stream.remaining -= done;
    if (budget)
        *budget -= done;

    if (0 == conn->io_data.file_stream.remaining)
        connection_file_stream_close(conn);

    return 1;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool out_pending(const Connection *conn) {

    return (NULL != conn->io_data.out.buffer) ||
           !ov_list_is_empty(conn->io_data.out.queue) ||
           (conn->io_data.file_stream.active &&
            (conn->io_data.file_stream.remaining > 0));
}

/*----------------------------------------------------------------------------*/

/* Send what is queued, until the socket takes no more.
 *
 * @returns false if the connection is broken. The connection is NOT closed
 * here, the caller knows if that is to be done now or later. */
static bool stream_flush(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    size_t file_budget = OV_IO_HTTP_STREAM_BURST;

    while (true) {

        if (!conn->io_data.out.buffer) {

            conn->io_data.out.buffer =
                ov_list_queue_pop(conn->io_data.out.queue);
            conn->io_data.out.offset = 0;
        }

        if (!conn->io_data.out.buffer && conn->io_data.file_stream.active) {

            int pumped = connection_file_stream_pump(conn, &file_budget);
            if (pumped < 0)
                return false;

            if (pumped > 0) {
                conn->io_data.out.buffer =
                    ov_list_queue_pop(conn->io_data.out.queue);
                conn->io_data.out.offset = 0;
            } else if (conn->io_data.file_stream.active) {
                /* Per-tick burst reached: yield to event loop with OUT armed */
                return set_events(self, conn, true);
            }
        }

        ov_buffer *buffer = conn->io_data.out.buffer;

        if (!buffer) {

            // all sent, no more interest in outgoing readiness
            conn->io_data.out.bytes = 0;
            io_out_bytes_sync(self, conn);
            conn->out_stall_since_usec = 0;
            return set_events(self, conn, false);
        }

        if (conn->io_data.out.offset < buffer->length) {

            size_t open = buffer->length - conn->io_data.out.offset;

            int send_flags = 0;
#ifdef MSG_NOSIGNAL
            send_flags |= MSG_NOSIGNAL;
#endif
            ssize_t bytes = send(conn->socket,
                                 buffer->start + conn->io_data.out.offset, open,
                                 send_flags);

            if (bytes < 0) {

                if ((EAGAIN == errno) || (EWOULDBLOCK == errno) ||
                    (EINTR == errno))
                    return true;

                return false;
            }

            if (0 == bytes)
                return true;

            /* The socket MAY take a part only. The rest stays in front of
             * the queue: it was dropped, and a buffer of one byte was sent
             * twice. */

            conn->io_data.out.offset += (size_t)bytes;

            if (conn->io_data.out.bytes >= (size_t)bytes)
                conn->io_data.out.bytes -= (size_t)bytes;
            io_out_bytes_sync(self, conn);

            // actual socket write progress advances last_update_usec
            conn->last_update_usec = ov_time_get_current_time_usecs();
            conn->out_stall_since_usec = 0;

            if (conn->io_data.out.offset < buffer->length)
                return true;
        }

        conn->io_data.out.buffer = ov_buffer_free(conn->io_data.out.buffer);
        conn->io_data.out.offset = 0;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* An event of a connection which is closed once its output is sent.
 *
 * @returns false if the connection is to be closed now: all is sent, or
 * the peer is gone. The connection is NOT closed here. */
static bool flush_before_close(ov_io *self, Connection *conn, uint8_t events) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    /* A close with input is no reason to stop: some loops report the end
     * of the input of a peer this way (kqueue, poll of macOS), which MAY
     * read still. One without input, or after the end of the input, is. */
    if ((events & OV_EVENT_IO_ERR) ||
        ((events & OV_EVENT_IO_CLOSE) &&
         (!(events & OV_EVENT_IO_IN) || conn->io_data.in_eof)))
        return false;

    /* Input is not wanted any more, but it has to be taken: the socket
     * stays readable otherwise, and the loop called this again and again
     * without a pause for as long as the peer did not read. */
    if ((events & OV_EVENT_IO_IN) && !conn->io_data.in_eof) {

        while (true) {

            uint8_t discard[4096];
            ssize_t bytes = recv(conn->socket, discard, sizeof(discard), 0);

            if (bytes < 0) {

                if (EINTR == errno)
                    continue;

                if ((EAGAIN == errno) || (EWOULDBLOCK == errno))
                    break;

                return false;
            }

            /* The peer is done sending, but MAY wait for the output (a
             * request, then a shutdown of its write side): the flush
             * goes on. Closed here, the peer got a part of it only. */
            if (0 == bytes) {
                conn->io_data.in_eof = true;
                break;
            }

            /* With a close all of the input is taken (the peer sends no
             * more, it ends), to tell the end of the input from a peer
             * which is gone: a loop MAY report a close once only. */
            if (!(events & OV_EVENT_IO_CLOSE))
                break;
        }

        if ((events & OV_EVENT_IO_CLOSE) && !conn->io_data.in_eof)
            return false;
    }

    // a peer which is gone is found by the write
    if (!stream_flush(self, conn) || !out_pending(conn))
        return false;

    // no input any more, see set_events
    if (conn->io_data.in_eof && !set_events(self, conn, true))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool io_stream(int socket, uint8_t events, void *data) {

    ov_io *self = ov_io_cast(data);
    if (!self)
        goto error;

    timers_retry(self);

    Connection *conn =
        (Connection *)ov_dict_get(self->connections, (void *)(intptr_t)socket);

    if (!conn)
        goto error;

    const uint64_t id = conn->id;

    if (conn->closing) {

        /* An event is no activity here: last_update_usec is the time of
         * the last output the socket took, see stream_flush. */

        if (conn->lingering) {

            if (linger_event(conn, events))
                return true;

            goto close;
        }

        if (conn->close_after_flush && out_pending(conn) &&
            flush_before_close(self, conn, events))
            return true;

        if (conn->close_after_flush && !out_pending(conn) &&
            !(events & OV_EVENT_IO_ERR) && linger_start(self, conn))
            return true;

        goto close;
    }

    conn->last_update_usec = ov_time_get_current_time_usecs();

    /* What the peer sent before it closed is read first, whatever the
     * loop reports with the close: one MAY report it without IN while
     * input is unread still (kqueue: the end of the write side is an
     * event of its own, OUT|CLOSE, the one of the read filter comes
     * behind it). Closed at once, that input was lost. So a close or an
     * error is read up to the end of the input, or to an empty socket. */

    if (events & (OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR))
        events |= OV_EVENT_IO_IN;

    /* A write which fails (the peer is gone: EPIPE, ECONNRESET) is an
     * error of the connection, but what the peer sent before it went is
     * read first: closed at once, it was lost (epoll reports the end of a
     * peer which did not read as OUT|IN|CLOSE, the write comes first). */
    if ((events & OV_EVENT_IO_OUT) && !stream_flush(self, conn))
        events |= OV_EVENT_IO_IN | OV_EVENT_IO_ERR;

    if (events & OV_EVENT_IO_IN) {

        /* With a close all of the input is read, up to its end: the peer
         * is done sending, so what it sent is all there is (at most what
         * the socket buffers), and there MAY be no other event for it (a
         * loop MAY report a close once only). One read took the first
         * OV_IO_STREAM_BUFFER bytes, the rest was lost with the close
         * below. Not for a connection the callback closes: its input is
         * not wanted any more. */
        const bool all =
            (0 != (events & (OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR)));

        // the others first, the rest later (see OV_IO_INPUT_BUDGET)
        size_t calls = 0;
        bool budget = true;

        do {

            if (budget && (calls >= self->input_budget)) {

                if (defer_input(self, conn, events))
                    return true;

                budget = false;
            }

            uint8_t buffer[OV_IO_STREAM_BUFFER];

            ssize_t bytes = recv(socket, buffer, OV_IO_STREAM_BUFFER, 0);

            if (0 == bytes) {

                /* The peer is done sending, but MAY read still (a request,
                 * then a shutdown of its write side): what waits for it
                 * (the answer, the rest of a file) is sent, then the
                 * connection is closed. Closed here, the peer got a part
                 * of it only. A peer which is gone is found by the write,
                 * or by the limits of the flush. */
                if ((events & OV_EVENT_IO_ERR) || !out_pending(conn))
                    goto close;

                // with a close the peer MAY be gone: found by the write
                if (all && (!stream_flush(self, conn) || !out_pending(conn)))
                    goto close;

                conn->io_data.in_eof = true;
                close_after_flush(self, conn);

                /* (output pending: registered for it by close_after_flush,
                 * closed once it is sent; closed by a deferred action if
                 * that failed) */
                return true;
            }

            if (bytes < 0) {

                if (all && (EINTR == errno))
                    continue;

                if ((EAGAIN != errno) && (EWOULDBLOCK != errno) &&
                    (EINTR != errno))
                    goto close;

                break;
            }

            conn->established = true;

            if (conn->config.callbacks.io) {

                calls++;

                io_enter_scope(self);
                conn->config.callbacks.io(
                    conn->config.callbacks.userdata, socket, conn->domain,
                    (ov_memory_pointer){.start = buffer,
                                        .length = (size_t)bytes});
                if (io_leave_scope(self))
                    return true;

                // the callback MAY have closed the connection
                conn = connection_get(self, socket, id);
                if (!conn)
                    return true;
            }

        } while (all && !conn->closing);
    }

    /* The input above MAY have been answered with output to be sent
     * before the close, and its end is reported as a close by some loops:
     * a peer which is done sending, but reads, is not closed here. This
     * holds for an answer without a close too (keep-alive): there is no
     * next request, so the connection is closed once it is sent. */
    if ((events & OV_EVENT_IO_CLOSE) && (events & OV_EVENT_IO_IN) &&
        !(events & OV_EVENT_IO_ERR) && !conn->closing && out_pending(conn))
        close_after_flush(self, conn);

    if ((events & OV_EVENT_IO_CLOSE) && conn->closing &&
        conn->close_after_flush && out_pending(conn) &&
        flush_before_close(self, conn, events))
        return true;

    if (conn->lingering && !(events & OV_EVENT_IO_ERR))
        return true;

    if (events & (OV_EVENT_IO_CLOSE | OV_EVENT_IO_ERR))
        goto close;

    return true;

close:
    ov_dict_del(self->connections, (void *)(intptr_t)socket);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool is_tls(const Connection *conn) {

    return (conn->io_data.callback == io_stream_ssl) ||
           (conn->io_data.callback == io_stream_https);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool peer_ip_bucket(const struct sockaddr_storage *peer,
                                   char *out, size_t out_size) {

    if (!peer || !out || (out_size < INET6_ADDRSTRLEN + 4))
        return false;

    out[0] = 0;

    switch (peer->ss_family) {

    case AF_INET: {
        const struct sockaddr_in *in = (const struct sockaddr_in *)peer;
        return NULL != inet_ntop(AF_INET, &in->sin_addr, out,
                                 (socklen_t)out_size);
    }

    case AF_INET6: {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)peer;
        if (IN6_IS_ADDR_V4MAPPED(&in6->sin6_addr)) {
            struct in_addr v4 = {0};
            memcpy(&v4, &in6->sin6_addr.s6_addr[12], sizeof(v4));
            return NULL != inet_ntop(AF_INET, &v4, out, (socklen_t)out_size);
        }
        /* Bucket true IPv6 peers by /64 prefix: a single /64 allocation is
         * one peer when connections are taken for others (evict_for_peer). */
        struct in6_addr prefix = in6->sin6_addr;
        memset(&prefix.s6_addr[8], 0, 8);
        char addr[INET6_ADDRSTRLEN] = {0};
        if (!inet_ntop(AF_INET6, &prefix, addr, sizeof(addr)))
            return false;
        int n = snprintf(out, out_size, "%s/64", addr);
        return (n > 0) && ((size_t)n < out_size);
    }

    default:
        /* local sockets: single shared bucket */
        return snprintf(out, out_size, "local") > 0;
    }
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool peer_net_bucket(const struct sockaddr_storage *peer,
                                    char *out, size_t out_size) {

    /* The network of an IPv6 peer: its /48. Anybody gets a /48 (65536 /64
     * peers) for free: with one connection of each /64 all connections
     * were taken, none of them given up for a new peer (a peer gives up
     * one only with more than the new one). Who has all connections is
     * told by the /48 then. Empty for any other peer (its IP is its
     * network). */

    if (!peer || !out || (out_size < INET6_ADDRSTRLEN + 8))
        return false;

    out[0] = 0;

    if (AF_INET6 != peer->ss_family)
        return true;

    const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)peer;
    if (IN6_IS_ADDR_V4MAPPED(&in6->sin6_addr))
        return true;

    struct in6_addr prefix = in6->sin6_addr;
    memset(&prefix.s6_addr[6], 0, 10);
    char addr[INET6_ADDRSTRLEN] = {0};
    if (!inet_ntop(AF_INET6, &prefix, addr, sizeof(addr)))
        return false;

    int n = snprintf(out, out_size, "net:%s/48", addr);
    return (n > 0) && ((size_t)n < out_size);
}

/*----------------------------------------------------------------------------*/

static const char *conn_net(const Connection *conn) {

    return conn->net_bucket[0] ? conn->net_bucket : conn->ip_bucket;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL uint64_t ip_bucket_count(ov_io *self, const char *bucket) {

    if (!self || !self->ip_counts || !bucket || (0 == bucket[0]))
        return 0;

    uint64_t *count = ov_dict_get(self->ip_counts, bucket);
    return count ? *count : 0;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool ip_bucket_inc(ov_io *self, const char *bucket) {

    if (!self || !self->ip_counts || !bucket || (0 == bucket[0]))
        return false;

    uint64_t *count = ov_dict_get(self->ip_counts, bucket);
    if (count) {
        (*count)++;
        self->evict_gen++;
        return true;
    }

    char *key = ov_string_dup(bucket);
    count = calloc(1, sizeof(uint64_t));
    if (!key || !count) {
        free(key);
        free(count);
        return false;
    }

    *count = 1;
    if (!ov_dict_set(self->ip_counts, key, count, NULL)) {
        free(key);
        free(count);
        return false;
    }

    self->evict_gen++;
    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void ip_bucket_dec(ov_io *self, const char *bucket) {

    if (!self || !self->ip_counts || !bucket || (0 == bucket[0]))
        return;

    uint64_t *count = ov_dict_get(self->ip_counts, bucket);
    if (!count)
        return;

    self->evict_gen++;

    if (*count > 1) {
        (*count)--;
        return;
    }

    ov_dict_del(self->ip_counts, bucket);
}

/*----------------------------------------------------------------------------*/

struct evict_search {

    ov_io *io;
    uint64_t own_count;
    uint64_t min_count;
    bool is_local;
    bool lingering;
    bool established;
    uint64_t count;
    uint64_t last_update_usec;
    int socket;
    uint64_t id;
};

static bool find_evictable(const void *key, void *val, void *data) {

    UNUSED(key); // the fd, 0 is one
    if (!val)
        return true;

    Connection *conn = (Connection *)val;
    struct evict_search *search = (struct evict_search *)data;

    /* A connection which lingers has its answer, only its end is waited for:
     * it is the first one to be given up, whoever it is of. Skipped as the
     * others which are closing, they kept all new peers out.
     *
     * One which is closed once its output is sent is as any other: a peer which
     * reads slowly kept it for a minute and more, whoever else waited. */
    const bool lingering = conn->lingering;
    const bool gone = conn->closing && !conn->close_after_flush;

    if (!conn->counted_ip ||
        (!lingering &&
         (gone || conn->authenticated || conn->tls.peer_verified)))
        return true;

    /* Exempt LOCAL Unix domain sockets from being evicted by external TCP/TLS
     * connection floods. */
    if (!lingering && !search->is_local &&
        ((LOCAL == conn->config.socket.type) ||
         (AF_UNIX == conn->peer.ss_family)))
        return true;

    uint64_t count = ip_bucket_count(search->io, conn_net(conn));
    const bool stale_unestablished =
        !conn->established && (0 == search->own_count) && (count >= 1);
    if (!lingering && !stale_unestablished && (count < search->min_count))
        return true;

    /* Prefer evicting unestablished (pre-TLS / pre-HTTP) connections over
     * established sessions so raw TCP connects cannot displace active users. */
    bool better = false;
    if (-1 == search->socket) {
        better = true;
    } else if (lingering != search->lingering) {
        better = lingering;
    } else if (!conn->established && search->established) {
        better = true;
    } else if (conn->established == search->established) {
        if ((count > search->count) ||
            ((count == search->count) &&
             (conn->last_update_usec < search->last_update_usec)))
            better = true;
    }

    if (better) {
        search->lingering = lingering;
        search->established = conn->established;
        search->count = count;
        search->last_update_usec = conn->last_update_usec;
        search->socket = conn->socket;
        search->id = conn->id;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool evict_for_peer(ov_io *self, const char *bucket,
                                   const char *net) {

    /* All connections taken: the peer gets the one of the peer with the
     * most of them (unestablished connections first, then longest idle),
     * if that peer has more than the new one would have. One which lingers
     * (see linger_start) is taken first, from any peer. Refused were all
     * new peers, when a few peers took all of them. A connection of a
     * peer which logged in (ov_io_set_authenticated) is not taken: whoever
     * has many addresses must not push the users of one (NAT) out. Peers
     * are told by their network here: an IPv6 /48 (see peer_net_bucket). */

    const bool is_local = (bucket && (0 == strcmp(bucket, "local")));

    if (net && net[0])
        bucket = net;

    uint64_t own = ip_bucket_count(self, bucket);
    uint64_t min_count = own + 2;
    uint64_t now = ov_time_get_current_time_usecs();

    /* O(1) fast-path rejections to prevent O(N) CPU DoS during accept floods:
     * skip scanning when no lingering connections exist and either this peer
     * holds all connections, min_count exceeds total accepted connections
     * (with own > 0), or an equivalent/lower scan already failed in this
     * state generation within the last second. */
    if (0 == self->lingering_connections) {
        if (own >= self->accepted_connections)
            return false;
        if ((own > 0) && (min_count > self->accepted_connections))
            return false;
        if (!is_local && (self->evict_fail_gen == self->evict_gen) &&
            (min_count >= self->evict_fail_min_count) &&
            (now >= self->evict_fail_usec) &&
            ((now - self->evict_fail_usec) < 1000000ULL))
            return false;
    }

    struct evict_search search = {.io = self,
                                  .own_count = own,
                                  .min_count = min_count,
                                  .is_local = is_local,
                                  .established = true,
                                  .count = 0,
                                  .last_update_usec = UINT64_MAX,
                                  .socket = -1};

    ov_dict_for_each(self->connections, &search, find_evictable);

    if (-1 == search.socket) {
        if ((0 == self->lingering_connections) && !is_local) {
            if ((self->evict_fail_gen != self->evict_gen) ||
                (min_count < self->evict_fail_min_count)) {
                self->evict_fail_gen = self->evict_gen;
                self->evict_fail_min_count = min_count;
                self->evict_fail_usec = now;
            }
        }
        return false;
    }

    Connection *victim = connection_get(self, search.socket, search.id);
    if (!victim)
        return false;

    ov_log_info("%s all connections taken, closing %i of %s (%" PRIu64
                " connections) for a connection of %s (%" PRIu64 ")",
                self->config.name, victim->socket, conn_net(victim),
                search.count, bucket, own);

    io_enter_scope(self);
    peer_reason(victim, OV_IO_PEER_REASON_EVICTED);
    ov_dict_del(self->connections, (void *)(intptr_t)search.socket);
    bool freed = self->free_requested;
    bool room = !freed &&
                (self->accepted_connections < self->config.limits.max_connections);
    io_leave_scope(self);

    return room;
}

/*----------------------------------------------------------------------------*/

/* A peer which is gone without closing is noticed after 40 seconds: the host
 * of a service which lost its network was connected forever, and the other
 * side never connected again. */
#define KEEPALIVE_IDLE_SEC 20
#define KEEPALIVE_INTERVAL_SEC 5
#define KEEPALIVE_COUNT 4

static void set_tcp_options(int socket) {

    if (!ov_socket_set_keepalive(socket, KEEPALIVE_IDLE_SEC,
                                 KEEPALIVE_INTERVAL_SEC, KEEPALIVE_COUNT))
        ov_log_warning("no keepalive at socket %i", socket);

    /* Small messages are sent at once: one behind another waited for the
     * (delayed) acknowledgement of the first one, up to 200 ms */
    if (!ov_socket_disable_nagl(socket))
        ov_log_warning("no TCP_NODELAY at socket %i", socket);
}

/*----------------------------------------------------------------------------*/

static bool listener_emfile_resume(uint32_t timer, void *data) {

    Connection *conn = (Connection *)data;
    if (!conn || !conn->io)
        return false;

    OV_ASSERT(timer == conn->timer_id);
    UNUSED(timer);

    conn->timer_id = OV_TIMER_INVALID;
    ov_event_loop_reserve_spare_fd();
    conn->io_data.in_paused = false;
    set_events(conn->io, conn, false);
    return true;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL Connection *accept_stream_base(
    ov_io *self, Connection *listener, int socket,
    bool (*callback)(int socket, uint8_t events, void *userdata)) {

    OV_ASSERT(self);
    OV_ASSERT(listener);
    OV_ASSERT(callback);

    int nfd = -1;

    // to be told that the socket is closed: it was told that it is accepted
    ov_io_socket_config told = {0};

    io_enter_scope(self);

    struct sockaddr_storage sa = {0};
    socklen_t sa_len = sizeof(sa);

#if (defined(__linux__) || defined(__FreeBSD__)) && defined(SOCK_CLOEXEC) && \
    defined(SOCK_NONBLOCK)
    nfd = accept4(socket, (struct sockaddr *)&sa, &sa_len,
                  SOCK_CLOEXEC | SOCK_NONBLOCK);
#else
    nfd = accept(socket, (struct sockaddr *)&sa, &sa_len);
#endif
    if (nfd < 0) {
        if ((EMFILE == errno) || (ENFILE == errno)) {
            ov_event_loop_reserve_spare_fd();
            ov_event_loop_drain_emfile_accept(socket);

            /* If the listener still has a pending connection (e.g. spare FD
             * unavailable or sustained flood under FD exhaustion), pause
             * OV_EVENT_IO_IN briefly to avoid a 100% CPU spin-loop. */
            struct pollfd pfd = {.fd = socket, .events = POLLIN};
            if ((1 == poll(&pfd, 1, 0)) && (pfd.revents & POLLIN) &&
                (OV_TIMER_INVALID == listener->timer_id)) {

                listener->timer_id = ov_event_loop_timer_set(
                    self->config.loop, OV_IO_EMFILE_BACKOFF_USEC, listener,
                    listener_emfile_resume);

                if (OV_TIMER_INVALID != listener->timer_id) {
                    listener->io_data.in_paused = true;
                    if (!set_events(self, listener, false)) {
                        ov_event_loop_timer_unset(self->config.loop,
                                                  listener->timer_id, NULL);
                        listener->timer_id = OV_TIMER_INVALID;
                        listener->io_data.in_paused = false;
                    }
                }
            }
        }
        goto error;
    }

#if !(defined(__linux__) || defined(__FreeBSD__)) || !defined(SOCK_CLOEXEC) || \
    !defined(SOCK_NONBLOCK)
    // (no connection is handed on to a process which is started)
    if (-1 == fcntl(nfd, F_SETFD, FD_CLOEXEC)) {
        ov_log_error("Failed to set FD_CLOEXEC at accepted socket %i", nfd);
        goto error;
    }

    if (!ov_socket_ensure_nonblocking(nfd))
        goto error;
#endif

    set_socket_nosigpipe(nfd);

    if ((AF_INET == sa.ss_family) || (AF_INET6 == sa.ss_family))
        set_tcp_options(nfd);

    char bucket[64] = {0};
    if (!peer_ip_bucket(&sa, bucket, sizeof(bucket)))
        goto error;

    char net[64] = {0};
    if (!peer_net_bucket(&sa, net, sizeof(net)))
        goto error;

    uint64_t listener_id = listener->id;

    if ((self->config.limits.max_connections_per_ip > 0) &&
        (ip_bucket_count(self, bucket) >=
         self->config.limits.max_connections_per_ip)) {
        ov_log_info("%s refused a connection from %s: per-IP limit %" PRIu64
                    " reached",
                    self->config.name, bucket,
                    self->config.limits.max_connections_per_ip);
        peer_tell(self, OV_IO_PEER_REFUSED, NULL, &sa,
                  OV_IO_PEER_REASON_IP_LIMIT);
        goto error;
    }

    /* No default limit for one peer: protected by fail2ban (professional
     * edition). Only the global limit counts unless max_connections_per_ip is
     * configured, see evict_for_peer. */

    if (self->accepted_connections >= self->config.limits.max_connections) {

        if (!evict_for_peer(self, bucket, net)) {
            if (!self->free_requested) {
                ov_log_info("%s refused a connection: global limit %" PRIu64
                            " reached",
                            self->config.name,
                            self->config.limits.max_connections);
                peer_tell(self, OV_IO_PEER_REFUSED, NULL, &sa,
                          OV_IO_PEER_REASON_CONNECTION_LIMIT);
            }
            goto error;
        }

        // (a close callback of the one evicted MAY have closed the listener)
        if (self->free_requested)
            goto error;
        listener = connection_get(self, socket, listener_id);
        if (!listener)
            goto error;
    }

    ov_io_socket_config listener_config = listener->config;
    ov_io_https_config listener_https = listener->https;

    if (NULL != listener_config.callbacks.accept) {

        // refused: the socket was left open
        if (!listener_config.callbacks.accept(
                listener_config.callbacks.userdata, socket, nfd))
            goto error;

        told = listener_config;
    }

    // Re-validate listener in case accept callback closed it (prevent UAF).
    if (self->free_requested || !connection_get(self, socket, listener_id))
        goto error;

    Connection *conn = connection_create(self, nfd, callback);
    if (!conn) goto error;

    // closed with the connection from here on
    nfd = -1;

    conn->type = OV_IO_CONNECTION;
    conn->listener = socket;
    conn->listener_id = listener_id;
    conn->peer = sa;
    conn->config = listener_config;
    conn->config.auto_reconnect = false;
    conn->https = listener_https;

    if (ip_bucket_inc(self, bucket)) {
        if (net[0] && !ip_bucket_inc(self, net)) {
            ip_bucket_dec(self, bucket);
            ov_dict_del(self->connections, (void *)(intptr_t)conn->socket);
            goto error;
        }
        snprintf(conn->ip_bucket, sizeof(conn->ip_bucket), "%s", bucket);
        snprintf(conn->net_bucket, sizeof(conn->net_bucket), "%s", net);
        conn->counted_ip = true;
        self->accepted_connections++;
        self->evict_gen++;
    } else {
        ov_dict_del(self->connections, (void *)(intptr_t)conn->socket);
        goto error;
    }

    if (!set_events(self, conn, false)) {

        ov_dict_del(self->connections, (void *)(intptr_t)conn->socket);
        goto error;
    }

    conn->peer_accepted = true;
    peer_tell(self, OV_IO_PEER_ACCEPTED, conn, NULL, OV_IO_PEER_REASON_NONE);

    io_leave_scope(self);
    return conn;

error:
    if (-1 != nfd) {

        int closed_nfd = nfd;
        close(nfd);
        nfd = -1;

        if (told.callbacks.close)
            told.callbacks.close(told.callbacks.userdata, closed_nfd);
    }
    io_leave_scope(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool accept_stream(int socket, uint8_t events, void *data) {

    ov_io *self = ov_io_cast(data);
    if (!self)
        goto error;

    Connection *listener_conn =
        (Connection *)ov_dict_get(self->connections, (void *)(intptr_t)socket);

    if (!listener_conn)
        goto error;

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {
        close_listener(self, socket);
        goto done;
    }

    if (!(events & OV_EVENT_IO_IN))
        goto error;

    Connection *conn =
        accept_stream_base(self, listener_conn, socket, io_stream);

    if (!conn)
        goto error;

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* conn, which was not reported to anybody yet, failed: it is closed, and
 * queued for a reconnect. Within a call of the user of the io (deferred) that
 * is done by the loop, as the close callback is not to run within the call. */
static void client_connection_failed(ov_io *self, Connection *conn,
                                     const ov_io_socket_config *config,
                                     bool deferred) {

    const int socket = conn->socket;

    if (deferred) {

        // nothing of it is delivered any more
        conn->closing = true;
        conn->close_after_flush = false;
        ov_event_loop_unset(self->config.loop, socket, NULL);

        if (defer(self, conn, OV_IO_DEFERRED_CLOSE))
            return;

        // not possible: closed without the callback
        conn->config.auto_reconnect = false;
        conn->config.callbacks = (ov_io_callback){0};
    }

    ov_dict_del(self->connections, (void *)(intptr_t)socket);

    if (deferred && config->auto_reconnect)
        queue_reconnect(self, config);
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL int register_client_connection(ov_io *self, int socket,
                                      ov_io_socket_config config,
                                      bool defer_connected) {

    bool (*io)(int socket, uint8_t events, void *data) = NULL;

    if (!self || (socket < 0))
        goto error;

    switch (config.socket.type) {

    case TCP:
    case LOCAL:
        io = io_stream;
        break;
    case TLS:
        io = io_stream_ssl;
        break;
    default:
        ov_log_error("Socket type unsupported.");
        goto unconnected;
    }

    if (!config.callbacks.io)
        goto unconnected;

    if (!ov_socket_ensure_nonblocking(socket))
        goto unconnected;

    set_socket_nosigpipe(socket);

    if (LOCAL != config.socket.type)
        set_tcp_options(socket);

    Connection *conn = connection_create(self, socket, io);
    if (!conn)
        goto unconnected;

    // closed, and queued for a reconnect, with the connection from here on

    const uint64_t id = conn->id;

    conn->type = OV_IO_CLIENT_CONNECTION;
    conn->config = config;

    if (TLS == config.socket.type) {

        if (!init_ssl_client(self, conn)) {
            client_connection_failed(self, conn, &config, defer_connected);
            goto error;
        }

    } else {

        conn->established = true;
    }

    if (!set_events(self, conn, conn->io_data.out_enabled)) {

        client_connection_failed(self, conn, &config, defer_connected);
        goto error;
    }

    if (config.callbacks.connected) {

        if (defer_connected) {

            if (!defer(self, conn, OV_IO_DEFERRED_CONNECTED)) {
                client_connection_failed(self, conn, &config, true);
                goto error;
            }

        } else {

            io_enter_scope(self);
            config.callbacks.connected(config.callbacks.userdata, socket);
            bool alive =
                !self->free_requested && (NULL != connection_get(self, socket, id));
            io_leave_scope(self);

            // closed by the callback
            if (!alive)
                goto error;
        }
    }

    return socket;

unconnected:

    close(socket);

    if (config.auto_reconnect)
        queue_reconnect(self, &config);

error:
    return -1;
}

/*----------------------------------------------------------------------------*/

static bool sockaddr_is_loopback(const struct sockaddr_storage *sa) {

    if (!sa)
        return false;

    if (AF_INET == sa->ss_family) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)sa;
        uint32_t addr = ntohl(in->sin_addr.s_addr);
        return (addr >> 24) == 127U;
    }

    if (AF_INET6 == sa->ss_family) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)sa;
        return IN6_IS_ADDR_LOOPBACK(&in6->sin6_addr);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Connect what is connected without waiting for anybody, called by the thread
 * of the event loop: LOCAL sockets and numeric loopback addresses. Nothing is
 * sent to any other host, the threads look up and connect it.
 *
 * @param at_once set to true if the connection was not opened, but is to be
 * handed to the threads now: it was not tried, or the peer was busy */
OV_IO_INTERNAL int connect_nonblocking_fast(ov_socket_configuration config,
                                            bool *at_once) {

    OV_ASSERT(at_once);

    *at_once = false;

    if (LOCAL == config.type) {

        ov_socket_error error = {0};
        int local = ov_socket_connect_nonblocking_local(config.host, &error);

        // the backlog of the peer is full
        *at_once = (-1 == local) && (EAGAIN == error.err);
        if (local >= 0)
            set_socket_nosigpipe(local);
        return local;
    }

    struct sockaddr_storage sa = {0};
    socklen_t sa_len = 0;

    if (!ov_socket_resolve_numeric(config.host, config.port, &sa, &sa_len, NULL,
                                   0) ||
        !sockaddr_is_loopback(&sa)) {
        *at_once = true;
        return -1;
    }

    bool in_progress = false;
    int fd = ov_socket_connect_nonblocking_literal(config, &in_progress, NULL);
    if (fd < 0)
        return -1;

    if (!in_progress) {
        set_socket_nosigpipe(fd);
        return fd;
    }

    /* Wait briefly (<= 5 ms) for the SYN/ACK of the own host, or an
     * immediate ECONNREFUSED. */

    struct pollfd pfd = {.fd = fd, .events = POLLOUT};
    int pr = -1;
    do {
        pr = poll(&pfd, 1, OV_IO_LOOPBACK_WAIT_MSEC);
    } while ((pr < 0) && (EINTR == errno));

    int so_error = -1;
    socklen_t len = sizeof(so_error);
    if ((1 == pr) &&
        (0 == getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len)) &&
        (0 == so_error)) {
        set_socket_nosigpipe(fd);
        return fd;
    }

    close(fd);
    return -1;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL bool io_send(ov_io *self, Connection *conn, ov_memory_pointer buffer){

    /* The connection is never closed (and conn never freed) within this
     * function: a connection which is broken, or whose peer does not read,
     * is closed when the caller returned to the event loop. */

    OV_ASSERT(self);
    OV_ASSERT(conn);

    if (conn->closing)
        goto error;

    if (0 == buffer.length)
        return true;

    if (!buffer.start)
        goto error;

    /* The peer does not read: what was sent to it was queued without
     * limit. A send is refused once more than the limit is waiting (a
     * single buffer MAY be larger than the limit), and the connection
     * closed, as a part of the stream is missing for the peer. */

    uint64_t send_limit = self->config.limits.max_send_queue_bytes;
    if ((conn->io_data.out.bytes > send_limit) ||
        ((conn->io_data.out.bytes > 0) &&
         ((buffer.length > send_limit) ||
          (conn->io_data.out.bytes > send_limit - buffer.length)))) {

        ov_log_error("%zu bytes waiting to be sent at socket %i (+%zu), the peer "
                     "does not read - closing",
                     conn->io_data.out.bytes, conn->socket, buffer.length);
        goto broken;
    }

    uint64_t total_limit = self->config.limits.max_total_buffer_bytes;
    if ((total_limit > 0) &&
        ((buffer.length > total_limit) ||
         (self->total_out_bytes > total_limit - buffer.length))) {
        io_out_bytes_recompute(self);
        if ((buffer.length > total_limit) ||
            (self->total_out_bytes > total_limit - buffer.length)) {
            ov_log_error("global send buffer limit %" PRIu64
                         " reached (%zu + %zu) at socket %i - closing",
                         total_limit, self->total_out_bytes, buffer.length,
                         conn->socket);
            goto broken;
        }
    }

    size_t max = OV_IO_SEND_CHUNK_DEFAULT;

    int send_buffer_size = ov_socket_get_send_buffer_size(conn->socket);
    if (send_buffer_size > OV_IO_SEND_CHUNK_DEFAULT)
        max = (size_t)send_buffer_size;

    /* A file is streamed and its header is queued: the buffer waits until
     * the file is sent (connection_file_stream_close), it is the answer of
     * a pipelined request and MUST NOT be sent within the body. */

    ov_list *queue = conn->io_data.out.queue;

    if (conn->io_data.file_stream.active &&
        conn->io_data.file_stream.header_queued) {

        if (!conn->io_data.file_stream.behind)
            conn->io_data.file_stream.behind = ov_linked_list_create(
                (ov_list_config){.item.free = ov_buffer_free});

        queue = conn->io_data.file_stream.behind;
        if (!queue)
            goto broken;
    }

    const uint8_t *ptr = buffer.start;
    size_t open = buffer.length;

    while (open > 0) {

        size_t len = (open > max) ? max : open;

        ov_buffer *temp = ov_buffer_create(len);
        if (!temp)
            goto broken;

        if (!ov_buffer_set(temp, ptr, len) ||
            !ov_list_queue_push(queue, temp)) {

            temp = ov_buffer_free(temp);
            goto broken;
        }

        conn->io_data.out.bytes += len;
        io_out_bytes_sync(self, conn);

        open -= len;
        ptr += len;
    }

    if (is_tls(conn)) {

        // sent when the handshake is done, see tls_handshake
        if (!conn->tls.handshaked)
            return true;

    } else {

        // see check_connection_timeout
        conn->established = true;
    }

    /* Ensure outgoing readiness listening */

    if (!set_events(self, conn, true)) {

        ov_log_error("Failed to set SEND in IO");
        goto broken;
    }

    /* Send now what the socket takes */

    if (is_tls(conn)) {

        // progress counts within, as for plain TCP
        if (!tls_flush(self, conn))
            goto broken;
        io_out_bytes_sync(self, conn);

    } else {

        if (!stream_flush(self, conn))
            goto broken;
    }

    if (out_pending(conn) && (0 == conn->out_stall_since_usec)) {
        conn->out_stall_since_usec = ov_time_get_current_time_usecs();
        conn->out_stall_bytes = conn->io_data.out.bytes;
        conn->out_stall_file_remaining = conn->io_data.file_stream.active
                                             ? conn->io_data.file_stream.remaining
                                             : 0;
    }

    return true;

broken:

    /* A part of buffer MAY be queued, the stream of the peer is broken */
    close_deferred(self, conn);

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL void connection_input_compact(Connection *conn) {

    /* The messages (frames) before in.offset are processed: the rest of
     * the input is moved to its start, once for all the messages of an
     * input. */

    ov_buffer *in = conn->io_data.in.buffer;
    size_t offset = conn->io_data.in.offset;

    conn->io_data.in.offset = 0;

    if (!in || (0 == offset))
        return;

    if (offset >= in->length) {
        conn->io_data.in.buffer = ov_buffer_free(in);
        return;
    }

    memmove(in->start, in->start + offset, in->length - offset);
    memset(in->start + in->length - offset, 0, offset);
    in->length -= offset;
}
