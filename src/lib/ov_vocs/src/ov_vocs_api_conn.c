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
        @file           ov_vocs_api_conn.c
        @author         Markus Töpfer
        @date           2026-12-13

        End of a connection.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_api_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      END OF A CONNECTION
 *
 *      ------------------------------------------------------------------------
 */

/* To be called by the thread of the event loop */
void ov_vocs_api_i_timer_set(ov_vocs_api *self, uint64_t usec) {

    ov_event_loop *loop = self->config.loop;

    ov_timer_keep_unset(loop, self->timer, self, ov_vocs_api_i_cb_check);

    if (!ov_timer_keep_set(loop, usec, self, ov_vocs_api_i_cb_check,
                           &self->timer))
        ov_log_error("failed to set the timer of the API");
}

/*----------------------------------------------------------------------------*/

/* Close the connection. Other threads just tell the event loop to do so, after
 * everything sent before. The event loop itself would call cb_close, which
 * waits for the lock: it closes the socket with its timer. */
void ov_vocs_api_i_close_unlocked(ov_vocs_api *self, int socket) {

    bool in_loop = pthread_equal(self->thread, pthread_self());

    if (!in_loop && ov_app_close(self->app, socket)) return;

    /* Closed later, if it is the same connection still: the socket may be the
     * one of another client by then */
    uint64_t id = ov_app_get_connection_id(self->app, socket);
    if (0 == id) return;

    if (!ov_dict_set(self->closing, ov_vocs_api_i_key_of(socket),
                     (void *)(uintptr_t)id, NULL))
        ov_log_error("failed to close %i", socket);

    if (in_loop) ov_vocs_api_i_timer_set(self, CLOSE_USEC);
}

/*----------------------------------------------------------------------------*/

/* No Conn is created for the connection any more, see conn_get_unlocked */
void ov_vocs_api_i_mark_closed_unlocked(ov_vocs_api *self, int socket) {

    ov_value *data = ov_value_object();
    ov_vocs_api_i_set(data, KEY_CLOSED, ov_value_true());

    if (!ov_app_set_socket_data(self->app, socket, &data)) ov_value_free(data);
}

/*----------------------------------------------------------------------------*/

struct left {

    ov_vocs_api *self;
    const Conn *conn;
};

struct talks {

    const Conn *not;
    const char *loop;
    bool found;
};

/* Another connection of the same client, which talks in the loop */
static bool search_talks(const void *key, void *value, void *data) {

    if (!key) return true;

    const Conn *conn = value;
    struct talks *talks = data;

    if ((conn == talks->not) || !conn->client || !talks->not->client ||
        (0 != strcmp(conn->client, talks->not->client)))
        return true;

    const Loop *loop = ov_dict_get(conn->loops, talks->loop);
    talks->found = loop && loop->talking;
    return !talks->found;
}

/* The end of talking is told as well: the client may be a participant still,
 * with the connection it has by now, and was shown as talking then */
static bool tell_left(const void *key, void *value, void *data) {

    if (!key) return true;

    const Loop *loop = value;
    const struct left *left = data;

    if (OV_VOCS_NONE == loop->state) return true;

    if (loop->talking) {

        struct talks talks = {.not = left->conn, .loop = loop->name};
        ov_dict_for_each(left->self->conns, &talks, search_talks);

        if (!talks.found)
            ov_vocs_api_i_tell_talking_unlocked(left->self, left->conn,
                                                loop->name, false);
    }

    ov_vocs_api_i_broadcast_loop_unlocked(left->self, left->conn, loop->name,
                                          OV_VOCS_NONE);
    return true;
}

/* Tell that a connection closed left its loops, and free it */
void ov_vocs_api_i_left_unlocked(ov_vocs_api *self, Conn *conn) {

    struct left left = {.self = self, .conn = conn};
    ov_dict_for_each(conn->loops, &left, tell_left);
    ov_vocs_api_i_conn_free(conn);
}

/*----------------------------------------------------------------------------*/

/* Drop the media session of conn at the proxy, if it is still there */
void ov_vocs_api_i_drop_session_unlocked(ov_vocs_api *self, Conn *conn) {

    if (0 == conn->session[0]) return;

    ov_dict_del(self->sessions, conn->session);

    // gone already if the proxy told so. The answer is not of interest.
    ov_vocs_frontend_drop_session(self->frontend, "drop", conn->session);
}

/*----------------------------------------------------------------------------*/

/* The client is gone, or has to go. conn is not to be used any more. The states
 * of its loops are kept within the DB: the client joins them again with the
 * next connection. */
void ov_vocs_api_i_drop_unlocked(ov_vocs_api *self, Conn *conn) {

    int socket = conn->socket;

    // (the ones without role were not logged as clients)
    if (conn->role) ov_log_info("client %s at %i is gone", conn->user, socket);

    ov_dict_remove(self->conns, ov_vocs_api_i_key_of(socket));
    ov_vocs_api_i_mark_closed_unlocked(self, socket);

    Request *request = NULL;

    while ((request = ov_vocs_api_i_find_request_unlocked(
                self, (struct search_request){.socket = socket})))
        ov_dict_del(self->requests, request->id);

    ov_vocs_api_i_drop_session_unlocked(self, conn);

    /* The others are told once the mixer is released: by a worker, so this
     * comes after whatever other workers sent about the loops before. Sent by
     * the event loop it overtook that, and the others showed participants
     * which are gone. */

    request = ov_vocs_api_i_request_create_unlocked(conn, REQUEST_LEFT, NULL);
    ov_id id = {0};

    if (request) {
        memcpy(id, request->id, sizeof(id));
        request->left = conn;
    }

    if (!request || !ov_vocs_api_i_set_by_string(self->requests, id, request)) {

        if (request) request->left = NULL;
        ov_vocs_api_i_request_free(request);
        ov_vocs_backend_release(self->backend, "drop", conn->session);
        ov_vocs_api_i_left_unlocked(self, conn);

    } else if (!ov_vocs_backend_release(self->backend, id, conn->session)) {

        // there is no mixer. Nobody else took it: self is locked
        request = ov_vocs_api_i_request_take_unlocked(self, id);
        if (!request) return;

        request->left = NULL;
        ov_vocs_api_i_request_free(request);
        ov_vocs_api_i_left_unlocked(self, conn);
    }
}

/*----------------------------------------------------------------------------*/

void ov_vocs_api_i_drop_and_close_unlocked(ov_vocs_api *self, Conn *conn) {

    int socket = conn->socket;
    ov_vocs_api_i_drop_unlocked(self, conn);
    ov_vocs_api_i_close_unlocked(self, socket);
}
