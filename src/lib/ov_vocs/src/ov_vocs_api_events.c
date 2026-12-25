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
        @file           ov_vocs_api_events.c
        @author         Markus Töpfer
        @date           2026-12-13

        Events of the clients.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_api_internal.h"

#include <time.h>

#define CLIENT_MAX 255 // "client", as of a login

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS OF THE CLIENTS (workers)
 *
 *      Each function is called with the lock held and returns 0, an error code,
 *      or LATER. out is the response, it may be left NULL.
 *
 *      ------------------------------------------------------------------------
 */

struct media_count {

    const char *user;
    size_t count;
};

static bool count_media(const void *key, void *value, void *data) {

    if (!key) return true;

    const Conn *conn = value;
    struct media_count *media = data;

    if ((conn->creating || (0 != conn->session[0])) &&
        (0 == strcmp(conn->user, media->user)))
        media->count++;

    return true;
}

/* Each session takes a mixer, of which there are few: a user must not take
 * them all with many connections */
static bool media_limit_reached(const ov_vocs_api *self, const Conn *conn) {

    size_t max = self->config.limits.media_per_user;
    if (0 == max) max = OV_VOCS_API_MEDIA_PER_USER_DEFAULT;

    struct media_count media = {.user = conn->user};
    ov_dict_for_each(self->conns, &media, count_media);

    return media.count >= max;
}

/*----------------------------------------------------------------------------*/

static uint64_t event_media(ov_vocs_api *self, Conn *conn,
                            const ov_value *input, ov_value **out) {

    UNUSED(out);

    const char *type = ov_vocs_api_i_parameter(input, OV_KEY_TYPE);
    const char *sdp = ov_vocs_api_i_parameter(input, OV_KEY_SDP);
    bool create = type && (0 == strcmp(type, OV_KEY_REQUEST));

    if (!create && (!type || (0 != strcmp(type, OV_KEY_ANSWER)) || !sdp))
        return OV_ERROR_CODE_PARAMETER_ERROR;

    if (create && (conn->creating || (0 != conn->session[0])))
        return OV_ERROR_CODE_ALREADY_SET;

    /* Media is of use with the loops of a role only, the clients authorize
     * first */
    if (create &&
        (!conn->role ||
         !ov_vocs_db_authorize(self->config.db, conn->user, conn->role)))
        return OV_ERROR_CODE_AUTH;

    if (create && media_limit_reached(self, conn)) {
        ov_log_error("%s at %i: too many media sessions of the user",
                     conn->user, conn->socket);
        return OV_ERROR_CODE_AUTH_PERMISSION;
    }

    if (!create && (0 == conn->session[0]))
        return OV_ERROR_CODE_SESSION_UNKNOWN;

    Request *request = ov_vocs_api_i_request_create_unlocked(
        conn, create ? REQUEST_CREATE : REQUEST_PROXY, input);

    if (!ov_vocs_api_i_request_store_unlocked(self, request))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    bool ok =
        create ? ov_vocs_frontend_create_session(self->frontend, request->id)
               : ov_vocs_frontend_update_answer(self->frontend, request->id,
                                                conn->session, sdp);

    if (ok) {
        if (create) conn->creating = true;
        return LATER;
    }

    ov_vocs_api_i_request_done_unlocked(
        self, ov_vocs_api_i_request_take_unlocked(self, request->id),
        OV_ERROR_CODE_PROCESSING_ERROR,
        create ? "no ICE proxy available" : NULL, NULL);
    return LATER;
}

/*----------------------------------------------------------------------------*/

static uint64_t event_candidate(ov_vocs_api *self, Conn *conn,
                                const ov_value *input, ov_value **out) {

    UNUSED(out);

    bool end = ov_value_api_event_is(input, OV_ICE_STRING_END_OF_CANDIDATES);

    const ov_ice_candidate_info info =
        ov_ice_candidate_info_from_value(ov_value_api_get_parameter(input));

    if (!end && (!info.candidate || !info.ufrag))
        return OV_ERROR_CODE_PARAMETER_ERROR;

    if (0 == conn->session[0]) return OV_ERROR_CODE_SESSION_UNKNOWN;

    Request *request =
        ov_vocs_api_i_request_create_unlocked(conn, REQUEST_PROXY, input);

    if (!ov_vocs_api_i_request_store_unlocked(self, request))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    bool ok = end ? ov_vocs_frontend_end_of_candidates_in(
                        self->frontend, request->id, conn->session)
                  : ov_vocs_frontend_candidate_in(self->frontend, request->id,
                                                  conn->session, &info);

    if (!ok)
        ov_vocs_api_i_request_done_unlocked(
            self, ov_vocs_api_i_request_take_unlocked(self, request->id),
            OV_ERROR_CODE_PROCESSING_ERROR, NULL, NULL);
    return LATER;
}

/*----------------------------------------------------------------------------*/

static uint64_t event_authorize(ov_vocs_api *self, Conn *conn,
                                const ov_value *input, ov_value **out) {

    const char *role = ov_vocs_api_i_parameter(input, OV_KEY_ROLE);

    // a role is changed with another login
    if (conn->role) return OV_ERROR_CODE_NOT_IMPLEMENTED;

    if (!role) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_vocs_db_authorize(self->config.db, conn->user, role))
        return OV_ERROR_CODE_AUTH;

    *out = ov_value_object();
    if (!ov_vocs_api_i_set(*out, OV_KEY_ID, ov_value_string(role)))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    conn->role = ov_string_dup(role);
    if (!conn->role) return OV_ERROR_CODE_PROCESSING_ERROR;

    ov_log_info("%s at %i authorized as %s", conn->user, conn->socket, role);
    return 0;
}

/*----------------------------------------------------------------------------*/

struct interest {

    ov_vocs_api *self;
    Conn *conn;
    bool failed;
};

static bool add_loop_interest(const char *loop, ov_value *value, void *data) {

    UNUSED(value);

    struct interest *interest = data;

    if (!ov_vocs_api_i_set_loop_interest_unlocked(interest->self,
                                                  interest->conn, loop, true))
        interest->failed = true;

    return !interest->failed;
}

/* From now on the client is told what happens within these loops */
static uint64_t event_role_loops(ov_vocs_api *self, Conn *conn,
                                 const ov_value *input, ov_value **out) {

    UNUSED(input);

    // it may have been taken away meanwhile
    if (!conn->role ||
        !ov_vocs_db_authorize(self->config.db, conn->user, conn->role))
        return OV_ERROR_CODE_AUTH;

    ov_value *loops = ov_vocs_db_get_user_role_loops(self->config.db,
                                                     conn->user, conn->role);

    struct interest interest = {.self = self, .conn = conn};
    ov_value_object_for_each(loops, &interest, add_loop_interest);

    *out = ov_value_object();
    bool ok = ov_vocs_api_i_set(*out, OV_KEY_LOOPS, loops);

    return (ok && !interest.failed) ? 0 : OV_ERROR_CODE_PROCESSING_ERROR;
}

/*----------------------------------------------------------------------------*/

/* Loops are used with a role only, and the ones of the role only */
static uint64_t get_loop(const ov_vocs_api *self, const Conn *conn,
                         const ov_value *input, const char **loop,
                         ov_vocs_permission *permission) {

    // it may have been taken away meanwhile
    if (!conn->role ||
        !ov_vocs_db_authorize(self->config.db, conn->user, conn->role))
        return OV_ERROR_CODE_AUTH;

    *loop = ov_vocs_api_i_parameter(input, OV_KEY_LOOP);
    if (!*loop) return OV_ERROR_CODE_PARAMETER_ERROR;

    *permission =
        ov_vocs_db_get_permission(self->config.db, conn->role, *loop);
    return 0;
}

/*----------------------------------------------------------------------------*/

static uint64_t event_switch_state(ov_vocs_api *self, Conn *conn,
                                   const ov_value *input, ov_value **out) {

    UNUSED(out);

    const char *name = NULL;
    const char *string = ov_vocs_api_i_parameter(input, OV_KEY_STATE);
    ov_vocs_permission permission = OV_VOCS_NONE;

    uint64_t code = get_loop(self, conn, input, &name, &permission);
    if (code) return code;

    ov_vocs_permission state = ov_vocs_permission_from_string(string);

    // any unknown string is none
    if (!string || (0 != strcmp(string, ov_vocs_permission_to_string(state))))
        return OV_ERROR_CODE_PARAMETER_ERROR;

    /* A loop joined may always be left, or be listened to only: the permission
     * may have been taken away meanwhile */
    const Loop *loop = ov_dict_get(conn->loops, name);
    bool less = loop && (state < loop->state);

    if (!less && ((OV_VOCS_NONE == permission) ||
                  !ov_vocs_permission_granted(permission, state)))
        return OV_ERROR_CODE_AUTH_PERMISSION;

    if (!conn->ready) return OV_ERROR_CODE_SESSION_UNKNOWN;

    if ((OV_VOCS_NONE != permission) &&
        !ov_vocs_api_i_set_loop_interest_unlocked(self, conn, name, true))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    return ov_vocs_api_i_loop_request_unlocked(self, conn, name, REQUEST_LOOP,
                                               input, state, 0);
}

/*----------------------------------------------------------------------------*/

static uint64_t event_switch_volume(ov_vocs_api *self, Conn *conn,
                                    const ov_value *input, ov_value **out) {

    UNUSED(out);

    const char *name = NULL;
    const ov_value *value = ov_value_object_get(
        ov_value_api_get_parameter(input), OV_KEY_VOLUME);
    ov_vocs_permission permission = OV_VOCS_NONE;

    uint64_t code = get_loop(self, conn, input, &name, &permission);
    if (code) return code;

    double volume = ov_value_get_number(value);

    if (!ov_value_is_number(value) || !isfinite(volume) || (volume < 0.0) ||
        (volume > 100.0))
        return OV_ERROR_CODE_PARAMETER_ERROR;

    if (OV_VOCS_NONE == permission) return OV_ERROR_CODE_AUTH_PERMISSION;

    return ov_vocs_api_i_loop_request_unlocked(
        self, conn, name, REQUEST_VOLUME, input, OV_VOCS_NONE, (uint8_t)volume);
}

/*----------------------------------------------------------------------------*/

/* Push to talk: just told to the others, the state of the loop is not
 * changed */
static uint64_t event_talking(ov_vocs_api *self, Conn *conn,
                              const ov_value *input, ov_value **out) {

    const char *name = NULL;
    const ov_value *state = ov_value_object_get(
        ov_value_api_get_parameter(input), OV_KEY_STATE);
    ov_vocs_permission permission = OV_VOCS_NONE;

    uint64_t code = get_loop(self, conn, input, &name, &permission);
    if (code) return code;

    if (!ov_value_is_bool(state)) return OV_ERROR_CODE_PARAMETER_ERROR;

    /* Told for a loop the connection talks in only. The end of a talk is
     * told as well after the loop was left, or the permission taken away,
     * meanwhile. */
    Loop *loop = ov_dict_get(conn->loops, name);
    bool on = ov_value_is_true(state);
    bool sending = loop && (OV_VOCS_SEND == loop->state);

    if (on && ((OV_VOCS_SEND != permission) || !sending))
        return OV_ERROR_CODE_AUTH_PERMISSION;

    if (!on && !sending && !(loop && (loop->talking || loop->ended)))
        return OV_ERROR_CODE_AUTH_PERMISSION;

    loop->talking = on;
    loop->ended = false;

    *out = ov_value_object();
    ov_vocs_api_i_set(*out, OV_KEY_LOOP, ov_value_string(name));
    ov_vocs_api_i_set(*out, OV_KEY_STATE, ov_value_clone(state));
    ov_vocs_api_i_set(*out, OV_KEY_USER, ov_value_string(conn->user));
    ov_vocs_api_i_set(*out, OV_KEY_ROLE, ov_value_string(conn->role));

    ov_vocs_api_i_tell_talking_unlocked(self, conn, name, on);
    return 0;
}

/*----------------------------------------------------------------------------*/

/* Whoever has the permission to talk in both loops may merge them: the user
 * could say in one of them whatever is said in the other one as well */
static uint64_t event_merge_loops(ov_vocs_api *self, Conn *conn,
                                  const ov_value *input, ov_value **out) {

    // it may have been taken away meanwhile
    if (!conn->role ||
        !ov_vocs_db_authorize(self->config.db, conn->user, conn->role))
        return OV_ERROR_CODE_AUTH;

    const ov_value *list = ov_value_object_get(
        ov_value_api_get_parameter(input), OV_KEY_LOOPS);

    if (!ov_value_is_array(list) || (2 != ov_value_array_count(list)))
        return OV_ERROR_CODE_PARAMETER_ERROR;

    const char *loops[2] = {ov_value_get_string(ov_value_array_get(list, 0)),
                            ov_value_get_string(ov_value_array_get(list, 1))};

    if (!loops[0] || !loops[1] || (0 == strcmp(loops[0], loops[1])))
        return OV_ERROR_CODE_PARAMETER_ERROR;

    for (size_t i = 0; i < 2; i++)
        if (OV_VOCS_SEND != ov_vocs_db_get_permission(self->config.db,
                                                      conn->role, loops[i]))
            return OV_ERROR_CODE_AUTH_PERMISSION;

    ov_id id = {0};
    const uint64_t code =
        ov_vocs_merge_add(self->merge, loops, conn->user, conn->role, id);
    if (code) return code;

    *out = ov_value_object();
    ov_vocs_api_i_set(*out, OV_KEY_ID, ov_value_string(id));

    ov_vocs_api_i_broadcast_merges_unlocked(self);
    return 0;
}

/*----------------------------------------------------------------------------*/

/* Any user may end any merge, also of loops the role does not have */
static uint64_t event_unmerge_loops(ov_vocs_api *self, Conn *conn,
                                    const ov_value *input, ov_value **out) {

    if (!conn->role ||
        !ov_vocs_db_authorize(self->config.db, conn->user, conn->role))
        return OV_ERROR_CODE_AUTH;

    const char *id = ov_vocs_api_i_parameter(input, OV_KEY_ID);

    const uint64_t code = ov_vocs_merge_remove(self->merge, id, conn->user);
    if (code) return code;

    *out = ov_value_object();
    ov_vocs_api_i_set(*out, OV_KEY_ID, ov_value_string(id));

    ov_vocs_api_i_broadcast_merges_unlocked(self);
    return 0;
}

/*----------------------------------------------------------------------------*/

/* All merges. From now on the client is told whenever they are changed */
static uint64_t event_loop_merges(ov_vocs_api *self, Conn *conn,
                                  const ov_value *input, ov_value **out) {

    UNUSED(input);

    if (!conn->role ||
        !ov_vocs_db_authorize(self->config.db, conn->user, conn->role))
        return OV_ERROR_CODE_AUTH;

    if (!ov_app_set_interest(self->app, conn->socket, INTEREST_MERGES, true))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    *out = ov_vocs_merge_to_value(self->merge);
    return *out ? 0 : OV_ERROR_CODE_PROCESSING_ERROR;
}

/*----------------------------------------------------------------------------*/

/* Whether a module is loaded. Any user who is logged in may ask, before the
 * role is chosen as well. One which is unknown is not enabled. */
static uint64_t event_is_module_enabled(ov_vocs_api *self, Conn *conn,
                                        const ov_value *input, ov_value **out) {

    UNUSED(conn);

    const char *name = ov_vocs_api_i_parameter(input, OV_KEY_NAME);
    if (!name || !name[0]) return OV_ERROR_CODE_PARAMETER_ERROR;

    *out = ov_value_object();
    const bool ok =
        ov_vocs_api_i_set(*out, OV_KEY_NAME, ov_value_string(name)) &&
        ov_vocs_api_i_set(
            *out, OV_KEY_ENABLED,
            ov_value_bool(ov_app_plugins_is_loaded(self->plugins, name)));
    return ok ? 0 : OV_ERROR_CODE_PROCESSING_ERROR;
}

/*----------------------------------------------------------------------------*/

/* The client wants to get the broadcasts of the admins */
static uint64_t event_register(ov_vocs_api *self, Conn *conn,
                               const ov_value *input, ov_value **out) {

    UNUSED(input);
    UNUSED(out);

    if (!ov_app_set_interest(self->app, conn->socket, INTEREST_SYSTEM, true))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    conn->system = true;
    return 0;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      INPUT (workers)
 *
 *      ------------------------------------------------------------------------
 */

/* The connection of a user logged in. NULL: the caller has to answer, and to
 * close the connection. */
static Conn *conn_get_unlocked(ov_vocs_api *self, int socket,
                               const ov_value *input) {

    /* In this order: the mark is dropped when the connection is closed
     * completely, and nobody is logged in from then on. */
    ov_value *data = ov_app_get_socket_data(self->app, socket);
    bool closed = ov_value_is_true(ov_value_object_get(data, KEY_CLOSED));
    ov_value_free(data);

    char *user = closed ? NULL : ov_app_get_user(self->app, socket);
    if (!user) return NULL;

    Conn *conn = ov_dict_get(self->conns, ov_vocs_api_i_key_of(socket));

    if (conn && (0 != strcmp(conn->user, user))) {

        // role, session and loops are the ones of the former user
        ov_log_error("%s logged in at %i as %s: closed", conn->user, socket,
                     user);
        free(user);
        ov_vocs_api_i_drop_unlocked(self, conn);
        return NULL;
    }

    if (conn) {

        free(user);

    } else {

        conn = calloc(1, sizeof(Conn));
        if (conn) {
            conn->socket = socket;
            conn->user = user;
            conn->loops = ov_vocs_api_i_dict_by_string(ov_vocs_api_i_loop_free);
            conn->interests = ov_vocs_api_i_dict_by_string(NULL);
        } else {
            free(user);
        }

        if (!conn || !conn->loops || !conn->interests ||
            !ov_vocs_api_i_set_interest_unlocked(self, socket, INTEREST_USER,
                                                 conn->user, true) ||
            !ov_dict_set(self->conns, ov_vocs_api_i_key_of(socket), conn, NULL))
            return ov_vocs_api_i_conn_free(conn);
    }

    /* The first one is kept: other clients know the connection by it. It is
     * part of each message about the connection, to all who listen: with a long
     * one (up to the limit of the input) their connections were closed. */
    const char *client =
        ov_value_get_string(ov_value_object_get(input, OV_KEY_CLIENT));
    if (!conn->client && client) {

        if (CLIENT_MAX >= strnlen(client, CLIENT_MAX + 1)) {

            conn->client = ov_string_dup(client);

        } else if (!conn->client_refused) {

            // once: it is part of each event of the client
            conn->client_refused = true;
            ov_log_error("client of %s at %i is too long: ignored", conn->user,
                         socket);
        }
    }

    return conn;
}

/*----------------------------------------------------------------------------*/

const ov_vocs_api_event ov_vocs_api_i_events[] = {

    {OV_VALUE_API_AUTHORIZE, false, event_authorize},
    {OV_VALUE_API_AUTHORISE, false, event_authorize},
    {OV_VALUE_API_REGISTER, false, event_register},
    {OV_VALUE_API_IS_MODULE_ENABLED, false, event_is_module_enabled},

    {OV_VALUE_API_MEDIA, false, event_media},
    {OV_ICE_STRING_CANDIDATE, false, event_candidate},
    {OV_ICE_STRING_END_OF_CANDIDATES, false, event_candidate},

    {OV_VALUE_API_ROLE_LOOPS, false, event_role_loops},
    {OV_VALUE_API_SWITCH_LOOP_STATE, false, event_switch_state},
    {OV_VALUE_API_SWITCH_LOOP_VOLUME, false, event_switch_volume},
    {OV_VALUE_API_TALKING, false, event_talking},

    {OV_VALUE_API_MERGE_LOOPS, false, event_merge_loops},
    {OV_VALUE_API_UNMERGE_LOOPS, false, event_unmerge_loops},
    {OV_VALUE_API_LOOP_MERGES, false, event_loop_merges},

    {"log", false, ov_vocs_api_i_event_log},

    {OV_KEY_BROADCAST, true, ov_vocs_api_i_event_broadcast},
    {OV_VALUE_API_STATE_MIXER, true, ov_vocs_api_i_event_state_mixer},
    {OV_VALUE_API_STATE_SESSION, true, ov_vocs_api_i_event_state_session},
    {"db_get_clients", true, ov_vocs_api_i_event_get_clients}};

#define EVENTS (sizeof(ov_vocs_api_i_events) / sizeof(ov_vocs_api_i_events[0]))

const size_t ov_vocs_api_i_events_count = EVENTS;

/*----------------------------------------------------------------------------*/

static void cb_event(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!self) return;

    size_t i = 0;
    while ((i < EVENTS) && (0 != strcmp(ov_vocs_api_i_events[i].name, name)))
        i++;
    if (i == EVENTS) return;

    ov_value *out = NULL;
    uint64_t code = OV_ERROR_CODE_AUTH;

    if (!ov_vocs_api_i_lock(self)) return;

    Conn *conn = conn_get_unlocked(self, socket, input);

    if (conn && (!ov_vocs_api_i_events[i].admin ||
                 ov_vocs_db_api_is_domain_admin(self->config.db, conn->user)))
        code = ov_vocs_api_i_events[i].run(self, conn, input, &out);

    if (LATER != code)
        ov_vocs_api_i_answer_unlocked(self, socket, input, code, NULL, out);

    if (!conn) ov_vocs_api_i_close_unlocked(self, socket);

    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_db_event_done_unlocked(ov_vocs_api *self, const char *name,
                                          int socket, const ov_value *input,
                                          const char *user, uint64_t code,
                                          ov_value *out) {

    if (!self) {
        ov_value_free(out);
        return;
    }

    const Conn *conn = ov_dict_get(self->conns, ov_vocs_api_i_key_of(socket));

    if (!user || !conn || (0 != strcmp(conn->user, user))) {
        ov_value_free(out);
        return;
    }

    if (!code && name && (0 == strcmp(name, OV_VOCS_DB_SET_USER_DATA)))
        ov_vocs_api_i_broadcast_unlocked(
            self, conn, name, OV_BROADCAST_KEY_USER_BROADCAST, INTEREST_USER,
            user, ov_value_clone(out));

    ov_vocs_api_i_answer_unlocked(self, socket, input, code, NULL, out);
}

/*----------------------------------------------------------------------------*/

static void cb_db_event(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!self) return;

    const ov_vocs_db_api_event *event = ov_vocs_db_api_find(name);
    if (!event) return;

    if (!ov_vocs_api_i_lock(self)) return;
    const Conn *conn = conn_get_unlocked(self, socket, input);

    if (!conn) {

        // still locked: the socket is the one of the request
        ov_vocs_api_i_answer_unlocked(self, socket, input, OV_ERROR_CODE_AUTH,
                                      NULL, NULL);
        ov_vocs_api_i_close_unlocked(self, socket);
        ov_vocs_api_i_unlock(self);
        return;
    }

    char *user = ov_string_dup(conn->user);
    ov_vocs_api_i_unlock(self);

    ov_vocs_db_api_call call = {
        .db = self->config.db,
        .user = user,
        .input = ov_value_api_get_parameter(input),
        .out = ov_value_object()};

    // not locked: others do not have to wait for the DB
    uint64_t code = user ? event->run(&call) : OV_ERROR_CODE_PROCESSING_ERROR;

    if (!ov_vocs_api_i_lock(self)) {
        ov_value_free(call.out);
        free(user);
        return;
    }

    ov_vocs_api_i_db_event_done_unlocked(self, name, socket, input, user, code,
                                         call.out);
    ov_vocs_api_i_unlock(self);

    free(user);
}

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_ice_servers_done_unlocked(ov_vocs_api *self, int socket,
                                             const ov_value *input,
                                             const char *user, uint64_t code,
                                             ov_value *out) {

    if (!self) {
        ov_value_free(out);
        return;
    }

    // the connection may be closed meanwhile, or be the one of another user
    const Conn *conn = ov_dict_get(self->conns, ov_vocs_api_i_key_of(socket));

    if (!user || !conn || (0 != strcmp(conn->user, user))) {
        ov_value_free(out);
        return;
    }

    ov_vocs_api_i_answer_unlocked(self, socket, input, code, NULL, out);
}

/*----------------------------------------------------------------------------*/

/* Credentials of the TURN server, see ov_vocs_turn.h */
static void cb_ice_servers(void *userdata, const char *name, int socket,
                           const ov_value *input) {

    UNUSED(name);

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!self) return;

    if (!ov_vocs_api_i_lock(self)) return;
    const Conn *conn = conn_get_unlocked(self, socket, input);

    if (!conn) {

        // still locked: the socket is the one of the request
        ov_vocs_api_i_answer_unlocked(self, socket, input, OV_ERROR_CODE_AUTH,
                                      NULL, NULL);
        ov_vocs_api_i_close_unlocked(self, socket);
        ov_vocs_api_i_unlock(self);
        return;
    }

    char *user = ov_string_dup(conn->user);
    ov_vocs_api_i_unlock(self);

    ov_value *out = NULL;
    uint64_t code = OV_ERROR_CODE_PROCESSING_ERROR;

    // not locked: the secret is read from its file
    if (user && !ov_vocs_turn_enabled(&self->config.turn)) {

        code = OV_ERROR_CODE_NOT_ENABLED_ERROR;

    } else if (user) {

        time_t now = time(NULL);
        if (0 <= now)
            out = ov_vocs_turn_ice_servers(&self->config.turn, user,
                                           (uint64_t)now);
        code = out ? 0 : OV_ERROR_CODE_PROCESSING_ERROR;
    }

    if (!ov_vocs_api_i_lock(self)) {
        ov_value_free(out);
        free(user);
        return;
    }

    ov_vocs_api_i_ice_servers_done_unlocked(self, socket, input, user, code,
                                            out);
    ov_vocs_api_i_unlock(self);

    free(user);
}

/*----------------------------------------------------------------------------*/

static void cb_logout(void *userdata, const char *name, int socket,
                      const ov_value *input) {

    UNUSED(name);

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!self) return;

    if (!ov_vocs_api_i_lock(self)) return;

    if (!ov_app_logout(self->app, socket)) {

        // closed meanwhile: the socket may be the one of another client
        ov_vocs_api_i_unlock(self);
        return;
    }

    ov_vocs_api_i_answer_unlocked(self, socket, input, 0, NULL, NULL);

    Conn *conn = ov_dict_get(self->conns, ov_vocs_api_i_key_of(socket));

    if (conn)
        ov_vocs_api_i_drop_and_close_unlocked(self, conn);
    else
        ov_vocs_api_i_close_unlocked(self, socket);

    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

/* Asked before the login: whether passwords and roles are the ones of LDAP */
static void cb_is_ldap_enabled(void *userdata, const char *name, int socket,
                               const ov_value *input) {

    UNUSED(name);

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!self) return;

    bool users = self->config.ldap.enabled;
    bool roles = users && self->config.ldap.config.roles;

    ov_value *out = ov_value_object();
    const bool ok = ov_vocs_api_i_set(out, OV_KEY_USERS, ov_value_bool(users)) &&
                    ov_vocs_api_i_set(out, OV_KEY_ROLES, ov_value_bool(roles));

    if (!ov_vocs_api_i_lock(self)) {
        ov_value_free(out);
        return;
    }
    ov_vocs_api_i_answer_unlocked(
        self, socket, input, ok ? 0 : OV_ERROR_CODE_PROCESSING_ERROR, NULL, out);
    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_api_i_register_events(ov_vocs_api *self) {

    ov_app *app = self->app;

    if (!ov_app_enable_login(app) ||
        !ov_app_register_public(app, OV_VALUE_API_LOGOUT, self, cb_logout) ||
        !ov_app_register_public(app, "is_ldap_enabled", self,
                                cb_is_ldap_enabled) ||
        !ov_app_register(app, OV_VOCS_TURN_EVENT, self, cb_ice_servers))
        return false;

    for (size_t i = 0; i < EVENTS; i++)
        if (!ov_app_register(app, ov_vocs_api_i_events[i].name, self,
                             cb_event))
            return false;

    size_t count = 0;
    const ov_vocs_db_api_event *list = ov_vocs_db_api_events(&count);

    // changes are up to the control, see ov_vocs.h
    for (size_t i = 0; i < count; i++)
        if ((OV_VOCS_DB_API_CHANGE != list[i].kind) &&
            !ov_app_register(app, list[i].name, self, cb_db_event))
            return false;

    return true;
}
