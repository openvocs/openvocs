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
        @file           ov_vocs_api_send.c
        @author         Markus Töpfer
        @date           2026-12-13

        What is sent to the clients.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_api_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      SEND
 *
 *      The functions *_unlocked are to be called with the lock held.
 *
 *      ------------------------------------------------------------------------
 */

/* Answer the event input. out is the response, taken in any case, NULL: an
 * empty one. desc is the one of the code if NULL. */
void ov_vocs_api_i_answer_unlocked(ov_vocs_api *self, int socket,
                                   const ov_value *input, uint64_t code,
                                   const char *desc, ov_value *out) {

    // a password must not be sent back
    ov_value *request = ov_auth_sanitize_request(input);

    if (!desc) desc = ov_vocs_db_api_error_desc(code);

    ov_value *msg =
        code ? ov_value_api_create_error_response(request, code, desc)
             : ov_value_api_create_success_response(request);

    if (out) ov_vocs_api_i_set(msg, OV_VALUE_API_KEY_RESPONSE, out);

    if (code)
        ov_log_info("%s at %i refused: %s", ov_value_api_get_event(input),
                    socket, desc);

    // (it is closed if the client is gone)
    if (!ov_app_send(self->app, socket, msg))
        ov_log_error("failed to answer %s at %i", ov_value_api_get_event(input),
                     socket);

    ov_value_free(msg);
    ov_value_free(request);
}

/*----------------------------------------------------------------------------*/

/* Send an event to the client, par is taken */
void ov_vocs_api_i_send_unlocked(ov_vocs_api *self, const Conn *conn,
                                 const char *event, ov_value *par) {

    ov_value *msg = ov_value_api_message_create(event, NULL, 0);
    ov_value_api_set_type(msg, OV_KEY_UNICAST);

    if (!ov_vocs_api_i_set(msg, OV_VALUE_API_KEY_PARAMETER, par) ||
        !ov_app_send(self->app, conn->socket, msg))
        ov_log_error("failed to send %s to %i", event, conn->socket);

    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

/* Interest for some id, to be freed */
static char *interest_of(const char *prefix, const char *id) {

    size_t length = strlen(prefix) + strlen(id) + 1;
    char *out = calloc(1, length);
    if (out) snprintf(out, length, "%s%s", prefix, id);
    return out;
}

bool ov_vocs_api_i_set_interest_unlocked(ov_vocs_api *self, int socket,
                                         const char *prefix, const char *id,
                                         bool on) {

    char *interest = interest_of(prefix, id);
    bool ok = interest && ov_app_set_interest(self->app, socket, interest, on);
    free(interest);
    return ok;
}

bool ov_vocs_api_i_set_loop_interest_unlocked(ov_vocs_api *self, Conn *conn,
                                              const char *loop, bool on) {

    if (on == ov_dict_is_set(conn->interests, loop)) return true;

    // known first: it is to be taken away once the permission is
    if (on && !ov_vocs_api_i_set_by_string(conn->interests, loop, conn))
        return false;

    bool ok = ov_vocs_api_i_set_interest_unlocked(self, conn->socket,
                                                  INTEREST_LOOP, loop, on);

    // (loop may be the key itself)
    if (on != ok) ov_dict_del(conn->interests, loop);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* What conn did, par is taken. The clients tell by client what they did
 * themselves: NULL is something nobody asked for. */
static ov_value *message_of(const Conn *conn, const char *client,
                            const char *event, const char *type,
                            ov_value *par) {

    ov_value *msg = ov_value_api_message_create(event, NULL, 0);
    ov_value_api_set_type(msg, type);

    bool ok = ov_vocs_api_i_set(par, OV_KEY_USER, ov_value_string(conn->user));

    if (client)
        ok = ov_vocs_api_i_set(par, OV_KEY_CLIENT, ov_value_string(client)) &&
             ok;
    if (conn->role)
        ok = ov_vocs_api_i_set(par, OV_KEY_ROLE, ov_value_string(conn->role)) &&
             ok;

    ok = ov_vocs_api_i_set(msg, OV_VALUE_API_KEY_PARAMETER, par) && ok;
    return ok ? msg : ov_value_free(msg);
}

/* Tell all who are interested what conn did, par is taken */
void ov_vocs_api_i_broadcast_unlocked(ov_vocs_api *self, const Conn *conn,
                                      const char *event, const char *type,
                                      const char *prefix, const char *id,
                                      ov_value *par) {

    char *interest = interest_of(prefix, id);
    ov_value *msg = message_of(conn, conn->client, event, type, par);

    if (!msg || !interest || !ov_app_broadcast_loop(self->app, msg, interest))
        ov_log_error("failed to broadcast %s", event);

    ov_value_free(msg);
    free(interest);
}

/* Tell conn what was done without a request of it, par is taken. Another
 * connection of the user is told what was done with its own loops. */
void ov_vocs_api_i_tell_unlocked(ov_vocs_api *self, const Conn *conn,
                                 const char *event, ov_value *par) {

    ov_value *msg =
        message_of(conn, NULL, event, OV_BROADCAST_KEY_USER_BROADCAST, par);

    if (!msg || !ov_app_send(self->app, conn->socket, msg))
        ov_log_error("failed to send %s to %i", event, conn->socket);

    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

static ov_value *talking_of(const char *loop, bool on) {

    ov_value *par = ov_value_object();
    ov_vocs_api_i_set(par, OV_KEY_LOOP, ov_value_string(loop));
    ov_vocs_api_i_set(par, OV_KEY_STATE, ov_value_bool(on));
    return par;
}

/* Tell all who are interested that conn talks in the loop, or not any more */
void ov_vocs_api_i_tell_talking_unlocked(ov_vocs_api *self, const Conn *conn,
                                         const char *loop, bool on) {

    ov_vocs_api_i_broadcast_unlocked(
        self, conn, OV_VALUE_API_TALKING, OV_BROADCAST_KEY_LOOP_BROADCAST,
        INTEREST_LOOP, loop, talking_of(loop, on));
}

/*----------------------------------------------------------------------------*/

struct activity {

    ov_vocs_api *self;
    const Conn *to;
    const char *loop;
};

static bool tell_talker(const void *key, void *value, void *data) {

    if (!key) return true;

    const Conn *conn = value;
    const struct activity *activity = data;
    const Conn *to = activity->to;
    const Loop *loop = ov_dict_get(conn->loops, activity->loop);

    if ((conn == to) || !loop || !loop->talking) return true;

    // the former connection of the client, which is not noticed as lost yet
    if (conn->client && to->client && (0 == strcmp(conn->client, to->client)))
        return true;

    ov_value *msg = message_of(conn, conn->client, OV_VALUE_API_TALKING,
                               OV_BROADCAST_KEY_LOOP_BROADCAST,
                               talking_of(loop->name, true));

    if (!msg || !ov_app_send(activity->self->app, to->socket, msg))
        ov_log_error("failed to tell %i who talks in loop %s", to->socket,
                     loop->name);

    ov_value_free(msg);
    return true;
}

static ov_value *voice_of(const char *loop, bool on) {

    ov_value *par = ov_value_object();
    ov_value *msg = ov_value_api_message_create(OV_KEY_VAD, NULL, 0);
    ov_value_api_set_type(msg, OV_BROADCAST_KEY_LOOP_BROADCAST);

    bool ok = ov_vocs_api_i_set(par, OV_KEY_LOOP, ov_value_string(loop));
    ok = ov_vocs_api_i_set(par, OV_KEY_ON, ov_value_bool(on)) && ok;
    ok = ov_vocs_api_i_set(msg, OV_VALUE_API_KEY_PARAMETER, par) && ok;
    return ok ? msg : ov_value_free(msg);
}

/* Tell conn who talks in the loop it came to: this is told once, to whoever is
 * there when it begins. That there is no voice as well: conn may not have been
 * told the end of the last one. By the thread of the event loop only. */
void ov_vocs_api_i_tell_activity_unlocked(ov_vocs_api *self, const Conn *conn,
                                          const char *loop) {

    struct activity activity = {.self = self, .to = conn, .loop = loop};
    ov_dict_for_each(self->conns, &activity, tell_talker);

    ov_value *msg = voice_of(loop, ov_dict_is_set(self->voices, loop));

    if (!msg || !ov_app_send(self->app, conn->socket, msg))
        ov_log_error("failed to tell %i the voice in loop %s", conn->socket,
                     loop);

    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

/* The voice detection: somebody begins or stops to talk in the loop */
void ov_vocs_api_i_cb_vad(void *userdata, const char *loop, bool on) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!ov_vocs_api_i_enter(self)) return;

    // for whoever joins later on
    if (!on)
        ov_dict_del(self->voices, loop);
    else if (!ov_vocs_api_i_set_by_string(self->voices, loop, self))
        ov_log_error("voice in loop %s is not told to who joins it", loop);

    char *interest = interest_of(INTEREST_LOOP, loop);
    ov_value *msg = voice_of(loop, on);

    if (!msg || !interest || !ov_app_broadcast_loop(self->app, msg, interest))
        ov_log_error("failed to tell the voice in loop %s", loop);

    ov_value_free(msg);
    free(interest);
    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_broadcast_merges_unlocked(ov_vocs_api *self) {

    ov_value *msg =
        ov_value_api_message_create(OV_VALUE_API_LOOP_MERGES, NULL, 0);
    ov_value_api_set_type(msg, OV_BROADCAST_KEY_SYSTEM_BROADCAST);

    if (!ov_vocs_api_i_set(msg, OV_VALUE_API_KEY_PARAMETER,
                           ov_vocs_merge_to_value(self->merge)) ||
        !ov_app_broadcast_loop(self->app, msg, INTEREST_MERGES))
        ov_log_error("failed to tell the merges of the loops");

    ov_value_free(msg);
}

/* The manager of the merges: something was changed */
void ov_vocs_api_i_cb_merges(void *userdata) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!ov_vocs_api_i_enter(self)) return;

    ov_vocs_api_i_broadcast_merges_unlocked(self);
    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

struct participants {

    const char *loop;
    ov_value *out;
    bool failed;
};

static bool add_participant(const void *key, void *value, void *data) {

    if (!key) return true;

    const Conn *conn = value;
    struct participants *p = data;
    const Loop *loop = ov_dict_get(conn->loops, p->loop);

    if (!loop || (OV_VOCS_NONE == loop->state)) return true;

    ov_value *item = ov_value_object();

    bool ok =
        ov_vocs_api_i_set(item, OV_KEY_CLIENT,
                          conn->client ? ov_value_string(conn->client)
                                       : ov_value_null()) &&
        ov_vocs_api_i_set(item, OV_KEY_USER, ov_value_string(conn->user)) &&
        ov_vocs_api_i_set(item, OV_KEY_ROLE, ov_value_string(conn->role)) &&
        ov_value_array_push(p->out, item);

    if (ok) return true;

    p->failed = true;
    ov_value_free(item);
    return false;
}

/* Who is in the loop, and the state of one connection there */
ov_value *ov_vocs_api_i_loop_to_value_unlocked(ov_vocs_api *self,
                                               const char *loop,
                                               ov_vocs_permission state) {

    struct participants p = {.loop = loop, .out = ov_value_array()};
    ov_dict_for_each(self->conns, &p, add_participant);

    if (p.failed) ov_log_error("participants of loop %s incomplete", loop);

    ov_value *out = ov_value_object();

    bool ok = ov_vocs_api_i_set(out, OV_KEY_PARTICIPANTS, p.out);
    ok = ov_vocs_api_i_set(out, OV_KEY_LOOP, ov_value_string(loop)) && ok;
    ok = ov_vocs_api_i_set(
             out, OV_KEY_STATE,
             ov_value_string(ov_vocs_permission_to_string(state))) &&
         ok;

    return ok ? out : ov_value_free(out);
}

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_broadcast_loop_unlocked(ov_vocs_api *self, const Conn *conn,
                                           const char *loop,
                                           ov_vocs_permission state) {

    ov_vocs_api_i_broadcast_unlocked(
        self, conn, OV_VALUE_API_SWITCH_LOOP_STATE,
        OV_BROADCAST_KEY_LOOP_BROADCAST, INTEREST_LOOP, loop,
        ov_vocs_api_i_loop_to_value_unlocked(self, loop, state));
}
