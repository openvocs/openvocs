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
        @file           ov_app_io.c
        @author         Markus Töpfer

        @date           2026-11-06

        JSON stream framing, connection scheduling, worker threads, event dispatch and socket/WebSocket IO.

        ------------------------------------------------------------------------
*/
#include "ov_app_internal.h"

#include "../include/ov_event_cc.h"

#include <sched.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      STREAMING JSON PARSER (ov_value)
 *
 *      ------------------------------------------------------------------------
 */

void *ov_app_i_input_free(void *data) {

    Input *self = data;
    if (!self) return NULL;

    if (self->bytes && self->bytes->start && (0 < self->bytes->length)) {
        ov_arch_explicit_bzero(self->bytes->start, self->bytes->length);
    }

    if (self->event) {
        ov_value *par = ov_value_api_get_parameter(self->event);
        wipe_value_secret(par, "password");
        wipe_value_secret(par, "session");
    }

    self->bytes = ov_buffer_free(self->bytes);
    self->event = ov_value_free(self->event);
    self->auth.request = ov_value_free(self->auth.request);
    self = ov_data_pointer_free(self);
    return NULL;
}



/* The result of a password check which is still queued when the connection
 * goes: nobody processes it, but the login it ends was begun at the throttle
 * and a rejected one is a failure of the peer. Freed only, the check counted
 * as in work until the throttle forgot it, and closing skipped the count. */
static bool end_queued_login(void *item, void *data) {

    Input *input = item;
    Connection *conn = data;

    if (input && input->auth.request)
        ov_app_i_login_end_dropped(conn->app, input->auth.request,
                                   input->auth.result);
    return true;
}

/*----------------------------------------------------------------------------*/

Connection *ov_app_i_connection_free(Connection *self) {

    if (!self) return NULL;

    if (self->app && self->inputs)
        ov_list_for_each(self->inputs, self, end_queued_login);

    self->inputs = ov_list_free(self->inputs);
    self->buffer = ov_value_json_stream_free(self->buffer);

    while (self->first_event) {
        Input *event = self->first_event;
        self->first_event = event->next;
        ov_app_i_input_free(event);
    }

    self->domain = ov_data_pointer_free(self->domain);
    self->login.user = ov_data_pointer_free(self->login.user);
    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

Connection *ov_app_i_connection_create(ov_app *app, int socket, uint64_t id,
                                     const char *domain) {

    Connection *self = calloc(1, sizeof(Connection));
    if (!self) return NULL;

    self->app = app;
    self->socket = socket;
    self->id = id;

    if (domain) self->domain = ov_string_dup(domain);

    ov_socket_data remote = {0};
    if ((socket >= 0) && ov_socket_get_data(socket, NULL, &remote) &&
        (0 != remote.host[0])) {
        snprintf(self->peer_ip, sizeof(self->peer_ip), "%s", remote.host);
        self->peer_port = remote.port;
    }

    self->inputs = ov_list_create((ov_list_config){.item.free = ov_app_i_input_free});

    if (!self->inputs || (domain && !self->domain))
        return ov_app_i_connection_free(self);

    return self;
}

/*----------------------------------------------------------------------------*/

/* Removed from the dict, which is locked. A worker, which still has the
 * connection, frees it. */
void *ov_app_i_connection_removed(void *data) {

    Connection *self = data;
    if (!self) return NULL;

    self->closed = true;
    if (!self->scheduled) self = ov_app_i_connection_free(self);
    return NULL;
}



uint64_t ov_app_i_connection_id_unlocked(ov_app *self, int socket) {

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);
    return conn ? conn->id : 0;
}

/*----------------------------------------------------------------------------*/

/* Id of the connection this thread works for, or the current one of socket */
uint64_t ov_app_i_connection_id(ov_app *self, int socket) {

    if ((ov_app_i_context.app == self) && (ov_app_i_context.socket == socket))
        return ov_app_i_context.connection;

    if (in_loop_thread(self))
        return ov_io_get_connection_id(self->config.io, socket);

    if (!lock(&self->connections.lock))
        return 0;
    uint64_t id = ov_app_i_connection_id_unlocked(self, socket);
    unlock(&self->connections.lock);
    return id;
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_connection_is_open(ov_app *self, int socket, uint64_t id) {

    if (!self->connections.lock_init) return !self->config.io;
    if (!lock(&self->connections.lock)) return false;

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);

    bool open = false;
    if (0 != id) {
        open = conn && (id == conn->id);
    } else {
        /* Synthetic non-IO sockets (id == 0) must never match a real IO
         * connection that subsequently took over the socket FD (conn->id != 0). */
        open = (!conn || (0 == conn->id));
    }

    unlock(&self->connections.lock);
    return open;
}

/*----------------------------------------------------------------------------*/

/* Get the connection of a socket, to be called with the lock held.
 * A connection not seen yet starts without data, whatever was stored for the
 * socket before. */
Connection *ov_app_i_connection_get_unlocked(ov_app *self, int socket,
                                           uint64_t id) {

    Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);

    if (conn && (conn->id == id)) return conn;

    // closed meanwhile. New connections are found by the event loop only.
    if (!in_loop_thread(self)) return NULL;

    const char *domain = ov_io_get_socket_domain(self->config.io, socket);

    conn = ov_app_i_connection_create(self, socket, id, domain);
    if (!conn) return NULL;

    conn->accepted = (0 != id) && ov_io_is_accepted(self->config.io, socket, id);

    if (0 != id) ov_app_i_drop_socket_data(self, socket);

    if (!ov_dict_set(self->connections.dict, (void *)(intptr_t)socket, conn,
                     NULL))
        conn = ov_app_i_connection_free(conn);

    return conn;
}

/*----------------------------------------------------------------------------*/

static void connection_closed(ov_app *self, int socket) {

    if (lock(&self->connections.lock)) {
        ov_dict_del(self->connections.dict, (void *)(intptr_t)socket);
        ov_app_i_drop_socket_data(self, socket);
        unlock(&self->connections.lock);
    }
    ov_auth_throttle_connection_closed(self->throttle, socket);
    ov_app_i_peer_closed(self, socket);
}

/*----------------------------------------------------------------------------*/

#define SCHEDULE_MAX_ATTEMPTS 10

static ov_thread_message *wake_message_free(ov_thread_message *msg) {

    if (msg) atomic_store(&((WakeMessage *)msg)->used, false);
    return NULL;
}

/* There is a free one: see WakeMessage */
static WakeMessage *wake_message_get(ov_app *self) {

    for (size_t i = 0; i < OV_APP_MAX_THREADS; ++i) {

        WakeMessage *msg = &self->ready.wake[i];
        if (atomic_exchange(&msg->used, true)) continue;

        msg->public = (ov_thread_message){
            .magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES,
            .type = APP_MSG_INPUT,
            .free = wake_message_free,
        };
        return msg;
    }

    return NULL;
}

/* The caller counted one more of ready.workers.
 *
 * Nothing is processed here, whatever fails: the caller of ov_app_push may
 * hold a lock which the callbacks of the events take, or be the event loop,
 * which has no time for them. */
static void wake_worker(ov_app *self) {

    WakeMessage *msg = wake_message_get(self);

    for (size_t i = 0; msg && (i < SCHEDULE_MAX_ATTEMPTS); ++i) {

        if (ov_thread_loop_send_message(self->tloop, &msg->public,
                                        OV_RECEIVER_THREAD))
            return;

        /* (a busy queue: the workers get the processor to take from it,
         * all attempts at once failed for the same reason) */
        sched_yield();
    }

    /* what is ready is processed by the other workers, or by the one
     * ov_app_i_ready_sweep wakes */
    ov_log_error("Failed to wake a worker, tried again");
    if (msg) wake_message_free(&msg->public);

    if (!lock(&self->connections.lock)) return;
    self->ready.workers--;
    unlock(&self->connections.lock);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_ready_sweep(void *app) {

    ov_app *self = ov_app_cast(app);
    if (!self || !self->tloop || !lock(&self->connections.lock)) return;

    const bool wake = self->ready.first && !self->ready.stop &&
                      (0 == self->ready.workers);

    if (wake) self->ready.workers++;

    unlock(&self->connections.lock);

    if (wake) wake_worker(self);
}

/*----------------------------------------------------------------------------*/

/* Hand the connection, which is marked as scheduled, to the workers.
 *
 * The connections are NOT queued within the thread loop, which refuses a
 * message when its queue is full. The messages just wake the workers, there is
 * one for each at most. */
static void connection_schedule(Connection *conn) {

    ov_app *self = conn->app;

    if (!lock(&self->connections.lock))
        return;

    conn->next_ready = NULL;

    if (self->ready.last) {
        self->ready.last->next_ready = conn;
    } else {
        self->ready.first = conn;
    }

    self->ready.last = conn;

    bool wake = !self->ready.stop &&
                (self->ready.workers < self->config.limits.threads);

    if (wake) self->ready.workers++;

    unlock(&self->connections.lock);

    if (wake) wake_worker(self);
}

/*----------------------------------------------------------------------------*/

Connection *ov_app_i_ready_pop_unlocked(ov_app *self) {

    Connection *conn = self->ready.first;
    if (!conn) return NULL;

    self->ready.first = conn->next_ready;
    if (!self->ready.first) self->ready.last = NULL;

    conn->next_ready = NULL;
    return conn;
}

/*----------------------------------------------------------------------------*/

static bool connection_process(Connection *conn);

/* Queue input of a connection. On success the input is taken. */
bool ov_app_i_connection_push(ov_app *self, int socket, uint64_t id,
                            Input *input) {

    bool ok = false;
    bool schedule = false;
    size_t bytes = input->bytes ? input->bytes->length : 0;

    if (!lock(&self->connections.lock))
        return false;

    Connection *conn = ov_app_i_connection_get_unlocked(self, socket, id);

    size_t max_bytes = self->config.limits.max_connection_bytes
                           ? self->config.limits.max_connection_bytes
                           : OV_APP_DEFAULT_MAX_CONNECTION_BYTES;

    // the result of a login is always taken, there is one at most
    if (conn &&
        (input->auth.request || (ov_list_count(conn->inputs) <
                                 self->config.limits.connection_inputs)) &&
        (bytes <= max_bytes) && (conn->pending_bytes <= max_bytes - bytes) &&
        ov_list_queue_push(conn->inputs, input)) {

        ok = true;
        conn->pending_bytes += bytes;

        schedule = !conn->scheduled;
        conn->scheduled = true;
    }

    unlock(&self->connections.lock);

    if (!schedule) return ok;

    // not freed while scheduled

    if (self->config.events_in_loop) {
        while (connection_process(conn)) {}
    } else {
        connection_schedule(conn);
    }

    return ok;
}

/*----------------------------------------------------------------------------*/
/*----------------------------------------------------------------------------*/



/* Tell those who subscribed to the event, which was processed */
static void process_subscriptions(const Subscription *list, const char *event,
                                  int socket, const ov_value *msg) {

    ov_value *copy = NULL;

    for (; list; list = list->next) {

        if (0 != strcmp(list->name, event)) continue;

        // without the secrets, which are up to the event itself
        if (!copy) {
            ov_value *sanitized = ov_auth_sanitize_request(msg);
            copy = sanitized ? ov_event_cc_redact(sanitized) : NULL;
            ov_value_free(sanitized);
        }

        if (!copy) {
            ov_log_error("failed to tell the subscribers of %s", event);
            return;
        }

        list->callback(list->userdata, event, socket, copy);
    }

    ov_value_free(copy);
}

/*----------------------------------------------------------------------------*/

static void process_event(ov_app *self, Connection *conn,
                          const ov_value *msg) {

    int socket = conn->socket;

    const char *event = ov_value_api_get_event(msg);
    if (!event) return;

    ListenerEvent listener = {0};

    if (!lock(&self->events.lock)) return;
    ListenerEvent *found = ov_dict_get(self->events.dict, event);
    if (found) listener = *found;
    bool login_required = self->events.login_required;
    const Subscription *subscriptions = self->events.subscriptions;
    self->events.started = true;
    unlock(&self->events.lock);

    /* Default deny: with login enabled, a peer not logged in gets the
     * events of the login only. Else each callback had to check the login
     * itself, and one which forgot it was open to anybody. */
    if (listener.callback && conn->accepted && !listener.public &&
        ((login_required && !ov_app_is_authenticated(self, socket)) ||
         (self->peer.check && !conn->peer))) {

        // an answer is not answered: two apps would answer each other
        if (ov_value_api_get_response(msg)) return;

        ov_value *sanitized = ov_auth_sanitize_request(msg);
        ov_value *out = ov_value_api_create_error_response(
            sanitized ? sanitized : msg, OV_ERROR_CODE_AUTH,
            "not authenticated");
        if (out) ov_app_send(self, socket, out);
        ov_value_free(out);
        ov_value_free(sanitized);
        return;
    }

    // NOT locked: called by several workers at once
    if (listener.callback) {
        listener.callback(listener.userdata, event, socket, msg);
        process_subscriptions(subscriptions, event, socket, msg);
    }

    if (self->cc) ov_event_cc_log(self->cc, socket, msg);
}

/*----------------------------------------------------------------------------*/

/* Parsed some event, it is processed when it is its turn */
static void json_io_success(void *userdata, int socket, ov_value *msg){

    UNUSED(socket);

    Connection *conn = userdata;
    if (!conn || conn->failed) {
        ov_value_free(msg);
        return;
    }

    uint64_t max_events = conn->app->config.limits.connection_inputs;
    if ((0 < max_events) && (conn->parsed_events >= max_events)) {
        conn->failed = true;
        ov_value_free(msg);
        return;
    }

    Input *event = calloc(1, sizeof(Input));

    if (!event) {
        conn->failed = true;
        ov_value_free(msg);
        return;
    }

    event->event = msg;

    if (conn->last_event) {
        conn->last_event->next = event;
    } else {
        conn->first_event = event;
    }

    conn->last_event = event;
    conn->parsed_events++;
}

/*----------------------------------------------------------------------------*/

/* Closed after the events parsed before are processed */
static void json_io_failure(void *userdata, int socket){

    UNUSED(socket);

    Connection *conn = userdata;
    if (conn) conn->failed = true;
}

/*----------------------------------------------------------------------------*/

static bool app_json_stream_on_value(void *userdata, ov_value *val) {

    Connection *conn = userdata;
    json_io_success(conn, conn->socket, val);
    return !conn->failed;
}

/*----------------------------------------------------------------------------*/

static void process_bytes(Connection *conn, const ov_buffer *bytes) {

    // to be closed by the loop
    if (conn->failed) return;

    if (!conn->buffer) {

        size_t max_bytes = conn->app->config.limits.max_connection_bytes
                               ? conn->app->config.limits.max_connection_bytes
                               : OV_APP_DEFAULT_MAX_CONNECTION_BYTES;

        conn->buffer = ov_value_json_stream_create(
            (ov_value_json_stream_config){
                .max_bytes = max_bytes,
                .mode = OV_VALUE_JSON_STREAM_CONTAINERS,
                .wipe_on_clear = true,
            });
    }

    if (!conn->buffer) {
        json_io_failure(conn, conn->socket);
        return;
    }

    ov_value_json_stream_status st = ov_value_json_stream_push(
        conn->buffer, bytes->start, bytes->length, app_json_stream_on_value,
        conn);

    if ((OV_VALUE_JSON_STREAM_OK != st) &&
        (OV_VALUE_JSON_STREAM_STOPPED != st)) {
        json_io_failure(conn, conn->socket);
    }
}

/*----------------------------------------------------------------------------*/


static void process_input(Connection *conn, Input *input) {

    ov_app *self = conn->app;

    if (input->bytes) process_bytes(conn, input->bytes);

    if (input->event && ov_app_i_connection_is_open(self, conn->socket, conn->id))
        process_event(self, conn, input->event);

    if (input->auth.request) {

        AppAsyncData adata = {.socket = conn->socket,
                              .value = input->auth.request};
        input->auth.request = NULL;
        ov_app_i_process_auth_result(self, adata, input->auth.result);
    }
}

/*----------------------------------------------------------------------------*/

static Input *event_pop(Connection *conn) {

    Input *event = conn->first_event;
    if (!event) return NULL;

    conn->first_event = event->next;
    if (!conn->first_event) conn->last_event = NULL;
    if (conn->parsed_events > 0) conn->parsed_events--;

    return event;
}

/*----------------------------------------------------------------------------*/

/* Process one event of a connection.
 * @returns true if there are more. Else conn is not to be used any more. */
static bool connection_process(Connection *conn) {

    ov_thread_lock *l = &conn->app->connections.lock;

    /* Taken only with the lock held: an event popped before a lock which
     * failed was lost (and leaked). The connection stays marked as
     * scheduled then, which cannot be undone without the lock: a fatal
     * error of the lock stops the processing of all connections anyway. */
    if (!lock(l))
        return false;

    Input *input = event_pop(conn);
    bool closed = conn->closed;

    if (!closed && !input) {
        input = ov_list_queue_pop(conn->inputs);
        if (input && input->bytes) conn->pending_bytes -= input->bytes->length;
    }

    unlock(l);

    // within the event loop a callback may push an event of another socket
    Context before = ov_app_i_context;

    ov_app_i_context = (Context){.app = conn->app,
                        .socket = conn->socket,
                        .connection = conn->id,
                        .domain = conn->domain};

    if (input && !closed) {

        process_input(conn, input);

        // the first of the events just parsed
        if (input->bytes) {
            input = ov_app_i_input_free(input);
            input = event_pop(conn);
            if (input) process_input(conn, input);
        }
    }

    input = ov_app_i_input_free(input);

    if (conn->failed && !conn->first_event && !conn->close_called) {
        if (ov_app_close(conn->app, conn->socket))
            conn->close_called = true;
    }

    ov_app_i_context = before;

    if (!lock(l))
        return false;

    bool again = !conn->closed &&
                 (conn->first_event || (0 < ov_list_count(conn->inputs)));

    if (!again) {
        conn->scheduled = false;
        if (conn->closed) conn = ov_app_i_connection_free(conn);
    }

    unlock(l);

    return again;
}

/*----------------------------------------------------------------------------*/

/* Process the connections which are ready until there are none. The caller is
 * one of ready.workers. */
static bool process_ready(ov_app *self);

bool ov_app_i_handle_in_app_thread(ov_thread_loop *tloop, ov_thread_message *tmsg){

    bool ok = tloop && tmsg && (APP_MSG_INPUT == tmsg->type) &&
              ((wake_message_free == tmsg->free) || ov_app_i_message_cast(tmsg));
    ov_app *self = ok ? ov_app_cast(ov_thread_loop_get_data(tloop)) : NULL;

    ov_thread_message_free(tmsg);
    if (!self) return false;

    return process_ready(self);
}

/*----------------------------------------------------------------------------*/

static bool process_ready(ov_app *self) {

    while (true) {

        Connection *conn = NULL;

        if (!lock(&self->connections.lock))
            return false;

        if (!self->ready.stop) conn = ov_app_i_ready_pop_unlocked(self);
        if (!conn) self->ready.workers--;

        unlock(&self->connections.lock);

        if (!conn) return true;

        // scheduled again: other connections get their turn in between
        if (connection_process(conn)) connection_schedule(conn);
    }
}

/*----------------------------------------------------------------------------*/

static bool io_send_text(ov_app *self, int socket, const char *text) {

    return ov_io_send(self->config.io, socket, (ov_memory_pointer){
        .start = (uint8_t*) text,
        .length = strlen(text)
    });
}

/*----------------------------------------------------------------------------*/

/* Called by the event loop. Receivers which are gone are no failure. */
bool ov_app_i_io_broadcast(ov_app *self, const char *text,
                         const Receiver *receivers, size_t count) {

    bool result = true;

    for (size_t i = 0; i < count; ++i) {

        // the socket may be the one of somebody else by now
        if (receivers[i].connection !=
            ov_io_get_connection_id(self->config.io, receivers[i].socket))
            continue;

        if (!io_send_text(self, receivers[i].socket, text)) {
            ov_log_error("Failed to broadcast to %i", receivers[i].socket);
            result = false;
        }
    }

    return result;
}

/*----------------------------------------------------------------------------*/

static bool io_send(ov_app *self, int socket, const ov_value *msg) {

    char *out = ov_value_json_encode(msg);
    if (!out) return false;

    size_t len = strlen(out);
    bool result = io_send_text(self, socket, out);

    ov_arch_explicit_bzero(out, len);
    out = ov_data_pointer_free(out);
    return result;
}



static void process_login_result(ov_app *self, const AppMessage *msg) {

    ov_app_login login = msg->login;
    login.user = msg->user ? msg->user : "";
    login.host = msg->text ? msg->text : "";

    if (!lock(&self->events.lock)) return;
    const LoginSubscription *list = self->events.logins;
    unlock(&self->events.lock);

    for (; list; list = list->next)
        list->callback(list->userdata, &login);
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_handle_in_app_loop(ov_thread_loop *tloop, ov_thread_message *tmsg){

    bool result = false;

    if (!tloop || !tmsg) goto done;

    ov_app *self = ov_app_cast(ov_thread_loop_get_data(tloop));
    if (!self) goto done;

    /* The connection may have been closed, and the socket be one of another
     * connection, since the message was queued */

    AppMessage *amsg = ov_app_i_message_cast(tmsg);

    if (amsg && (APP_MSG_LDAP == tmsg->type)) {
        atomic_fetch_sub(&self->login.queued, 1);
    }

    if (amsg && (0 != amsg->connection) &&
        (amsg->connection !=
         ov_io_get_connection_id(self->config.io, tmsg->socket))) {

        if ((APP_MSG_LDAP == tmsg->type) && amsg->id) {
            AppAsyncData adata = ov_app_i_async_unset(self->async, amsg->id);
            if (adata.value) {
                ov_app_i_login_end_closed(self, tmsg->socket,
                                          amsg->connection, &adata);
            } else {
                ov_app_i_login_late_end(self, amsg->id, OV_LDAP_AUTH_ERROR);
            }
            ov_app_i_async_data_clear(&adata);
        }
        goto done;
    }

    /* A send or close for connection 0 skipped the check above: queued for
     * a socket which was no connection of the app (closed already), it
     * went to whichever connection got the socket number since. */
    if (amsg && (0 == amsg->connection) &&
        ((APP_MSG_SEND == tmsg->type) || (APP_MSG_CLOSE == tmsg->type)))
        goto done;

    switch (tmsg->type) {

        case APP_MSG_SEND:
            result = amsg ? io_send(self, tmsg->socket, amsg->value) : false;
            break;

        case APP_MSG_AUTHENTICATED:
        case APP_MSG_UNAUTHENTICATED:
            result = amsg ? ov_io_set_authenticated(
                                self->config.io, tmsg->socket,
                                amsg->connection,
                                APP_MSG_AUTHENTICATED == tmsg->type)
                          : false;
            break;

        case APP_MSG_LDAP:
            if (!amsg) break;
            if ((0 != amsg->deadline_usec) &&
                (ov_time_get_current_time_usecs() >= amsg->deadline_usec)) {
                // timed out, not checked
                ov_app_i_login_expired(self, amsg->id);
                result = true;
                break;
            }
            ov_app_i_login_check_password(self, amsg->id, amsg->user,
                                          amsg->password, true);
            result = true;
            break;

        case APP_MSG_BROADCAST:
            if (!amsg) break;
            result = ov_app_i_io_broadcast(self, amsg->text, amsg->receivers,
                                  amsg->count);
            break;

        case APP_MSG_LOGIN_RESULT:
            if (amsg) process_login_result(self, amsg);
            result = true;
            break;

        case APP_MSG_CLOSE:
            result = ov_io_close(self->config.io, tmsg->socket);
            break;

        default:
            break;
    }

done:
    ov_thread_message_free(tmsg);
    return result;
}


/*
 *      ------------------------------------------------------------------------
 *
 *      EVENT FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

static void websocket_io_callback(void *userdata, int socket, ov_value *msg){

    ov_app *self = ov_app_cast(userdata);

    if (!self || !msg) goto error;
    if (!ov_app_push(self, socket, msg)) goto error;
    return;

error:
    ov_value_free(msg);
    return;
}

/*----------------------------------------------------------------------------*/

static void close_socket(void *userdata, int socket);
static bool websocket_input(void *userdata, int socket,
                            const ov_memory_pointer content);

bool ov_app_enable_websocket_events(ov_app *self,
                                       const char *domain,
                                       const char *uri){

    if (!ov_app_cast(self) || !domain || !uri || !self->config.io) return false;

    if (!in_loop_thread(self)) {
        ov_log_error("ov_app_enable_websocket_events must be called on the event loop thread");
        return false;
    }

    if (!ov_io_enable_websocket_events(self->config.io,
                                       domain,
                                       uri,
                                       self,
                                       websocket_io_callback)) return false;

    // parsed by the workers, as any other input
    if (!ov_io_set_websocket_input(self->config.io,
                                   domain,
                                   uri,
                                   self,
                                   websocket_input)) {
        ov_io_disable_websocket_events(self->config.io, self);
        return false;
    }

    if (!ov_io_set_websocket_close(self->config.io,
                                   domain,
                                   uri,
                                   self,
                                   close_socket)) {
        ov_io_disable_websocket_events(self->config.io, self);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_app_push(ov_app *self, int socket, ov_value *msg){

    if (!self || !msg) return false;

    Input *input = calloc(1, sizeof(Input));
    if (!input) return false;

    input->event = msg;

    if (ov_app_i_connection_push(self, socket, ov_app_i_connection_id(self, socket), input))
        return true;

    /* msg stays owned by the caller on failure */
    input->event = NULL;
    ov_app_i_input_free(input);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool register_event(ov_app *self, const char *name, void *userdata,
                           void (*callback)(void *userdata, const char *name,
                                            int socket, const ov_value *input),
                           bool public) {

    ListenerEvent *ev = NULL;
    char *key = NULL;

    if (!self || !name || !userdata || !callback) goto error;

    ev = calloc(1, sizeof(ListenerEvent));
    if (!ev) goto error;

    ev->userdata = userdata;
    ev->callback = callback;
    ev->public = public;

    key = ov_string_dup(name);
    if (!key) goto error;

    if (!lock(&self->events.lock))
        goto error;
    bool r = !(self->events.protected &&
               ov_dict_get(self->events.dict, name)) &&
             ov_dict_set(self->events.dict, key, ev, NULL);
    unlock(&self->events.lock);

    if (!r) goto error;

    return true;
error:
    ov_data_pointer_free(key);
    ov_data_pointer_free(ev);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_app_register(ov_app *self, const char *name, void *userdata,
                     void (*callback)(void *userdata, const char *name,
                                      int socket, const ov_value *input)) {

    return register_event(self, name, userdata, callback, false);
}

/*----------------------------------------------------------------------------*/

bool ov_app_register_public(ov_app *self, const char *name, void *userdata,
                            void (*callback)(void *userdata, const char *name,
                                             int socket,
                                             const ov_value *input)) {

    return register_event(self, name, userdata, callback, true);
}

/*----------------------------------------------------------------------------*/

bool ov_app_is_registered(ov_app *self, const char *name) {

    if (!ov_app_cast(self) || !name || !lock(&self->events.lock)) return false;

    bool found = (NULL != ov_dict_get(self->events.dict, name));
    unlock(&self->events.lock);
    return found;
}

/*----------------------------------------------------------------------------*/

void ov_app_protect_events(ov_app *self) {

    if (!ov_app_cast(self) || !lock(&self->events.lock)) return;

    self->events.protected = true;
    unlock(&self->events.lock);
}

/*----------------------------------------------------------------------------*/

bool ov_app_subscribe(ov_app *self, const char *name, void *userdata,
                      void (*callback)(void *userdata, const char *name,
                                       int socket, const ov_value *input)) {

    if (!ov_app_cast(self) || !name || !userdata || !callback) return false;

    Subscription *item = calloc(1, sizeof(Subscription));
    if (!item) return false;

    item->name = ov_string_dup(name);
    item->userdata = userdata;
    item->callback = callback;

    if (!item->name || !lock(&self->events.lock)) goto error;

    bool found = (NULL != ov_dict_get(self->events.dict, name));

    if (found) {
        item->next = self->events.subscriptions;
        self->events.subscriptions = item;
    }

    unlock(&self->events.lock);
    if (found) return true;
error:
    free(item->name);
    free(item);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_app_subscribe_login(ov_app *self, void *userdata,
                            void (*callback)(void *userdata,
                                             const ov_app_login *login)) {

    if (!ov_app_cast(self) || !userdata || !callback) return false;

    LoginSubscription *item = calloc(1, sizeof(LoginSubscription));
    if (!item) return false;

    item->userdata = userdata;
    item->callback = callback;

    if (!lock(&self->events.lock)) {
        free(item);
        return false;
    }

    item->next = self->events.logins;
    self->events.logins = item;
    unlock(&self->events.lock);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_app_subscribe_peers(ov_app *self, void *userdata,
                            void (*callback)(void *userdata,
                                             const ov_io_peer_event *event)) {

    if (!ov_app_cast(self) || !userdata || !callback) return false;

    return ov_io_subscribe_peers(self->config.io, userdata, callback);
}

/*----------------------------------------------------------------------------*/

bool ov_app_unsubscribe_peers(ov_app *self, void *userdata,
                              void (*callback)(void *userdata,
                                               const ov_io_peer_event *event)) {

    if (!ov_app_cast(self) || !userdata || !callback) return false;

    return ov_io_unsubscribe_peers(self->config.io, userdata, callback);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_require_login(ov_app *self) {

    if (!lock(&self->events.lock))
        return;
    self->events.login_required = true;
    unlock(&self->events.lock);
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_events_started(ov_app *self) {

    // no ov_app (a fuzz or test stand-in): no workers, nothing started
    if (!ov_app_cast(self)) return false;
    if (!lock(&self->events.lock)) return true;
    bool started = self->events.started;
    unlock(&self->events.lock);
    return started;
}

/*----------------------------------------------------------------------------*/

void ov_app_i_unregister(ov_app *self, const char *name) {

    if (!ov_app_cast(self) || !name || !lock(&self->events.lock)) return;
    ov_dict_del(self->events.dict, name);
    unlock(&self->events.lock);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_unsubscribe(ov_app *self, const char *name, void *userdata,
                          void (*callback)(void *userdata, const char *name,
                                           int socket, const ov_value *input)) {

    if (!ov_app_cast(self) || !name || !lock(&self->events.lock)) return;

    /* Workers walk the list without lock once events flow: a node freed
     * then is used after free. Left as it is (unused, freed with the app). */
    if (self->events.started) {
        unlock(&self->events.lock);
        ov_log_error("app: %s not unsubscribed, events are processed already",
                     name);
        return;
    }

    Subscription **pp = &self->events.subscriptions;
    while (*pp) {
        Subscription *cur = *pp;
        if ((cur->userdata == userdata) && (cur->callback == callback) &&
            cur->name && (0 == strcmp(cur->name, name))) {
            *pp = cur->next;
            free(cur->name);
            free(cur);
            break;
        }
        pp = &cur->next;
    }

    unlock(&self->events.lock);
}

/*----------------------------------------------------------------------------*/

void ov_app_i_unsubscribe_login(ov_app *self, void *userdata,
                                void (*callback)(void *userdata,
                                                 const ov_app_login *login)) {

    if (!ov_app_cast(self) || !lock(&self->events.lock)) return;

    // as for ov_app_i_unsubscribe
    if (self->events.started) {
        unlock(&self->events.lock);
        ov_log_error("app: login not unsubscribed, events are processed "
                     "already");
        return;
    }

    LoginSubscription **pp = &self->events.logins;
    while (*pp) {
        LoginSubscription *cur = *pp;
        if ((cur->userdata == userdata) && (cur->callback == callback)) {
            *pp = cur->next;
            free(cur);
            break;
        }
        pp = &cur->next;
    }

    unlock(&self->events.lock);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKET FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static void cb_connected(void *userdata, int connection){

    ov_app *self = ov_app_cast(userdata);
    if (!self) return;

    // the callback may set data of the socket
    if (lock(&self->connections.lock)) {
        ov_app_i_connection_get_unlocked(
            self, connection,
            ov_io_get_connection_id(self->config.io, connection));
        unlock(&self->connections.lock);
    }

    // the login is sent before whatever the callback sends
    ov_app_i_peer_connected(self, connection);

    if (self->config.callbacks.connected)
        self->config.callbacks.connected(
            self->config.callbacks.userdata, connection);

    return;
}

/*----------------------------------------------------------------------------*/

/* Called by the event loop: the bytes are for the workers */
static bool push_bytes(ov_app *self, int socket,
                       const ov_memory_pointer content) {

    if (!content.start || (0 == content.length)) return false;

    Input *input = calloc(1, sizeof(Input));
    if (!input) goto error;

    input->bytes = ov_buffer_create(content.length);

    if (!input->bytes ||
        !ov_buffer_set(input->bytes, content.start, content.length))
        goto error;

    if (ov_app_i_connection_push(self, socket, ov_app_i_connection_id(self, socket), input))
        return true;

error:
    /* Without these bytes, whatever follows makes no sense */
    ov_log_error("Failed to queue input of socket %i, closing", socket);
    ov_app_i_input_free(input);
    ov_app_close(self, socket);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_socket(void *userdata, int connection, const char *domain, 
    const ov_memory_pointer buffer){

    UNUSED(domain);

    ov_app *self = ov_app_cast(userdata);
    if (!self) return false;

    return push_bytes(self, connection, buffer);
}

/*----------------------------------------------------------------------------*/

static bool websocket_input(void *userdata, int socket,
                            const ov_memory_pointer content) {

    ov_app *self = ov_app_cast(userdata);
    if (!self) return false;

    return push_bytes(self, socket, content);
}

/*----------------------------------------------------------------------------*/

static void close_socket(void *userdata, int socket){

    ov_app *self = ov_app_cast(userdata);
    if (!self) return;

    if (self->config.callbacks.close)
        self->config.callbacks.close(self->config.callbacks.userdata, socket);

    /* The socket is used again by some other connection, which must neither
     * be logged in as this one nor get the rest of its input. */
    connection_closed(self, socket);
    return;
}

/*----------------------------------------------------------------------------*/

bool ov_app_close(ov_app *self, int socket){

    if (!self) return false;

    if (in_loop_thread(self)) return ov_io_close(self->config.io, socket);

    // no connection of the app (closed already): nothing to close
    uint64_t id = ov_app_i_connection_id(self, socket);
    if (0 == id) return false;

    return ov_app_i_close_connection(self, socket, id);
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_close_connection(ov_app *self, int socket, uint64_t id) {

    if (in_loop_thread(self)) {

        if (id != ov_io_get_connection_id(self->config.io, socket)) return true;
        return ov_io_close(self->config.io, socket);
    }

    // (the loop compares the id)
    AppMessage *amsg = ov_app_i_message_create(APP_MSG_CLOSE, socket, id);
    if (!amsg) return false;

    if (!ov_thread_loop_send_message(
        self->tloop, &amsg->public, OV_RECEIVER_EVENT_LOOP)) {

        ov_app_i_message_free(&amsg->public);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_app_get_connection_id(ov_app *self, int socket) {

    return ov_app_cast(self) ? ov_app_i_connection_id(self, socket) : 0;
}

/*----------------------------------------------------------------------------*/

int ov_app_open_listener(ov_app *self, 
    ov_io_socket_config config){

    if (!ov_app_cast(self) || !self->config.io) goto error;

    if (!in_loop_thread(self)) {
        ov_log_error("ov_app_open_listener must be called on the event loop thread");
        goto error;
    }

    config.callbacks.userdata = self;
    config.callbacks.accept = NULL;
    config.callbacks.connected = NULL;
    config.callbacks.io = io_socket;
    config.callbacks.close = close_socket;

    return ov_io_open_listener(self->config.io, config);
error:
    return -1;
}

/*----------------------------------------------------------------------------*/

int ov_app_open_connection(ov_app *self, 
    ov_io_socket_config config){

    if (!ov_app_cast(self) || !self->config.io) goto error;

    if (!in_loop_thread(self)) {
        ov_log_error("ov_app_open_connection must be called on the event loop thread");
        goto error;
    }

    config.callbacks.userdata = self;
    config.callbacks.accept = NULL;
    config.callbacks.connected = cb_connected;
    config.callbacks.io = io_socket;
    config.callbacks.close = close_socket;

    return ov_io_open_connection(self->config.io, config);
error:
    return -1;
}

/*----------------------------------------------------------------------------*/

bool ov_app_get_peer(ov_app *self, int socket, char host[OV_HOST_NAME_MAX],
                     uint16_t *port) {

    if (!ov_app_cast(self) || !host) return false;

    const uint64_t id = ov_app_i_connection_id(self, socket);

    if (!lock(&self->connections.lock)) return false;

    const Connection *conn =
        ov_dict_get(self->connections.dict, (void *)(intptr_t)socket);
    const bool ok = conn && (conn->id == id) && (0 != conn->peer_ip[0]);

    if (ok) {
        snprintf(host, OV_HOST_NAME_MAX, "%s", conn->peer_ip);
        if (port) *port = conn->peer_port;
    }

    unlock(&self->connections.lock);
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_app_i_io_authenticated(ov_app *self, int socket, uint64_t connection,
                             bool authenticated) {

    if (!self || (0 == connection))
        return false;

    // (the io is the one of the loop thread: not read by another one)
    if (in_loop_thread(self))
        return self->config.io &&
               ov_io_set_authenticated(self->config.io, socket, connection,
                                       authenticated);

    AppMessage *amsg = ov_app_i_message_create(
        authenticated ? APP_MSG_AUTHENTICATED : APP_MSG_UNAUTHENTICATED, socket,
        connection);
    if (!amsg)
        return false;

    if (!ov_thread_loop_send_message(self->tloop, &amsg->public,
                                     OV_RECEIVER_EVENT_LOOP)) {
        ov_app_i_message_free(&amsg->public);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_app_send(ov_app *self, int socket, const ov_value *msg){

    AppMessage *amsg = NULL;

    if (!self || !msg) goto error;

    uint64_t id = ov_app_i_connection_id(self, socket);

    if (in_loop_thread(self)) {

        if ((0 != id) &&
            (id != ov_io_get_connection_id(self->config.io, socket)))
            goto error;

        if (!io_send(self, socket, msg)) goto error;

        if (self->cc) ov_event_cc_log(self->cc, socket, msg);
        return true;
    }

    // no connection of the app (closed already): see ov_app_close
    if (0 == id) goto error;

    amsg = ov_app_i_message_create(APP_MSG_SEND, socket, id);
    if (!amsg) goto error;

    amsg->value = ov_value_clone(msg);
    if (!amsg->value) goto error;

    if (!ov_thread_loop_send_message(
        self->tloop, &amsg->public, OV_RECEIVER_EVENT_LOOP)) goto error;

    return true;
error:
    if (amsg) ov_app_i_message_free(&amsg->public);
    return false;
}

