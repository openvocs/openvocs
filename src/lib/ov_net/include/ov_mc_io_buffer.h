/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mc_io_buffer.h
        @author         Töpfer, Markus

        @date           2026-03-10


        ------------------------------------------------------------------------
*/
#ifndef ov_mc_io_buffer_h
#define ov_mc_io_buffer_h

#include <ov_value/ov_value.h>
#include "ov_socket.h"
#include <ov_base/ov_memory_pointer.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Opaque multicast per-sender JSON I/O reassembly buffer. */
typedef struct ov_mc_io_buffer ov_mc_io_buffer;

/*----------------------------------------------------------------------------*/

/** Default maximum bytes buffered per remote sender for an incomplete JSON
 * value (1 MiB). Whoever reaches the group can send, with any address: all of
 * the entries may be in use, with 1 GiB together. */
#define OV_MC_IO_BUFFER_DEFAULT_MAX_BYTES (1024 * 1024)
/** Default maximum simultaneous remote sender entries tracked. */
#define OV_MC_IO_BUFFER_DEFAULT_MAX_ENTRIES 1024

/**
 * Configuration for creating an ov_mc_io_buffer instance.
 */
typedef struct ov_mc_io_buffer_config {

    bool debug;        /**< Enable debug logging for buffered multicast payloads. */
    bool objects_only; /**< Accept only JSON object values when true. */

    /** Bytes buffered for a value which is not complete, per connection.
     * More is a failure, the buffer is dropped. 0 is
     * OV_MC_IO_BUFFER_DEFAULT_MAX_BYTES. */
    size_t max_bytes;

    /** Maximum number of distinct remote senders tracked simultaneously.
     * When full, the least-recently-used sender entry is evicted. 0 selects
     * OV_MC_IO_BUFFER_DEFAULT_MAX_ENTRIES. */
    size_t max_entries;

    /** Callbacks invoked upon JSON parse completion or error. */
    struct {

        void *userdata; /**< Opaque user pointer passed to callbacks. */
        /** Invoked when a complete JSON value has been parsed from remote. */
        void (*success)(void *userdata, ov_socket_data remote, ov_value *value);
        /** Invoked when incoming data from remote fails to parse or exceeds limits. */
        void (*failure)(void *userdata, ov_socket_data remote);

    } callback; /**< Callbacks invoked upon JSON parse completion or error. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_mc_io_buffer_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new ov_mc_io_buffer with the given configuration. */
ov_mc_io_buffer *ov_mc_io_buffer_create(ov_mc_io_buffer_config config);
/** Free an ov_mc_io_buffer instance and all buffered sender data. Returns NULL on success. */
ov_mc_io_buffer *ov_mc_io_buffer_free(ov_mc_io_buffer *self);
/** Cast a generic pointer to ov_mc_io_buffer if its magic byte matches, else NULL. */
ov_mc_io_buffer *ov_mc_io_buffer_cast(const void *self);

/*----------------------------------------------------------------------------*/

/**
    Push some new IO content to the io buffer for some socket
    (or any other int id).

    @param self     instance pointer
    @param remote   remote id
    @param content  new content received at socket

    @returns true if the content within the IO buffer is valid JSON
    @returns false if the content within the IO buffer is not valid JSON
    in case of non valid content, the buffer will be emptied at id socket.

    The success callback may drop its remote and push for other ones. A push for
    its own remote is refused: false, the content is ignored, the buffer stays.
*/
bool ov_mc_io_buffer_push(ov_mc_io_buffer *self, ov_socket_data remote,
                            const ov_memory_pointer content);

/*----------------------------------------------------------------------------*/

/**
    Drop all content of the io buffer at socket.

    e.g. to be used on socket close, to drop all uncomplete received content.

    @param self     instance pointer
    @param remote   remote id
*/
bool ov_mc_io_buffer_drop(ov_mc_io_buffer *self, ov_socket_data remote);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mc_io_buffer_h */
