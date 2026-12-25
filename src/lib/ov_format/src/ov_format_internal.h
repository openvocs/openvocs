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
        @file           ov_format_internal.h

        Private internal declarations shared across ov_format.c,
        ov_format_mem.c, and ov_format_file.c. Not installed publicly.

        ------------------------------------------------------------------------
*/
#ifndef ov_format_internal_h
#define ov_format_internal_h

#include "../include/ov_format.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#define OV_FORMAT_INTERNAL __attribute__((visibility("hidden")))

/* What marks an ov_format as one of ours: see ov_format_i_internal() */
#define OV_FORMAT_INTERNAL_MAGIC_BYTES 0x6f76466dU

typedef struct {

    ov_format public;

    uint32_t magic_bytes;

    ov_buffer (*read_next_payload_chunk)(ov_format *, size_t, void *);
    ssize_t (*write_payload_chunk)(ov_format *, ov_buffer const *, void *);

    ssize_t (*overwrite)(ov_format *f, size_t offset, ov_buffer const *chunk,
                         void *data);

    void *(*free_data)(void *);

    bool (*ready_format)(ov_format *f, void *data);

    /* Called once by the close, before free_data: false if something written
     * may be lost. (ready_format is also called while the format is used.) */
    bool (*close_data)(void *data);

    bool (*has_more_data)(ov_format const *);

    /* The has_more_data of the handler, if it has one: called with the lower
     * layer and the custom data, like the other handler functions */
    bool (*handler_has_more_data)(ov_format const *f, void *data);

    ov_format *(*responsible_for)(ov_format const *f, char const *type_name);
    void *data;

    /*
     * Maps to lower layer format.
     * For bare formats, points back to itself
     */
    ov_format *lower_layer;

    /* The copy of the type name a wrapped format got: public.type points to
     * it, not to the string of the caller, which ov_format_get() may compare
     * after the caller freed it. 0 for bare formats, their type is a
     * constant. */
    char *type_copy;

} internal;

/* The registry of the formats created here and not closed yet (ov_format.c).
 * A format is registered as the last step of its creation and leaves it as
 * the last step of its close, just before its memory is freed: while its
 * close readies and frees its data, it still is a format. Register fails
 * for lack of memory only. */
OV_FORMAT_INTERNAL bool ov_format_i_register(internal const *f);
OV_FORMAT_INTERNAL void ov_format_i_unregister(internal const *f);
OV_FORMAT_INTERNAL bool ov_format_i_is_registered(void const *f);

/* Registers a format which is complete, returns its public part. If that
 * fails, frees its data and itself (not its lower layer): 0. */
OV_FORMAT_INTERNAL ov_format *ov_format_i_publish(internal *f);

/**
 * The format as what it is behind its public part, checked: an ov_format
 * of somebody else (a struct of its own, a format closed already) must not
 * have its octets called as handlers. 0 for a 0 pointer and for what is not
 * a format created here. The pointer itself is looked up, nothing behind
 * it is read before: a mark within the internal struct would be read past
 * the end of a smaller foreign struct, or in freed memory.
 */
static inline internal *ov_format_i_internal(ov_format const *f) {

    if ((0 == f) || (!ov_format_i_is_registered(f))) {
        return 0;
    }

    internal *intformat = (internal *)f;

    if (OV_FORMAT_INTERNAL_MAGIC_BYTES != intformat->magic_bytes) {
        return 0;
    }

    return intformat;
}

typedef struct {
    uint8_t *start;
    uint8_t **start_tracker;
    size_t size;
    uint8_t *access_pointer;
    uint8_t **end_tracker;
} mem_data;

typedef struct {
    mem_data mem;
    int filedescriptor;
} file_data;

OV_FORMAT_INTERNAL extern char const *const MEM_TYPE;
OV_FORMAT_INTERNAL extern char const *const FILE_TYPE;

OV_FORMAT_INTERNAL ov_buffer read_next_payload_chunk_from_mem(
    mem_data *mem, size_t requested_bytes);
OV_FORMAT_INTERNAL ssize_t overwrite_on_fd_nocheck(int fd, size_t offset,
                                                   ov_buffer const *chunk);
OV_FORMAT_INTERNAL ssize_t file_write_payload_chunk(ov_format *f,
                                                    ov_buffer const *chunk,
                                                    void *data);
OV_FORMAT_INTERNAL ssize_t file_overwrite(ov_format *f, size_t offset,
                                          ov_buffer const *chunk, void *data);

#endif /* ov_format_internal_h */
