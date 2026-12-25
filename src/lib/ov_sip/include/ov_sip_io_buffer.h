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
        @file           ov_sip_io_buffer.h
        @author         Töpfer, Markus

        @date           2026-06-30


        ------------------------------------------------------------------------
*/
#ifndef ov_sip_io_buffer_h
#define ov_sip_io_buffer_h

#include "ov_sip_pointer.h"
#include <ov_base/ov_memory_pointer.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Opaque per-socket SIP stream framing and buffering context. */
typedef struct ov_sip_io_buffer ov_sip_io_buffer;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_sip_io_buffer instance. */
typedef struct ov_sip_io_buffer_config {

    /** Message delivery and error callbacks. */
    struct {

        void *userdata; /**< Opaque userdata pointer passed to callbacks. */
        /** Invoked for each complete parsed SIP message (callback owns value). */
        void (*success)(void *userdata, int socket, ov_sip_message *value);
        /** Invoked when framing fails or a message exceeds configured limits. */
        void (*failure)(void *userdata, int socket);

        /** For later versions, MUST be 0. */
        void (*reserved[4])(void);

    } callback; /**< Message delivery and error callbacks. */

    /**
     *  Config of the messages parsed, limits the bytes buffered for a
     *  socket: message.buffer.max_size is the max size of a message,
     *  0 == default of ov_sip_message_config (1 MB).
     */
    ov_sip_message_config message;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_io_buffer_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a SIP IO buffer with the given configuration. */
ov_sip_io_buffer *ov_sip_io_buffer_create(ov_sip_io_buffer_config config);
/** Free a SIP IO buffer and all buffered per-socket state. */
ov_sip_io_buffer *ov_sip_io_buffer_free(ov_sip_io_buffer *self);
/** Safely cast an opaque pointer to ov_sip_io_buffer. */
ov_sip_io_buffer *ov_sip_io_buffer_cast(const void *self);

/*----------------------------------------------------------------------------*/

/**
    Push some new IO content to the io buffer for some socket
    (or any other int id).

    @param self     instance pointer
    @param socket   socket id
    @param content  new content received at socket

    Each complete SIP message is delivered over callback.success (the
    callback owns the message), some uncomplete message stays buffered for
    the socket until the next push.

    @returns true if the content within the IO buffer is valid SIP so far
    (complete messages and / or the start of a message)
    @returns false if the content within the IO buffer is not valid SIP,
    or some message is bigger than config.message.buffer.max_size.
    In this case callback.failure is called and the buffer of the socket
    is dropped.

    No more than config.message.buffer.max_size bytes are buffered for a
    socket at any time: content is taken in slices of what is left of it.

    @note if callback.success drops the socket, the rest of the buffer is
    gone, the rest of content is not parsed, callback.failure is NOT called
    and the function returns true.

    @note the buffer of a socket MUST be dropped with ov_sip_io_buffer_drop
    when the socket is closed, some new connection with the same id would
    start with the leftover of the old one otherwise.
*/
bool ov_sip_io_buffer_push(ov_sip_io_buffer *self, int socket,
                            const ov_memory_pointer content);

/*----------------------------------------------------------------------------*/

/**
    Drop all content of the io buffer at socket.

    e.g. to be used on socket close, to drop all uncomplete received content.

    @param self     instance pointer
    @param socket   socket id
*/
bool ov_sip_io_buffer_drop(ov_sip_io_buffer *self, int socket);



#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sip_io_buffer_h */
