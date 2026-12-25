/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/


#include "ov_format_internal.h"


ov_format_mode ov_format_get_mode(ov_format *self) {

    if (!ov_ptr_valid(self, "Invalid format: 0 pointer")) {
        return OV_INVALID;
    } else {
        return self->mode;
    }
}

/*----------------------------------------------------------------------------*/

/*****************************************************************************
                        Registry of the live formats
 ****************************************************************************/

/* The addresses of the formats which are open: a set of pointers, open
 * addressing with linear probing, 0 is an empty slot. At most half full.
 * Freed when the last format is closed. */

static pthread_mutex_t g_live_lock = PTHREAD_MUTEX_INITIALIZER;
static uintptr_t *g_live = 0;
static size_t g_live_capacity = 0; // a power of 2, or 0
static size_t g_live_count = 0;

/* The test (which includes this file) defines OV_FORMAT_LIVE_CALLOC to
 * let it fail, to reach the path of a format not published. Chosen at
 * compile time: no function pointer to write over in the library. */
#ifndef OV_FORMAT_LIVE_CALLOC
#define OV_FORMAT_LIVE_CALLOC calloc
#endif

static size_t live_home(uintptr_t p, size_t capacity) {

    uint64_t h = (uint64_t)p;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;

    return (size_t)h & (capacity - 1);
}

/*----------------------------------------------------------------------------*/

// index of p, or of the empty slot where it belongs
static size_t live_find(uintptr_t const *table, size_t capacity, uintptr_t p) {

    size_t i = live_home(p, capacity);

    while ((0 != table[i]) && (p != table[i])) {
        i = (i + 1) & (capacity - 1);
    }

    return i;
}

/*----------------------------------------------------------------------------*/

static bool live_grow(void) {

    size_t capacity = (0 == g_live_capacity) ? 16 : 2 * g_live_capacity;

    if ((0 == capacity) || (SIZE_MAX / sizeof(uintptr_t) < capacity)) {
        return false;
    }

    uintptr_t *table = OV_FORMAT_LIVE_CALLOC(capacity, sizeof(uintptr_t));

    if (0 == table) {
        return false;
    }

    for (size_t i = 0; i < g_live_capacity; ++i) {
        if (0 != g_live[i]) {
            table[live_find(table, capacity, g_live[i])] = g_live[i];
        }
    }

    free(g_live);
    g_live = table;
    g_live_capacity = capacity;

    return true;
}

/*----------------------------------------------------------------------------*/

OV_FORMAT_INTERNAL bool ov_format_i_register(internal const *f) {

    if (0 == f) {
        return false;
    }

    uintptr_t p = (uintptr_t)&f->public;
    bool ok = true;

    pthread_mutex_lock(&g_live_lock);

    if ((2 * (g_live_count + 1) > g_live_capacity) && (!live_grow())) {
        ok = false;
    } else {
        size_t i = live_find(g_live, g_live_capacity, p);
        if (0 == g_live[i]) {
            g_live[i] = p;
            ++g_live_count;
        }
    }

    pthread_mutex_unlock(&g_live_lock);

    return ok;
}

/*----------------------------------------------------------------------------*/

OV_FORMAT_INTERNAL void ov_format_i_unregister(internal const *f) {

    if (0 == f) {
        return;
    }

    uintptr_t p = (uintptr_t)&f->public;

    pthread_mutex_lock(&g_live_lock);

    if (0 == g_live_count) {
        goto finish;
    }

    size_t mask = g_live_capacity - 1;
    size_t i = live_find(g_live, g_live_capacity, p);

    if (0 == g_live[i]) {
        goto finish;
    }

    g_live[i] = 0;
    --g_live_count;

    /* No tombstones: the entries behind which were placed past the slot
     * now empty move up, else a lookup stops at the gap */

    for (size_t j = (i + 1) & mask; 0 != g_live[j]; j = (j + 1) & mask) {

        size_t home = live_home(g_live[j], g_live_capacity);

        bool stays = (i <= j) ? ((i < home) && (home <= j))
                              : ((i < home) || (home <= j));

        if (!stays) {
            g_live[i] = g_live[j];
            g_live[j] = 0;
            i = j;
        }
    }

    if (0 == g_live_count) {
        free(g_live);
        g_live = 0;
        g_live_capacity = 0;
    }

finish:

    pthread_mutex_unlock(&g_live_lock);
}

/*----------------------------------------------------------------------------*/

OV_FORMAT_INTERNAL bool ov_format_i_is_registered(void const *f) {

    if (0 == f) {
        return false;
    }

    bool found = false;

    pthread_mutex_lock(&g_live_lock);

    if (0 < g_live_count) {
        uintptr_t p = (uintptr_t)f;
        found = (p == g_live[live_find(g_live, g_live_capacity, p)]);
    }

    pthread_mutex_unlock(&g_live_lock);

    return found;
}

/*----------------------------------------------------------------------------*/

OV_FORMAT_INTERNAL ov_format *ov_format_i_publish(internal *f) {

    if (0 == f) {
        return 0;
    }

    if (ov_format_i_register(f)) {
        return &f->public;
    }

    ov_log_error("Could not register format: out of memory");

    if (0 != f->free_data) {
        f->data = f->free_data(f->data);
    }

    f->type_copy = ov_free(f->type_copy);
    f->magic_bytes = 0;
    free(f);

    return 0;
}

/*----------------------------------------------------------------------------*/

/*****************************************************************************
                            General format functions
 ****************************************************************************/

/* Closes the format and the formats below it. *ok is set to false (never to
 * true) if a format of the stack could not be readied, or its file not be
 * closed. */
static ov_format *close_stack(ov_format *f, bool *ok) {

    internal *intformat = ov_format_i_internal(f);

    if (0 == intformat) {

        // not a format (of ours): nothing we could ready or free
        if (0 != f) {

            ov_log_error("Cannot close format: not a format");

            if (0 != ok) {
                *ok = false;
            }
        }

        goto finish;
    }

    f = 0;

    ov_format *lower_fmt = intformat->lower_layer;
    OV_ASSERT(0 != lower_fmt);

    if ((0 != intformat->ready_format) &&
        (!intformat->ready_format(lower_fmt, intformat->data))) {

        ov_log_error("While closing format: Could not ready its content for "
                     "usage");

        if (0 != ok) {
            *ok = false;
        }
    }

    // (logged there)
    if ((0 != intformat->close_data) &&
        (!intformat->close_data(intformat->data)) && (0 != ok)) {

        *ok = false;
    }

    if (0 != intformat->free_data) {

        intformat->data = intformat->free_data(intformat->data);
    }

    OV_ASSERT(0 == intformat->data);

    if (&intformat->public == intformat->lower_layer) {

        /* A bare format pints its lower_layer to itself ... */
        intformat->lower_layer = 0;
    }

    intformat->lower_layer = close_stack(intformat->lower_layer, ok);

    OV_ASSERT(0 == intformat->lower_layer);

    intformat->type_copy = ov_free(intformat->type_copy);

    // closed twice, or used after the close: not a format any more
    ov_format_i_unregister(intformat);
    intformat->magic_bytes = 0;
    intformat = ov_free(intformat);

finish:

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_format *ov_format_close(ov_format *f) { return close_stack(f, 0); }

/*----------------------------------------------------------------------------*/

ov_format *ov_format_close_checked(ov_format *f, bool *ok) {

    /* Without a format there is nothing to finalise: not a success, so a
     * caller which lost its format notices. */

    bool all_ready = (0 != f);

    f = close_stack(f, &all_ready);

    if (0 != ok) {
        *ok = all_ready;
    }

    return f;
}

/*----------------------------------------------------------------------------*/

ov_format *ov_format_close_non_recursive(ov_format *f) {

    internal *intformat = ov_format_i_internal(f);

    if (0 == intformat) {

        if (0 != f) {
            ov_log_error("Cannot close format: not a format");
        }

        return 0;
    }

    /* Readied like ov_format_close() does: a WAV closed this way kept the
     * sizes of 0 in its headers e.g. */

    ov_format *lower_fmt = intformat->lower_layer;
    OV_ASSERT(0 != lower_fmt);

    if ((0 != intformat->ready_format) &&
        (!intformat->ready_format(lower_fmt, intformat->data))) {

        ov_log_error("While closing format: Could not ready its content for "
                     "usage");
    }

    if (0 != intformat->close_data) {

        (void)intformat->close_data(intformat->data);
    }

    if (0 != intformat->free_data) {

        intformat->data = intformat->free_data(intformat->data);
    }

    OV_ASSERT(0 == intformat->data);

    intformat->type_copy = ov_free(intformat->type_copy);
    ov_format_i_unregister(intformat);
    intformat->magic_bytes = 0;
    intformat = ov_free(intformat);

    return 0;
}

/*****************************************************************************
                                Format stacking
 ****************************************************************************/

static bool recursive_has_more_data(ov_format const *format) {

    return ov_format_has_more_data(format);
}

/*----------------------------------------------------------------------------*/

ov_format *ov_format_wrap(ov_format *f, char const *type,
                          ov_format_handler *handler, void *options) {

    internal *intformat = 0;
    bool registered = false;

    if (0 == ov_format_i_internal(f)) {

        ov_log_error("No lower format given (0 pointer or not a format)");
        goto error;
    }

    if (0 == type) {

        ov_log_error("No type given (0 pointer)");
        goto error;
    }

    if (0 == handler) {

        ov_log_error("No format handler");
        goto error;
    }

    intformat = calloc(1, sizeof(internal));

    if (0 == intformat) {
        goto error;
    }

    /* Copied: ov_format_get() compares the type, also after the caller
     * freed its own. Copied before the data is created, nothing is to be
     * freed then if it fails. */

    intformat->type_copy = strdup(type);

    if (0 == intformat->type_copy) {
        ov_log_error("Could not copy format type %s", type);
        goto error;
    }

    intformat->magic_bytes = OV_FORMAT_INTERNAL_MAGIC_BYTES;
    intformat->read_next_payload_chunk = handler->next_chunk;
    intformat->write_payload_chunk = handler->write_chunk;
    intformat->overwrite = handler->overwrite;
    intformat->ready_format = handler->ready_format;
    intformat->free_data = handler->free_data;
    intformat->responsible_for = handler->responsible_for;

    intformat->has_more_data = recursive_has_more_data;
    intformat->handler_has_more_data = handler->has_more_data;

    intformat->data = 0;

    /* Before create_data: what the options hand over (e.g. a codec) belongs to
     * the format afterwards, and stays the caller's if this function fails */
    registered = ov_format_i_register(intformat);

    if (!registered) {
        ov_log_error("Could not register format: out of memory");
        goto error;
    }

    if (0 != handler->create_data) {

        intformat->data = handler->create_data(f, options);
    }

    if ((0 != handler->create_data) && (0 == intformat->data)) {

        ov_log_error("Could not initialize format");
        goto error;
    }

    intformat->lower_layer = f;

    intformat->public = (ov_format){

        .type = intformat->type_copy,
        .mode = f->mode,

    };

    return &intformat->public;

error:

    if (registered) {
        ov_format_i_unregister(intformat);
    }

    if (0 != intformat) {
        intformat->type_copy = ov_free(intformat->type_copy);
    }

    intformat = ov_free(intformat);

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_format const *ov_format_get(ov_format const *f, char const *format_desc) {

    ov_format const *found = 0;

    if (0 == f)
        goto error;
    if (0 == format_desc)
        goto error;

    OV_ASSERT(0 != f);
    OV_ASSERT(0 != format_desc);

    /* Looked up before anything of it is read: the type of whatever comes
     * in is not compared (it may be smaller, or freed), and a foreign
     * struct with the type asked for is not "found" */
    internal *intformat = ov_format_i_internal(f);

    if (0 == intformat) {
        goto error;
    }

    if (0 == strncmp(f->type, format_desc, OV_FORMAT_TYPE_MAX_STR_LEN)) {

        goto we_are_requested;
    }

    OV_ASSERT(0 != intformat->lower_layer);

    if (0 != intformat->responsible_for) {

        found = intformat->responsible_for(f, format_desc);
    }

    if (0 != found)
        goto found_format;

    /* Are we the lowest layer already -> nothing suitable found */
    if (f == intformat->lower_layer) {

        ov_log_error(" No format %s found in format stack", format_desc);
        goto error;
    }

    /* Otherwise, look deeper */
    return ov_format_get(intformat->lower_layer, format_desc);

we_are_requested:

    found = f;

found_format:

    return found;

error:

    return 0;
}

/*****************************************************************************
                     Public - general functions on formats
 ****************************************************************************/

bool ov_format_has_more_data(ov_format const *f) {

    internal *intformat = ov_format_i_internal(f);

    if (0 == intformat)
        goto error;

    OV_ASSERT(0 != intformat->lower_layer);

    /* The format itself knows whether there is more if it says so: the
     * lower layer may have more which is not of the format (a WAV has
     * chunks behind its audio e.g.). Otherwise, the lower layer is asked. */

    if (0 != intformat->handler_has_more_data) {

        return intformat->handler_has_more_data(intformat->lower_layer,
                                                intformat->data);
    }

    if (0 == intformat->has_more_data)
        goto error;

    return intformat->has_more_data(intformat->lower_layer);

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static ov_buffer *buffer_wrap(ov_buffer *buf) {

    if (0 == buf)
        return 0;

    if (0 == buf->length)
        return 0;

    ov_buffer *ret_buffer = ov_buffer_create(buf->length);

    if ((0 == ret_buffer) || (buf->length > ret_buffer->capacity)) {
        return ov_buffer_free(ret_buffer);
    }

    ret_buffer->length = buf->length;
    memcpy(ret_buffer->start, buf->start, buf->length);

    ov_buffer_clear(buf);

    return ret_buffer;
}

/*----------------------------------------------------------------------------*/

ov_buffer *ov_format_payload_read_chunk(ov_format *f, size_t requested_bytes) {

    internal *intformat = ov_format_i_internal(f);

    if (0 == intformat)
        goto error;

    OV_ASSERT(0 != intformat->lower_layer);

    if (0 == intformat->read_next_payload_chunk)
        goto error;

    ov_buffer data = intformat->read_next_payload_chunk(
        intformat->lower_layer, requested_bytes, intformat->data);

    return buffer_wrap(&data);

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_buffer ov_format_payload_read_chunk_nocopy(ov_format *f,
                                              size_t requested_bytes) {

    ov_buffer buf = {0};

    internal *intformat = ov_format_i_internal(f);

    if (0 == intformat)
        goto error;

    OV_ASSERT(0 != intformat->lower_layer);

    if (0 == intformat->read_next_payload_chunk)
        goto error;

    buf = intformat->read_next_payload_chunk(intformat->lower_layer,
                                             requested_bytes, intformat->data);

    if (0 == buf.length) {

        buf.start = 0;
    }

error:

    return buf;
}

/*----------------------------------------------------------------------------*/

ssize_t ov_format_payload_write_chunk(ov_format *f, ov_buffer const *chunk) {

    if (0 == f) {
        ov_log_error("Format is a 0 pointer");
        goto error;
    }

    if (0 == chunk) {

        ov_log_error("Chunk is a 0 pointer");
        goto error;
    }

    if (0 == chunk->start) {

        ov_log_error("Chunk->start is a 0 pointer");
        goto error;
    }

    internal *intformat = ov_format_i_internal(f);

    if (0 == intformat) {
        ov_log_error("Not a format");
        goto error;
    }

    OV_ASSERT(0 != intformat->lower_layer);

    if (0 == intformat->write_payload_chunk)
        goto error;

    return intformat->write_payload_chunk(intformat->lower_layer, chunk,
                                          intformat->data);

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

ssize_t ov_format_payload_overwrite(ov_format *f, size_t offset,
                                    ov_buffer const *chunk) {

    if (0 == f) {

        ov_log_error("Require format, got 0 pointer");
        goto error;
    }

    if ((0 == chunk) || (0 == chunk->start)) {

        ov_log_error("No chunk to write given");
        goto error;
    }

    internal *intformat = ov_format_i_internal(f);

    if (0 == intformat) {
        ov_log_error("Not a format");
        goto error;
    }

    OV_ASSERT(intformat->lower_layer);

    if (0 == intformat->overwrite) {

        ov_log_error("Overwrite not supported by format");
        goto error;
    }

    return intformat->overwrite(intformat->lower_layer, offset, chunk,
                                intformat->data);

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

void *ov_format_get_custom_data(ov_format const *f) {

    internal *intformat = ov_format_i_internal(f);

    if (0 == intformat)
        goto error;

    OV_ASSERT(0 != intformat->lower_layer);

    return intformat->data;

error:

    return 0;
}
