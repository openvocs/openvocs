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
        @file           ov_vocs_api_loops.c
        @author         Markus Töpfer
        @date           2026-12-13

        Loops of the clients, switched at the mixers.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_api_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      LOOPS
 *
 *      none, recv and send are the states of a loop. A request is done step by
 *      step: the mixer joins or leaves the loop (none <-> recv), the proxy
 *      starts or stops to forward what the client says (recv <-> send).
 *
 *      ------------------------------------------------------------------------
 */

static bool set_loop_data(const ov_vocs_api *self, const Conn *conn,
                          Loop *loop) {

    ov_mc_loop_data *data = &loop->data;

    *data = (ov_mc_loop_data){
        .socket = ov_vocs_db_get_multicast_group(self->config.db, loop->name),
        .volume = ov_vocs_db_get_volume(self->config.db, conn->user, conn->role,
                                        loop->name)};

    // not cut: it was another loop
    if (strlen(loop->name) >= sizeof(data->name)) return false;
    memcpy(data->name, loop->name, strlen(loop->name) + 1);

    if (0 != data->socket.host[0]) return true;

    ov_log_error("no multicast group configured for loop %s", loop->name);
    return false;
}

/*----------------------------------------------------------------------------*/

/* The group of the DB is another one than the one the loop was joined with.
 * Whoever joined before did not hear the ones who joined afterwards. */
static bool group_changed(const ov_vocs_api *self, const Loop *loop) {

    const ov_socket_configuration group =
        ov_vocs_db_get_multicast_group(self->config.db, loop->name);

    return (group.port != loop->data.socket.port) ||
           (0 != strcmp(group.host, loop->data.socket.host));
}

/*----------------------------------------------------------------------------*/

/* Ask for the next step. @returns false if this is not possible */
static bool step_unlocked(ov_vocs_api *self, const Conn *conn,
                          Request *request) {

    Loop *loop = request->loop;
    const char *session = conn->session;

    if (REQUEST_VOLUME == request->type)
        return ov_vocs_backend_volume(self->backend, request->id, session,
                                      loop->name, request->volume);

    switch (loop->state) {

        case OV_VOCS_NONE:

            request->next = OV_VOCS_RECV;
            return set_loop_data(self, conn, loop) &&
                   ov_vocs_backend_join(self->backend, request->id, session,
                                        loop->data);

        case OV_VOCS_RECV:

            request->next = request->state;

            if (OV_VOCS_NONE == request->state)
                return ov_vocs_backend_leave(self->backend, request->id,
                                             session, loop->name);

            return ov_vocs_frontend_talk(self->frontend, request->id, session,
                                         true, loop->data);

        case OV_VOCS_SEND:

            request->next = OV_VOCS_RECV;
            return ov_vocs_frontend_talk(self->frontend, request->id, session,
                                         false, loop->data);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Tell the client, and the other ones of the user */
static void loop_done_unlocked(ov_vocs_api *self, Conn *conn, Request *request,
                               uint64_t code, const char *desc) {

    Loop *loop = request->loop;
    ov_value *out = NULL;
    ov_value *par = NULL;
    const char *event = OV_VALUE_API_SWITCH_LOOP_STATE;

    if (REQUEST_VOLUME == request->type) {

        event = OV_VALUE_API_SWITCH_LOOP_VOLUME;

        if (!code) {

            if (!ov_vocs_db_set_volume(self->config.db, conn->user, conn->role,
                                       loop->name, request->volume))
                ov_log_error("failed to store the volume of %s", loop->name);

            out = ov_value_object();
            ov_vocs_api_i_set(out, OV_KEY_LOOP, ov_value_string(loop->name));
            ov_vocs_api_i_set(out, OV_KEY_VOLUME,
                              ov_value_number(request->volume));
            par = ov_value_clone(out);
        }

    } else {

        // also after an error: a request may fail halfway
        out =
            ov_vocs_api_i_loop_to_value_unlocked(self, loop->name, loop->state);
        // joined again: back where it was, but it was told none meanwhile
        if ((loop->state != request->start) || request->rejoined)
            par = ov_value_clone(out);

        /* The steps of the server on the way were not stored (see
         * ov_vocs_api_i_loop_answered_unlocked): where it ended is, e.g. with
         * a right taken away meanwhile, or left by the client. */
        if (!code && (request->input || request->rejoined) &&
            !ov_vocs_db_set_state(self->config.db, conn->user, conn->role,
                                  loop->name, loop->state))
            ov_log_error("failed to store the state of %s", loop->name);
    }

    /* Came to the loop, maybe halfway: who talks there already. Told by the
     * thread of the event loop, as the voices are: what a worker sends may be
     * overtaken by the end of a voice. */
    if (request->input && (REQUEST_LOOP == request->type) &&
        (OV_VOCS_NONE == request->start) && (OV_VOCS_NONE != loop->state)) {
        loop->came = true;
        self->came = true;
    }

    /* A right was taken away, but the mixer or the proxy did not do it: the
     * user went on talking or listening. Nobody asks for it again, the
     * connection is closed. */
    const bool close =
        code && !request->input && (REQUEST_LOOP == request->type) &&
        (loop->state >
         ov_vocs_db_get_permission(self->config.db, conn->role, loop->name));

    if (close)
        ov_log_error("failed to take %s from %s, its connection is closed",
                     loop->name, conn->user);
    else if (code && !request->input && (REQUEST_LOOP == request->type))
        // nobody gets an answer: joined again with another group, which failed
        ov_log_error("%s at %i %s loop %s: %s", conn->user, conn->socket,
                     (OV_VOCS_NONE == loop->state)
                         ? "failed to join again the"
                         : "stays in the former group of",
                     loop->name, desc ? desc : "failed");

    // Nobody asked for it: each connection has a request of its own
    if (par && !request->input)
        ov_vocs_api_i_tell_unlocked(self, conn, event, par);
    else if (par)
        ov_vocs_api_i_broadcast_unlocked(self, conn, event,
                                         OV_BROADCAST_KEY_USER_BROADCAST,
                                         INTEREST_USER, conn->user, par);

    ov_vocs_api_i_request_done_unlocked(self, request, code, desc, out);

    if (close) ov_vocs_api_i_close_unlocked(self, conn->socket);
}

/*----------------------------------------------------------------------------*/

/* Do the next step of a request, which is taken
 * @returns false if it is done */
static bool loop_continue_unlocked(ov_vocs_api *self, Conn *conn,
                                   Request *request) {

    const Loop *loop = request->loop;

    /* Never more than the role has now, at each step: a request is checked
     * when it comes, a permission taken away before it is done counts. */
    if (REQUEST_LOOP == request->type) {

        const ov_vocs_permission allowed = ov_vocs_db_get_permission(
            self->config.db, conn->role, loop->name);

        if (request->state > allowed) request->state = allowed;
    }

    // the volume is used by the mixer once the loop is joined
    bool done = (REQUEST_VOLUME == request->type)
                    ? (OV_VOCS_NONE == loop->state)
                    : (request->state == loop->state);

    if (done && request->rejoin) {

        // left: back to what it was, as far as it is still allowed

        const ov_vocs_permission allowed = ov_vocs_db_get_permission(
            self->config.db, conn->role, loop->name);

        request->rejoin = false;
        request->rejoined = true;
        request->state =
            (request->start < allowed) ? request->start : allowed;
        done = (request->state == loop->state);
    }

    if (!done) {

        if (!ov_vocs_api_i_set_by_string(self->requests, request->id,
                                         request)) {

            loop_done_unlocked(self, conn, request,
                               OV_ERROR_CODE_PROCESSING_ERROR, NULL);
            return false;
        }

        if (step_unlocked(self, conn, request)) return true;

        ov_dict_remove(self->requests, request->id);
        loop_done_unlocked(self, conn, request, OV_ERROR_CODE_PROCESSING_ERROR,
                           NULL);
        return false;
    }

    loop_done_unlocked(self, conn, request, 0, NULL);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Start the requests of a loop, until one has to wait */
static void loop_start_unlocked(ov_vocs_api *self, Conn *conn, Loop *loop) {

    while (!loop->busy) {

        Request *request = ov_list_queue_pop(loop->queue);
        if (!request) return;

        // a permission was taken away: never more than there is
        if (!request->input && (REQUEST_LOOP == request->type) &&
            (request->state > loop->state))
            request->state = loop->state;

        // done meanwhile
        if (request->rejoin &&
            ((OV_VOCS_NONE == loop->state) || !group_changed(self, loop))) {
            request->rejoin = false;
            request->state = loop->state;
        }

        request->start = loop->state;
        loop->busy = loop_continue_unlocked(self, conn, request);
    }
}

/*----------------------------------------------------------------------------*/

/* The step asked for was done, or failed */
void ov_vocs_api_i_loop_answered_unlocked(ov_vocs_api *self, Conn *conn,
                                          Request *request, ov_result result) {

    Loop *loop = request->loop;

    if (result.error_code) {

        loop_done_unlocked(self, conn, request, result.error_code,
                           result.message);
        loop->busy = false;

    } else if (REQUEST_VOLUME == request->type) {

        loop_done_unlocked(self, conn, request, 0, NULL);
        loop->busy = false;

    } else {

        ov_vocs_permission former = loop->state;
        loop->state = request->next;

        /* Joined again by the server: the steps on the way are not stored. If
         * the connection is lost meanwhile the DB has what the user wanted. */
        const bool again = request->rejoin ||
                           (request->rejoined && (loop->state != request->state));

        if (!again &&
            !ov_vocs_db_set_state(self->config.db, conn->user, conn->role,
                                  loop->name, loop->state))
            ov_log_error("failed to store the state of %s", loop->name);

        /* It is not heard any more, but the client did not tell: the right was
         * taken away, or the group changed. The others would show it as
         * talking until they leave the loop. */
        if (loop->talking && (OV_VOCS_SEND != loop->state)) {
            loop->talking = false;
            loop->ended = true;
            ov_vocs_api_i_tell_talking_unlocked(self, conn, loop->name, false);
        }

        // joined or left
        if ((OV_VOCS_NONE == former) || (OV_VOCS_NONE == loop->state))
            ov_vocs_api_i_broadcast_loop_unlocked(self, conn, loop->name,
                                                  loop->state);

        loop->busy = loop_continue_unlocked(self, conn, request);
    }

    loop_start_unlocked(self, conn, loop);
}

/*----------------------------------------------------------------------------*/

/* Loop of the connection, created if necessary */
static Loop *loop_get_unlocked(Conn *conn, const char *name) {

    Loop *loop = ov_dict_get(conn->loops, name);
    if (loop) return loop;

    loop = calloc(1, sizeof(Loop));
    if (!loop) return NULL;

    loop->name = ov_string_dup(name);
    loop->queue = ov_linked_list_create(
        (ov_list_config){.item.free = ov_vocs_api_i_request_free});

    if (loop->name && loop->queue &&
        ov_vocs_api_i_set_by_string(conn->loops, name, loop))
        return loop;

    return ov_vocs_api_i_loop_free(loop);
}

/*----------------------------------------------------------------------------*/

/* The request is freed if this fails */
static bool queue_unlocked(ov_vocs_api *self, Conn *conn, Loop *loop,
                           Request *request) {

    request->loop = loop;

    if (!ov_list_queue_push(loop->queue, request)) {
        if (request->input) conn->open--;
        ov_vocs_api_i_request_free(request);
        return false;
    }

    loop_start_unlocked(self, conn, loop);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Queue a request for a loop */
uint64_t ov_vocs_api_i_loop_request_unlocked(ov_vocs_api *self, Conn *conn,
                                             const char *name, RequestType type,
                                             const ov_value *input,
                                             ov_vocs_permission state,
                                             uint8_t volume) {

    Loop *loop = loop_get_unlocked(conn, name);
    Request *request =
        loop ? ov_vocs_api_i_request_create_unlocked(conn, type, input) : NULL;

    if (!request) return OV_ERROR_CODE_PROCESSING_ERROR;

    request->state = state;
    request->volume = volume;

    return queue_unlocked(self, conn, loop, request)
               ? LATER
               : OV_ERROR_CODE_PROCESSING_ERROR;
}

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_loop_update_group_unlocked(ov_vocs_api *self, Conn *conn,
                                              Loop *loop) {

    if (((OV_VOCS_NONE == loop->state) && !loop->busy) ||
        !group_changed(self, loop))
        return;

    ov_log_info("multicast group of loop %s changed: joined again for %s at %i",
                loop->name, conn->user, conn->socket);

    Request *request =
        ov_vocs_api_i_request_create_unlocked(conn, REQUEST_LOOP, NULL);

    if (request) {
        request->state = OV_VOCS_NONE;
        request->rejoin = true;
    }

    if (!request || !queue_unlocked(self, conn, loop, request))
        ov_log_error("%s at %i stays in the former group of loop %s",
                     conn->user, conn->socket, loop->name);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ANSWERS OF THE BACKEND
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_cb_backend_response(
    void *userdata, const ov_vocs_backend_response *response) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!ov_vocs_api_i_enter(self)) return;

    const ov_result result = response->result;
    Request *request =
        ov_vocs_api_i_request_take_unlocked(self, response->uuid);
    Conn *conn = request ? ov_dict_get(self->conns,
                                       ov_vocs_api_i_key_of(request->socket))
                         : NULL;

    if (request && (REQUEST_LEFT == request->type)) {

        // (its socket may be the one of another connection by now)
        Conn *left = request->left;
        request->left = NULL;
        ov_vocs_api_i_request_free(request);
        ov_vocs_api_i_left_unlocked(self, left);

    } else if (!conn) {

        ov_vocs_api_i_request_free(request);

    } else if (request->loop) {

        ov_vocs_api_i_loop_answered_unlocked(self, conn, request, result);

    } else if (REQUEST_ACQUIRE == request->type) {

        ov_vocs_api_i_request_free(request);

        if (result.error_code) {
            ov_log_error("no mixer for %s at %i: %s", conn->user, conn->socket,
                         result.message);
            ov_vocs_api_i_drop_and_close_unlocked(self, conn);
        } else {
            conn->mixer = true;
            ov_vocs_api_i_tell_ready_unlocked(self, conn);
        }

    } else {

        // REQUEST_STATE. The session may be gone meanwhile.
        const Conn *other =
            ov_vocs_api_i_conn_of_session_unlocked(self, response->user);
        ov_value *out = ov_value_object();

        if (other)
            ov_vocs_api_i_set(out, OV_KEY_FRONTEND,
                              ov_vocs_api_i_session_to_value_unlocked(other));
        if (response->state)
            ov_vocs_api_i_set(out, OV_KEY_BACKEND,
                              ov_value_clone(response->state));

        ov_vocs_api_i_request_done_unlocked(self, request, result.error_code,
                                            result.message, out);
    }

    ov_vocs_api_i_unlock(self);
}
