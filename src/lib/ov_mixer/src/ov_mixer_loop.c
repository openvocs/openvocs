/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mixer_loop.c
        @author         Markus

        @date           2022-11-10


        ------------------------------------------------------------------------
*/
#include "../include/ov_mixer_loop.h"
#include <errno.h>
#include <inttypes.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_net/ov_mc_socket.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#define OV_MIXER_LOOP_MAGIC_BYTES 0x3101

struct ov_mixer_loop {

    uint16_t magic_byte;

    ov_mixer_loop_config config;

    int rtp_fhd;

    struct {

        uint32_t timer;     // the group is joined again, see reopen_later
        uint64_t last_usec; // the last time it was, 0: never

    } reopen;

    struct {

        uint64_t count;     // errors of recvmsg (not EAGAIN / EINTR)
        uint64_t logged;    // of them logged
        uint64_t last_usec; // the last one logged, 0: none
        uint64_t since;     // not logged since the last one logged

    } recv_error;
};

/* A group which cannot be joined again is tried again after this time. So is
 * one whose socket fails within this time after it was. */
#define REOPEN_INTERVAL_USECS (5ULL * 1000 * 1000)

// to be shortened by the test
static uint64_t g_reopen_interval_usecs = REOPEN_INTERVAL_USECS;

/* An error of recvmsg is logged at most once per this time, with the number
 * of those not logged since */
#define RECV_ERROR_LOG_INTERVAL_USECS (10ULL * 1000 * 1000)

/*----------------------------------------------------------------------------*/

static void recv_error(ov_mixer_loop *self, int error) {

    self->recv_error.count++;

    char errbuf[128] = {0};
    const uint64_t now = ov_time_get_current_time_usecs();

    if ((0 != self->recv_error.last_usec) &&
        (now >= self->recv_error.last_usec) &&
        (now - self->recv_error.last_usec < RECV_ERROR_LOG_INTERVAL_USECS)) {
        self->recv_error.since++;
        return;
    }

    ov_log_error("loop %s|%s:%i - receive failed: %s (%i), %" PRIu64
                 " more not logged",
                 self->config.data.name, self->config.data.socket.host,
                 self->config.data.socket.port,
                 ov_arch_strerror(error, errbuf, sizeof(errbuf)), error,
                 self->recv_error.since);

    self->recv_error.logged++;
    self->recv_error.last_usec = now;
    self->recv_error.since = 0;
}

/*----------------------------------------------------------------------------*/

static void reopen(ov_mixer_loop *self);

static bool io_multicast(int sfd, uint8_t events, void *userdata) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};

    ov_mixer_loop *loop = ov_mixer_loop_cast(userdata);
    if (!loop)
        goto error;

    /* The socket stayed open and set, the loop got nothing anymore */

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {

        ov_log_error("Socket close at %i loop %s|%s:%i - joining again", sfd,
                     loop->config.data.name, loop->config.data.socket.host,
                     loop->config.data.socket.port);

        reopen(loop);
        goto done;
    }

    ov_socket_data in = {0};

    /* recvmsg: a datagram larger than the buffer is cut, which recvfrom
     * does not tell. A cut one is dropped, it is no RTP frame of a loop. */

    struct iovec iov = {.iov_base = buffer, .iov_len = OV_UDP_PAYLOAD_OCTETS};
    struct msghdr msg = {0};

    ssize_t bytes = 0;
    do {
        memset(&msg, 0, sizeof(msg));
        msg.msg_name = &in.sa;
        msg.msg_namelen = (socklen_t)sizeof(in.sa);
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        bytes = recvmsg(sfd, &msg, 0);
    } while ((bytes < 0) && (EINTR == errno));

    if (bytes < 0) {

        // EAGAIN / EWOULDBLOCK: nothing there (any more), no error
        const int error = errno;
        if ((EAGAIN != error) && (EWOULDBLOCK != error))
            recv_error(loop, error);

        goto done;
    }

    if (msg.msg_flags & MSG_TRUNC) {
        ov_log_debug("loop %s - dropped datagram larger than %i bytes",
                     loop->config.data.name, OV_UDP_PAYLOAD_OCTETS);
        goto done;
    }

    in = ov_socket_data_from_sockaddr_storage(&in.sa);

    if (loop->config.callback.io)
        loop->config.callback.io(loop->config.callback.userdata,
                                 &loop->config.data, buffer, bytes, &in);

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static int open_mc_udp_socket(char const *interface, int port) {

    ov_socket_configuration s_config =
        (ov_socket_configuration){.type = UDP, .port = port};

    if (!interface)
        return -1;

    snprintf(s_config.host, sizeof(s_config.host), "%s", interface);

    int s = ov_mc_socket(s_config);

    if (0 > s) {

        ov_log_error("Failed to open Multicast socket %s:%i", s_config.host,
                     s_config.port);
    }

    return s;
}

/*----------------------------------------------------------------------------*/

static bool open_socket(ov_mixer_loop *self) {

    self->rtp_fhd = open_mc_udp_socket(self->config.data.socket.host,
                                       self->config.data.socket.port);

    if (0 > self->rtp_fhd) {
        self->rtp_fhd = -1;
        return false;
    }

    if (ov_socket_ensure_nonblocking(self->rtp_fhd) &&
        ov_event_loop_set(self->config.loop, self->rtp_fhd,
                          OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                          self, io_multicast))
        return true;

    ov_mc_socket_drop_membership(self->rtp_fhd);
    close(self->rtp_fhd);
    self->rtp_fhd = -1;
    return false;
}

/*----------------------------------------------------------------------------*/

static void close_mc_sfh(ov_event_loop *loop, int sfh);

static bool cb_reopen(uint32_t timer, void *userdata);

/* The user still has the loop, and hears nothing until this is done */
static void reopen_later(ov_mixer_loop *self) {

    if (OV_TIMER_INVALID != self->reopen.timer)
        return;

    self->reopen.timer = ov_event_loop_timer_set(
        self->config.loop, g_reopen_interval_usecs, self, cb_reopen);

    if (OV_TIMER_INVALID == self->reopen.timer)
        ov_log_error("No timer to join loop %s again: nothing is received "
                     "until it is tried again with the next check",
                     self->config.data.name);
}

/*----------------------------------------------------------------------------*/

static bool cb_reopen(uint32_t timer, void *userdata) {

    UNUSED(timer);

    ov_mixer_loop *self = ov_mixer_loop_cast(userdata);
    if (!self)
        return false;

    self->reopen.timer = OV_TIMER_INVALID;

    if (-1 != self->rtp_fhd)
        return true;

    self->reopen.last_usec = ov_time_get_current_time_usecs();

    if (open_socket(self)) {

        ov_log_info("Joined loop %s at %s:%i again", self->config.data.name,
                    self->config.data.socket.host,
                    self->config.data.socket.port);
        return true;
    }

    ov_log_error("Failed to join loop %s at %s:%i again",
                 self->config.data.name, self->config.data.socket.host,
                 self->config.data.socket.port);

    reopen_later(self);
    return true;
}

/*----------------------------------------------------------------------------*/

/* At once, but not as fast as the event loop turns if the socket can be opened
 * and fails right away */
static void reopen(ov_mixer_loop *self) {

    close_mc_sfh(self->config.loop, self->rtp_fhd);
    self->rtp_fhd = -1;

    const uint64_t now = ov_time_get_current_time_usecs();

    if ((0 != self->reopen.last_usec) &&
        ((now < self->reopen.last_usec) ||
         (now - self->reopen.last_usec < g_reopen_interval_usecs))) {

        reopen_later(self);
        return;
    }

    if (OV_TIMER_INVALID == self->reopen.timer)
        cb_reopen(OV_TIMER_INVALID, self);
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_loop_check(ov_mixer_loop *self) {

    if (!ov_mixer_loop_cast(self))
        return false;

    if (-1 == self->rtp_fhd) {

        if (OV_TIMER_INVALID == self->reopen.timer)
            cb_reopen(OV_TIMER_INVALID, self);

    } else if (ov_mc_socket_membership_lost(self->rtp_fhd)) {

        ov_log_warning("Loop %s|%s:%i - its interface was created again, "
                       "joining again",
                       self->config.data.name, self->config.data.socket.host,
                       self->config.data.socket.port);

        reopen(self);
    }

    return -1 != self->rtp_fhd;
}

/*----------------------------------------------------------------------------*/

ov_mixer_loop *ov_mixer_loop_create(ov_mixer_loop_config config) {

    ov_mixer_loop *loop = NULL;

    if (!config.loop)
        goto error;
    if (0 == config.data.socket.host[0])
        goto error;
    if (0 == config.data.name[0])
        goto error;

    loop = calloc(1, sizeof(ov_mixer_loop));
    if (!loop)
        goto error;

    loop->magic_byte = OV_MIXER_LOOP_MAGIC_BYTES;
    loop->config = config;
    loop->rtp_fhd = -1;
    loop->reopen.timer = OV_TIMER_INVALID;

    /* A volume of 0 is a muted loop - it was joined with 50 */

    if (loop->config.data.volume > 100)
        loop->config.data.volume = 100;

    if (open_socket(loop))
        return loop;

error:
    ov_mixer_loop_free(loop);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void close_mc_sfh(ov_event_loop *loop, int sfh) {

    if (-1 != sfh) {
        ov_event_loop_unset(loop, sfh, 0);
        ov_mc_socket_drop_membership(sfh);
        close(sfh);
    }
}

/*----------------------------------------------------------------------------*/

ov_mixer_loop *ov_mixer_loop_free(ov_mixer_loop *self) {

    if (!ov_mixer_loop_cast(self))
        return self;

    if (OV_TIMER_INVALID != self->reopen.timer)
        ov_event_loop_timer_unset(self->config.loop, self->reopen.timer, NULL);

    close_mc_sfh(self->config.loop, self->rtp_fhd);

    self->magic_byte = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_mixer_loop *ov_mixer_loop_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != OV_MIXER_LOOP_MAGIC_BYTES)
        return NULL;

    return (ov_mixer_loop *)data;
}

/*----------------------------------------------------------------------------*/

void *ov_mixer_loop_free_void(void *self) {

    ov_mixer_loop *loop = ov_mixer_loop_cast(self);
    return ov_mixer_loop_free(loop);
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_loop_set_volume(ov_mixer_loop *self, uint8_t volume) {

    if (!self || volume > 100)
        goto error;

    self->config.data.volume = volume;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

uint8_t ov_mixer_loop_get_volume(ov_mixer_loop *self) {

    if (!self)
        return 0;
    return self->config.data.volume;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_loop_to_value(ov_mixer_loop *self) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!self)
        goto error;

    out = ov_value_object();
    val = ov_mc_loop_data_to_value(self->config.data);
    if (!ov_value_object_set(out, OV_KEY_DATA, val))
        goto error;

    val = ov_value_number(self->rtp_fhd);
    if (!ov_value_object_set(out, OV_KEY_SOCKET, val))
        goto error;

    return out;
error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}
