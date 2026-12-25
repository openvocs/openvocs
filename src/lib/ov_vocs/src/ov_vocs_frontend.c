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
        @file           ov_vocs_frontend.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "../include/ov_vocs_frontend.h"
#include <ov_app/ov_peer_login.h>

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_id.h>
#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <ov_app/ov_app.h>
#include <ov_app/ov_app_protocol.h>
#include <ov_auth/ov_auth_throttle.h>
#include <ov_value/ov_value_api.h>
#include <ov_ice/ov_ice_string.h>
#include <ov_ice_proxy/ov_ice_proxy_vocs_msg.h>
#include <ov_media/ov_media_definitions.h>
#include <ov_net/ov_timer_keep.h>

#include <stdlib.h>
#include <string.h>

#define OV_VOCS_FRONTEND_MAGIC_BYTES 0x70c6

#define DEFAULT_REQUEST_USEC (5ULL * 1000 * 1000)

/* A lock which is waited for that long is logged, see ov_thread_lock_lock */
#define LOCK_USEC (1000ULL * 1000)

/* Interval of cb_check */
#define CHECK_MIN_USEC (10ULL * 1000)
#define CHECK_MAX_USEC (1000ULL * 1000)

/* Pushed by ourselves, see cb_announce */
#define EVENT_ANNOUNCE "announce"

/* Data of the socket */
#define KEY_LOGIN "login"   // true: logged in
#define KEY_ID "id"         // id of a register received before the login
#define KEY_CLOSED "closed" // true: see cb_close

/* Request without a value in ov_vocs_frontend_request, it has an answer of
 * its own (callback.session.created) */
#define CREATE_SESSION (-1)

/*----------------------------------------------------------------------------*/

struct ov_vocs_frontend {

    uint16_t magic_bytes;
    ov_vocs_frontend_config config;

    ov_app *app;
    uint32_t timer; // thread of the event loop only

    /* Held while anything below is used, and while a message is sent: the
     * socket cannot become the one of another connection until then, as
     * cb_close waits for the lock. It is never held while a callback of the
     * config is called.
     *
     * (A connection which breaks is never closed within ov_app_send, but by
     * the event loop afterwards: cb_close is not called with the lock held) */
    ov_thread_lock lock;

    ov_dict *proxies;  // socket -> Proxy
    ov_dict *sessions; // session id -> Session
    ov_dict *requests; // uuid sent to the proxy -> Request
    ov_list *lost;     // Proxy not connected any more, not told yet

    ov_peer_login *login;
};

/*----------------------------------------------------------------------------*/

typedef struct Proxy {

    ov_id id;
    int socket;

    size_t sessions;
    size_t creating; // requested, not answered yet

    /* Workers which process a message of the proxy. The proxy is neither told
     * as lost nor freed until they are done. */
    size_t busy;

    bool announced;     // callback.proxy.registered called
    bool replaced;      // the proxy connected again, to be closed
    bool closing;       // of replaced: the app was told to close it
    bool lost;          // connection closed
    bool authenticated; // told to the io

    /* A request was not answered in time, and nothing was heard of the proxy
     * since: it may hang, with its connection still open */
    bool silent;

} Proxy;

/*----------------------------------------------------------------------------*/

typedef struct Session {

    ov_id id;
    Proxy *proxy;

} Session;

/*----------------------------------------------------------------------------*/

/* The uuid of the caller may be one of a client, which is not unique: the
 * proxy gets one of our own (id) */
typedef struct Request {

    ov_id id;
    int type; // ov_vocs_frontend_request or CREATE_SESSION
    Proxy *proxy;
    uint64_t expires_usec;

    ov_id session; // empty for CREATE_SESSION
    char *uuid;

    char *talk; // loop of a request to talk there, else NULL

} Request;

/*----------------------------------------------------------------------------*/

static void *request_free(void *data) {

    Request *request = data;
    if (!request) return NULL;

    free(request->uuid);
    free(request->talk);
    free(request);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool lock(const ov_vocs_frontend *self) {

    // waits as long as it takes
    return self && ov_thread_lock_lock((ov_thread_lock *)&self->lock);
}

static void unlock(const ov_vocs_frontend *self) {

    ov_thread_lock_unlock((ov_thread_lock *)&self->lock);
}

/*----------------------------------------------------------------------------*/

/* Results are cleared by request_done */

static ov_result result_error(uint64_t code, const char *desc) {

    ov_result result = {0};
    ov_result_set(&result, OV_ERROR_CODE_UNKNOWN, desc ? desc : "");

    /* The code of a proxy may be no int. It is set in any case: an error
     * without memory for its message is no success. */
    result.error_code = code ? code : OV_ERROR_CODE_UNKNOWN;
    return result;
}

/*----------------------------------------------------------------------------*/

static ov_result result_of(const ov_value *input) {

    if (!ov_value_api_get_error(input)) return (ov_result){0};

    return result_error(ov_value_api_get_error_code(input),
                        ov_value_api_get_error_desc(input));
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STATE
 *
 *      The functions *_unlocked are to be called with the lock held.
 *
 *      ------------------------------------------------------------------------
 */

/* The proxy a worker processes a message for, NULL if there is none.
 * To be ended with leave. */
static Proxy *enter(ov_vocs_frontend *self, int socket) {

    if (!self || !lock(self)) return NULL;
    Proxy *proxy = ov_dict_get(self->proxies, (void *)(intptr_t)socket);
    if (proxy) {
        proxy->busy++;
        proxy->silent = false;
    }
    unlock(self);

    return proxy;
}

/*----------------------------------------------------------------------------*/

static void leave(ov_vocs_frontend *self, Proxy *proxy) {

    if (!lock(self)) return;
    proxy->busy--;
    unlock(self);
}

/*----------------------------------------------------------------------------*/

/* The session, if it is one of the proxy: no proxy tells about the sessions of
 * another one */
static Session *session_of_unlocked(const ov_vocs_frontend *self,
                                    const Proxy *proxy, const char *id) {

    Session *session = id ? ov_dict_get(self->sessions, id) : NULL;

    return (session && (proxy == session->proxy)) ? session : NULL;
}

/*----------------------------------------------------------------------------*/

static bool is_session_of(const ov_vocs_frontend *self, const Proxy *proxy,
                          const char *id) {

    if (!lock(self)) return false;
    bool ok = (NULL != session_of_unlocked(self, proxy, id));
    unlock(self);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* Whoever takes a request answers it, and whoever takes a session tells that
 * it is closed: both are done once */

static Request *take_request_unlocked(ov_vocs_frontend *self,
                                      Request *request) {

    ov_dict_remove(self->requests, request->id);
    if (CREATE_SESSION == request->type) request->proxy->creating--;
    return request;
}

/*----------------------------------------------------------------------------*/

static Session *take_session_unlocked(ov_vocs_frontend *self,
                                      Session *session) {

    ov_dict_remove(self->sessions, session->id);
    session->proxy->sessions--;
    return session;
}

/*----------------------------------------------------------------------------*/

/* The request answered by input, NULL if the proxy was not asked (any more) */
static Request *take_answered(ov_vocs_frontend *self, const Proxy *proxy,
                              int type, const ov_value *input) {

    const char *id = ov_value_api_get_uuid(input);

    if (!lock(self)) return NULL;

    Request *request = id ? ov_dict_get(self->requests, id) : NULL;

    if (request && (proxy == request->proxy) && (type == request->type))
        take_request_unlocked(self, request);
    else
        request = NULL;

    unlock(self);
    return request;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CALLS OF THE CALLBACKS (without lock)
 *
 *      ------------------------------------------------------------------------
 */

/* Answer a request taken, and free it and the result */
static void request_done(const ov_vocs_frontend *self, Request *request,
                         ov_result result,
                         const ov_vocs_frontend_session *session) {

    void *userdata = self->config.callback.userdata;

    if (CREATE_SESSION != request->type) {

        if (self->config.callback.response)
            self->config.callback.response(
                userdata, (ov_vocs_frontend_request)request->type,
                request->uuid, request->session, result);

    } else if (self->config.callback.session.created) {

        self->config.callback.session.created(userdata, request->uuid, result,
                                              session);
    }

    ov_result_clear(&result);
    request_free(request);
}

/*----------------------------------------------------------------------------*/

/* Tell that a session taken is closed, and free it */
static void session_done(const ov_vocs_frontend *self, Session *session,
                         ov_vocs_frontend_closed reason) {

    if (self->config.callback.session.closed)
        self->config.callback.session.closed(self->config.callback.userdata,
                                             session->id, reason);

    free(session);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      THREAD OF THE EVENT LOOP
 *
 *      ------------------------------------------------------------------------
 */

struct select {

    const Proxy *proxy; // requests and sessions of this proxy ...
    uint64_t now_usec;  // ... or requests expired, if there is none
    ov_list *list;
};

/*----------------------------------------------------------------------------*/

static bool select_request(const void *key, void *value, void *data) {

    if (!key) return true;

    Request *request = value;
    struct select *select = data;

    if (select->proxy ? (select->proxy == request->proxy)
                      : (select->now_usec >= request->expires_usec))
        return ov_list_push(select->list, request);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool select_session(const void *key, void *value, void *data) {

    if (!key) return true;

    Session *session = value;
    struct select *select = data;

    if (select->proxy == session->proxy)
        return ov_list_push(select->list, session);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool take_request_item(void *item, void *data) {

    take_request_unlocked(data, item);
    return true;
}

static bool take_session_item(void *item, void *data) {

    take_session_unlocked(data, item);
    return true;
}

/*----------------------------------------------------------------------------*/

/* The next proxy lost no worker uses any more, NULL if there is none */
static Proxy *take_lost(ov_vocs_frontend *self) {

    Proxy *proxy = NULL;

    if (!lock(self)) return NULL;

    size_t count = ov_list_count(self->lost);

    for (size_t pos = 1; !proxy && (pos <= count); pos++) {

        proxy = ov_list_get(self->lost, pos);

        if (0 == proxy->busy)
            ov_list_remove(self->lost, pos);
        else
            proxy = NULL;
    }

    unlock(self);
    return proxy;
}

/*----------------------------------------------------------------------------*/

static void tell_lost(ov_vocs_frontend *self) {

    Proxy *proxy = NULL;

    while ((proxy = take_lost(self))) {

        struct select requests = {
            .proxy = proxy, .list = ov_linked_list_create((ov_list_config){0})};
        struct select sessions = {
            .proxy = proxy, .list = ov_linked_list_create((ov_list_config){0})};

        if (!lock(self)) {
            ov_list_free(requests.list);
            ov_list_free(sessions.list);
            return;
        }
        ov_dict_for_each(self->requests, &requests, select_request);
        ov_dict_for_each(self->sessions, &sessions, select_session);
        ov_list_for_each(requests.list, self, take_request_item);
        ov_list_for_each(sessions.list, self, take_session_item);
        unlock(self);

        ov_log_warning("ICE proxy %s at socket %i lost with %zu sessions",
                       proxy->id, proxy->socket,
                       (size_t)ov_list_count(sessions.list));

        Request *request = NULL;
        Session *session = NULL;

        while ((request = ov_list_remove(requests.list, 1)))
            request_done(self, request,
                         result_error(OV_ERROR_CODE_CONNECTION_LOST,
                                      OV_ERROR_DESC_CONNECTION_LOST),
                         NULL);

        while ((session = ov_list_remove(sessions.list, 1)))
            session_done(self, session, OV_VOCS_FRONTEND_CLOSED_PROXY_LOST);

        if (proxy->announced && self->config.callback.proxy.lost)
            self->config.callback.proxy.lost(self->config.callback.userdata,
                                             proxy->id);

        ov_list_free(requests.list);
        ov_list_free(sessions.list);
        free(proxy);
    }
}

/*----------------------------------------------------------------------------*/

static void close_session(ov_vocs_frontend *self, const Proxy *proxy,
                          const char *id, ov_vocs_frontend_closed reason);

static bool talk_off(ov_vocs_frontend *self, const char *session_id,
                     const char *loop);

static bool set_silent(void *item, void *data) {

    UNUSED(data);

    Request *request = item;
    request->proxy->silent = true;
    return true;
}

static void tell_expired(ov_vocs_frontend *self) {

    struct select expired = {.now_usec = ov_time_get_abs_timeout_usec(0),
                             .list = ov_linked_list_create((ov_list_config){0})};

    if (!lock(self)) {
        ov_list_free(expired.list);
        return;
    }
    ov_dict_for_each(self->requests, &expired, select_request);
    ov_list_for_each(expired.list, self, take_request_item);
    ov_list_for_each(expired.list, NULL, set_silent);
    unlock(self);

    Request *request = NULL;

    while ((request = ov_list_remove(expired.list, 1))) {

        ov_log_error("request to an ICE proxy not answered in time");

        /* The proxy may do it later on: the client would be told that it does
         * not talk, and be heard. Sent before anybody asks to talk again. */
        if (request->talk &&
            !talk_off(self, request->session, request->talk))
            ov_log_error("failed to stop talking in %s", request->talk);

        /* Given up either way. The proxy is not used by anybody who keeps it,
         * events of it are ignored. */
        if (OV_VOCS_FRONTEND_DROP_SESSION == request->type)
            close_session(self, request->proxy, request->session,
                          OV_VOCS_FRONTEND_CLOSED_DROPPED);

        request_done(self, request,
                     result_error(OV_ERROR_TIMEOUT, OV_ERROR_DESC_TIMEOUT),
                     NULL);
    }

    ov_list_free(expired.list);
}

/*----------------------------------------------------------------------------*/

static bool check_proxy(const void *key, void *value, void *data) {

    if (!key) return true;

    Proxy *proxy = value;
    ov_vocs_frontend *self = data;

    /* Else the io closes the connection once it is idle. The proxy is still
     * connected, as cb_close waits for the lock. */
    if (!proxy->authenticated)
        proxy->authenticated = ov_io_set_authenticated(
            self->config.io, proxy->socket, 0, true);

    if (proxy->announced) return true;

    // by a worker, in the order of whatever else there is of the proxy
    ov_value *msg = ov_value_api_message_create(EVENT_ANNOUNCE, NULL, 0);
    if (!ov_app_push(self->app, proxy->socket, msg)) ov_value_free(msg);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool search_replaced(const void *key, void *value, void *data) {

    Proxy *proxy = value;
    Proxy **found = data;

    if (key && proxy->replaced && !proxy->closing) *found = proxy;
    return true;
}

/*----------------------------------------------------------------------------*/

/* The connections which could not be closed when they were replaced: the new
 * one of the proxy is not announced before that */
static void close_replaced(ov_vocs_frontend *self) {

    while (true) {

        Proxy *proxy = NULL;

        if (!lock(self)) return;
        ov_dict_for_each(self->proxies, &proxy, search_replaced);
        const int socket = proxy ? proxy->socket : -1;
        if (proxy) proxy->closing = true;
        unlock(self);

        // calls cb_close, which locks
        if (!proxy) return;
        if (ov_app_close(self->app, socket)) continue;

        // with the next check
        if (!lock(self)) return;
        proxy = ov_dict_get(self->proxies, (void *)(intptr_t)socket);
        if (proxy && proxy->replaced) proxy->closing = false;
        unlock(self);
        return;
    }
}

/*----------------------------------------------------------------------------*/

static bool cb_check(uint32_t id, void *userdata);

static void timer_set(ov_vocs_frontend *self, uint64_t usec) {

    ov_event_loop *loop = self->config.loop;

    ov_timer_keep_unset(loop, self->timer, self, cb_check);

    if (!ov_timer_keep_set(loop, usec, self, cb_check, &self->timer))
        ov_log_error("failed to set the timer of the frontend");
}

/*----------------------------------------------------------------------------*/

static bool cb_check(uint32_t id, void *userdata) {

    UNUSED(id);

    ov_vocs_frontend *self = ov_vocs_frontend_cast(userdata);
    if (!self) return false;

    self->timer = OV_TIMER_INVALID;

    close_replaced(self);
    tell_lost(self);
    tell_expired(self);

    // (not locked: with the next check)
    bool waiting = true;

    if (lock(self)) {
        ov_dict_for_each(self->proxies, self, check_proxy);
        waiting = (0 < ov_list_count(self->lost));
        unlock(self);
    }

    uint64_t usec = self->config.limits.request_usec / 4;

    if (waiting || (usec < CHECK_MIN_USEC)) usec = CHECK_MIN_USEC;
    if (usec > CHECK_MAX_USEC) usec = CHECK_MAX_USEC;

    timer_set(self, usec);
    return true;
}

/*----------------------------------------------------------------------------*/

/* The connection is closed: no callback here, as this may be called within a
 * function of the frontend, and while a worker calls one for the proxy */
static void cb_close(void *userdata, int socket) {

    ov_vocs_frontend *self = ov_vocs_frontend_cast(userdata);
    if (!self) return;

    if (!lock(self)) return;

    /* A worker may be about to register the proxy: it finds the mark, as it
     * holds the lock as well. (The data is dropped by the app afterwards) */
    ov_value *data = ov_value_object();
    ov_value *closed = ov_value_true();

    if (!ov_value_object_set(data, KEY_CLOSED, closed)) ov_value_free(closed);
    if (!ov_app_set_socket_data(self->app, socket, &data)) ov_value_free(data);

    Proxy *proxy = ov_dict_remove(self->proxies, (void *)(intptr_t)socket);

    if (proxy) {
        proxy->lost = true;
        if (!ov_list_push(self->lost, proxy))
            ov_log_error("no memory, the loss of the proxy at %i is not told",
                         socket);
    }

    unlock(self);

    ov_peer_login_closed(self->login, socket);

    if (proxy) timer_set(self, CHECK_MIN_USEC);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LOGIN AND REGISTER (workers)
 *
 *      ------------------------------------------------------------------------
 */

static void answer(ov_vocs_frontend *self, int socket, const ov_value *input,
                   uint64_t code, const char *desc) {

    ov_value *request = ov_auth_sanitize_request(input);
    ov_value *out =
        code ? ov_value_api_create_error_response(request, code, desc)
             : ov_value_api_create_success_response(request);

    if (code)
        ov_log_error("%s of an ICE proxy at socket %i refused: %s",
                     ov_value_api_event_is(input, OV_PEER_LOGIN_EVENT) ? "login"
                                                                       : "register",
                     socket, desc);

    if (!ov_app_send(self->app, socket, out))
        ov_log_error("failed to answer the ICE proxy at socket %i", socket);

    ov_value_free(out);
    ov_value_free(request);
}

/*----------------------------------------------------------------------------*/

/* Another connection of the proxy id, which is not told as lost yet */
struct same {

    const Proxy *proxy;
    const char *id;
    Proxy *found;
};

static bool search_same(const void *key, void *value, void *data) {

    if (!key) return true;

    Proxy *proxy = value;
    struct same *same = data;

    if ((proxy != same->proxy) && (0 == strcmp(proxy->id, same->id)))
        same->found = proxy;

    return true;
}

static Proxy *other_unlocked(const ov_vocs_frontend *self, const Proxy *proxy,
                             const char *id) {

    struct same same = {.proxy = proxy, .id = id};

    ov_dict_for_each(self->proxies, &same, search_same);

    for (size_t i = 1; !same.found && (i <= ov_list_count(self->lost)); i++)
        search_same(self, ov_list_get(self->lost, i), &same);

    return same.found;
}

/*----------------------------------------------------------------------------*/

/* @returns 0 if the proxy id is registered at the socket, else an error */
static uint64_t register_unlocked(ov_vocs_frontend *self, int socket,
                                  const char *id) {

    Proxy *proxy = ov_dict_get(self->proxies, (void *)(intptr_t)socket);

    // sent again: nothing changes
    if (proxy)
        return (0 == strcmp(proxy->id, id)) ? 0 : OV_ERROR_CODE_ALREADY_SET;

    proxy = calloc(1, sizeof(Proxy));
    if (!proxy) return OV_ERROR_CODE_PROCESSING_ERROR;

    proxy->socket = socket;
    ov_id_set(proxy->id, id);

    /* The proxy is back before we were told that its old connection is gone.
     * It dropped the sessions of that one itself. */
    Proxy *old = other_unlocked(self, proxy, id);

    if (!ov_dict_set(self->proxies, (void *)(intptr_t)socket, proxy, NULL)) {
        free(proxy);
        return OV_ERROR_CODE_PROCESSING_ERROR;
    }

    if (old && !old->lost && !old->replaced) {
        old->replaced = true;
        old->closing = ov_app_close(self->app, old->socket);
        if (!old->closing)
            ov_log_error("failed to close the old connection of ICE proxy "
                         "%s, tried again",
                         old->id);
    }

    ov_log_info("ICE proxy %s registered at socket %i", id, socket);
    return 0;
}

/*----------------------------------------------------------------------------*/

/* Tell that the proxy is registered, unless it was told before. If there is an
 * old connection of the proxy that one is told as lost first: cb_check pushes
 * the event until it is done. */
static void cb_announce(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    UNUSED(name);
    UNUSED(input);

    ov_vocs_frontend *self = ov_vocs_frontend_cast(userdata);
    Proxy *proxy = enter(self, socket);
    if (!proxy) return;

    if (!lock(self)) {
        leave(self, proxy);
        return;
    }
    bool now = !proxy->announced && !proxy->lost &&
               !other_unlocked(self, proxy, proxy->id);
    if (now) proxy->announced = true;
    unlock(self);

    if (now && self->config.callback.proxy.registered)
        self->config.callback.proxy.registered(self->config.callback.userdata,
                                               proxy->id);

    leave(self, proxy);
}

/*----------------------------------------------------------------------------*/

static void cb_login(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    ov_vocs_frontend *self = ov_vocs_frontend_cast(userdata);
    if (!self || !input || ov_value_api_get_response(input)) return;

    uint64_t code = ov_peer_login_check(self->login, socket, input);

    if (0 != code) {
        answer(self, socket, input, code,
               (OV_ERROR_CODE_AUTH == code) ? OV_ERROR_DESC_AUTH
                                            : OV_ERROR_DESC_PROCESSING_ERROR);
        return;
    }

    if (!lock(self)) {
        answer(self, socket, input, OV_ERROR_CODE_PROCESSING_ERROR,
               OV_ERROR_DESC_PROCESSING_ERROR);
        return;
    }

    ov_value *data = ov_app_get_socket_data(self->app, socket);
    bool closed = ov_value_is_true(ov_value_object_get(data, KEY_CLOSED));

    /* The proxy registers once, right after its first login. If that one was
     * refused, it logs in again, but does not register again. */
    ov_id id = {0};
    const char *early =
        ov_value_get_string(ov_value_object_get(data, KEY_ID));
    if (ov_id_valid(early)) ov_id_set(id, early);

    ov_value *flag = ov_value_true();
    if (!ov_value_object_set(data, KEY_LOGIN, flag)) flag = ov_value_free(flag);

    // (refused if the connection of this worker is closed)
    if (closed || !flag || !ov_app_set_socket_data(self->app, socket, &data))
        code = OV_ERROR_CODE_PROCESSING_ERROR;
    else if (0 != id[0])
        register_unlocked(self, socket, id);

    unlock(self);
    ov_value_free(data);

    answer(self, socket, input, code, OV_ERROR_DESC_PROCESSING_ERROR);
    cb_announce(self, name, socket, input);
}

/*----------------------------------------------------------------------------*/

static void cb_register(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    ov_vocs_frontend *self = ov_vocs_frontend_cast(userdata);
    if (!self || !input || ov_value_api_get_response(input)) return;

    const char *id = ov_value_api_get_uuid(ov_value_api_get_parameter(input));

    if (!ov_id_valid(id)) {
        answer(self, socket, input, OV_ERROR_CODE_INPUT_ERROR,
               OV_ERROR_DESC_INPUT_ERROR);
        return;
    }

    ov_app_protocol_check(input, "ICE proxy", socket);

    uint64_t code = OV_ERROR_CODE_AUTH;

    if (!lock(self)) {
        answer(self, socket, input, OV_ERROR_CODE_PROCESSING_ERROR,
               OV_ERROR_DESC_PROCESSING_ERROR);
        return;
    }

    ov_value *data = ov_app_get_socket_data(self->app, socket);
    bool closed = ov_value_is_true(ov_value_object_get(data, KEY_CLOSED));

    if (!closed && ov_value_is_true(ov_value_object_get(data, KEY_LOGIN))) {

        code = register_unlocked(self, socket, id);

    } else if (!closed) {

        // see cb_login
        ov_value *early = ov_value_string(id);
        if (!ov_value_object_set(data, KEY_ID, early)) ov_value_free(early);
        if (ov_app_set_socket_data(self->app, socket, &data)) data = NULL;
    }

    unlock(self);
    ov_value_free(data);

    answer(self, socket, input, code,
           (OV_ERROR_CODE_AUTH == code)          ? OV_ERROR_DESC_AUTH
           : (OV_ERROR_CODE_ALREADY_SET == code) ? OV_ERROR_DESC_ALREADY_SET
                                                 : OV_ERROR_DESC_PROCESSING_ERROR);

    if (0 == code) cb_announce(self, name, socket, input);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS OF THE PROXIES (workers)
 *
 *      Whoever did not log in and register is no proxy, and ignored (enter).
 *
 *      Nothing is answered here: the proxy would take the answer for a
 *      request, and answer it.
 *
 *      ------------------------------------------------------------------------
 */

/* A session nobody knows at our side: the proxy would keep it forever */
static void drop_unknown(ov_vocs_frontend *self, int socket, const char *id) {

    ov_value *out = ov_ice_proxy_vocs_msg_drop_session(id);

    if (out && !ov_app_send(self->app, socket, out))
        ov_log_error("failed to drop a session at socket %i", socket);

    ov_value_free(out);
}

/*----------------------------------------------------------------------------*/

/* @returns 0 if the session is stored, else an error */
static uint64_t session_add(ov_vocs_frontend *self, Proxy *proxy,
                            const char *id) {

    uint64_t code = OV_ERROR_CODE_PROCESSING_ERROR;

    Session *session = calloc(1, sizeof(Session));
    char *key = strdup(id);

    if (session && key) {
        session->proxy = proxy;
        ov_id_set(session->id, id);
    }

    if (!lock(self)) {
        free(key);
        free(session);
        return OV_ERROR_CODE_PROCESSING_ERROR;
    }

    // an id in use is not taken over
    if (ov_dict_get(self->sessions, id)) {
        code = OV_ERROR_CODE_ALREADY_SET;
    } else if (session && key &&
               ov_dict_set(self->sessions, key, session, NULL)) {
        proxy->sessions++;
        code = 0;
    }

    unlock(self);

    if (0 != code) {
        free(key);
        free(session);
    }

    return code;
}

/*----------------------------------------------------------------------------*/

static void session_created(ov_vocs_frontend *self, Proxy *proxy, int socket,
                            const ov_value *input) {

    const ov_value *res = ov_value_api_get_response(input);
    if (!res) return;

    const ov_vocs_frontend_session session = {
        .id = ov_value_get_string(ov_value_object_get(res, OV_KEY_SESSION)),
        .proxy = proxy->id,
        .sdp = ov_value_get_string(ov_value_object_get(res, OV_KEY_SDP)),
        .stream = ov_ice_proxy_vocs_stream_forward_data_from_value(
            ov_value_array_get(ov_value_object_get(res, OV_KEY_PROXY), 0))};

    Request *request = take_answered(self, proxy, CREATE_SESSION, input);

    if (!request) {
        // answered too late
        ov_log_error("unexpected session of the ICE proxy %s", proxy->id);
        if (!ov_value_api_get_error(input) &&
            !is_session_of(self, proxy, session.id))
            drop_unknown(self, socket, session.id);
        return;
    }

    if (ov_value_api_get_error(input)) {
        request_done(self, request, result_of(input), NULL);
        return;
    }

    uint64_t code = 0;

    if (!session.sdp || !ov_id_valid(session.id) ||
        !ov_ice_proxy_vocs_stream_forward_data_check_valid(&session.stream))
        code = OV_ERROR_CODE_COMMS_ERROR;
    else
        code = session_add(self, proxy, session.id);

    if (0 == code) {
        request_done(self, request, (ov_result){0}, &session);
        return;
    }

    ov_result result = result_error(
        code, (OV_ERROR_CODE_COMMS_ERROR == code)   ? OV_ERROR_DESC_COMMS_ERROR
              : (OV_ERROR_CODE_ALREADY_SET == code) ? OV_ERROR_DESC_ALREADY_SET
                                                    : OV_ERROR_DESC_PROCESSING_ERROR);

    ov_log_error("session of the ICE proxy %s refused: %s", proxy->id,
                 ov_result_get_message(result));

    if (!is_session_of(self, proxy, session.id))
        drop_unknown(self, socket, session.id);

    request_done(self, request, result, NULL);
}

/*----------------------------------------------------------------------------*/

static void close_session(ov_vocs_frontend *self, const Proxy *proxy,
                          const char *id, ov_vocs_frontend_closed reason) {

    if (!lock(self)) return;
    Session *session = session_of_unlocked(self, proxy, id);
    if (session) take_session_unlocked(self, session);
    unlock(self);

    if (session) session_done(self, session, reason);
}

/*----------------------------------------------------------------------------*/

static void session_dropped(ov_vocs_frontend *self, Proxy *proxy, int socket,
                            const ov_value *input) {

    UNUSED(socket);
    if (!ov_value_api_get_response(input)) return;

    // (also the answer to drop_unknown, which is no request)
    Request *request =
        take_answered(self, proxy, OV_VOCS_FRONTEND_DROP_SESSION, input);
    if (!request) return;

    /* The proxy fails to drop a session only if it does not know it. Either
     * way the session is gone, which is what was asked for. */
    close_session(self, proxy, request->session,
                  OV_VOCS_FRONTEND_CLOSED_DROPPED);

    request_done(self, request, (ov_result){0}, NULL);
}

/*----------------------------------------------------------------------------*/

static void session_completed(ov_vocs_frontend *self, Proxy *proxy, int socket,
                              const ov_value *input) {

    UNUSED(socket);

    const ov_value *par = ov_value_api_get_parameter(input);
    const char *id = ov_ice_proxy_vocs_msg_get_session_id(input);
    const char *state =
        ov_value_get_string(ov_value_object_get(par, OV_KEY_STATE));

    if (!state || !is_session_of(self, proxy, id)) return;

    if (OV_ICE_COMPLETED != ov_ice_state_from_string(state)) {

        // the proxy dropped the session already
        close_session(self, proxy, id, OV_VOCS_FRONTEND_CLOSED_FAILED);
        return;
    }

    if (self->config.callback.session.completed)
        self->config.callback.session.completed(self->config.callback.userdata,
                                                id);
}

/*----------------------------------------------------------------------------*/

static void answered(ov_vocs_frontend *self, const Proxy *proxy,
                     ov_vocs_frontend_request type, const ov_value *input) {

    if (!ov_value_api_get_response(input)) return;

    Request *request = take_answered(self, proxy, type, input);
    if (request) request_done(self, request, result_of(input), NULL);
}

/*----------------------------------------------------------------------------*/

static void session_updated(ov_vocs_frontend *self, Proxy *proxy, int socket,
                            const ov_value *input) {

    UNUSED(socket);
    answered(self, proxy, OV_VOCS_FRONTEND_UPDATE_ANSWER, input);
}

/*----------------------------------------------------------------------------*/

static void talk(ov_vocs_frontend *self, Proxy *proxy, int socket,
                 const ov_value *input) {

    UNUSED(socket);
    answered(self, proxy, OV_VOCS_FRONTEND_TALK, input);
}

/*----------------------------------------------------------------------------*/

static void candidate(ov_vocs_frontend *self, Proxy *proxy, int socket,
                      const ov_value *input) {

    UNUSED(socket);

    if (ov_value_api_get_response(input)) {
        answered(self, proxy, OV_VOCS_FRONTEND_CANDIDATE, input);
        return;
    }

    const char *id = ov_ice_proxy_vocs_msg_get_session_id(input);
    ov_ice_candidate_info info =
        ov_ice_candidate_info_from_value(ov_value_api_get_parameter(input));

    if (!is_session_of(self, proxy, id) || !info.candidate || !info.ufrag)
        return;

    if (self->config.callback.candidate)
        self->config.callback.candidate(self->config.callback.userdata, id,
                                        &info);
}

/*----------------------------------------------------------------------------*/

static void end_of_candidates(ov_vocs_frontend *self, Proxy *proxy, int socket,
                              const ov_value *input) {

    UNUSED(socket);

    if (ov_value_api_get_response(input)) {
        answered(self, proxy, OV_VOCS_FRONTEND_END_OF_CANDIDATES, input);
        return;
    }

    const char *id = ov_ice_proxy_vocs_msg_get_session_id(input);

    if (is_session_of(self, proxy, id) &&
        self->config.callback.end_of_candidates)
        self->config.callback.end_of_candidates(self->config.callback.userdata,
                                                id);
}

/*----------------------------------------------------------------------------*/

static const struct {

    const char *name;
    void (*process)(ov_vocs_frontend *self, Proxy *proxy, int socket,
                    const ov_value *input);

} proxy_events[] = {{OV_KEY_ICE_SESSION_CREATE, session_created},
                    {OV_KEY_ICE_SESSION_DROP, session_dropped},
                    {OV_KEY_ICE_SESSION_UPDATE, session_updated},
                    {OV_KEY_ICE_SESSION_COMPLETED, session_completed},
                    {OV_ICE_STRING_CANDIDATE, candidate},
                    {OV_ICE_STRING_END_OF_CANDIDATES, end_of_candidates},
                    {OV_KEY_TALK, talk}};

#define PROXY_EVENTS (sizeof(proxy_events) / sizeof(proxy_events[0]))

/*----------------------------------------------------------------------------*/

static void cb_proxy_event(void *userdata, const char *name, int socket,
                           const ov_value *input) {

    ov_vocs_frontend *self = ov_vocs_frontend_cast(userdata);
    if (!name || !input) return;

    Proxy *proxy = enter(self, socket);
    if (!proxy) return;

    for (size_t i = 0; i < PROXY_EVENTS; i++)
        if (0 == strcmp(name, proxy_events[i].name))
            proxy_events[i].process(self, proxy, socket, input);

    leave(self, proxy);
}

/*----------------------------------------------------------------------------*/

static bool register_events(ov_vocs_frontend *self) {

    for (size_t i = 0; i < PROXY_EVENTS; i++)
        if (!ov_app_register(self->app, proxy_events[i].name, self,
                             cb_proxy_event))
            return false;

    return ov_app_register(self->app, OV_PEER_LOGIN_EVENT, self, cb_login) &&
           ov_app_register(self->app, OV_KEY_REGISTER, self, cb_register) &&
           ov_app_register(self->app, EVENT_ANNOUNCE, self, cb_announce);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_vocs_frontend *ov_vocs_frontend_create(ov_vocs_frontend_config config) {

    ov_vocs_frontend *self = NULL;

    if (!config.loop || !config.io) goto error;

    if (0 == config.listener.socket.host[0]) {
        ov_log_error("frontend config without socket for the ICE proxies");
        goto error;
    }

    if (!ov_peer_login_socket_allowed(&config.listener.socket,
                                      config.plaintext,
                                      "socket for the ICE proxies"))
        goto error;

    if (0 == config.password.path[0]) {
        ov_log_error("frontend config without password of the ICE proxies");
        goto error;
    }

    if (0 == config.limits.request_usec)
        config.limits.request_usec = DEFAULT_REQUEST_USEC;

    self = calloc(1, sizeof(ov_vocs_frontend));
    if (!self) goto error;

    // (free needs the lock)
    if (!ov_thread_lock_init(&self->lock, LOCK_USEC)) {
        free(self);
        self = NULL;
        goto error;
    }

    self->magic_bytes = OV_VOCS_FRONTEND_MAGIC_BYTES;
    self->config = config;
    self->timer = OV_TIMER_INVALID;

    ov_dict_config d_config = ov_dict_intptr_key_config(255);
    d_config.value.data_function.free = ov_data_pointer_free;
    self->proxies = ov_dict_create(d_config);

    d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = ov_data_pointer_free;
    self->sessions = ov_dict_create(d_config);

    d_config.value.data_function.free = request_free;
    self->requests = ov_dict_create(d_config);

    self->lost = ov_linked_list_create((ov_list_config){0});
    self->login = ov_peer_login_create(config.password.path, "ICE proxies");

    if (!self->proxies || !self->sessions || !self->requests || !self->lost ||
        !self->login)
        goto error;

    self->app = ov_app_create(
        (ov_app_config){.loop = config.loop,
                        .io = config.io,
                        .name = "vocs_frontend",
                        .callbacks.userdata = self,
                        .callbacks.close = cb_close,
                        .limits.threads = config.limits.threads});

    if (!self->app || !register_events(self)) goto error;

    timer_set(self, CHECK_MIN_USEC);
    if (OV_TIMER_INVALID == self->timer) goto error;

    if (-1 == ov_app_open_listener(self->app, config.listener)) {
        ov_log_error("failed to open the socket for the ICE proxies %s:%i",
                     config.listener.socket.host, config.listener.socket.port);
        goto error;
    }

    return self;
error:
    ov_vocs_frontend_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_vocs_frontend *ov_vocs_frontend_free(ov_vocs_frontend *self) {

    if (!ov_vocs_frontend_cast(self)) return self;

    ov_timer_keep_unset(self->config.loop, self->timer, self, cb_check);
    self->timer = OV_TIMER_INVALID;

    /* Waits for the workers, and does not call cb_close. They call back with
     * self: kept as long as the app is there. */
    self->app = ov_app_free(self->app);
    if (self->app) return self;

    self->requests = ov_dict_free(self->requests);
    self->sessions = ov_dict_free(self->sessions);
    self->proxies = ov_dict_free(self->proxies);

    Proxy *proxy = NULL;
    while ((proxy = ov_list_pop(self->lost))) free(proxy);
    self->lost = ov_list_free(self->lost);

    self->login = ov_peer_login_free(self->login);
    ov_thread_lock_clear(&self->lock);

    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_vocs_frontend *ov_vocs_frontend_cast(const void *data) {

    if (!data || (OV_VOCS_FRONTEND_MAGIC_BYTES != ov_magic_u16(data)))
        return NULL;

    return (ov_vocs_frontend *)data;
}

/*----------------------------------------------------------------------------*/

ov_vocs_frontend_config
ov_vocs_frontend_config_from_value(const ov_value *input) {

    ov_vocs_frontend_config out = {0};

    const ov_value *config = ov_value_object_get(input, OV_KEY_FRONTEND);
    if (!config) config = input;

    out.listener = ov_io_socket_config_from_value(config);
    out.plaintext = ov_value_is_true(ov_value_object_get(config, "plaintext"));

    const char *path = ov_value_get_string(ov_value_pointer_get(
        config, "/" OV_KEY_PASSWORD "/" OV_KEY_PATH));

    // not cut if it is too long: some other file was used
    if (path && (strlen(path) < PATH_MAX))
        memcpy(out.password.path, path, strlen(path) + 1);
    else if (path)
        ov_log_error("frontend config: password path is too long, ignored");

    const ov_value *usec = ov_value_pointer_get(
        config, "/" OV_KEY_LIMITS "/request_usec");

    if (usec && !ov_value_get_uint64(usec, UINT32_MAX,
                                     &out.limits.request_usec)) {
        ov_log_error("frontend config: request_usec is no valid number, "
                     "default used");
        out.limits.request_usec = 0;
    }

    uint64_t threads = 0;
    const ov_value *val =
        ov_value_pointer_get(config, "/" OV_KEY_LIMITS "/threads");

    if (val && !ov_value_get_uint64(val, 1024, &threads))
        ov_log_error("frontend config: threads is no valid number, "
                     "default used");
    else
        out.limits.threads = (size_t)threads;

    return out;
}

/*----------------------------------------------------------------------------*/

static size_t count(const ov_vocs_frontend *self, ov_dict *const *dict) {

    if (!lock(self)) return 0;
    int64_t items = ov_dict_count(*dict);
    unlock(self);
    return (0 < items) ? (size_t)items : 0;
}

/*----------------------------------------------------------------------------*/

size_t ov_vocs_frontend_count_proxies(const ov_vocs_frontend *self) {

    return ov_vocs_frontend_cast(self) ? count(self, &self->proxies) : 0;
}

/*----------------------------------------------------------------------------*/

size_t ov_vocs_frontend_count_sessions(const ov_vocs_frontend *self) {

    return ov_vocs_frontend_cast(self) ? count(self, &self->sessions) : 0;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SESSION FUNCTIONS (any thread)
 *
 *      ------------------------------------------------------------------------
 */

/* Send msg with an id of our own and keep the request. The answer is processed
 * once the lock is released. */
static bool send_unlocked(ov_vocs_frontend *self, int type, Proxy *proxy,
                          const char *uuid, const char *session_id,
                          const char *talk, ov_value *msg) {

    char *key = NULL;
    Request *request = calloc(1, sizeof(Request));
    if (!request || !msg) goto error;

    request->type = type;
    request->proxy = proxy;
    request->expires_usec =
        ov_time_get_abs_timeout_usec(self->config.limits.request_usec);
    request->uuid = strdup(uuid);

    if (talk && !(request->talk = strdup(talk))) goto error;

    if (session_id) ov_id_set(request->session, session_id);
    ov_id_fill_with_uuid(request->id);
    key = strdup(request->id);

    if (!request->uuid || !key || !ov_value_api_set_uuid(msg, request->id))
        goto error;

    if (!ov_app_send(self->app, proxy->socket, msg)) {
        ov_log_error("failed to send to the ICE proxy %s", proxy->id);
        goto error;
    }

    if (!ov_dict_set(self->requests, key, request, NULL)) goto error;

    if (CREATE_SESSION == type) proxy->creating++;
    return true;
error:
    free(key);
    request_free(request);
    return false;
}

/*----------------------------------------------------------------------------*/

/* One which does not answer had the least sessions soon, and so got each new
 * one: it is used only if there is no other */
static bool search_least(const void *key, void *value, void *data) {

    if (!key) return true;

    Proxy *proxy = value;
    Proxy **least = data;

    if (!proxy->announced || proxy->replaced) return true;

    if (*least && (proxy->silent != (*least)->silent)) {
        if (!proxy->silent) *least = proxy;
        return true;
    }

    if (!*least || (proxy->sessions + proxy->creating <
                    (*least)->sessions + (*least)->creating))
        *least = proxy;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_frontend_create_session(ov_vocs_frontend *self, const char *uuid) {

    if (!ov_vocs_frontend_cast(self) || !uuid) return false;

    // ov_ice_proxy_vocs_msg_create_session has no type, the proxy refuses it
    ov_value *msg =
        ov_value_api_message_create(OV_KEY_ICE_SESSION_CREATE, NULL, 0);

    bool ok = ov_value_api_set_type(ov_value_api_set_parameter(msg),
                                    ov_media_type_to_string(OV_MEDIA_OFFER));

    Proxy *proxy = NULL;

    if (lock(self)) {
        ov_dict_for_each(self->proxies, &proxy, search_least);
        ok = ok && proxy &&
             send_unlocked(self, CREATE_SESSION, proxy, uuid, NULL, NULL, msg);
        unlock(self);
    } else {
        ok = false;
    }

    if (!proxy) ov_log_error("no ICE proxy registered to create a session");

    ov_value_free(msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* Send msg (freed here) to the proxy of the session */
static bool send_to_session(ov_vocs_frontend *self,
                            ov_vocs_frontend_request type, const char *uuid,
                            const char *session_id, const char *talk,
                            ov_value *msg) {

    bool ok = false;

    if (ov_vocs_frontend_cast(self) && uuid && session_id && msg &&
        lock(self)) {
        const Session *session = ov_dict_get(self->sessions, session_id);
        ok = session && !session->proxy->lost && !session->proxy->replaced &&
             send_unlocked(self, (int)type, session->proxy, uuid, session_id,
                           talk, msg);
        unlock(self);
    }

    ov_value_free(msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_frontend_drop_session(ov_vocs_frontend *self, const char *uuid,
                                   const char *session_id) {

    return send_to_session(self, OV_VOCS_FRONTEND_DROP_SESSION, uuid,
                           session_id, NULL,
                           ov_ice_proxy_vocs_msg_drop_session(session_id));
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_frontend_update_answer(ov_vocs_frontend *self, const char *uuid,
                                    const char *session_id, const char *sdp) {

    if (!session_id) return false;

    return send_to_session(self, OV_VOCS_FRONTEND_UPDATE_ANSWER, uuid,
                           session_id, NULL,
                           ov_ice_proxy_vocs_msg_update_session(
                               uuid, session_id, OV_MEDIA_ANSWER, sdp));
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_frontend_candidate_in(ov_vocs_frontend *self, const char *uuid,
                                   const char *session_id,
                                   const ov_ice_candidate_info *info) {

    return send_to_session(self, OV_VOCS_FRONTEND_CANDIDATE, uuid, session_id,
                           NULL, ov_ice_proxy_vocs_msg_candidate(session_id, info));
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_frontend_end_of_candidates_in(ov_vocs_frontend *self,
                                           const char *uuid,
                                           const char *session_id) {

    return send_to_session(self, OV_VOCS_FRONTEND_END_OF_CANDIDATES, uuid,
                           session_id, NULL,
                           ov_ice_proxy_vocs_msg_end_of_candidates(session_id));
}

/*----------------------------------------------------------------------------*/

/* Talk off with the name of the loop only, which
 * ov_ice_proxy_vocs_msg_talk does not create */
static ov_value *msg_talk_off(const char *session_id, const char *loop) {

    ov_value *msg = ov_value_api_message_create(OV_KEY_TALK, NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value *data = ov_value_object();

    ov_value *id = ov_value_string(session_id);
    ov_value *name = ov_value_string(loop);
    ov_value *on = ov_value_false();

    if (ov_value_object_set(par, OV_KEY_SESSION, id)) id = NULL;
    if (ov_value_object_set(par, OV_KEY_ON, on)) on = NULL;
    if (ov_value_object_set(data, OV_KEY_NAME, name)) name = NULL;
    if (ov_value_object_set(par, OV_KEY_LOOP, data)) data = NULL;

    if (id || name || data || on) msg = ov_value_free(msg);

    ov_value_free(id);
    ov_value_free(name);
    ov_value_free(on);
    ov_value_free(data);
    return msg;
}

/*----------------------------------------------------------------------------*/

/* Nobody asked for it, the answer is ignored */
static bool talk_off(ov_vocs_frontend *self, const char *session_id,
                     const char *loop) {

    ov_value *msg = msg_talk_off(session_id, loop);

    if (!lock(self)) {
        ov_value_free(msg);
        return false;
    }
    const Session *session = ov_dict_get(self->sessions, session_id);
    bool ok = !session || session->proxy->lost ||
              (msg && ov_app_send(self->app, session->proxy->socket, msg));
    unlock(self);

    ov_value_free(msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_frontend_talk(ov_vocs_frontend *self, const char *uuid,
                           const char *session_id, bool on,
                           ov_mc_loop_data data) {

    if (!session_id || (0 == data.name[0])) return false;

    data.name[OV_MC_LOOP_NAME_MAX - 1] = 0;

    return send_to_session(
        self, OV_VOCS_FRONTEND_TALK, uuid, session_id, on ? data.name : NULL,
        on ? ov_ice_proxy_vocs_msg_talk(uuid, session_id, true, data)
           : msg_talk_off(session_id, data.name));
}
