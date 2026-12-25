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
        @file           ov_vocs_backend.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "../include/ov_vocs_backend.h"
#include <ov_app/ov_peer_login.h>

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_convert.h>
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
#include <ov_net/ov_timer_keep.h>

#include <stdlib.h>
#include <string.h>

#define OV_VOCS_BACKEND_MAGIC_BYTES 0x70c8

#define DEFAULT_REQUEST_USEC (5ULL * 1000 * 1000)

/* A lock which is waited for that long is logged, see ov_thread_lock_lock */
#define LOCK_USEC (1000ULL * 1000)

/* Interval of cb_check */
#define CHECK_MIN_USEC (10ULL * 1000)
#define CHECK_MAX_USEC (100ULL * 1000)

/* Data of the socket */
#define KEY_LOGIN "login"   // true: logged in
#define KEY_ID "id"         // id of a register received before the login
#define KEY_CLOSED "closed" // true: see cb_close

/*----------------------------------------------------------------------------*/

struct ov_vocs_backend {

    uint16_t magic_bytes;
    ov_vocs_backend_config config;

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

    ov_dict *mixers; // socket -> Mixer, each one connected and registered
    ov_list *lost;   // Mixer not connected any more, not told yet

    /* The mixers which can be acquired, and their users. (It has a lock of its
     * own, but is to be changed together with the mixers) */
    ov_mixer_registry *registry;

    ov_peer_login *login;
};

/*----------------------------------------------------------------------------*/

typedef struct Mixer {

    ov_id id;
    int socket;

    /* Not answered yet. Only the first one is sent, see ask_unlocked. */
    ov_list *requests;

    /* Who uses the mixer, empty: free. Kept if the mixer is broken, until the
     * user was told. */
    char user[OV_HOST_NAME_MAX];
    uint64_t use;  // changed with each acquire and release
    bool acquired; // the mixer accepted the user

    /* Workers which process a message of the mixer. The mixer is neither told
     * as lost nor freed until they are done. */
    size_t busy;

    bool authenticated; // told to the io
    bool ready;         // within the registry
    bool broken;        // not used any more, to be closed
    bool closing;       // closed by us

} Mixer;

/*----------------------------------------------------------------------------*/

/* The uuid of the caller may be one of a client, which is not unique: the
 * mixer gets one of our own (id) */
typedef struct Request {

    ov_id id;
    ov_vocs_backend_request type;
    uint64_t use; // the one of the mixer
    uint64_t expires_usec;

    ov_value *msg;

    char *uuid;
    char *user;
    char *loop; // may be NULL
    uint8_t volume;

} Request;

/*----------------------------------------------------------------------------*/

/* Event of each request, by ov_vocs_backend_request */
static const char *const events[] = {
    [OV_VOCS_BACKEND_ACQUIRE] = OV_KEY_ACQUIRE,
    [OV_VOCS_BACKEND_FORWARD] = OV_KEY_FORWARD,
    [OV_VOCS_BACKEND_RELEASE] = OV_KEY_RELEASE,
    [OV_VOCS_BACKEND_JOIN] = OV_KEY_JOIN,
    [OV_VOCS_BACKEND_LEAVE] = OV_KEY_LEAVE,
    [OV_VOCS_BACKEND_VOLUME] = OV_KEY_VOLUME,
    [OV_VOCS_BACKEND_STATE] = OV_KEY_STATE};

#define EVENTS (sizeof(events) / sizeof(events[0]))

/*----------------------------------------------------------------------------*/

static void *request_free(void *data) {

    Request *request = data;
    if (!request) return NULL;

    ov_value_free(request->msg);
    free(request->uuid);
    free(request->user);
    free(request->loop);
    free(request);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void *mixer_free(void *data) {

    Mixer *mixer = data;
    if (!mixer) return NULL;

    ov_list_free(mixer->requests);
    free(mixer);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool lock(const ov_vocs_backend *self) {

    // waits as long as it takes
    return self && ov_thread_lock_lock((ov_thread_lock *)&self->lock);
}

static void unlock(const ov_vocs_backend *self) {

    ov_thread_lock_unlock((ov_thread_lock *)&self->lock);
}

/*----------------------------------------------------------------------------*/

/* Results are cleared by request_done */

static ov_result result_error(uint64_t code, const char *desc) {

    ov_result result = {0};
    ov_result_set(&result, OV_ERROR_CODE_UNKNOWN, desc ? desc : "");

    /* The code of a mixer may be no int. It is set in any case: an error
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

/* The mixer a worker processes a message for, NULL if there is none.
 * To be ended with leave. */
static Mixer *enter(ov_vocs_backend *self, int socket) {

    if (!self || !lock(self)) return NULL;
    Mixer *mixer = ov_dict_get(self->mixers, (void *)(intptr_t)socket);
    if (mixer) mixer->busy++;
    unlock(self);

    return mixer;
}

/*----------------------------------------------------------------------------*/

static void leave(ov_vocs_backend *self, Mixer *mixer) {

    if (!lock(self)) return;
    mixer->busy--;
    unlock(self);
}

/*----------------------------------------------------------------------------*/

/* Nobody knows the state of the mixer, or cannot reach it: it is not acquired
 * any more, and closed by cb_check (the connection must not be closed with the
 * lock held, see cb_close) */
static void set_broken_unlocked(ov_vocs_backend *self, Mixer *mixer) {

    if (mixer->broken) return;

    mixer->broken = true;
    if (mixer->ready)
        ov_mixer_registry_unregister_mixer(self->registry, mixer->socket);
}

/*----------------------------------------------------------------------------*/

/* The user has no mixer any more */
static void drop_user_unlocked(ov_vocs_backend *self, Mixer *mixer) {

    if (!mixer->broken)
        ov_mixer_registry_release_user(self->registry, mixer->user);

    mixer->user[0] = 0;
    mixer->acquired = false;
    mixer->use++;
}

/*----------------------------------------------------------------------------*/

static Request *first_unlocked(const Mixer *mixer) {

    return ov_list_get(mixer->requests, 1);
}

/*----------------------------------------------------------------------------*/

/* Send the first request. If this fails it is answered once the mixer is
 * closed, as all others. */
static void send_first_unlocked(ov_vocs_backend *self, Mixer *mixer) {

    Request *request = first_unlocked(mixer);
    if (!request || mixer->broken) return;

    request->expires_usec =
        ov_time_get_abs_timeout_usec(self->config.limits.request_usec);

    if (ov_app_send(self->app, mixer->socket, request->msg)) return;

    ov_log_error("failed to send %s to the mixer %s", events[request->type],
                 mixer->id);
    set_broken_unlocked(self, mixer);
}

/*----------------------------------------------------------------------------*/

/* Take the first request: whoever does answers it, so it is done once */
static Request *take_first_unlocked(ov_vocs_backend *self, Mixer *mixer,
                                    bool ok) {

    Request *request = ov_list_remove(mixer->requests, 1);
    if (!request) return NULL;

    if (OV_VOCS_BACKEND_ACQUIRE != request->type) return request;

    // the user may have released the mixer meanwhile
    if (request->use != mixer->use) return request;

    if (ok)
        mixer->acquired = true;
    else
        drop_user_unlocked(self, mixer);

    return request;
}

/*----------------------------------------------------------------------------*/

/* The mixer of the user, NULL if there is none (which can be used) */
static Mixer *mixer_of_unlocked(const ov_vocs_backend *self,
                                const char *user) {

    ov_mixer_data data = ov_mixer_registry_get_user(self->registry, user);

    if (0 == data.user[0]) return NULL;

    return ov_dict_get(self->mixers, (void *)(intptr_t)data.socket);
}

/*----------------------------------------------------------------------------*/

/* Some mixer by user or id, connected or not told as lost yet */
struct search {

    const char *user;
    const char *id;
    Mixer *found;
};

static bool search_mixer(const void *key, void *value, void *data) {

    if (!key) return true;

    Mixer *mixer = value;
    struct search *search = data;

    if ((search->user && (0 == strcmp(search->user, mixer->user))) ||
        (search->id && !mixer->broken && (0 == strcmp(search->id, mixer->id))))
        search->found = mixer;

    return true;
}

static bool has_mixer_unlocked(const ov_vocs_backend *self, const char *user) {

    struct search search = {.user = user};

    ov_dict_for_each(self->mixers, &search, search_mixer);

    for (size_t i = 1; !search.found && (i <= ov_list_count(self->lost)); i++)
        search_mixer(self, ov_list_get(self->lost, i), &search);

    return NULL != search.found;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CALLS OF THE CALLBACKS (without lock)
 *
 *      ------------------------------------------------------------------------
 */

/* Answer a request taken, and free it and the result */
static void request_done(const ov_vocs_backend *self, Request *request,
                         ov_result result, const ov_value *state) {

    const ov_vocs_backend_response response = {.request = request->type,
                                               .uuid = request->uuid,
                                               .user = request->user,
                                               .loop = request->loop,
                                               .volume = request->volume,
                                               .state = state,
                                               .result = result};

    if (self->config.callback.response)
        self->config.callback.response(self->config.callback.userdata,
                                       &response);

    ov_result_clear(&result);
    request_free(request);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      THREAD OF THE EVENT LOOP
 *
 *      ------------------------------------------------------------------------
 */

struct select {

    bool expired; // else broken
    uint64_t now_usec;
    Mixer *found;
};

static bool select_mixer(const void *key, void *value, void *data) {

    if (!key) return true;

    Mixer *mixer = value;
    struct select *select = data;

    if (select->expired) {

        const Request *request = first_unlocked(mixer);

        if (request && !mixer->broken &&
            (select->now_usec >= request->expires_usec))
            select->found = mixer;

    } else if (mixer->broken && !mixer->closing) {

        select->found = mixer;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* A mixer which did not answer in time is not used any more: else the answer
 * may come when it is used by someone else */
static void tell_expired(ov_vocs_backend *self) {

    Request *request = NULL;

    do {

        struct select select = {.expired = true,
                                .now_usec = ov_time_get_abs_timeout_usec(0)};

        if (!lock(self)) return;

        ov_dict_for_each(self->mixers, &select, select_mixer);

        if (select.found) {
            ov_log_error("mixer %s did not answer in time",
                         select.found->id);
            set_broken_unlocked(self, select.found);
        }

        request = select.found ? take_first_unlocked(self, select.found, false)
                               : NULL;
        unlock(self);

        if (request)
            request_done(self, request,
                         result_error(OV_ERROR_TIMEOUT, OV_ERROR_DESC_TIMEOUT),
                         NULL);

    } while (request);
}

/*----------------------------------------------------------------------------*/

static void close_broken(ov_vocs_backend *self) {

    struct select select = {0};

    do {

        select = (struct select){0};

        if (!lock(self)) return;
        ov_dict_for_each(self->mixers, &select, select_mixer);
        int socket = select.found ? select.found->socket : -1;
        if (select.found) select.found->closing = true;
        unlock(self);

        // calls cb_close. Nobody else closes the socket meanwhile.
        if (select.found && !ov_app_close(self->app, socket)) {

            ov_log_error("failed to close the mixer at socket %i, tried again",
                         socket);

            // with the next check
            if (!lock(self)) return;
            Mixer *mixer = ov_dict_get(self->mixers, (void *)(intptr_t)socket);
            if (mixer) mixer->closing = false;
            unlock(self);
            return;
        }

    } while (select.found);
}

/*----------------------------------------------------------------------------*/

/* Tell about all mixers lost no worker uses any more */
static void tell_lost(ov_vocs_backend *self) {

    size_t pos = 1;

    while (true) {

        if (!lock(self)) return;
        Mixer *mixer = ov_list_get(self->lost, pos);
        bool busy = mixer && (0 < mixer->busy);
        Request *request =
            (mixer && !busy) ? take_first_unlocked(self, mixer, false) : NULL;

        // the user may acquire another one once all is answered
        if (mixer && !busy && !request) ov_list_remove(self->lost, pos);
        unlock(self);

        if (!mixer) return;

        if (busy) {

            pos++;

        } else if (request) {

            // a mixer lost releases itself: that is what was asked for
            request_done(self, request,
                         (OV_VOCS_BACKEND_RELEASE == request->type)
                             ? (ov_result){0}
                             : result_error(OV_ERROR_CODE_CONNECTION_LOST,
                                            OV_ERROR_DESC_CONNECTION_LOST),
                         NULL);
        } else {

            ov_log_warning("mixer %s at socket %i lost%s", mixer->id,
                           mixer->socket,
                           mixer->acquired ? " with its user" : "");

            if (mixer->acquired && self->config.callback.mixer.lost)
                self->config.callback.mixer.lost(
                    self->config.callback.userdata, mixer->user);

            mixer_free(mixer);
        }
    }
}

/*----------------------------------------------------------------------------*/

/* Prepare a mixer registered. It is sent its config here, as messages sent by
 * a worker may come later than the ones sent by the event loop: nobody can
 * acquire the mixer before. */
static bool check_mixer(const void *key, void *value, void *data) {

    if (!key) return true;

    Mixer *mixer = value;
    ov_vocs_backend *self = data;

    /* Else the io closes the connection once it is idle. The mixer is still
     * connected, as cb_close waits for the lock. */
    if (!mixer->authenticated)
        mixer->authenticated = ov_io_set_authenticated(
            self->config.io, mixer->socket, 0, true);

    if (mixer->ready || mixer->broken) return true;

    if (self->config.mixer.configure) {

        ov_value *msg = ov_mixer_msg_configure(self->config.mixer.config);
        bool ok = msg && ov_app_send(self->app, mixer->socket, msg);
        ov_value_free(msg);

        if (!ok) {
            ov_log_error("failed to configure the mixer %s", mixer->id);
            set_broken_unlocked(self, mixer);
            return true;
        }
    }

    ov_socket_data local = {0};
    ov_socket_data remote = {0};
    ov_socket_get_data(mixer->socket, &local, &remote);

    mixer->ready = ov_mixer_registry_register_mixer(self->registry,
                                                    mixer->socket, &remote);

    if (mixer->ready)
        ov_log_info("mixer %s ready at socket %i", mixer->id, mixer->socket);
    else
        set_broken_unlocked(self, mixer);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool cb_check(uint32_t id, void *userdata);

static void timer_set(ov_vocs_backend *self, uint64_t usec) {

    ov_event_loop *loop = self->config.loop;

    ov_timer_keep_unset(loop, self->timer, self, cb_check);

    if (!ov_timer_keep_set(loop, usec, self, cb_check, &self->timer))
        ov_log_error("failed to set the timer of the backend");
}

/*----------------------------------------------------------------------------*/

static bool cb_check(uint32_t id, void *userdata) {

    UNUSED(id);

    ov_vocs_backend *self = ov_vocs_backend_cast(userdata);
    if (!self) return false;

    self->timer = OV_TIMER_INVALID;

    tell_expired(self);
    close_broken(self);
    tell_lost(self);

    // (not locked: with the next check)
    bool waiting = true;

    if (lock(self)) {
        ov_dict_for_each(self->mixers, self, check_mixer);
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

/* The connection is closed: no callback here, as a worker may call one for the
 * mixer at the same time */
static void cb_close(void *userdata, int socket) {

    ov_vocs_backend *self = ov_vocs_backend_cast(userdata);
    if (!self) return;

    if (!lock(self)) return;

    /* A worker may be about to register the mixer: it finds the mark, as it
     * holds the lock as well. (The data is dropped by the app afterwards) */
    ov_value *data = ov_value_object();
    ov_value *closed = ov_value_true();

    if (!ov_value_object_set(data, KEY_CLOSED, closed)) ov_value_free(closed);
    if (!ov_app_set_socket_data(self->app, socket, &data)) ov_value_free(data);

    Mixer *mixer = ov_dict_remove(self->mixers, (void *)(intptr_t)socket);

    if (mixer) {
        set_broken_unlocked(self, mixer);
        if (!ov_list_push(self->lost, mixer))
            ov_log_error("no memory, the loss of the mixer at %i is not told",
                         socket);
    }

    unlock(self);

    ov_peer_login_closed(self->login, socket);

    if (mixer) timer_set(self, CHECK_MIN_USEC);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LOGIN AND REGISTER (workers)
 *
 *      ------------------------------------------------------------------------
 */

static void answer(ov_vocs_backend *self, int socket, const ov_value *input,
                   uint64_t code, const char *desc) {

    ov_value *request = ov_auth_sanitize_request(input);
    ov_value *out =
        code ? ov_value_api_create_error_response(request, code, desc)
             : ov_value_api_create_success_response(request);

    if (code)
        ov_log_error("%s of a mixer at socket %i refused: %s",
                     ov_value_api_event_is(input, OV_PEER_LOGIN_EVENT) ? "login"
                                                               : "register",
                     socket, desc);

    if (!ov_app_send(self->app, socket, out))
        ov_log_error("failed to answer the mixer at socket %i", socket);

    ov_value_free(out);
    ov_value_free(request);
}

/*----------------------------------------------------------------------------*/

/* @returns 0 if the mixer id is registered at the socket, else an error */
static uint64_t register_unlocked(ov_vocs_backend *self, int socket,
                                  const char *id) {

    Mixer *mixer = ov_dict_get(self->mixers, (void *)(intptr_t)socket);

    // sent again: nothing changes
    if (mixer)
        return (0 == strcmp(mixer->id, id)) ? 0 : OV_ERROR_CODE_ALREADY_SET;

    /* The mixer is back before we were told that its old connection is gone.
     * It released itself. */
    struct search same = {.id = id};
    ov_dict_for_each(self->mixers, &same, search_mixer);

    mixer = calloc(1, sizeof(Mixer));
    if (!mixer) return OV_ERROR_CODE_PROCESSING_ERROR;

    mixer->socket = socket;
    ov_id_set(mixer->id, id);
    mixer->requests =
        ov_linked_list_create((ov_list_config){.item.free = request_free});

    if (!mixer->requests ||
        !ov_dict_set(self->mixers, (void *)(intptr_t)socket, mixer, NULL)) {
        mixer_free(mixer);
        return OV_ERROR_CODE_PROCESSING_ERROR;
    }

    if (same.found) set_broken_unlocked(self, same.found);

    ov_log_info("mixer %s registered at socket %i", id, socket);
    return 0;
}

/*----------------------------------------------------------------------------*/

static void cb_login(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    UNUSED(name);

    ov_vocs_backend *self = ov_vocs_backend_cast(userdata);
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

    /* The mixer registers once, right after its first login. If that one was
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
}

/*----------------------------------------------------------------------------*/

static void cb_register(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    UNUSED(name);

    ov_vocs_backend *self = ov_vocs_backend_cast(userdata);
    if (!self || !input || ov_value_api_get_response(input)) return;

    const ov_value *par = ov_value_api_get_parameter(input);
    const char *id = ov_value_api_get_uuid(par);
    const char *type = ov_value_api_get_type(par);

    if (!ov_id_valid(id) || !type || (0 != strcmp(type, OV_KEY_AUDIO))) {
        answer(self, socket, input, OV_ERROR_CODE_INPUT_ERROR,
               OV_ERROR_DESC_INPUT_ERROR);
        return;
    }

    ov_app_protocol_check(input, "mixer", socket);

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
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ANSWERS OF THE MIXERS (workers)
 *
 *      ------------------------------------------------------------------------
 */

static void cb_answer(void *userdata, const char *name, int socket,
                      const ov_value *input) {

    ov_vocs_backend *self = ov_vocs_backend_cast(userdata);
    if (!self || !name || !input) return;

    /* A mixer asks for nothing. No error is sent: the mixer would take it for
     * a request, and answer it. */
    bool ok = !ov_value_api_get_error(input);
    if (ok && !ov_value_api_get_response(input)) return;

    Mixer *mixer = enter(self, socket);
    if (!mixer) return;

    const char *id = ov_value_api_get_uuid(input);

    if (!lock(self)) {
        leave(self, mixer);
        return;
    }

    // the only one it was asked
    Request *request = first_unlocked(mixer);

    if (request && id && (0 == strcmp(id, request->id)) &&
        (0 == strcmp(name, events[request->type]))) {

        take_first_unlocked(self, mixer, ok);

        // it may still mix the loops of its former user
        if (!ok && (OV_VOCS_BACKEND_RELEASE == request->type))
            set_broken_unlocked(self, mixer);

        send_first_unlocked(self, mixer);

    } else {

        request = NULL;
    }

    unlock(self);

    if (request)
        request_done(self, request, result_of(input),
                     (ok && (OV_VOCS_BACKEND_STATE == request->type))
                         ? ov_value_api_get_response(input)
                         : NULL);
    else
        ov_log_error("unexpected answer of the mixer %s: %s", mixer->id, name);

    leave(self, mixer);
}

/*----------------------------------------------------------------------------*/

static bool register_events(ov_vocs_backend *self) {

    for (size_t i = 0; i < EVENTS; i++)
        if (!ov_app_register(self->app, events[i], self, cb_answer))
            return false;

    return ov_app_register(self->app, OV_PEER_LOGIN_EVENT, self, cb_login) &&
           ov_app_register(self->app, OV_KEY_REGISTER, self, cb_register);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_vocs_backend *ov_vocs_backend_create(ov_vocs_backend_config config) {

    ov_vocs_backend *self = NULL;

    if (!config.loop || !config.io) goto error;

    if (0 == config.listener.socket.host[0]) {
        ov_log_error("backend config without socket for the mixers");
        goto error;
    }

    if (!ov_peer_login_socket_allowed(&config.listener.socket,
                                      config.plaintext,
                                      "socket for the mixers"))
        goto error;

    if (0 == config.password.path[0]) {
        ov_log_error("backend config without password of the mixers");
        goto error;
    }

    // refused by each mixer: they would come and go without end
    if (config.mixer.configure) {

        const ov_mixer_config *mixer = &config.mixer.config;

        if (mixer->agc.enabled && !ov_pcm_agc_config_valid(mixer->agc)) {
            ov_log_error("backend config with an invalid agc of the mixers");
            goto error;
        }

        if (0 < mixer->comfort_noise_max_amplitude) {
            ov_log_error("backend config with a noise of the mixers above 0 dB");
            goto error;
        }
    }

    if (0 == config.limits.request_usec)
        config.limits.request_usec = DEFAULT_REQUEST_USEC;

    self = calloc(1, sizeof(ov_vocs_backend));
    if (!self) goto error;

    // (free needs the lock)
    if (!ov_thread_lock_init(&self->lock, LOCK_USEC)) {
        free(self);
        self = NULL;
        goto error;
    }

    self->magic_bytes = OV_VOCS_BACKEND_MAGIC_BYTES;
    self->config = config;
    self->timer = OV_TIMER_INVALID;

    ov_dict_config d_config = ov_dict_intptr_key_config(255);
    d_config.value.data_function.free = mixer_free;
    self->mixers = ov_dict_create(d_config);

    self->lost = ov_linked_list_create((ov_list_config){.item.free = mixer_free});
    self->registry = ov_mixer_registry_create((ov_mixer_registry_config){
        .limits.threadlock_timeout_usec = LOCK_USEC});
    self->login = ov_peer_login_create(config.password.path, "mixers");

    if (!self->mixers || !self->lost || !self->registry || !self->login)
        goto error;

    self->app = ov_app_create(
        (ov_app_config){.loop = config.loop,
                        .io = config.io,
                        .name = "vocs_backend",
                        .callbacks.userdata = self,
                        .callbacks.close = cb_close,
                        .limits.threads = config.limits.threads});

    if (!self->app || !register_events(self)) goto error;

    timer_set(self, CHECK_MIN_USEC);
    if (OV_TIMER_INVALID == self->timer) goto error;

    if (-1 == ov_app_open_listener(self->app, config.listener)) {
        ov_log_error("failed to open the socket for the mixers %s:%i",
                     config.listener.socket.host, config.listener.socket.port);
        goto error;
    }

    return self;
error:
    ov_vocs_backend_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_vocs_backend *ov_vocs_backend_free(ov_vocs_backend *self) {

    if (!ov_vocs_backend_cast(self)) return self;

    ov_timer_keep_unset(self->config.loop, self->timer, self, cb_check);
    self->timer = OV_TIMER_INVALID;

    /* Waits for the workers, and does not call cb_close. They call back with
     * self: kept as long as the app is there. */
    self->app = ov_app_free(self->app);
    if (self->app) return self;

    self->mixers = ov_dict_free(self->mixers);
    self->lost = ov_list_free(self->lost);
    self->registry = ov_mixer_registry_free(self->registry);
    self->login = ov_peer_login_free(self->login);

    ov_thread_lock_clear(&self->lock);

    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_vocs_backend *ov_vocs_backend_cast(const void *data) {

    if (!data || (OV_VOCS_BACKEND_MAGIC_BYTES != ov_magic_u16(data)))
        return NULL;

    return (ov_vocs_backend *)data;
}

/*----------------------------------------------------------------------------*/

ov_vocs_backend_config
ov_vocs_backend_config_from_value(const ov_value *input) {

    ov_vocs_backend_config out = {0};

    const ov_value *config = ov_value_object_get(input, OV_KEY_BACKEND);
    if (!config) config = input;

    out.listener = ov_io_socket_config_from_value(config);
    out.plaintext = ov_value_is_true(ov_value_object_get(config, "plaintext"));

    const char *path = ov_value_get_string(ov_value_pointer_get(
        config, "/" OV_KEY_PASSWORD "/" OV_KEY_PATH));

    // not cut if it is too long: some other file was used
    if (path && (strlen(path) < PATH_MAX))
        memcpy(out.password.path, path, strlen(path) + 1);
    else if (path)
        ov_log_error("backend config: password path is too long, ignored");

    const ov_value *mixer = ov_value_object_get(config, OV_KEY_MIXER);

    if (ov_value_is_object(mixer)) {
        out.mixer.configure = true;
        out.mixer.config = ov_mixer_config_from_value(mixer);
    }

    const ov_value *usec = ov_value_pointer_get(
        config, "/" OV_KEY_LIMITS "/request_usec");

    if (usec && !ov_value_get_uint64(usec, UINT32_MAX,
                                     &out.limits.request_usec)) {
        ov_log_error("backend config: request_usec is no valid number, "
                     "default used");
        out.limits.request_usec = 0;
    }

    uint64_t threads = 0;
    const ov_value *val =
        ov_value_pointer_get(config, "/" OV_KEY_LIMITS "/threads");

    if (val && !ov_value_get_uint64(val, 1024, &threads))
        ov_log_error("backend config: threads is no valid number, "
                     "default used");
    else
        out.limits.threads = (size_t)threads;

    return out;
}

/*----------------------------------------------------------------------------*/

ov_mixer_registry_count
ov_vocs_backend_count_mixers(const ov_vocs_backend *self) {

    if (!ov_vocs_backend_cast(self)) return (ov_mixer_registry_count){0};

    return ov_mixer_registry_count_mixers(self->registry);
}

/*----------------------------------------------------------------------------*/

ov_mixer_data ov_vocs_backend_get_mixer(const ov_vocs_backend *self,
                                        const char *user) {

    if (!ov_vocs_backend_cast(self)) return (ov_mixer_data){0};

    return ov_mixer_registry_get_user(self->registry, user);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      USER FUNCTIONS (any thread)
 *
 *      ------------------------------------------------------------------------
 */

/* What is asked, msg is freed by whoever creates it */
struct ask {

    ov_vocs_backend_request type;
    const char *uuid;
    const char *user;
    const char *loop;
    uint8_t volume;
    ov_value *msg;
};

/*----------------------------------------------------------------------------*/

/* Add a request, and send it unless another one has to be answered before.
 *
 * Messages of a worker are sent later than the ones of the event loop, so with
 * two of them on the way a release may be processed before some join sent
 * earlier: the mixer had a loop of the former user for the next one. */
static bool ask_unlocked(ov_vocs_backend *self, Mixer *mixer,
                         const struct ask *ask) {

    Request *request = calloc(1, sizeof(Request));
    if (!request) return false;

    request->type = ask->type;
    request->use = mixer->use;
    request->volume = ask->volume;
    request->uuid = strdup(ask->uuid);
    request->user = strdup(ask->user);
    if (ask->loop) request->loop = strdup(ask->loop);
    ov_id_fill_with_uuid(request->id);

    if (!request->uuid || !request->user || (ask->loop && !request->loop) ||
        !ov_value_api_set_uuid(ask->msg, request->id) ||
        !ov_value_copy((void **)&request->msg, ask->msg) ||
        !ov_list_push(mixer->requests, request)) {

        request_free(request);
        return false;
    }

    if (1 == ov_list_count(mixer->requests)) send_first_unlocked(self, mixer);

    return true;
}

/*----------------------------------------------------------------------------*/

/* Ask the mixer of the user, and free the message */
static bool ask_mixer(ov_vocs_backend *self, struct ask ask) {

    bool ok = false;

    if (ov_vocs_backend_cast(self) && ask.uuid && ask.user && ask.msg &&
        lock(self)) {

        Mixer *mixer = mixer_of_unlocked(self, ask.user);
        ok = mixer && ask_unlocked(self, mixer, &ask);

        /* Free for the next user at once: whatever that one asks for is sent
         * once the release is answered */
        if (ok && (OV_VOCS_BACKEND_RELEASE == ask.type))
            drop_user_unlocked(self, mixer);

        unlock(self);
    }

    ov_value_free(ask.msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_backend_acquire(ov_vocs_backend *self, const char *uuid,
                             const char *user, ov_mixer_forward forward) {

    if (!ov_vocs_backend_cast(self) || !uuid || !user || (0 == user[0]) ||
        (OV_HOST_NAME_MAX <= strlen(user)))
        return false;

    const struct ask ask = {.type = OV_VOCS_BACKEND_ACQUIRE,
                            .uuid = uuid,
                            .user = user,
                            .msg = ov_mixer_msg_acquire(user, forward)};
    if (!ask.msg) return false;

    bool ok = false;

    if (!lock(self)) {
        ov_value_free(ask.msg);
        return false;
    }

    if (has_mixer_unlocked(self, user)) {

        ov_log_error("user %s has a mixer already", user);

    } else {

        ov_mixer_data data =
            ov_mixer_registry_acquire_user(self->registry, user);

        Mixer *mixer =
            data.user[0]
                ? ov_dict_get(self->mixers, (void *)(intptr_t)data.socket)
                : NULL;

        if (mixer) {

            memcpy(mixer->user, user, strlen(user) + 1);
            mixer->use++;
            ok = ask_unlocked(self, mixer, &ask);
            if (ok)
                ov_log_info("mixer %s at socket %i acquired for session %s",
                            mixer->id, mixer->socket, user);
            else
                drop_user_unlocked(self, mixer);

        } else {

            ov_log_error("no mixer free for user %s", user);
        }
    }

    unlock(self);

    ov_value_free(ask.msg);
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_backend_forward(ov_vocs_backend *self, const char *uuid,
                             const char *user, ov_mixer_forward forward) {

    return ask_mixer(self,
                     (struct ask){.type = OV_VOCS_BACKEND_FORWARD,
                                  .uuid = uuid,
                                  .user = user,
                                  .msg = ov_mixer_msg_forward(user, forward)});
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_backend_release(ov_vocs_backend *self, const char *uuid,
                             const char *user) {

    return ask_mixer(self, (struct ask){.type = OV_VOCS_BACKEND_RELEASE,
                                        .uuid = uuid,
                                        .user = user,
                                        .msg = ov_mixer_msg_release(user)});
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_backend_join(ov_vocs_backend *self, const char *uuid,
                          const char *user, ov_mc_loop_data loop) {

    const uint8_t percent = loop.volume;

    loop.name[OV_MC_LOOP_NAME_MAX - 1] = 0;
    loop.volume = ov_convert_from_vol_percent(percent, 3);

    return ask_mixer(self, (struct ask){.type = OV_VOCS_BACKEND_JOIN,
                                        .uuid = uuid,
                                        .user = user,
                                        .loop = loop.name,
                                        .volume = percent,
                                        .msg = ov_mixer_msg_join(loop)});
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_backend_leave(ov_vocs_backend *self, const char *uuid,
                           const char *user, const char *loop) {

    return ask_mixer(self, (struct ask){.type = OV_VOCS_BACKEND_LEAVE,
                                        .uuid = uuid,
                                        .user = user,
                                        .loop = loop,
                                        .msg = ov_mixer_msg_leave(loop)});
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_backend_volume(ov_vocs_backend *self, const char *uuid,
                            const char *user, const char *loop,
                            uint8_t percent) {

    return ask_mixer(
        self, (struct ask){.type = OV_VOCS_BACKEND_VOLUME,
                           .uuid = uuid,
                           .user = user,
                           .loop = loop,
                           .volume = percent,
                           .msg = ov_mixer_msg_volume(
                               loop, ov_convert_from_vol_percent(percent, 3))});
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_backend_state(ov_vocs_backend *self, const char *uuid,
                           const char *user) {

    return ask_mixer(self, (struct ask){.type = OV_VOCS_BACKEND_STATE,
                                        .uuid = uuid,
                                        .user = user,
                                        .msg = ov_mixer_msg_state()});
}
