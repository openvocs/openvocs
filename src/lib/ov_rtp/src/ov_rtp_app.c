/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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

#include "../include/ov_rtp_app.h"
#include "ov_rtp_socket_error.h"
#include <errno.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_net/ov_mc_socket.h>
#include <ov_base/ov_string.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

#define MAGIC_BYTES 0x919A9900

/*----------------------------------------------------------------------------*/

#define DEFAULT_RTP_INTERFACE "0.0.0.0"

/*----------------------------------------------------------------------------*/

struct ov_rtp_app {

    uint32_t magic_bytes;

    ov_socket_configuration rtp_socket;
    bool multicast;

    ov_event_loop *loop;

    struct fd_handler_struct {

        int fd;
        ov_event_loop *loop; // to drop a socket which failed for good
        bool (*handler)(ov_rtp_frame *rtp_frame, void *userdata);
        void (*dropped)(int fd, int error, void *userdata);
        void *userdata;

    } rtp;
};

/*----------------------------------------------------------------------------*/

static ov_rtp_app const *as_rtp_app(void const *ptr) {

    ov_rtp_app const *rtpapp = ptr;

    if ((0 != ptr) && (MAGIC_BYTES == rtpapp->magic_bytes)) {
        return rtpapp;
    } else {
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

/* The socket cannot be read any more: it is taken out of the loop, which
 * does not unregister a socket whose callback returns false and reported
 * the error again and again. The socket stays open and the app's until the
 * app is freed. The owner is told last: it may free the app. */
static void drop_from_loop(struct fd_handler_struct *data, int fd,
                           int error) {

    if ((0 != data) && (0 != data->loop) && (-1 < fd) && (data->fd == fd)) {

        (void)data->loop->callback.unset(data->loop, fd, 0);

        if (0 != data->dropped)
            data->dropped(fd, error, data->userdata);
    }
}

/*----------------------------------------------------------------------------*/

static bool cb_rtp_io(int fd, uint8_t events, void *userdata) {

    struct fd_handler_struct *data = userdata;

    if ((events & (OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE)) &&
        !(events & OV_EVENT_IO_IN)) {

        /* An error pending at the socket is reported as long as it is
         * pending (epoll and poll are level triggered) and nothing else
         * takes it: the callback was called again at once, with 100 % CPU,
         * until a datagram arrived. Reading SO_ERROR takes the error from
         * the socket. A transient error (ov_rtp_socket_error.h, the policy
         * shared with ov_rtp_buffering_io) is no end of a UDP socket, which
         * stays in use; with any other error, or if the peer has gone, it
         * is taken out of the loop. */
        int error = 0;

        if ((events & OV_EVENT_IO_CLOSE) ||
            !ov_rtp_socket_error_take_pending(fd, &error)) {

            drop_from_loop(data, fd, error);
            return false;
        }

        return true;
    }

    if (0 == data)
        return false;

    /* One octet more than a datagram may have: a larger one is truncated
     * by read, and its rest is no frame of its own */
    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS + 1];

    ssize_t in = read(fd, buffer, sizeof(buffer));

    if (in < 0) {

        // the failed read took the error from the socket
        int error = errno;
        if (ov_rtp_socket_error_is_transient(error)) {
            return true;
        }

        drop_from_loop(data, fd, error);
        return false;

    } else if (in > OV_UDP_PAYLOAD_OCTETS) {

        // truncated: dropped, the socket stays in use
        return true;

    } else {

        /* RFC 5761: drop multiplexed RTCP packets (second byte 192..223) */
        if ((in >= 2) && (buffer[1] >= 192) && (buffer[1] <= 223)) {
            return true;
        }

        ov_rtp_frame *frame = ov_rtp_frame_decode(buffer, (size_t)in);

        if ((0 != frame) && (0 != data->handler)) {

            data->handler(frame, data->userdata);

        } else {

            frame = ov_rtp_frame_free(frame);
        }

        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool install_handler(ov_event_loop *loop,
                            struct fd_handler_struct *handler_struct,
                            bool (*low_level_handler)(int, uint8_t, void *)) {

    if ((0 != loop) && (0 != handler_struct) && (-1 < handler_struct->fd)) {

        return ov_event_loop_set(loop, handler_struct->fd,
                                 OV_EVENT_IO_IN | OV_EVENT_IO_ERR |
                                     OV_EVENT_IO_CLOSE,
                                 handler_struct, low_level_handler);

    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static int create_socket_for(ov_socket_configuration scfg, bool mc,
                             ov_socket_error *err) {

    if (mc) {
        return ov_mc_socket(scfg);
    }

    return ov_socket_create(scfg, false, err);
}

/*----------------------------------------------------------------------------*/

static int close_socket(int fd, bool mc) {

    if (mc) {
        ov_mc_socket_drop_membership(fd);
    }
    close(fd);
    return -1;
}

/*----------------------------------------------------------------------------*/

/* Opens the RTP socket and writes the address it was bound to (the port,
 * if 0 was asked for) to *media. (There is no RTCP socket: the code which
 * opened one at port + 1 was never reached and was removed.)
 * @return the socket or -1 */
static int create_media_socket(ov_socket_configuration *media,
                               bool multicast) {

    ov_socket_error err = {0};

    int fd = create_socket_for(*media, multicast, &err);

    if (0 > fd) {
        return -1;
    }

    if (!ov_socket_get_config(fd, media, 0, &err)) {
        return close_socket(fd, multicast);
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

static void uninstall_handler(ov_event_loop *loop,
                              struct fd_handler_struct *handler_struct) {

    if ((0 != loop) && (0 != handler_struct)) {

        loop->callback.unset(loop, handler_struct->fd, 0);
    }
}

/*----------------------------------------------------------------------------*/

static bool set_handler_fd(struct fd_handler_struct *handler_struct, int fd) {

    if ((0 != handler_struct) && (fd > -1)) {

        handler_struct->fd = fd;
        return true;

    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static ov_socket_configuration
or_default_rtp_socket(ov_socket_configuration cfg, bool set_default_port) {

    ov_socket_configuration res_cfg = cfg;

    if (0 == res_cfg.host[0]) {
        ov_string_copy(res_cfg.host, DEFAULT_RTP_INTERFACE, OV_HOST_NAME_MAX);
    }

    if ((0 == res_cfg.port) && set_default_port) {
        res_cfg.port = OV_DEFAULT_RTP_PORT;
    }

    return res_cfg;
}

/*----------------------------------------------------------------------------*/

ov_rtp_app *ov_rtp_app_create(ov_event_loop *loop, ov_rtp_app_config cfg) {

    ov_rtp_app *self = calloc(1, sizeof(ov_rtp_app));

    if (0 == self)
        return 0;

    self->magic_bytes = MAGIC_BYTES;

    /* No socket yet. The fd was 0 from calloc: a create which failed
     * (no handler, no loop, socket not available) unset the callback of
     * fd 0 at the loop and closed fd 0, which is stdin. */
    self->rtp.fd = -1;

    self->rtp_socket = or_default_rtp_socket(cfg.rtp_socket, cfg.multicast);

    self->loop = loop;
    self->rtp.loop = loop;
    self->rtp.handler = cfg.rtp_handler;
    self->rtp.dropped = cfg.socket_dropped;
    self->rtp.userdata = cfg.rtp_handler_userdata;
    self->multicast = cfg.multicast;

    int fd = -1;

    if ((0 != cfg.rtp_handler) &&
        (-1 < (fd = create_media_socket(&self->rtp_socket, cfg.multicast))) &&
        set_handler_fd(&self->rtp, fd) &&
        install_handler(loop, &self->rtp, cb_rtp_io)) {

        return self;

    } else {

        // a socket which is open, but not the one of the app yet
        if ((-1 < fd) && (fd != self->rtp.fd))
            close_socket(fd, self->multicast);

        return ov_rtp_app_free(self);
    }
}

/*----------------------------------------------------------------------------*/

ov_rtp_app *ov_rtp_app_free(ov_rtp_app *self) {

    if (0 != as_rtp_app(self)) {

        if (-1 < self->rtp.fd) {

            uninstall_handler(self->loop, &self->rtp);
            close_socket(self->rtp.fd, self->multicast);
            self->rtp.fd = -1;
        }

        self->magic_bytes = 0;
        return ov_free(self);

    } else {
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_rtp_app_get_rtp_socket(ov_rtp_app const *self,
                               ov_socket_configuration *scfg) {

    if ((0 != scfg) && (0 != as_rtp_app(self))) {
        *scfg = self->rtp_socket;
        return true;
    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

int ov_rtp_app_get_rtp_sd(ov_rtp_app const *self) {

    if (0 != as_rtp_app(self)) {

        return self->rtp.fd;

    } else {

        return -1;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_rtp_app_send_to_sockaddr(int sd_to_send_from, ov_rtp_frame const *frame,
                                 struct sockaddr *dest, socklen_t dest_len) {

    if ((0 != frame) && (0 != dest)) {

        /* dest IS the address. The address of the pointer was handed to
         * sendto: nothing was ever sent, and dest_len bytes were read
         * from the 8 bytes of the pointer on the stack. */
        ssize_t bytes =
            sendto(sd_to_send_from, frame->bytes.data, frame->bytes.length, 0,
                   dest, dest_len);

        if ((0 > bytes) || (frame->bytes.length != (size_t)bytes)) {
            return false;

        } else {

            return true;
        }

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_rtp_app_send_socket(int sd_to_send_from, ov_rtp_frame const *frame,
                            ov_socket_configuration target,
                            ov_ip_version ip_version) {

    socklen_t len = sizeof(struct sockaddr_in);
    sa_family_t address_family = AF_INET;

    switch (ip_version) {

    case IPV4:

        break;

    case IPV6:
        address_family = AF_INET6;
        len = sizeof(struct sockaddr_in6);
        break;

    default:
        goto error;
    };

    struct sockaddr_storage dest = {0};

    if ((ov_socket_fill_sockaddr_storage(&dest, address_family, target.host,
                                         target.port))) {

        return (ov_rtp_app_send_to_sockaddr(sd_to_send_from, frame,
                                            (struct sockaddr *)&dest, len));

    } else {

        return false;
    }

error:
    return false;
}

/*----------------------------------------------------------------------------*/
