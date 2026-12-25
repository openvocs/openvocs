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

        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/

/*----------------------------------------------------------------------------*/

#include <ov_base/ov_utils.h>

#include <ov_base/ov_constants.h>
#include <ov_base/ov_linked_list.h>

#include "../include/ov_rtp_buffering_io.h"
#include "ov_rtp_socket_error.h"
#include <errno.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

struct ov_rtp_buffering_io {

    uint32_t magic_bytes;

    ov_event_loop *loop;

    ov_rtp_frame_buffer *frame_buffer;

    int fd;

    void (*socket_dropped)(ov_rtp_buffering_io *io, int fd, int error,
                           void *userdata);
    void *userdata;
};

/*----------------------------------------------------------------------------*/

#define MAGIC_BYTES 0xbbeeee01

/*----------------------------------------------------------------------------*/

static ov_rtp_buffering_io *as_rtp_io(void *vptr) {

    if (0 == vptr)
        return 0;

    ov_rtp_buffering_io *rtp_io = vptr;

    if (MAGIC_BYTES != rtp_io->magic_bytes)
        return 0;

    return rtp_io;
}

/*----------------------------------------------------------------------------*/

ov_rtp_buffering_io *
ov_rtp_buffering_io_create(ov_rtp_buffering_io_config config) {

    ov_rtp_buffering_io *io = 0;

    if (0 == config.loop) {

        goto error;
    }

    io = calloc(1, sizeof(ov_rtp_buffering_io));
    if (0 == io) {
        goto error;
    }

    io->magic_bytes = MAGIC_BYTES;
    io->fd = -1;

    size_t num_frames_per_stream = config.num_frames_to_buffer_per_stream;
    if (0 == num_frames_per_stream) {

        num_frames_per_stream = 2;
    }

    ov_rtp_frame_buffer_config fb_cfg = {
        .num_frames_to_buffer_per_stream = num_frames_per_stream,

    };

    io->frame_buffer = ov_rtp_frame_buffer_create(fb_cfg);

    if (0 == io->frame_buffer) {

        goto error;
    }

    io->loop = config.loop;
    io->socket_dropped = config.socket_dropped;
    io->userdata = config.userdata;

    return io;

error:

    if (0 != io) {

        free(io);
        io = 0;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_rtp_buffering_io *ov_rtp_buffering_io_free(ov_rtp_buffering_io *io) {

    if (0 == io) {
        return io;
    }

    if (0 <= io->fd) {
        (void)ov_rtp_buffering_io_unregister_socket(io);
    }

    if (0 != io->frame_buffer) {

        io->frame_buffer = io->frame_buffer->free(io->frame_buffer);
    }

    OV_ASSERT(0 == io->frame_buffer);

    io->magic_bytes = 0;
    free(io);

    return 0;
}

/*----------------------------------------------------------------------------*/

/* The socket failed for good. The loops do not unregister a socket whose
 * callback returns false, so it is unset here: an io that only forgot its
 * fd would not unset it when freed, and the next event on the socket would
 * call the callback with the freed io. The owner is told last: it may free
 * the io, or register another socket. */
static void drop_socket(ov_rtp_buffering_io *io, int fd, int error) {

    if (io->fd != fd)
        return;

    if (0 != io->loop) {
        (void)io->loop->callback.unset(io->loop, fd, 0);
    }

    io->fd = -1;

    if (0 != io->socket_dropped)
        io->socket_dropped(io, fd, error, io->userdata);
}

/*----------------------------------------------------------------------------*/

static bool cb_io_udp_media(int fd, uint8_t events, void *userdata) {

    ov_rtp_buffering_io *io = as_rtp_io(userdata);

    if (0 == io) {

        goto error;
    }

    if ((events & (OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE)) &&
        !(events & OV_EVENT_IO_IN)) {

        /* Same policy as ov_rtp_app (ov_rtp_socket_error.h): the peer has
         * gone, or the error is none which passes: the socket is dropped.
         * A transient error (ECONNREFUSED while the peer is not up yet) is
         * taken from the socket, which stays registered: dropping it ended
         * the reception for good, and nobody told the owner. */
        int error = 0;

        if ((events & OV_EVENT_IO_CLOSE) ||
            !ov_rtp_socket_error_take_pending(fd, &error)) {
            drop_socket(io, fd, error);
            return false;
        }

        return true;
    }

    /* One octet more than a datagram may have: a larger one is truncated
     * by read, and its rest is no frame of its own */
    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS + 1];

    ssize_t in = read(fd, buffer, sizeof(buffer));

    // a failed read took the error from the socket: read again later if it
    // was a transient one
    if (in < 0) {
        int error = errno;
        if (ov_rtp_socket_error_is_transient(error)) {
            return true;
        }
        drop_socket(io, fd, error);
        return false;
    }

    // truncated: dropped, the socket stays in use
    if (in > OV_UDP_PAYLOAD_OCTETS) {
        return true;
    }

    /* RFC 5761: drop multiplexed RTCP packets (second byte 192..223) */
    if ((in >= 2) && (buffer[1] >= 192) && (buffer[1] <= 223)) {
        return true;
    }

    ov_rtp_frame *decoded = ov_rtp_frame_decode(buffer, (size_t)in);

    if (0 == decoded) {
        /* Malformed UDP datagram: drop without unregistering the socket. */
        return true;
    }

    decoded = ov_rtp_frame_buffer_add(io->frame_buffer, decoded);

    if (0 != decoded) {

        /* A frame nobody waits for or which was there before: decided
         * by who sends, nothing for the log of errors */
        decoded = decoded->free(decoded);
    }

    OV_ASSERT(0 == decoded);

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/
bool ov_rtp_buffering_io_register_socket(ov_rtp_buffering_io *io, int fd) {

    if (0 > fd) {

        goto error;
    }

    if ((0 == io) || (0 == io->loop)) {

        goto error;
    }

    if (0 <= io->fd) {

        goto error;
    }

    OV_ASSERT(0 != io);
    OV_ASSERT(0 != io->loop);

    if (!io->loop->callback.set(
            io->loop, fd, OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
            io, cb_io_udp_media)) {

        goto error;
    }

    io->fd = fd;

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_rtp_buffering_io_unregister_socket(ov_rtp_buffering_io *io) {

    if (0 == io) {

        goto error;
    }

    if (0 > io->fd) {

        return true;
    }

    if (0 == io->loop) {

        goto error;
    }

    OV_ASSERT(0 != io);
    OV_ASSERT(0 != io->loop);

    if (!io->loop->callback.unset(io->loop, io->fd, 0)) {

        goto error;
    }

    io->fd = -1;

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_rtp_buffering_io_has_socket(ov_rtp_buffering_io const *io) {

    /* io comes from the caller, not through as_rtp_io: checked here */
    if ((0 == io) || (MAGIC_BYTES != io->magic_bytes)) {
        return false;
    }

    return (0 <= io->fd);
}

/*----------------------------------------------------------------------------*/

ov_list *ov_rtp_buffering_io_next_frame_list(ov_rtp_buffering_io *io) {

    if (0 == io) {

        goto error;
    }

    ov_list *list = ov_rtp_frame_buffer_get_current_frames(io->frame_buffer);

    if (0 == list) {

        list = ov_linked_list_create((ov_list_config){0});
    }

    return list;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/
