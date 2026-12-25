/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_http_message.c
        @author         Markus Töpfer

        @date           2020-12-10

        ov_http_message lifecycle, caching, JSON config and buffer management.

        ------------------------------------------------------------------------
*/
#include "ov_http_pointer_internal.h"
#include <ov_base/ov_utils.h>
#include <stdatomic.h>
#include <stddef.h>

// set by ov_http_message_enable_caching while other threads may use it
static _Atomic(ov_registered_cache *) g_cache = NULL;

void ov_http_message_enable_caching(size_t capacity) {

    ov_registered_cache_config cfg = {

        .capacity = capacity,
        .item_free = ov_http_message_free_uncached,

    };

    // (NULL: the one which is there stays)
    ov_registered_cache *cache =
        ov_registered_cache_extend("http_message", cfg);
    if (cache)
        atomic_store_explicit(&g_cache, cache, memory_order_release);
}

/*----------------------------------------------------------------------------*/

static size_t http_json_to_size_t(const ov_value *v) {
    if (!v || ov_value_is_null(v))
        return 0;
    double d = ov_value_is_number(v) ? ov_value_get_number(v) : -1.0;
    if (!isfinite(d) || (d < 0.0) || (d >= (double)SIZE_MAX)) {
        ov_log_warning("http_message config: a limit is no valid number - the "
                       "default is used");
        return 0;
    }
    return (size_t)d;
}

/* Free a pointer known to be a message, without the magic byte check of the
 * public functions: used for the messages made in this file, whose release
 * clang-analyzer otherwise cannot follow (the magic byte is read by memcpy). */
static ov_http_message *message_free_uncached(ov_http_message *msg) {

    if (!msg)
        return NULL;

    msg->buffer = ov_buffer_free_uncached(msg->buffer);
    return ov_data_pointer_free(msg);
}

/*----------------------------------------------------------------------------*/

static ov_http_message *message_free(ov_http_message *msg) {

    if (!msg)
        return NULL;

    ov_http_message_clear(msg);
    msg = ov_registered_cache_put(
        atomic_load_explicit(&g_cache, memory_order_acquire), msg);

    return message_free_uncached(msg);
}

/*----------------------------------------------------------------------------*/

// header_allocated is in the padding, nothing behind it moved
_Static_assert(offsetof(ov_http_message, config) ==
                   _Alignof(ov_http_message_config),
               "ov_http_message: layout changed");

/*----------------------------------------------------------------------------*/

static size_t header_allocated(const ov_http_message *msg) {

    if (0 != msg->header_allocated)
        return msg->header_allocated;

    return msg->config.header.capacity;
}

/*----------------------------------------------------------------------------*/

static ov_http_message *message_create(ov_registered_cache *cache,
                                       ov_http_message_config config) {

    if (config.header.capacity >
        (SIZE_MAX - sizeof(ov_http_message)) / sizeof(ov_http_header))
        return NULL;

    ov_http_message *msg = ov_registered_cache_get(cache);

    /* A cached message too small for the config is freed, not put back
     * into the cache: it was taken out of it again with each create. */

    if (msg && (header_allocated(msg) < config.header.capacity))
        msg = message_free_uncached(msg);

    if (!msg) {

        msg = calloc(1, sizeof(ov_http_message) +
                            config.header.capacity * sizeof(ov_http_header));

        if (!msg)
            goto error;

        msg->magic_byte = OV_HTTP_MESSAGE_MAGIC_BYTE;
        msg->config.header.capacity = config.header.capacity;
    }

    /* Kept before config.header.capacity is set to the one of the config,
     * which MAY be less (0 for more than it holds: the message is taken
     * for a config of its config.header.capacity only then) */
    const size_t allocated = header_allocated(msg);
    msg->header_allocated = (allocated <= UINT16_MAX) ? (uint16_t)allocated : 0;

    OV_ASSERT(ov_http_message_cast(msg));

    /* Perform a (re)init to zero in any case */

    for (size_t i = 0; i < config.header.capacity; i++) {
        msg->header[i] = (ov_http_header){0};
    }

    if (msg->buffer) {

        OV_ASSERT(ov_buffer_cast(msg->buffer));

        if (msg->buffer->capacity < config.buffer.default_size) {
            if (!ov_buffer_extend(msg->buffer, config.buffer.default_size -
                                                   msg->buffer->capacity))
                msg->buffer = ov_buffer_free(msg->buffer);
        }
    }

    /* A buffer which could not be extended is gone here, the message got
     * no buffer at all in that case. */

    if (msg->buffer) {

        ov_buffer_clear(msg->buffer);

    } else {

        msg->buffer = ov_buffer_create(config.buffer.default_size);
        if (!msg->buffer)
            goto error;
    }

    msg->version = (ov_http_version){0};
    msg->request = (ov_http_request){0};
    msg->status = (ov_http_status){0};
    msg->body = (ov_memory_pointer){0};
    msg->chunk = (ov_memory_pointer){0};

    msg->config = config;

    return msg;
error:
    msg = message_free_uncached(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_http_message_config
ov_http_message_config_init(ov_http_message_config config) {

    /* Set default config */
    if (0 == config.header.capacity)
        config.header.capacity = IMPL_DEFAULT_HEADER_CAPACITY;

    if (0 == config.buffer.default_size)
        config.buffer.default_size = IMPL_DEFAULT_BUFFER_SIZE;

    if (0 == config.buffer.max_bytes_recache)
        config.buffer.max_bytes_recache = IMPL_DEFAULT_MAX_BUFFER_RECACHE;

    if (0 == config.transfer.max)
        config.transfer.max = IMPL_DEFAULT_MAX_TRANSFER;

    if (0 == config.header.max_bytes_method_name)
        config.header.max_bytes_method_name = IMPL_DEFAULT_MAX_METHOD_NAME;

    if (0 == config.header.max_bytes_line)
        config.header.max_bytes_line = IMPL_DEFAULT_MAX_HEADER_LINE;

    if (0 == config.header.max_bytes) {

        config.header.max_bytes = OV_HTTP_DEFAULT_MAX_HEAD_BYTES;

        if (config.header.max_bytes_line > config.header.max_bytes / 2)
            config.header.max_bytes =
                (config.header.max_bytes_line > SIZE_MAX / 2)
                    ? SIZE_MAX
                    : 2 * config.header.max_bytes_line;
    }

    /* The body was unlimited: a Content-Length of any size_t was waited
     * for, a chunked body grew with each chunk. */

    if (0 == config.body.max_bytes)
        config.body.max_bytes = OV_HTTP_DEFAULT_MAX_BODY_BYTES;

    // a chunk is never larger than the body it is part of
    if ((0 == config.chunk.max_bytes) ||
        (config.chunk.max_bytes > config.body.max_bytes))
        config.chunk.max_bytes = config.body.max_bytes;

    return config;
}

/*----------------------------------------------------------------------------*/

ov_http_message *ov_http_message_create(ov_http_message_config config) {

    config = ov_http_message_config_init(config);

    ov_http_message *msg = message_create(
        atomic_load_explicit(&g_cache, memory_order_acquire), config);

    if (!msg) {
        ov_log_error("Failed to create a HTTP message structure");
        return NULL;
    }

    OV_ASSERT(ov_http_message_cast(msg));
    OV_ASSERT(msg);
    OV_ASSERT(msg->buffer);

    return msg;
}

/*----------------------------------------------------------------------------*/

bool ov_http_message_clear(ov_http_message *msg) {

    if (!ov_http_message_cast(msg))
        return false;

    for (size_t i = 0; i < msg->config.header.capacity; i++) {
        msg->header[i] = (ov_http_header){0};
    }

    msg->version = (ov_http_version){0};
    msg->request = (ov_http_request){0};
    msg->status = (ov_http_status){0};
    msg->body = (ov_memory_pointer){0};
    msg->chunk = (ov_memory_pointer){0};

    if (msg->buffer) {

        if (msg->buffer->capacity > msg->config.buffer.max_bytes_recache) {
            msg->buffer = ov_buffer_free_uncached(msg->buffer);
        } else {
            ov_buffer_clear(msg->buffer);
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

void *ov_http_message_free_uncached(void *message) {

    ov_http_message *msg = ov_http_message_cast(message);
    if (!msg)
        return message;

    return message_free_uncached(msg);
}

/*----------------------------------------------------------------------------*/

void *ov_http_message_free(void *message) {

    ov_http_message *msg = ov_http_message_cast(message);
    if (!msg)
        return message;

    return message_free(msg);
}

/*----------------------------------------------------------------------------*/

ov_http_message *ov_http_message_cast(void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) == OV_HTTP_MESSAGE_MAGIC_BYTE)
        return (ov_http_message *)data;

    return NULL;
}

bool ov_http_message_shift_trailing_bytes(ov_http_message *source,
                                          uint8_t *next,
                                          ov_http_message **dest) {

    ov_http_message *new = NULL;

    if (!source || !dest || !next)
        goto error;

    if (!source->buffer || !source->buffer->start)
        goto error;

    /* next MUST point into the content of the buffer (or to its end),
     * the length to shift is of some huge size otherwise. */

    if (next < source->buffer->start)
        goto error;

    if ((size_t)(next - source->buffer->start) > source->buffer->length)
        goto error;

    /* *dest is some message in any case on success, an empty one without
     * trailing bytes (as documented). It was left NULL without them. */

    new = ov_http_message_create(source->config);
    if (!new)
        goto error;

    if (next == source->buffer->start + source->buffer->length)
        goto done;

    size_t len =
        source->buffer->length - ((size_t)(next - source->buffer->start));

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

ov_http_message_config
ov_http_message_config_from_value(const ov_value *value) {

    ov_http_message_config out = {0};
    if (!value)
        goto error;

    ov_value *val = NULL;
    const ov_value *config = ov_value_object_get(value, OV_KEY_HTTP_MESSAGE);
    if (!config)
        config = value;

    val = ov_value_object_get(config, OV_KEY_BUFFER);
    out.buffer.default_size =
        http_json_to_size_t(ov_value_object_get(val, OV_KEY_SIZE));
    out.buffer.max_bytes_recache =
        http_json_to_size_t(ov_value_object_get(val, OV_KEY_MAX_CACHE));

    val = ov_value_object_get(config, OV_KEY_HEADER);

    out.header.capacity =
        http_json_to_size_t(ov_value_object_get(val, OV_KEY_CAPACITY));
    out.header.max_bytes_method_name =
        http_json_to_size_t(ov_value_object_get(val, OV_KEY_METHOD));
    out.header.max_bytes_line =
        http_json_to_size_t(ov_value_object_get(val, OV_KEY_LINES));
    out.header.max_bytes =
        http_json_to_size_t(ov_value_object_get(val, OV_KEY_MAX));

    val = ov_value_object_get(config, OV_KEY_TRANSFER);
    out.transfer.max =
        http_json_to_size_t(ov_value_object_get(val, OV_KEY_MAX));

    val = ov_value_object_get(config, OV_KEY_CHUNK);
    out.chunk.max_bytes =
        http_json_to_size_t(ov_value_object_get(val, OV_KEY_MAX));

    val = ov_value_object_get(config, OV_KEY_BODY);
    out.body.max_bytes =
        http_json_to_size_t(ov_value_object_get(val, OV_KEY_MAX));

    return out;
error:
    return (ov_http_message_config){0};
}

/*----------------------------------------------------------------------------*/

ov_value *ov_http_message_config_to_value(ov_http_message_config config) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *item = NULL;

    out = ov_value_object();
    if (!out)
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_KEY_TRANSFER, val))
        goto error;

    item = val;
    val = NULL;

    val = ov_value_number((double)config.transfer.max);
    if (!ov_value_object_set(item, OV_KEY_MAX, val))
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_KEY_CHUNK, val))
        goto error;

    item = val;
    val = NULL;

    val = ov_value_number((double)config.chunk.max_bytes);
    if (!ov_value_object_set(item, OV_KEY_MAX, val))
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_KEY_BODY, val))
        goto error;

    item = val;
    val = NULL;

    val = ov_value_number((double)config.body.max_bytes);
    if (!ov_value_object_set(item, OV_KEY_MAX, val))
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_KEY_BUFFER, val))
        goto error;

    item = val;
    val = NULL;

    val = ov_value_number((double)config.buffer.default_size);
    if (!ov_value_object_set(item, OV_KEY_SIZE, val))
        goto error;

    val = ov_value_number((double)config.buffer.max_bytes_recache);
    if (!ov_value_object_set(item, OV_KEY_MAX_CACHE, val))
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_KEY_HEADER, val))
        goto error;

    item = val;
    val = NULL;

    val = ov_value_number((double)config.header.capacity);
    if (!ov_value_object_set(item, OV_KEY_CAPACITY, val))
        goto error;

    val = ov_value_number((double)config.header.max_bytes_method_name);
    if (!ov_value_object_set(item, OV_KEY_METHOD, val))
        goto error;

    val = ov_value_number((double)config.header.max_bytes_line);
    if (!ov_value_object_set(item, OV_KEY_LINES, val))
        goto error;

    val = ov_value_number((double)config.header.max_bytes);
    if (!ov_value_object_set(item, OV_KEY_MAX, val))
        goto error;

    return out;
error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_http_message_ensure_open_capacity(ov_http_message *msg,
                                          size_t capacity) {

    if (!msg || (0 == capacity))
        goto error;

    if (!msg->buffer || !msg->buffer->start ||
        (msg->buffer->length > msg->buffer->capacity))
        goto error;

    size_t length = msg->buffer->length;
    size_t open = msg->buffer->capacity - length;

    if (open >= capacity)
        goto done;

    /* We need to reallocate */

    const uintptr_t before = (uintptr_t)msg->buffer->start;

    if (!ov_buffer_extend(msg->buffer, capacity - open))
        goto error;

    /* The buffer moved: what was parsed into the message points to the
     * memory which was freed. Reset, the message is to be parsed again by
     * whoever needs the pointers (the version holds no pointer). */

    if (before != (uintptr_t)msg->buffer->start) {

        msg->request = (ov_http_request){0};
        msg->status.phrase = (ov_memory_pointer){0};
        msg->body = (ov_memory_pointer){0};
        msg->chunk = (ov_memory_pointer){0};

        for (size_t i = 0; i < msg->config.header.capacity; i++)
            msg->header[i] = (ov_http_header){0};
    }

done:
    OV_ASSERT(length == msg->buffer->length);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/
