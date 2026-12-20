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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/


#include "ov_format_internal.h"

/*****************************************************************************
                                 MEMORY Format
 ****************************************************************************/

/* mem_data is defined in ov_format_internal.h */

/*----------------------------------------------------------------------------*/

// const and internal: nobody else can change it
OV_FORMAT_INTERNAL char const *const MEM_TYPE = "mem";

/*----------------------------------------------------------------------------*/

static internal *is_mem(ov_format const *f) {

    if (0 == f)
        return 0;

    if (MEM_TYPE == f->type)
        return ov_format_i_internal(f);

    return 0;
}

/*----------------------------------------------------------------------------*/

static mem_data *as_mem_data(void *data) {

    if (0 == data)
        return data;

    return data;
}

/*----------------------------------------------------------------------------*/

static mem_data *get_mem_data(ov_format *f) {

    internal *iformat = is_mem(f);

    if (0 == iformat) {

        ov_log_error("Expected mem format");
        goto error;
    }

    return as_mem_data(iformat->data);

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

static bool set_access_ptr(mem_data *mem, uint8_t *new_access_ptr) {

    if (0 != mem) {

        mem->access_pointer = new_access_ptr;

        if (mem->end_tracker) {
            *mem->end_tracker = new_access_ptr;
        }

        return true;

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

OV_FORMAT_INTERNAL ov_buffer read_next_payload_chunk_from_mem(mem_data *mem,
                                                  size_t requested_bytes) {

    if (0 == mem) {

        goto error;
    }

    uint8_t *rd_ptr = mem->access_pointer;
    uint8_t *base_ptr = mem->start;
    size_t size_bytes = mem->size;

    if (0 == mem->start) {

        OV_ASSERT(0 && "Only mem/mem-mapped supported currently!");
        goto error;
    }

    OV_ASSERT(rd_ptr >= base_ptr);
    OV_ASSERT(base_ptr + size_bytes >= rd_ptr);

    size_t bytes_available = (size_t)(base_ptr + size_bytes - rd_ptr);

    size_t bytes_to_read = bytes_available;

    if ((0 != requested_bytes) && (requested_bytes < bytes_to_read)) {

        bytes_to_read = requested_bytes;
    }

    ov_buffer result = {
        .start = rd_ptr,
        .length = bytes_to_read,
        .capacity = 0,
    };

    set_access_ptr(mem, mem->access_pointer + bytes_to_read);

    return result;

error:

    return (ov_buffer){0};
}

/*----------------------------------------------------------------------------*/

/* MEM read */

static ov_buffer
mem_read_next_payload_chunk(ov_format *f, size_t requested_bytes, void *data) {

    UNUSED(data);

    mem_data *mem = get_mem_data(f);

    return read_next_payload_chunk_from_mem(mem, requested_bytes);
}

/*----------------------------------------------------------------------------*/

static void *mem_free_data(void *data) {

    mem_data *mem = as_mem_data(data);

    if (0 == mem)
        return data;

    memset(mem, 0, sizeof(*mem));
    free(mem);

    mem = 0;

    return mem;
}

/*----------------------------------------------------------------------------*/

static bool mem_has_more_data(ov_format const *f) {

    mem_data *mem = as_mem_data(ov_format_get_custom_data(f));

    if (0 == mem)
        goto error;

    OV_ASSERT(mem->access_pointer >= mem->start);

    return mem->access_pointer < mem->start + mem->size;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static ov_format *mem_format_read_create(uint8_t *memory, size_t length_bytes) {

    if (0 == memory) {

        ov_log_error("Wont create format for 0 pointer");
        goto error;
    }

    if (0 == length_bytes) {

        ov_log_error("Wont create format for zero - length memory");
        goto error;
    }

    internal *f = calloc(1, sizeof(internal));
    mem_data *mem = calloc(1, sizeof(mem_data));

    if ((0 == f) || (0 == mem)) {
        f = ov_free(f);
        mem = ov_free(mem);
        goto error;
    }

    f->magic_bytes = OV_FORMAT_INTERNAL_MAGIC_BYTES;
    f->data = mem;

    mem->start = memory;
    mem->size = length_bytes;
    mem->access_pointer = memory;

    f->public = (ov_format){

        .type = MEM_TYPE,
        .mode = OV_READ,

    };

    f->free_data = mem_free_data;
    f->read_next_payload_chunk = mem_read_next_payload_chunk;
    f->write_payload_chunk = 0;
    f->has_more_data = mem_has_more_data;

    f->lower_layer = &f->public;

    return ov_format_i_publish(f);

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

/* MEM Write */

static ssize_t mem_write_payload_chunk_nocheck(mem_data *mem,
                                               ov_buffer const *chunk) {

    OV_ASSERT(0 != mem);
    OV_ASSERT(0 != chunk);

    if (0 == mem->start) {

        ov_log_error("Invalid format: No memory area to write to");
        goto error;
    }

    size_t num_bytes_writable = (size_t)((mem->start + mem->size) - mem->access_pointer);

    size_t bytes_to_write = chunk->length;

    if (num_bytes_writable < bytes_to_write) {

        bytes_to_write = num_bytes_writable;
        ov_log_info("Requested to write %zu, but only %zu bytes writable",
                    chunk->length, bytes_to_write);
    }

    /* A full memory is an error: it returned 0, and whoever wrote until all
     * was written never ended. (A chunk of 0 octets still writes 0) */

    if ((0 == bytes_to_write) && (0 < chunk->length)) {

        ov_log_error("Memory to write to is full");
        goto error;
    }

    memcpy(mem->access_pointer, chunk->start, bytes_to_write);
    set_access_ptr(mem, mem->access_pointer + bytes_to_write);

    return (ssize_t)bytes_to_write;

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

static ssize_t mem_write_payload_chunk(ov_format *f, ov_buffer const *chunk,
                                       void *data) {

    UNUSED(data);

    if ((0 == chunk) || (0 == chunk->start)) {

        ov_log_error("chunk is a 0 pointer");
        goto error;
    }

    mem_data *mem = get_mem_data(f);

    if (0 == mem) {

        goto error;
    }

    if (f->mode != OV_WRITE) {

        ov_log_error("Format is not writable");
        goto error;
    }

    return mem_write_payload_chunk_nocheck(mem, chunk);

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

static bool mem_extend_for(mem_data *mem, size_t bytes_to_write) {

    OV_ASSERT(0 != mem);

    size_t num_bytes_writable = (size_t)((mem->start + mem->size) - mem->access_pointer);

    if (num_bytes_writable >= bytes_to_write) {
        return true;
    }

    ptrdiff_t access_offset = mem->access_pointer - mem->start;
    if ((access_offset < 0) || ((size_t)access_offset > SIZE_MAX - bytes_to_write)) {
        ov_log_error("Fatal: Overflow in memory extension detected");
        goto error;
    }

    size_t required = (size_t)access_offset + bytes_to_write;
    size_t new_size = (0 == mem->size) ? 64 : mem->size;

    while (new_size < required) {
        if (new_size > SIZE_MAX / 2) {
            ov_log_error("Fatal: Overflow in memory extension detected");
            goto error;
        }
        new_size *= 2;
    }

    uint8_t *new_start = realloc(mem->start, new_size);

    if (0 == new_start) {
        ov_log_error("Could not extend memory to write to");
        goto error;
    }

    mem->start = new_start;
    mem->size = new_size;
    set_access_ptr(mem, mem->start + access_offset);

    ov_log_info("Extended memory to write to to %zu", mem->size);

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

static ssize_t mem_write_payload_chunk_auto_extend(ov_format *f,
                                                   ov_buffer const *chunk,
                                                   void *data) {

    if ((0 == chunk) || (0 == chunk->start)) {

        ov_log_error("chunk is a 0 pointer");
        goto error;
    }

    mem_data *mem = data;

    if (0 == mem) {

        goto error;
    }

    if (f->mode != OV_WRITE) {

        ov_log_error("Format is not writable");
        goto error;
    }

    if (0 == mem->start) {

        ov_log_error("Invalid format: no memory area to write to");
        goto error;
    }

    size_t bytes_to_write = chunk->length;

    if (!mem_extend_for(mem, bytes_to_write)) {
        goto error;
    }

    memcpy(mem->access_pointer, chunk->start, bytes_to_write);
    set_access_ptr(mem, mem->access_pointer + bytes_to_write);

    return (ssize_t)bytes_to_write;

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

static ssize_t mem_overwrite_payload_chunk(ov_format *f, size_t offset,
                                           ov_buffer const *chunk, void *data) {

    if ((0 == chunk) || (0 == chunk->start)) {

        ov_log_error("chunk is a 0 pointer");
        goto error;
    }

    mem_data *mem = data;

    if (0 == mem) {

        goto error;
    }

    if (f->mode != OV_WRITE) {

        ov_log_error("Format is not writable");
        goto error;
    }

    if (0 == mem->start) {

        ov_log_error("Invalid format: no memory area to write to");
        goto error;
    }

    /* Compared as numbers: with a pointer the sum wraps for an offset which
     * is large enough, and is "within" then. */

    size_t written = (size_t)(mem->access_pointer - mem->start);

    uint8_t *write_ptr = mem->start + ((offset > written) ? 0 : offset);

    if ((offset > written) || (chunk->length > written - offset)) {

        ov_log_error("Writing out - of - bounds");
        goto error;
    }

    memcpy(write_ptr, chunk->start, chunk->length);

    return (ssize_t)chunk->length;

error:

    return -1;
}
/*----------------------------------------------------------------------------*/

static void *mem_write_free_data_auto_extend(void *data) {

    mem_data *mem = as_mem_data(data);

    if (0 == mem)
        return data;

    mem->start = ov_free(mem->start);

    return mem_free_data(data);
}

/*----------------------------------------------------------------------------*/

static ov_format *mem_format_write_create(uint8_t *memory,
                                          size_t length_bytes) {

    // memory allocated here, to be freed if the format is not created
    uint8_t *own_memory = 0;

    ssize_t (*write_chunk)(ov_format *, ov_buffer const *, void *) =
        mem_write_payload_chunk;

    void *(*free_data)(void *data) = mem_free_data;

    if (0 == length_bytes) {

        ov_log_error("Wont create format for zero - length memory");
        goto error;
    }

    if (0 == memory) {

        /* Auto-extend mode */

        memory = calloc(1, length_bytes);
        own_memory = memory;

        if (0 == memory) {
            goto error;
        }

        write_chunk = mem_write_payload_chunk_auto_extend;
        free_data = mem_write_free_data_auto_extend;
    }

    internal *f = calloc(1, sizeof(internal));
    mem_data *mem = calloc(1, sizeof(mem_data));

    if ((0 == f) || (0 == mem)) {
        f = ov_free(f);
        mem = ov_free(mem);
        own_memory = ov_free(own_memory);
        goto error;
    }

    f->magic_bytes = OV_FORMAT_INTERNAL_MAGIC_BYTES;
    f->data = mem;

    mem->start = memory;
    mem->size = length_bytes;
    mem->access_pointer = memory;

    f->public = (ov_format){

        .type = MEM_TYPE,
        .mode = OV_WRITE,

    };

    f->free_data = free_data;
    f->read_next_payload_chunk = 0;
    f->write_payload_chunk = write_chunk;
    f->overwrite = mem_overwrite_payload_chunk;
    f->has_more_data = 0;

    f->lower_layer = &f->public;

    return ov_format_i_publish(f);

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

/* General ov_format_from_memory */

ov_format *ov_format_from_memory(uint8_t *memory, size_t length_bytes,
                                 ov_format_mode mode) {

    if (OV_READ == mode) {

        return mem_format_read_create(memory, length_bytes);
    }

    if (OV_WRITE == mode) {

        return mem_format_write_create(memory, length_bytes);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

/* ov_format_get_memory */

static ov_buffer get_memory_from_lower_layer_nocheck(ov_format const *f) {

    internal *intformat = ov_format_i_internal(f);

    if (0 == intformat) {
        ov_log_error("Not a format: no memory to get");
        return (ov_buffer){0};
    }

    ov_format *lower_fmt = intformat->lower_layer;

    OV_ASSERT(0 != lower_fmt);

    /* A bare format which is no memory format (a file) has no memory, and
     * its lower layer is itself: stop here, do not recurse into it, for a
     * file and each format stacked on one. */

    if (lower_fmt == f) {

        ov_log_error("Not a memory format: no memory to get");
        return (ov_buffer){0};
    }

    return ov_format_get_memory(lower_fmt);
}

/*----------------------------------------------------------------------------*/

ov_buffer ov_format_get_memory(ov_format const *f) {

    ov_buffer mem_area = {0};

    if (0 == f) {

        ov_log_error("Got 0 pointer");
        goto error;
    }

    if (OV_WRITE != f->mode) {

        ov_log_error("get_memory only supported by writeable formats");
        goto error;
    }

    internal *i = ov_format_i_internal(f);

    if (0 == i) {
        ov_log_error("Not a format");
        goto error;
    }

    void *data = ov_format_get_custom_data(f);

    if ((0 != i->ready_format) && (!i->ready_format(i->lower_layer, data))) {

        ov_log_error("Could not ready format for data usage");
        goto error;
    }

    if (0 == is_mem(f)) {

        return get_memory_from_lower_layer_nocheck(f);
    }

    /* We are a memory format */

    mem_data const *mem = get_mem_data((ov_format *)f);

    if (0 == mem) {
        goto error;
    }

    mem_area.start = mem->start;
    mem_area.length = (size_t)(mem->access_pointer - mem_area.start);

error:

    return mem_area;
}

/*----------------------------------------------------------------------------*/

bool ov_format_attach_end_ptr_tracker(ov_format *fmt, uint8_t **tracker) {

    if (ov_ptr_valid(tracker, "Won't attach end ptr tracker: No tracker") &&
        ov_ptr_valid(fmt, "Cannot attach end tracker - no format") &&
        ov_cond_valid(OV_WRITE == fmt->mode,
                      "get_memory only supported by writeable formats")) {

        if (0 == is_mem(fmt)) {

            internal *intformat = ov_format_i_internal(fmt);

            if (0 == intformat) {
                ov_log_error("Cannot attach end tracker: not a format");
                return false;
            }

            ov_format *lower_fmt = intformat->lower_layer;

            OV_ASSERT(0 != lower_fmt);

            // a bare format which is no memory: recursed without end before
            if (lower_fmt == fmt) {

                ov_log_error("Cannot attach end tracker: not a memory format");
                return false;
            }

            return ov_format_attach_end_ptr_tracker(lower_fmt, tracker);

        } else {

            /* We are a memory format */

            mem_data *mem = get_mem_data((ov_format *)fmt);

            if (ov_ptr_valid(mem,
                             "Cannot attach end tracker: Internal error")) {

                mem->end_tracker = tracker;
                *tracker = mem->access_pointer;
                return true;

            } else {

                return false;
            }
        }
    } else {

        return false;
    }
}



/*****************************************************************************
                                Buffered Format
 ****************************************************************************/

static ov_buffer impl_buffered_read_next_payload_chunk(ov_format *f,
                                                       size_t requested_bytes,
                                                       void *data) {

    UNUSED(data);

    mem_data *mem = get_mem_data(f);

    if (0 == mem) {

        goto error;
    }

    uint8_t *base_ptr = mem->start;
    size_t bytes_available = mem->size;

    if (0 == mem->start) {

        OV_ASSERT(0 && "Only mem supported currently!");
        goto error;
    }

    size_t bytes_to_read = bytes_available;

    if ((0 != requested_bytes) && (requested_bytes < bytes_to_read)) {

        bytes_to_read = requested_bytes;
    }

    ov_buffer result = {
        .start = base_ptr,
        .length = bytes_to_read,
        .capacity = 0,
    };

    return result;

error:

    return (ov_buffer){0};
}

/*----------------------------------------------------------------------------*/

ov_format *ov_format_buffered(uint8_t *data, size_t length) {

    ov_format *fmt = ov_format_from_memory(data, length, OV_READ);

    if (0 == fmt) {

        ov_log_error("Could not create buffered format");
        goto error;
    }

    internal *intformat = is_mem(fmt);

    OV_ASSERT(0 != intformat);

    intformat->read_next_payload_chunk = impl_buffered_read_next_payload_chunk;

    return fmt;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

bool ov_format_buffered_update(ov_format *f, uint8_t *new_data, size_t length) {

    if (0 == length) {
        ov_log_error("refuse to update buffered format with zero length "
                     "data");
        goto error;
    }

    if (0 == new_data) {

        ov_log_error("refuse to update buffered format with 0 pointer");
        goto error;
    }

    internal *intformat = is_mem(f);
    if ((0 == intformat) ||
        (impl_buffered_read_next_payload_chunk !=
         intformat->read_next_payload_chunk)) {

        ov_log_error("Format is not a buffered format");
        goto error;
    }

    mem_data *mem = get_mem_data(f);

    if (0 == mem) {

        ov_log_error("Buffered format has no memory attached");
        goto error;
    }

    /* The read position is moved into the new data: mem_has_more_data()
     * must not compare pointers into different objects. */

    mem->start = new_data;
    mem->size = length;
    set_access_ptr(mem, new_data);

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/
