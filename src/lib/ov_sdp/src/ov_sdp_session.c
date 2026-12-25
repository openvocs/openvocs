/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sdp_session.c
        @author         Markus Töpfer

        @ingroup        ov_sdp

        @brief          SDP session lifecycle, structures, and caching.

        ------------------------------------------------------------------------
*/
#include "ov_sdp_internal.h"
#include <ov_base/ov_utils.h>
#include <pthread.h>

/* The parser used to read a persisted session back, to be replaced by a
 * test */
#ifndef IMPL_PARSE_SESSION
#define IMPL_PARSE_SESSION ov_sdp_parse_session
#endif

typedef struct {

    bool enabled;

    ov_cache *buffer;
    ov_cache *session;
    ov_cache *description;
    ov_cache *bandwidth;
    ov_cache *list;
    ov_cache *time;
    ov_cache *connection;

} ov_static_global_sdp_cache;

/*----------------------------------------------------------------------------*/

static ov_static_global_sdp_cache ov_sdp_cache = {0};
static pthread_mutex_t g_sdp_cache_lock = PTHREAD_MUTEX_INITIALIZER;

static void *sdp_cache_get(ov_cache **cache) {
    void *item = NULL;
    pthread_mutex_lock(&g_sdp_cache_lock);
    if (ov_sdp_cache.enabled && *cache)
        item = ov_cache_get(*cache);
    pthread_mutex_unlock(&g_sdp_cache_lock);
    return item;
}

static void *sdp_cache_put(ov_cache **cache, void *item) {
    if (!item)
        return NULL;
    pthread_mutex_lock(&g_sdp_cache_lock);
    if (ov_sdp_cache.enabled && *cache)
        item = ov_cache_put(*cache, item);
    pthread_mutex_unlock(&g_sdp_cache_lock);
    return item;
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      #PUBLIC
 *
 *      ------------------------------------------------------------------------
 */

ov_sdp_session *ov_sdp_session_cast(const void *self) {

    if (!self)
        goto error;

    if (ov_magic_u16(self) == OV_SDP_SESSION_MAGIC_BYTE)
        return (ov_sdp_session *)self;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void *session_free(ov_sdp_session *session);

/* A session without buffer, for the parser: it clears the session it
 * parses into and creates the buffer itself */
static ov_sdp_session *session_alloc(void) {

    ov_sdp_session *session = sdp_cache_get(&ov_sdp_cache.session);
    if (session) {
        OV_ASSERT(AS_DEFAULT_SESSION(session));
        ov_sdp_session_clear(session);
    }

    if (!session) {
        DefaultSession *created = calloc(1, sizeof(DefaultSession));
        session = (ov_sdp_session *)created;
    }

    if (!session)
        return NULL;

    session->magic_byte = OV_SDP_SESSION_MAGIC_BYTE;
    session->type = IMPL_TYPE;

    return session;
}

/*----------------------------------------------------------------------------*/

ov_sdp_session *ov_sdp_session_create(void) {

    ov_sdp_session *session = session_alloc();
    if (!session)
        goto error;

    DefaultSession *sess = AS_DEFAULT_SESSION(session);
    OV_ASSERT(sess);

    /* Cannot be NULL (session_alloc set magic byte and type), but gcc with
     * -Wnull-dereference does not see that through the cast macro. */
    if (!sess)
        goto error;

    sess->buffer = ov_sdp_buffer_create();
    if (!sess->buffer)
        goto error;

    return session;
error:
    session_free(session);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void session_clear(DefaultSession *session) {

    /*
     *      unset the internal buffer
     */

    ov_sdp_cleanse_buffer(session->buffer);
    session->buffer = ov_sdp_buffer_free(session->buffer);

    /*
     *      unset external data
     */

    session->public.time = ov_sdp_time_free(session->public.time);
    session->public.connection =
        ov_sdp_connection_free(session->public.connection);
    session->public.email = ov_sdp_list_free(session->public.email);
    session->public.phone = ov_sdp_list_free(session->public.phone);
    session->public.bandwidth =
        ov_sdp_bandwidth_free(session->public.bandwidth);
    session->public.attributes = ov_sdp_list_free(session->public.attributes);
    session->public.description =
        ov_sdp_description_free(session->public.description);

    /*
     *      reinit session
     */

    *session = (DefaultSession){0};
    session->public.magic_byte = OV_SDP_SESSION_MAGIC_BYTE;
    session->public.type = IMPL_TYPE;
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_session_clear(ov_sdp_session *self) {

    DefaultSession *session = AS_DEFAULT_SESSION(self);
    if (!session)
        return false;

    session_clear(session);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Free a session known to be a DefaultSession (one of session_alloc),
 * without the magic byte check of the public functions: clang-analyzer
 * cannot follow the release otherwise (the magic byte is read by memcpy). */
static void *session_free(ov_sdp_session *session) {

    if (!session)
        return NULL;

    session_clear((DefaultSession *)session);

    session = sdp_cache_put(&ov_sdp_cache.session, session);

    if (session)
        session->magic_byte = 0;

    return ov_data_pointer_free(session);
}

/*----------------------------------------------------------------------------*/

void *ov_sdp_session_free(void *self) {

    ov_sdp_session *session = ov_sdp_session_cast(self);
    if (!session)
        return self;

    if (!AS_DEFAULT_SESSION(session))
        return session;

    return session_free(session);
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_session_persist(ov_sdp_session *session) {

    bool result = false;
    char *string = NULL;
    ov_sdp_session *persisted = NULL;

    DefaultSession *target = AS_DEFAULT_SESSION(session);
    if (!target)
        goto error;

    string = ov_sdp_stringify(session, false);
    if (!string)
        goto error;

    /* Read back into a session of its own: if that fails, the session is
     * left as it is. Otherwise the content is swapped, and the old one
     * (what it held of its own: lists, descriptions, buffer) is freed
     * with the other session. */

    persisted = session_alloc();
    DefaultSession *source = AS_DEFAULT_SESSION(persisted);
    if (!source)
        goto error;

    if (!IMPL_PARSE_SESSION(string, strlen(string), persisted))
        goto error;

    DefaultSession swap = *target;
    *target = *source;
    *source = swap;

    result = true;

error:
    session_free(persisted);
    ov_sdp_string_free_wiped(string, 0);
    return result;
}

/*----------------------------------------------------------------------------*/

ov_sdp_session *ov_sdp_session_copy(const ov_sdp_session *session) {

    ov_sdp_session *copy = NULL;
    char *string = NULL;

    if (!session)
        goto error;

    string = ov_sdp_stringify(session, false);
    if (!string)
        goto error;

    copy = session_alloc();
    if (!copy)
        goto error;

    if (!ov_sdp_parse_session(string, strlen(string), copy))
        goto error;

    string = ov_sdp_string_free_wiped(string, 0);
    return copy;

error:
    ov_sdp_string_free_wiped(string, 0);
    ov_sdp_session_free(copy);
    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CACHING
 *
 *      ------------------------------------------------------------------------
 */

void ov_sdp_enable_caching(size_t capacity) {

    pthread_mutex_lock(&g_sdp_cache_lock);

    if (NULL == ov_sdp_cache.buffer)
        ov_sdp_cache.buffer = ov_cache_extend(NULL, capacity);

    if (NULL == ov_sdp_cache.session)
        ov_sdp_cache.session = ov_cache_extend(NULL, capacity);

    if (NULL == ov_sdp_cache.description)
        ov_sdp_cache.description = ov_cache_extend(NULL, capacity);

    if (NULL == ov_sdp_cache.bandwidth)
        ov_sdp_cache.bandwidth = ov_cache_extend(NULL, capacity);

    if (NULL == ov_sdp_cache.list)
        ov_sdp_cache.list = ov_cache_extend(NULL, capacity);

    if (NULL == ov_sdp_cache.time)
        ov_sdp_cache.time = ov_cache_extend(NULL, capacity);

    if (NULL == ov_sdp_cache.connection)
        ov_sdp_cache.connection = ov_cache_extend(NULL, capacity);

    ov_sdp_cache.enabled = true;

    pthread_mutex_unlock(&g_sdp_cache_lock);
    return;
}

/*----------------------------------------------------------------------------*/

void ov_sdp_disable_caching(void) {

    pthread_mutex_lock(&g_sdp_cache_lock);

    ov_sdp_cache.enabled = false;

    ov_sdp_cache.buffer = ov_cache_free(ov_sdp_cache.buffer, 0, ov_buffer_free);
    ov_sdp_cache.session =
        ov_cache_free(ov_sdp_cache.session, 0, ov_data_pointer_free);
    ov_sdp_cache.description =
        ov_cache_free(ov_sdp_cache.description, 0, ov_data_pointer_free);
    ov_sdp_cache.bandwidth =
        ov_cache_free(ov_sdp_cache.bandwidth, 0, ov_dict_free);
    ov_sdp_cache.list =
        ov_cache_free(ov_sdp_cache.list, 0, ov_data_pointer_free);
    ov_sdp_cache.time =
        ov_cache_free(ov_sdp_cache.time, 0, ov_data_pointer_free);
    ov_sdp_cache.connection =
        ov_cache_free(ov_sdp_cache.connection, 0, ov_data_pointer_free);

    pthread_mutex_unlock(&g_sdp_cache_lock);
    return;
}

/*----------------------------------------------------------------------------*/

ov_buffer *ov_sdp_buffer_create(void) {

    ov_buffer *buffer = sdp_cache_get(&ov_sdp_cache.buffer);
    if (!buffer)
        buffer = ov_buffer_create(IMPL_DEFAULT_BUFFER_SIZE);

    return buffer;
}

/*----------------------------------------------------------------------------*/

ov_sdp_description *ov_sdp_description_create(void) {

    ov_sdp_description *description = sdp_cache_get(&ov_sdp_cache.description);
    if (!description)
        description = calloc(1, sizeof(ov_sdp_description));

    if (!description)
        return NULL;

    description->node.type = OV_SDP_DESCRIPTION_TYPE;
    description->node.prev = NULL;
    description->node.next = NULL;

    return description;
}

/*----------------------------------------------------------------------------*/

ov_dict *ov_sdp_bandwidth_create(void) {

    ov_dict_config config = ov_dict_string_key_config(255);

    ov_dict *bandwidth = sdp_cache_get(&ov_sdp_cache.bandwidth);
    if (!bandwidth)
        bandwidth = ov_dict_create(config);

    return bandwidth;
}

/*----------------------------------------------------------------------------*/

ov_sdp_list *ov_sdp_list_create(void) {

    ov_sdp_list *list = sdp_cache_get(&ov_sdp_cache.list);
    if (!list)
        list = calloc(1, sizeof(ov_sdp_list));

    if (!list)
        return NULL;

    list->node.type = OV_SDP_LIST_TYPE;
    list->node.prev = NULL;
    list->node.next = NULL;

    return list;
}

/*----------------------------------------------------------------------------*/

ov_sdp_time *ov_sdp_time_create(void) {

    ov_sdp_time *t = sdp_cache_get(&ov_sdp_cache.time);
    if (!t)
        t = calloc(1, sizeof(ov_sdp_time));

    if (!t)
        return NULL;

    t->node.type = OV_SDP_TIME_TYPE;
    t->node.prev = NULL;
    t->node.next = NULL;

    return t;
}

/*----------------------------------------------------------------------------*/

ov_sdp_connection *ov_sdp_connection_create(void) {

    ov_sdp_connection *c = sdp_cache_get(&ov_sdp_cache.connection);
    if (!c)
        c = calloc(1, sizeof(ov_sdp_connection));

    if (!c)
        return NULL;

    c->node.type = OV_SDP_CONNECTION_TYPE;
    c->node.prev = NULL;
    c->node.next = NULL;
    return c;
}

/*----------------------------------------------------------------------------*/

ov_buffer *ov_sdp_buffer_free(ov_buffer *buffer) {

    if (!buffer)
        return NULL;

    ov_buffer_clear(buffer);

    if (buffer->capacity <= IMPL_DEFAULT_BUFFER_SIZE)
        buffer = sdp_cache_put(&ov_sdp_cache.buffer, buffer);

    buffer = ov_buffer_free(buffer);
    return buffer;
}

/*----------------------------------------------------------------------------*/

ov_sdp_description *ov_sdp_description_free(ov_sdp_description *description) {

    if (!description)
        return NULL;

    void *head = description;

    ov_sdp_description *item = (ov_sdp_description *)ov_node_pop(&head);

    while (item) {

        item->media.name = NULL;
        item->media.protocol = NULL;
        item->media.port = 0;
        item->media.port2 = 0;
        item->media.formats = ov_sdp_list_free(item->media.formats);

        item->info = NULL;
        item->key = NULL;

        item->connection = ov_sdp_connection_free(item->connection);
        item->bandwidth = ov_sdp_bandwidth_free(item->bandwidth);
        item->attributes = ov_sdp_list_free(item->attributes);

        item = sdp_cache_put(&ov_sdp_cache.description, item);

        item = ov_data_pointer_free(item);
        item = (ov_sdp_description *)ov_node_pop(&head);
    }

    return ov_data_pointer_free(head);
}

/*----------------------------------------------------------------------------*/

ov_dict *ov_sdp_bandwidth_free(ov_dict *dict) {

    if (!dict)
        return NULL;

    ov_dict_clear(dict);

    dict = sdp_cache_put(&ov_sdp_cache.bandwidth, dict);

    return ov_dict_free(dict);
}

/*----------------------------------------------------------------------------*/

ov_sdp_list *ov_sdp_list_free(ov_sdp_list *list) {

    if (!list)
        return NULL;

    void *head = list;

    ov_sdp_list *item = (ov_sdp_list *)ov_node_pop(&head);

    while (item) {

        item->key = NULL;
        item->value = NULL;

        item = sdp_cache_put(&ov_sdp_cache.list, item);

        item = ov_data_pointer_free(item);
        item = (ov_sdp_list *)ov_node_pop(&head);
    }

    return ov_data_pointer_free(head);
}

/*----------------------------------------------------------------------------*/

ov_sdp_time *ov_sdp_time_free(ov_sdp_time *tme) {

    if (!tme)
        return NULL;

    void *head = tme;

    ov_sdp_time *item = (ov_sdp_time *)ov_node_pop(&head);

    while (item) {

        item->start = 0;
        item->stop = 0;

        item->repeat = ov_sdp_list_free(item->repeat);
        item->zone = ov_sdp_list_free(item->zone);

        item = sdp_cache_put(&ov_sdp_cache.time, item);

        item = ov_data_pointer_free(item);
        item = (ov_sdp_time *)ov_node_pop(&head);
    }

    return ov_data_pointer_free(head);
}

/*----------------------------------------------------------------------------*/

ov_sdp_connection *ov_sdp_connection_free(ov_sdp_connection *connection) {

    if (!connection)
        return NULL;

    void *head = connection;

    ov_sdp_connection *item = (ov_sdp_connection *)ov_node_pop(&head);

    while (item) {

        item->nettype = NULL;
        item->addrtype = NULL;
        item->address = NULL;

        item = sdp_cache_put(&ov_sdp_cache.connection, item);

        item = ov_data_pointer_free(item);
        item = (ov_sdp_connection *)ov_node_pop(&head);
    }

    return ov_data_pointer_free(head);
}
