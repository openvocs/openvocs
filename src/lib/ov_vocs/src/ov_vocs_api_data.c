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
        @file           ov_vocs_api_data.c
        @author         Markus Töpfer
        @date           2026-12-13

        Data of the connections, and the requests not answered yet.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_api_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      DATA
 *
 *      ------------------------------------------------------------------------
 */

void *ov_vocs_api_i_request_free(void *data) {

    Request *request = data;
    if (!request) return NULL;

    ov_value_free(request->input);
    ov_vocs_api_i_conn_free(request->left);
    free(request);
    return NULL;
}

/*----------------------------------------------------------------------------*/

void *ov_vocs_api_i_loop_free(void *data) {

    Loop *loop = data;
    if (!loop) return NULL;

    ov_list_free(loop->queue);
    free(loop->name);
    free(loop);
    return NULL;
}

/*----------------------------------------------------------------------------*/

void *ov_vocs_api_i_conn_free(void *data) {

    Conn *conn = data;
    if (!conn) return NULL;

    ov_dict_free(conn->loops);
    ov_dict_free(conn->interests);
    free(conn->user);
    free(conn->client);
    free(conn->role);
    free(conn->log.host);
    free(conn);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_dict *ov_vocs_api_i_dict_by_string(void *(*release)(void *)) {

    ov_dict_config config = ov_dict_string_key_config(255);
    config.value.data_function.free = release;
    return ov_dict_create(config);
}

ov_dict *ov_vocs_api_i_dict_by_socket(void *(*release)(void *)) {

    ov_dict_config config = ov_dict_intptr_key_config(255);
    config.value.data_function.free = release;
    return ov_dict_create(config);
}

bool ov_vocs_api_i_set_by_string(ov_dict *dict, const char *key, void *value) {

    char *copy = ov_string_dup(key);
    if (copy && ov_dict_set(dict, copy, value, NULL)) return true;

    free(copy);
    return false;
}

void *ov_vocs_api_i_key_of(int socket) { return (void *)(intptr_t)socket; }

/*----------------------------------------------------------------------------*/

bool ov_vocs_api_i_lock(ov_vocs_api *self) {

    // waits as long as it takes
    return self && ov_thread_lock_lock(&self->lock);
}

void ov_vocs_api_i_unlock(ov_vocs_api *self) {
    ov_thread_lock_unlock(&self->lock);
}

/*----------------------------------------------------------------------------*/

/* Begin of each callback of frontend and backend, to be ended with unlock.
 * They may still call when the app is gone, see ov_vocs_api_free. */
bool ov_vocs_api_i_enter(ov_vocs_api *self) {

    if (!self) return false;

    if (!ov_vocs_api_i_lock(self)) return false;
    if (!self->stopped) return true;

    ov_vocs_api_i_unlock(self);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Set key of object to value, which is taken in any case */
bool ov_vocs_api_i_set(ov_value *object, const char *key, ov_value *value) {

    if (value && ov_value_object_set(object, key, value)) return true;

    ov_value_free(value);
    return false;
}

/*----------------------------------------------------------------------------*/

const char *ov_vocs_api_i_parameter(const ov_value *input, const char *key) {

    return ov_value_get_string(
        ov_value_object_get(ov_value_api_get_parameter(input), key));
}

/*
 *      ------------------------------------------------------------------------
 *
 *      REQUESTS
 *
 *      ------------------------------------------------------------------------
 */

/* @returns NULL if the client has too many requests open */
Request *ov_vocs_api_i_request_create_unlocked(Conn *conn, RequestType type,
                                               const ov_value *input) {

    if (input && (MAX_OPEN <= conn->open)) {
        ov_log_error("too many requests open at %i", conn->socket);
        return NULL;
    }

    Request *self = calloc(1, sizeof(Request));
    if (!self) return NULL;

    ov_id_fill_with_uuid(self->id);
    self->type = type;
    self->socket = conn->socket;

    if (!input) return self;

    self->input = ov_value_clone(input);
    if (!self->input) return ov_vocs_api_i_request_free(self);

    conn->open++;
    return self;
}

/*----------------------------------------------------------------------------*/

/* Store a request, to be taken once it is answered. It is freed if this
 * fails. */
bool ov_vocs_api_i_request_store_unlocked(ov_vocs_api *self, Request *request) {

    if (request &&
        ov_vocs_api_i_set_by_string(self->requests, request->id, request))
        return true;

    // not open any more: see ov_vocs_api_i_request_create_unlocked
    if (request && request->input) {
        Conn *conn =
            ov_dict_get(self->conns, ov_vocs_api_i_key_of(request->socket));
        if (conn) conn->open--;
    }

    ov_vocs_api_i_request_free(request);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Take the request answered: whoever does answers the client. NULL if the
 * client is gone. */
Request *ov_vocs_api_i_request_take_unlocked(ov_vocs_api *self,
                                             const char *id) {

    return id ? ov_dict_remove(self->requests, id) : NULL;
}

/*----------------------------------------------------------------------------*/

/* Answer the client, and free the request. out is taken. */
void ov_vocs_api_i_request_done_unlocked(ov_vocs_api *self, Request *request,
                                         uint64_t code, const char *desc,
                                         ov_value *out) {

    Conn *conn =
        ov_dict_get(self->conns, ov_vocs_api_i_key_of(request->socket));

    if (conn && request->input) {
        conn->open--;
        ov_vocs_api_i_answer_unlocked(self, conn->socket, request->input, code,
                                      desc, out);
    } else {
        ov_value_free(out);
    }

    ov_vocs_api_i_request_free(request);
}

/*----------------------------------------------------------------------------*/

static bool search_request(const void *key, void *value, void *data) {

    if (!key) return true;

    Request *request = value;
    struct search_request *search = data;

    if ((REQUEST_LEFT != request->type) && (search->socket == request->socket))
        search->found = request;

    return true;
}

Request *ov_vocs_api_i_find_request_unlocked(ov_vocs_api *self,
                                             struct search_request search) {

    ov_dict_for_each(self->requests, &search, search_request);
    return search.found;
}
