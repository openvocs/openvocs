/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_buffer.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2019-01-25

        @ingroup        ov_buffer

        @brief          Implementation of a standard data buffer

        ------------------------------------------------------------------------
*/

#include <ov_arch/ov_arch_memory.h>
#include <limits.h>
#include "../../include/ov_utils.h"
#include <stdint.h>

#include "../../include/ov_constants.h"

#include "../../include/ov_buffer.h"
#include "../../include/ov_dump.h"
#include "../../include/ov_registered_cache.h"
#include <stdatomic.h>

/*----------------------------------------------------------------------------*/

static _Atomic(ov_registered_cache *) g_cache = NULL;

/* A buffer with more capacity is not cached: each free clears the whole
 * capacity (content may be behind length, callers write to start directly),
 * and a cached buffer may serve any small request next. */
#define MAX_CACHED_CAPACITY (64 * 1024)

/*----------------------------------------------------------------------------*/

static ov_buffer const *as_buffer(const void *vptr) {

    if (0 == vptr)
        return 0;

    if (OV_BUFFER_MAGIC_BYTE != ov_magic_u16(vptr))
        return 0;

    return (ov_buffer const *)vptr;
}

static ov_buffer *buffer_free(ov_buffer *buffer);

/*----------------------------------------------------------------------------*/

static bool adapt_size_nocheck(ov_buffer *buffer, size_t size) {

    if (size < 1) {
        goto error;
    }

    if (buffer->capacity >= size) {
        return true;
    }

    if (size == SIZE_MAX)
        goto error;

    /* Why one excess byte ?
     * Without memory the buffer is left as it is, with its content */
    uint8_t *start = calloc(size + 1, sizeof(uint8_t));
    if (!start) {
        goto error;
    }

    if (0 != buffer->capacity) {
        free(buffer->start);
    }

    buffer->start = start;
    buffer->length = 0;
    buffer->capacity = size;

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static ov_buffer *buffer_create(ov_registered_cache *cache,
                                const size_t min_size) {

    ov_buffer *buffer = 0;

    if (0 < min_size) {

        buffer = ov_registered_cache_get(cache);
    }

    if (0 == buffer) {

        buffer = calloc(1, sizeof(ov_buffer));

        if (0 == buffer)
            return 0;

        buffer->magic_byte = OV_BUFFER_MAGIC_BYTE;
        buffer->start = 0;
        buffer->capacity = 0;
    }

    OV_ASSERT(0 != buffer);

    buffer->length = 0;

    if (0 == min_size) {

        OV_ASSERT(0 == buffer->capacity);
        OV_ASSERT(0 == buffer->start);
        return buffer;
    }

    if (!adapt_size_nocheck(buffer, min_size)) {

        goto error;
    }

    OV_ASSERT(min_size <= buffer->capacity);

    return buffer;

error:

    /* Freed directly, not by ov_buffer_free: a buffer made here, which
     * failed to get memory, is no use in the cache. Without capacity start
     * is not owned (see ov_buffer_free_uncached). */
    if (0 != buffer->capacity)
        free(buffer->start);

    free(buffer);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ssize_t ov_buffer_len(ov_buffer const *self) {

    if (0 == self) {
        return -1;
    } else {
        return (ssize_t)self->length;
    }
}

/*----------------------------------------------------------------------------*/

uint8_t const *ov_buffer_data(ov_buffer const *self) {

    if (0 == self) {
        return 0;
    } else {
        return self->start;
    }
}

/*----------------------------------------------------------------------------*/

uint8_t *ov_buffer_data_mutable(ov_buffer *self) {

    if (0 == self) {
        return 0;
    } else {
        return self->start;
    }
}

/*----------------------------------------------------------------------------*/

ov_buffer *ov_buffer_create(size_t size) {

    ov_buffer *buffer =
        buffer_create(atomic_load_explicit(&g_cache, memory_order_acquire),
                      size);

    /* OV_ASSERT only logs in release builds: an allocation failure (or a
     * size which cannot be allocated) must not be dereferenced below. */
    if (0 == buffer)
        return NULL;

    OV_ASSERT(size <= buffer->capacity);
    OV_ASSERT(0 == buffer->length);

    OV_ASSERT((0 != buffer) || (0 == size));
    OV_ASSERT((0 == size) || (0 != buffer));

    return buffer;
}

/*----------------------------------------------------------------------------*/

bool ov_buffer_extend(ov_buffer *buffer, size_t size) {

    if (!buffer || (0 == size))
        goto error;

    void *new_start = NULL;
    size_t new_size = 0;

    if (0 == buffer->capacity) {

        /* Pointer buffer: start is memory of somebody else, which was
         * handed to realloc. The content becomes a copy of its own. */

        new_size = buffer->length + size;
        if (new_size < size || new_size > SIZE_MAX - 1)
            goto error;

        new_start = malloc(new_size + 1);
        if (!new_start)
            goto error;

        if (buffer->start && (buffer->length > 0))
            memcpy(new_start, buffer->start, buffer->length);

    } else {

        new_size = buffer->capacity + size;
        if (new_size < size || new_size > SIZE_MAX - 1)
            goto error;

        new_start = realloc(buffer->start, new_size + 1);
        if (!new_start)
            goto error;
    }

    buffer->start = new_start;
    buffer->capacity = new_size;

    memset(buffer->start + buffer->length, 0,
           buffer->capacity - buffer->length + 1);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_buffer *ov_buffer_from_string(const char *string) {

    if (0 == string) {

        ov_log_warning("Cannot convert string to buffer: No String");
        return 0;

    } else {

        size_t len = strlen(string);

        ov_buffer *buffer = ov_buffer_create(len + 1);

        if (0 == len) {

            /* The buffer of an empty string, which is no missing string:
             * an empty buffer, not NULL. */

            if (buffer) {
                buffer->length = 0;
                buffer->start[0] = 0;
            }

        } else if (ov_buffer_set(buffer, string, len)) {

            buffer->start[buffer->length] = 0;

        } else {

            buffer = buffer_free(buffer);
        }

        return buffer;
    }
}

/*----------------------------------------------------------------------------*/

ov_buffer *ov_buffer_concat(ov_buffer *b1, ov_buffer const *b2) {

    if (0 == b1) {
        return ov_buffer_copy(0, b2);
    } else if (0 == b2) {
        return b1;
    } else {
        size_t len1 = b1->length;
        size_t len2 = b2->length;

        if ((0 == len2) || (0 == b2->start))
            return b1;

        if (len2 > SIZE_MAX - len1 || len1 + len2 > SIZE_MAX - 1)
            return 0;

        /* Without the memory to extend b1, b2 must not be written behind
         * it: fail with b1 unchanged. */
        if ((b1->capacity < len1 + len2) &&
            !ov_buffer_extend(b1, len1 + len2 - b1->capacity + 1))
            return 0;

        OV_ASSERT(b1->capacity >= len1 + len2);
        memcpy(b1->start + len1, b2->start, len2);
        b1->length = len1 + len2;
        return b1;
    }
}

/*----------------------------------------------------------------------------*/

static bool strlist_total_length(char const **strlist, size_t initial,
                                 size_t *out_len) {

    if ((0 == strlist) || (0 == out_len) || (SIZE_MAX == initial))
        return false;

    size_t len = initial;

    for (char const **ptr = strlist; *ptr != 0; ++ptr) {
        size_t part = strlen(*ptr);
        if (part >= SIZE_MAX - len) {
            return false;
        }
        len += part;
    }

    *out_len = len;
    return true;
}

/*----------------------------------------------------------------------------*/

ov_buffer *ov_buffer_from_strlist_internal(char const **strlist) {

    if (ov_ptr_valid(strlist, "Invalid string list")) {

        size_t len = 0; // includes terminal zero
        if (!strlist_total_length(strlist, 1, &len))
            return 0;

        ov_buffer *b = ov_buffer_create(len);

        if (0 == b)
            return 0;

        if (0 == b->start) {
            buffer_free(b);
            return 0;
        }

        b->length = len;
        char *str = (char *)b->start;

        // appended at the end known, strcat searched it for each string
        for (char const **ptr = strlist; *ptr != 0; ++ptr) {
            size_t part = strlen(*ptr);
            memcpy(str, *ptr, part);
            str += part;
        }

        *str = 0;

        return b;

    } else {
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

ov_buffer *ov_buffer_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) == OV_BUFFER_MAGIC_BYTE)
        return (ov_buffer *)data;

    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_buffer_set(ov_buffer *buffer, const void *data, size_t length) {

    if ((0 == as_buffer(buffer)) || (0 == data) || (length < 1)) {
        goto error;
    }

    OV_ASSERT(0 != buffer);

    /* data MAY be part of the buffer itself (e.g. the rest of its content
     * moved to the front): the areas overlap then, and a buffer which has
     * to grow frees the memory data points to. */

    const uint8_t *source = data;
    uint8_t *copy = NULL;

    bool inside = (0 != buffer->start) && (0 != buffer->capacity) &&
                  (source >= buffer->start) &&
                  (source < buffer->start + buffer->capacity);

    if (inside && (buffer->capacity < length)) {

        size_t available = buffer->capacity - ((size_t)(source - buffer->start));
        if (available < length)
            goto error;

        copy = malloc(length);
        if (!copy)
            goto error;

        memcpy(copy, source, length);
        source = copy;
    }

    if (!adapt_size_nocheck(buffer, length)) {

        if (copy)
            free(copy);
        goto error;
    }

    OV_ASSERT(length <= buffer->capacity);
    OV_ASSERT(0 != buffer->start);
    if (!buffer->start) {
        free(copy);
        goto error;
    }

    memmove(buffer->start, source, length);

    if (copy)
        free(copy);

    buffer->length = length;
    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_buffer_clear(void *self) {

    ov_buffer *buffer = (ov_buffer *)as_buffer(self);

    if (!buffer)
        goto error;

    if (0 == buffer->capacity) {

        // pointer buffer, unset pointer data
        buffer->start = NULL;
        buffer->length = 0;
    }

    if (0 != buffer->start) {

        ov_arch_explicit_bzero(buffer->start, buffer->capacity);
        buffer->length = 0;
    }

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* Free a pointer known to be a buffer, without the magic byte check of the
 * public functions: used for the buffers made in this file, whose release
 * clang-analyzer otherwise cannot follow (the magic byte is read by memcpy). */
static ov_buffer *buffer_free_uncached(ov_buffer *buffer) {

    if (0 == buffer->capacity) {
        buffer->start = 0;
    }

    ov_free(buffer->start);

    return ov_free(buffer);
}

/*----------------------------------------------------------------------------*/

static ov_buffer *buffer_free(ov_buffer *buffer) {

    if (0 == buffer)
        return 0;

    if ((0 != buffer->capacity) && (0 != buffer->start)) {

        ov_arch_explicit_bzero(buffer->start, buffer->capacity);

        if (MAX_CACHED_CAPACITY >= buffer->capacity)
            buffer = ov_registered_cache_put(
                atomic_load_explicit(&g_cache, memory_order_acquire), buffer);

        if (0 == buffer)
            return 0;
    }

    return buffer_free_uncached(buffer);
}

/*----------------------------------------------------------------------------*/

void *ov_buffer_free_uncached(void *self) {

    ov_buffer *buffer = (ov_buffer *)as_buffer(self);

    if (0 != buffer) {

        return buffer_free_uncached(buffer);

    } else {

        return self;
    }
}

/*----------------------------------------------------------------------------*/

void *ov_buffer_free(void *self) {

    ov_buffer *buffer = (ov_buffer *)as_buffer(self);

    if (0 == buffer) {

        return buffer;
    }

    return buffer_free(buffer);
}

/*----------------------------------------------------------------------------*/

void *ov_buffer_copy(void **destination, const void *self) {

    ov_buffer *buffer_to_free_on_error = 0;

    ov_buffer *orig = (ov_buffer *)as_buffer(self);

    if (!orig)
        goto error;

    ov_buffer *copy = 0;

    if (0 != destination) {

        copy = (ov_buffer *)as_buffer(*destination);
    }

    if (0 == copy) {

        copy = ov_buffer_create(orig->length);
        buffer_to_free_on_error = copy;
    }

    // OV_ASSERT does not stop release builds on an allocation failure
    if (0 == copy)
        goto error;

    if (0 == orig->length) {

        copy->length = 0;
        goto done;
    }

    if (!ov_buffer_set(copy, orig->start, orig->length)) {

        goto error;
    }

done:

    if (0 != destination) {

        *destination = copy;
    }

    return copy;

error:

    if (0 != buffer_to_free_on_error) {

        buffer_to_free_on_error = buffer_free(buffer_to_free_on_error);
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_buffer_dump(FILE *stream, const void *self) {

    ov_buffer const *buffer = as_buffer((void *)self);

    if (!stream || !buffer)
        goto error;

    /* The content of a buffer is not terminated: printed by its length,
     * %s would read up to the first 0 byte behind it. A buffer without
     * content has nothing to print (%s of NULL). */

    const size_t printable =
        (buffer->start && (buffer->length <= INT_MAX)) ? buffer->length : 0;

    if (0 > fprintf(stream,
                    "BUFFER DUMP \n"
                    "    length   %zu\n"
                    "    capacity %zu\n"
                    "    content  %.*s\n"
                    "\n",
                    buffer->length, buffer->capacity, (int)printable,
                    printable ? (const char *)buffer->start : ""))
        goto error;

    if (buffer->start) {

        fprintf(stream, "BUFFER HEX DUMP\n");

        ov_dump_binary_as_hex(stream, buffer->start, buffer->length);

        fprintf(stream, "\n\n");
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_data_function ov_buffer_data_functions(void) {

    ov_data_function func = {

        .clear = ov_buffer_clear,
        .free = ov_buffer_free,
        .copy = ov_buffer_copy,
        .dump = ov_buffer_dump};

    return func;
}

/*----------------------------------------------------------------------------*/

bool ov_buffer_push(ov_buffer *buffer, const void *data, size_t size) {

    if ((0 == as_buffer(buffer)) || (0 == data) || (1 > size)) {
        goto error;
    }

    /* The new length and its one excess byte of calloc/realloc must not
     * wrap around, or a too small block would be written beyond. */
    if (size >= SIZE_MAX - buffer->length)
        goto error;

    const size_t new_length = buffer->length + size;

    /* A part of the buffer itself: it moves with the buffer */
    const uintptr_t first = (uintptr_t)buffer->start;
    const bool own = (0 < buffer->capacity) && ((uintptr_t)data >= first) &&
                     ((uintptr_t)data - first < buffer->capacity);
    const size_t offset = own ? (size_t)((uintptr_t)data - first) : 0;

    /* If start was not allocated ? */
    if (0 == buffer->capacity) {
        uint8_t *old_data = buffer->start;
        size_t new_cap = (new_length < 64) ? 64 : new_length;
        uint8_t *new_data = calloc(1, new_cap + 1);
        if (0 == new_data)
            goto error;

        // an empty buffer has no data to keep
        if (old_data && (buffer->length > 0))
            memcpy(new_data, old_data, buffer->length);

        buffer->start = new_data;
        buffer->capacity = new_cap;
    }

    if (buffer->capacity < new_length) {

        /* Geometric 2x growth prevents O(N^2) realloc+copy DoS under
         * byte-by-byte pushes from parsers and encoders. */
        size_t new_cap = buffer->capacity;
        while (new_cap < new_length) {
            if (new_cap > (SIZE_MAX - 1) / 2) {
                new_cap = new_length;
                break;
            }
            new_cap *= 2;
        }

        uint8_t *new_data = realloc(buffer->start, new_cap + 1);

        if (0 == new_data)
            goto error;

        buffer->start = new_data;
        buffer->capacity = new_cap;
        buffer->start[new_cap] = 0;
    }

    if (own)
        data = buffer->start + offset;

    memmove(buffer->start + buffer->length, data, size);

    buffer->length += size;
    if (buffer->length < buffer->capacity)
        buffer->start[buffer->length] = 0;
    return true;

error:
    return false;
}

/******************************************************************************
 *                                  CACHING
 ******************************************************************************/

static void *free_buffer(void *vptr) {

    return ov_buffer_free_uncached((ov_buffer *)as_buffer(vptr));
}

/*----------------------------------------------------------------------------*/

void ov_buffer_enable_caching(size_t capacity) {

    ov_registered_cache_config cfg = {

        .capacity = capacity,
        .item_free = free_buffer,

    };

    // (NULL: the one which is there stays)
    ov_registered_cache *cache = ov_registered_cache_extend("buffer", cfg);
    if (cache)
        atomic_store_explicit(&g_cache, cache, memory_order_release);
}

/*----------------------------------------------------------------------------*/

bool ov_buffer_shift(ov_buffer *buffer, uint8_t *next) {

    if (!buffer || !buffer->start || !next)
        goto error;

    int64_t length = next - buffer->start;
    if (length < 0)
        goto error;

    if (length > (int64_t)buffer->length)
        goto error;

    if (length == (int64_t)buffer->length)
        return ov_buffer_clear(buffer);

    return ov_buffer_shift_length(buffer, (size_t)length);

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_buffer_equals(ov_buffer const *self, char const *refstr) {

    if ((0 == refstr) || (0 == self)) {
        return (0 == refstr) && (0 == self);
    } else if (strlen(refstr) != self->length) {
        return false;
    } else if (0 == self->length) {
        return true;
    } else if (0 == self->start) {
        return false;
    } else {
        return 0 == strncmp(refstr, (char const *)self->start, self->length);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_buffer_shift_length(ov_buffer *buffer, size_t length) {

    if (!buffer || !buffer->start)
        return false;

    if (length == 0)
        return true;

    if (length > buffer->length)
        return false;

    if (length == buffer->length)
        return ov_buffer_clear(buffer);

    size_t size = buffer->length - length;

    if (buffer->capacity >= buffer->length) {

        /* Own memory: move the payload to the front and zero the rest, as
         * ov_buffer_clear would. Moved in place, not copied to an array on
         * the stack of its own size: a buffer of some MiB would be a stack
         * overflow. */

        memmove(buffer->start, buffer->start + length, size);
        memset(buffer->start + size, 0, buffer->capacity - size);
        buffer->length = size;
        return true;
    }

    // pointer buffer: the payload becomes a copy owned by the buffer

    uint8_t *temp = malloc(size);
    if (!temp)
        return false;

    memcpy(temp, buffer->start + length, size);

    bool result = ov_buffer_clear(buffer) && ov_buffer_set(buffer, temp, size);

    free(temp);
    return result;
}
