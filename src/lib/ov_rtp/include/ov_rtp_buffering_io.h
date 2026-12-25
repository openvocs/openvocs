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

        @file           ov_rtp_buffering_io.h
        @author         Michael J. Beer

        An `ov_rtp_buffering_io` manages *one* socket to receive / send
        RTP.

        The IO is done synchronously, i.e. output is just written to the socket
        immediately.

        Input is automatically parsed to `ov_rtp_frame` s, and sorted
        according to SSRC ID and sequence number.

        However, input is not forwarded further automatically, but must be
        requested using `ov_rtp_buffering_io_next_frame_list` , which will return
        a list of frames, namely for each SSRC ID frames were received for,
        the oldest frame will be in the list.

        It is meant to be used in conjunction with e.g. a timer that
        triggers `ov_rtp_buffering_io_next_frame_list` being called and the
        RTP frames therein being processed.

        ------------------------------------------------------------------------
*/
#ifndef OV_RTP_BUFFERING_IO_H
#define OV_RTP_BUFFERING_IO_H

#include <ov_net/ov_event_loop.h>
#include "ov_rtp_frame_buffer.h"

#include "ov_rtp_frame.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

struct ov_rtp_buffering_io;

/**
 * Opaque buffering RTP I/O instance managing one RTP socket and jitter buffer.
 */
typedef struct ov_rtp_buffering_io ov_rtp_buffering_io;

/*----------------------------------------------------------------------------*/

/**
 * Configuration for creating an ov_rtp_buffering_io instance.
 */
typedef struct {

    ov_event_loop *loop; /**< Event loop used to monitor the RTP socket. */

    size_t num_frames_to_buffer_per_stream; /**< Maximum frames buffered per SSRC stream. */

    /**
     * Optional: called in the thread of the event loop when the socket was
     * unregistered because of an error (see
     * ov_rtp_buffering_io_register_socket). error is the error of the
     * socket (an errno value), 0 if the peer hung up. The io MAY be freed
     * within, a new socket MAY be registered within.
     */
    void (*socket_dropped)(ov_rtp_buffering_io *io, int fd, int error,
                           void *userdata);
    void *userdata; /**< Opaque user pointer passed to socket_dropped. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_rtp_buffering_io_config;

/*----------------------------------------------------------------------------*/

/**
 * Creates a new rtp_io instance.
 * @param config event loop is required
 */
ov_rtp_buffering_io *
ov_rtp_buffering_io_create(ov_rtp_buffering_io_config config);

/**
 * Frees an rtp_io instance.
 * Underlying resources passed in on creation (like the event loop) are
 * *not* released/freed!
 */
ov_rtp_buffering_io *
ov_rtp_buffering_io_free(ov_rtp_buffering_io *rtp_buffering_io);

/**
 * register socket with an ov_rtp_buffering_io instance.
 *
 * The socket stays the caller's (it is never closed here).
 *
 * Errors of the socket (same policy as ov_rtp_app): a transient error -
 * ECONNREFUSED (the answer to a datagram sent from this socket to a port
 * nobody listens at), EAGAIN, EINTR, ENOBUFS, EHOSTUNREACH, ENETUNREACH -
 * is cleared and the socket stays registered. With any other error, or if
 * the peer hung up, the socket is unregistered from the event loop, as by
 * ov_rtp_buffering_io_unregister_socket, and config.socket_dropped is
 * called (if set); without it, ask ov_rtp_buffering_io_has_socket (e.g. in
 * the timer which fetches the frames) and register a new socket.
 */
bool ov_rtp_buffering_io_register_socket(ov_rtp_buffering_io *io, int fd);

/**
 * Unregister the socket.
 * @return true if at the end of the call, no socket is registered - no matter
 * whether it was before
 */
bool ov_rtp_buffering_io_unregister_socket(ov_rtp_buffering_io *io);

/**
 * @return true if a socket is registered: false before a socket was
 * registered, after it was unregistered, and after it failed for good (see
 * ov_rtp_buffering_io_register_socket).
 */
bool ov_rtp_buffering_io_has_socket(ov_rtp_buffering_io const *io);

/**
 * Retrieve and detach the next list of oldest buffered RTP frames (one per SSRC).
 */
ov_list *ov_rtp_buffering_io_next_frame_list(ov_rtp_buffering_io *io);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
