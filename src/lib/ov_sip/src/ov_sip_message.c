/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sip_message.c
        @author         Markus Töpfer

        @date           2022-03-04

        ov_sip_message lifecycle, caching, config init and buffer capacity management.

        ------------------------------------------------------------------------
*/
#include "ov_sip_pointer_internal.h"
#include <ov_base/ov_utils.h>
#include <stdatomic.h>

static _Atomic(ov_registered_cache *) g_cache = 0;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/* Free a pointer known to be a message, without the magic byte check of the
 * public functions: used for the messages made in this file, whose release
 * clang-analyzer otherwise cannot follow (the magic byte is read by memcpy). */
static ov_sip_message *message_free_uncached(ov_sip_message *msg) {

    if (!msg)
        return NULL;

    msg->buffer = ov_buffer_free_uncached(msg->buffer);
    msg->magic_byte = 0;
    return ov_data_pointer_free(msg);
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *message_free(ov_sip_message *msg) {

    if (!msg)
        return NULL;

    ov_sip_message_clear(msg);
    msg = ov_registered_cache_put(
        atomic_load_explicit(&g_cache, memory_order_acquire), msg);

    return message_free_uncached(msg);
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *message_create(ov_registered_cache *cache, ov_sip_message_config config){

    if (config.header.capacity >
        (SIZE_MAX - sizeof(ov_sip_message)) / sizeof(ov_sip_header))
        return NULL;

    ov_sip_message *msg = ov_registered_cache_get(cache);
    size_t allocated_header_capacity = config.header.capacity;

    if (msg) {

        /* We need to ensure a cached msg is in line with the current config.
         * Returning an undersized message back to the cache via
         * ov_sip_message_free() preserves it for smaller-capacity callers
         * (contract tested by ov_sip_message_test.c). */

        if (msg->config.header.capacity < config.header.capacity) {
            msg = ov_sip_message_free(msg);
        } else {
            allocated_header_capacity = msg->config.header.capacity;
        }
    }

    if (!msg) {

        msg = calloc(1, sizeof(ov_sip_message) +
                            config.header.capacity * sizeof(ov_sip_header));

        if (!msg)
            goto error;

        msg->magic_byte = OV_SIP_MESSAGE_MAGIC_BYTE;
    }

    OV_ASSERT(ov_sip_message_cast(msg));

    /* Perform a (re)init to zero in any case */

    for (size_t i = 0; i < allocated_header_capacity; i++) {
        msg->header[i] = (ov_sip_header){0};
    }

    if (msg->buffer) {

        OV_ASSERT(ov_buffer_cast(msg->buffer));

        if (msg->buffer->capacity < config.buffer.default_size) {
            if (!ov_buffer_extend(msg->buffer, config.buffer.default_size -
                                                   msg->buffer->capacity))
                msg->buffer = ov_buffer_free(msg->buffer);
        }
    }

    if (msg->buffer) {

        ov_buffer_clear(msg->buffer);

    } else {

        msg->buffer = ov_buffer_create(config.buffer.default_size);
        if (!msg->buffer)
            goto error;
    }

    msg->version = (ov_sip_version){0};
    msg->request = (ov_sip_request){0};
    msg->status = (ov_sip_status){0};
    msg->body = (ov_memory_pointer){0};

    msg->config = config;
    if (allocated_header_capacity > msg->config.header.capacity)
        msg->config.header.capacity = allocated_header_capacity;

    return msg;
error:
    msg = message_free_uncached(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sip_message_config
ov_sip_message_config_init(ov_sip_message_config config) {

    if (0 == config.header.capacity)
        config.header.capacity = IMPL_DEFAULT_HEADER_CAPACITY;

    if (0 == config.buffer.default_size)
        config.buffer.default_size = IMPL_DEFAULT_BUFFER_SIZE;

    if (0 == config.header.max_bytes_method_name)
        config.header.max_bytes_method_name = IMPL_DEFAULT_MAX_METHOD_NAME;

    if (0 == config.header.max_bytes_line)
        config.header.max_bytes_line = IMPL_DEFAULT_MAX_HEADER_LINE;

    if (0 == config.buffer.max_size)
        config.buffer.max_size = IMPL_DEFAULT_MAX_MESSAGE_SIZE;

    return config;
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_create(ov_sip_message_config config) {

    config = ov_sip_message_config_init(config);

    ov_sip_message *msg = message_create(
        atomic_load_explicit(&g_cache, memory_order_acquire), config);

    if (!msg) {
        ov_log_error("Failed to create a SIP message structure");
        return NULL;
    }

    OV_ASSERT(ov_sip_message_cast(msg));
    OV_ASSERT(msg->buffer);

    return msg;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_clear(ov_sip_message *msg){

    if (!ov_sip_message_cast(msg))
        return false;

    for (size_t i = 0; i < msg->config.header.capacity; i++) {
        msg->header[i] = (ov_sip_header){0};
    }

    msg->version = (ov_sip_version){0};
    msg->request = (ov_sip_request){0};
    msg->status = (ov_sip_status){0};
    msg->body = (ov_memory_pointer){0};

    if (msg->buffer) {
        size_t max_recache = msg->config.buffer.default_size * 4;
        if ((max_recache > 0) && (msg->buffer->capacity > max_recache)) {
            msg->buffer = ov_buffer_free_uncached(msg->buffer);
        } else {
            ov_buffer_clear(msg->buffer);
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

void *ov_sip_message_free_uncached(void *message) {

    ov_sip_message *msg = ov_sip_message_cast(message);
    if (!msg)
        return message;

    return message_free_uncached(msg);
}

/*----------------------------------------------------------------------------*/

void *ov_sip_message_free(void *message) {

    ov_sip_message *msg = ov_sip_message_cast(message);
    if (!msg)
        return message;

    return message_free(msg);
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_cast(void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) == OV_SIP_MESSAGE_MAGIC_BYTE)
        return (ov_sip_message *)data;

    return NULL;
}

/*----------------------------------------------------------------------------*/

void ov_sip_enable_caching(size_t capacity) {

    ov_registered_cache_config cfg = {

        .capacity = capacity,
        .item_free = ov_sip_message_free_uncached,

    };

    // (NULL: the one which is there stays)
    ov_registered_cache *cache = ov_registered_cache_extend("sip_message", cfg);
    if (cache)
        atomic_store_explicit(&g_cache, cache, memory_order_release);
}



bool ov_sip_message_shift_trailing_bytes(ov_sip_message *source,
                                          uint8_t *next,
                                          ov_sip_message **dest) {

    ov_sip_message *new = NULL;

    if (!source || !dest || !next)
        goto error;

    if (!source->buffer || !source->buffer->start)
        goto error;

    if ((next < source->buffer->start) ||
        (next > source->buffer->start + source->buffer->length))
        goto error;

    if (next == source->buffer->start + source->buffer->length)
        goto done;

    new = ov_sip_message_create(source->config);
    if (!new)
        goto error;

    size_t len = source->buffer->length - ((size_t)(next - source->buffer->start));

    if (!ov_buffer_set(new->buffer, next, len))
        goto error;

    if (!memset(next, 0, len))
        goto error;

    source->buffer->length = ((size_t)(next - source->buffer->start));

done:
    *dest = new;
    return true;
error:
    new = message_free(new);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_ensure_open_capacity(ov_sip_message *msg,
                                          size_t capacity) {

    if (!msg || (0 == capacity))
        goto error;

    if (!msg->buffer || !msg->buffer->start)
        goto error;

    size_t length = msg->buffer->length;
    size_t open = msg->buffer->capacity - length;

    if (open >= capacity)
        goto done;

    /* We need to reallocate */

    const uintptr_t before = (uintptr_t)msg->buffer->start;

    if (!ov_buffer_extend(msg->buffer, capacity - open))
        goto error;

    /* The buffer moved: what was parsed points to memory which was freed.
     * The message is to be parsed again by whoever needs it. */
    if (before != (uintptr_t)msg->buffer->start) {

        msg->request = (ov_sip_request){0};
        msg->status.phrase = (ov_memory_pointer){0};
        msg->body = (ov_memory_pointer){0};

        for (size_t i = 0; i < msg->config.header.capacity; i++)
            msg->header[i] = (ov_sip_header){0};
    }

done:
    OV_ASSERT(length == msg->buffer->length);
    return true;
error:
    return false;
}
