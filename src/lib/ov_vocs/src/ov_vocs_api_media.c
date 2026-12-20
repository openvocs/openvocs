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
        @file           ov_vocs_api_media.c
        @author         Markus Töpfer
        @date           2026-12-13

        Media of the clients: sessions of the proxies, mixers.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_api_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      MEDIA
 *
 *      ------------------------------------------------------------------------
 */

Conn *ov_vocs_api_i_conn_of_session_unlocked(const ov_vocs_api *self,
                                             const char *id) {

    return id ? ov_dict_get(self->sessions, id) : NULL;
}

/*----------------------------------------------------------------------------*/

/* Loops may be joined once the client is connected to the proxy, and there is
 * a mixer for it */
void ov_vocs_api_i_tell_ready_unlocked(ov_vocs_api *self, Conn *conn) {

    if (conn->ready || !conn->ice || !conn->mixer) return;

    conn->ready = true;
    ov_vocs_api_i_send_unlocked(self, conn, OV_KEY_MEDIA_READY,
                                ov_value_object());
}

/*----------------------------------------------------------------------------*/

static bool acquire_unlocked(ov_vocs_api *self, Conn *conn,
                             const ov_vocs_frontend_session *session) {

    const ov_mixer_forward forward = {.socket = session->stream.socket,
                                      .ssrc = session->stream.ssrc,
                                      .payload_type = PAYLOAD_TYPE};

    Request *request =
        ov_vocs_api_i_request_create_unlocked(conn, REQUEST_ACQUIRE, NULL);
    if (!ov_vocs_api_i_request_store_unlocked(self, request)) return false;

    if (ov_vocs_backend_acquire(self->backend, request->id, session->id,
                                forward))
        return true;

    ov_vocs_api_i_request_free(
        ov_vocs_api_i_request_take_unlocked(self, request->id));
    return false;
}

/*----------------------------------------------------------------------------*/

/* The proxy created a session for a client: it gets a mixer, and the client the
 * offer. */
void ov_vocs_api_i_cb_session_created(void *userdata, const char *uuid,
                                      ov_result result,
                                      const ov_vocs_frontend_session *session) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!ov_vocs_api_i_enter(self)) return;

    Request *request = ov_vocs_api_i_request_take_unlocked(self, uuid);
    Conn *conn = request ? ov_dict_get(self->conns,
                                       ov_vocs_api_i_key_of(request->socket))
                         : NULL;

    uint64_t code = result.error_code;
    const char *desc = result.message;
    ov_value *out = NULL;

    if (!conn) {

        // the client is gone
        if (session)
            ov_vocs_frontend_drop_session(self->frontend, "drop", session->id);

        ov_vocs_api_i_request_free(request);
        ov_vocs_api_i_unlock(self);
        return;
    }

    conn->creating = false;

    if (session && !code) {

        snprintf(conn->proxy, sizeof(conn->proxy), "%s", session->proxy);
        snprintf(conn->session, sizeof(conn->session), "%s", session->id);

        out = ov_value_object();
        bool ok =
            ov_vocs_api_i_set(out, OV_KEY_TYPE,
                              ov_value_string(OV_KEY_OFFER)) &&
            ov_vocs_api_i_set(out, OV_KEY_SDP, ov_value_string(session->sdp)) &&
            ov_vocs_api_i_set_by_string(self->sessions, session->id, conn);

        code = OV_ERROR_CODE_PROCESSING_ERROR;
        desc = NULL;

        if (ok && acquire_unlocked(self, conn, session)) {
            code = 0;
            ov_log_info("client %s at %i uses ICE proxy %s with session %s",
                        conn->user, conn->socket, conn->proxy, conn->session);
        } else {

            if (ok) desc = "no mixer available";
            out = ov_value_free(out);

            // the client may try again with the same connection
            ov_vocs_api_i_drop_session_unlocked(self, conn);
            conn->session[0] = 0;
        }
    }

    ov_vocs_api_i_request_done_unlocked(self, request, code, desc, out);
    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_cb_session_completed(void *userdata,
                                        const char *session_id) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!ov_vocs_api_i_enter(self)) return;

    Conn *conn = ov_vocs_api_i_conn_of_session_unlocked(self, session_id);

    if (conn) {
        conn->ice = true;
        ov_vocs_api_i_tell_ready_unlocked(self, conn);
    }

    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_cb_session_closed(void *userdata, const char *session_id,
                                     ov_vocs_frontend_closed reason) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!ov_vocs_api_i_enter(self)) return;

    // NULL if dropped by us
    Conn *conn = ov_vocs_api_i_conn_of_session_unlocked(self, session_id);

    if (conn) {
        ov_log_error("media session of %s at %i lost: %s", conn->user,
                     conn->socket,
                     (OV_VOCS_FRONTEND_CLOSED_PROXY_LOST == reason)
                         ? "proxy lost"
                         : "ICE failed");
        ov_vocs_api_i_drop_and_close_unlocked(self, conn);
    }

    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_cb_candidate(void *userdata, const char *session_id,
                                const ov_ice_candidate_info *info) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!ov_vocs_api_i_enter(self)) return;

    Conn *conn = ov_vocs_api_i_conn_of_session_unlocked(self, session_id);
    if (conn)
        ov_vocs_api_i_send_unlocked(self, conn, OV_ICE_STRING_CANDIDATE,
                                    ov_ice_candidate_info_to_value(*info));

    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_cb_end_of_candidates(void *userdata,
                                        const char *session_id) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!ov_vocs_api_i_enter(self)) return;

    Conn *conn = ov_vocs_api_i_conn_of_session_unlocked(self, session_id);
    if (conn)
        ov_vocs_api_i_send_unlocked(self, conn, OV_ICE_STRING_END_OF_CANDIDATES,
                                    ov_value_object());

    ov_vocs_api_i_unlock(self);
}

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_cb_mixer_lost(void *userdata, const char *user) {

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!ov_vocs_api_i_enter(self)) return;

    Conn *conn = ov_vocs_api_i_conn_of_session_unlocked(self, user);

    if (conn) {
        ov_log_error("mixer of %s at %i lost", conn->user, conn->socket);
        ov_vocs_api_i_drop_and_close_unlocked(self, conn);
    }

    ov_vocs_api_i_unlock(self);
}

void ov_vocs_api_i_cb_frontend_response(void *userdata,
                                        ov_vocs_frontend_request type,
                                        const char *uuid,
                                        const char *session_id,
                                        ov_result result) {

    UNUSED(type);
    UNUSED(session_id);

    ov_vocs_api *self = ov_vocs_api_cast(userdata);
    if (!ov_vocs_api_i_enter(self)) return;

    Request *request = ov_vocs_api_i_request_take_unlocked(self, uuid);
    Conn *conn = request ? ov_dict_get(self->conns,
                                       ov_vocs_api_i_key_of(request->socket))
                         : NULL;

    if (!conn)
        ov_vocs_api_i_request_free(request);
    else if (request->loop)
        ov_vocs_api_i_loop_answered_unlocked(self, conn, request, result);
    else
        ov_vocs_api_i_request_done_unlocked(self, request, result.error_code,
                                            result.message, NULL);

    ov_vocs_api_i_unlock(self);
}
