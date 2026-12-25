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
        @file           ov_interconnect_loop.c
        @author         Töpfer, Markus

        @date           2026-01-15


        ------------------------------------------------------------------------
*/
#include "../include/ov_interconnect_loop.h"
#include "ov_interconnect_internal.h"

#include <ov_base/ov_convert.h>
#include <ov_net/ov_mc_socket.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_time.h>
#include <inttypes.h>
#include <ov_rtp/ov_rtp_frame.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <ov_arch/ov_arch_compile.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

/* Each datagram which is ignored at the socket of a loop was logged:
 * whoever reaches the socket was able to flood the log. The first one is
 * logged, further ones at most once per interval with their number. */
#define IGNORED_LOG_INTERVAL_USEC (10ULL * 1000 * 1000)

typedef struct {

    uint64_t last_usec;
    uint64_t suppressed;
    uint64_t logged;

} ignored_log;

/* One state for each reason. With one state for all of them, the message
 * of the first reason hid the first messages of the other ones: a loop
 * without mixer which was probed kept quiet about the frames of a wrong
 * host afterwards. */
typedef enum {

    IGNORED_UNASSIGNED = 0,
    IGNORED_UNAUTHORIZED,
    IGNORED_NO_RTP,
    IGNORED_SOCKET_ERROR,
    IGNORED_NO_TIMER,
    IGNORED_REASONS

} ignored_reason;

/*----------------------------------------------------------------------------*/

/* Loops one loop can be duplicated to */
#define IMPL_LOOP_BRIDGES_MAX 16

typedef struct {

    char name[OV_MC_LOOP_NAME_MAX];
    struct sockaddr_storage sa;
    socklen_t len;

} bridge;

/*----------------------------------------------------------------------------*/

struct ov_interconnect_loop {

    ov_interconnect_loop_config config;

    uint32_t ssrc;

    ov_socket_data local;
    int socket;

    ov_mixer_data mixer;

    // the session which uses this lane, NULL if none does
    const ov_interconnect_session *session;

    // the next lane, @see ov_interconnect_i_loop_add_lane
    ov_interconnect_loop *lanes;

    // false for the loop itself
    bool additional;

    // @see ov_interconnect_i_loop_get_ignored
    uint64_t ignored_ssrcs;

    struct {
        char host[OV_HOST_NAME_MAX];
        uint16_t port;
        struct sockaddr_storage sa;
        socklen_t len;
        bool valid;
    } mcast_cache;

    // of a loop without instance (config.base), else it is not used
    ov_mc_sender sender;
    ov_mc_sender_log not_sent;

    uint16_t sequence_number;

    /* The loops this one is duplicated to. There was one: a second bridge
     * replaced the first one, of which one direction was left. */
    struct {

        size_t count;
        bridge to[IMPL_LOOP_BRIDGES_MAX];

    } bridges;

    ignored_log ignored[IGNORED_REASONS];

    /* Set after a hang up, @see socket_register_again */
    uint32_t register_timer;

    /* The socket is to be set again, but there was no timer for it: it is
     * set with the next frame sent to the loop. */
    bool register_pending;
};

/* After a hang up the event loop has dropped the socket: it is set with
 * the event loop again after this time */
#define REGISTER_AGAIN_USEC (1000ULL * 1000)

/*----------------------------------------------------------------------------*/

static bool ignored_log_due(ignored_log *log, uint64_t now_usec,
                            uint64_t *suppressed) {

    /* true: log the datagram ignored at now_usec, *suppressed is the
     * number of datagrams ignored without a message since the last one. */

    if (!log || !suppressed)
        return false;

    if ((0 != log->logged) && ((now_usec < log->last_usec) ||
                               (now_usec - log->last_usec <
                                IGNORED_LOG_INTERVAL_USEC))) {

        log->suppressed++;
        return false;
    }

    *suppressed = log->suppressed;

    log->suppressed = 0;
    log->last_usec = now_usec;
    log->logged++;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool ignored_due(ov_interconnect_loop *self, ignored_reason reason,
                        uint64_t *suppressed) {

    if (!self || (reason >= IGNORED_REASONS))
        return false;

    return ignored_log_due(&self->ignored[reason],
                           ov_time_get_current_time_usecs(), suppressed);
}

/*----------------------------------------------------------------------------*/

/* Send a frame of the loop to sa, which is the address of the loop to */
static bool send_to(ov_interconnect_loop *self, const char *to,
                    const struct sockaddr_storage *sa, socklen_t len,
                    const uint8_t *buffer, size_t size) {

    ov_interconnect *base = ov_interconnect_cast(self->config.base);

    if (ov_mc_sender_send(base ? &base->sender : &self->sender, self->socket,
                          &self->local, sa, len, buffer, size))
        return true;

    const int error = errno;
    uint64_t failed = 0;

    if (ov_mc_sender_log_due(base ? &base->not_sent : &self->not_sent,
                             &failed)) {

        char errbuf[128] = {0};
        ov_log_error("Audio of the remote was not sent to loop %s: %s (%" PRIu64
                     " frames of all loops since the last message)",
                     to, ov_arch_strerror(error, errbuf, sizeof(errbuf)),
                     failed);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool is_source_of_mixer(const ov_interconnect_loop *self,
                               const ov_socket_data *source) {

    return (0 == strcmp(source->host, self->mixer.remote.host)) ||
           (0 == strcmp(source->host, self->local.host));
}

/*----------------------------------------------------------------------------*/

static bool io_from_mixer(int socket, uint8_t events, void *userdata);
static bool socket_register_again(uint32_t timer, void *userdata);

/* The socket is set again by a timer. An event loop without a free timer
 * left the socket dropped for good, and nobody was told: it is set with
 * the next frame sent to the loop then (ov_interconnect_loop_send), or by
 * the spare timer of the instance, and
 * the log tells the audio of the mixer is gone until then. */
static void register_again_later(ov_interconnect_loop *self) {

    if (OV_TIMER_INVALID != self->register_timer)
        return;

    ov_interconnect *base = ov_interconnect_cast(self->config.base);

    if (base) {
        ov_interconnect_i_spare_timer(base);
        self->register_timer = ov_interconnect_i_timer_set(
            base, REGISTER_AGAIN_USEC, self, socket_register_again);
    } else {
        self->register_timer =
            ov_event_loop_timer_set(self->config.loop, REGISTER_AGAIN_USEC,
                                    self, socket_register_again);
    }

    self->register_pending = (OV_TIMER_INVALID == self->register_timer);

    uint64_t unlogged = 0;

    if (self->register_pending && ignored_due(self, IGNORED_NO_TIMER, &unlogged))
        ov_log_error("No timer to set the socket %i of loop %s again, no "
                     "audio of its mixer until it is tried again "
                     "(%" PRIu64 " more without message)",
                     self->socket, self->config.name, unlogged);
}

/*----------------------------------------------------------------------------*/

/* A socket which hung up was dropped by the event loop (kqueue and poll do
 * so, not to be called again and again for it), and nothing set it again:
 * the loop got no audio of its mixer any more. The socket itself is kept -
 * its port is what the mixer was told to send to. */
static bool socket_register_again(uint32_t timer, void *userdata) {

    UNUSED(timer);

    ov_interconnect_loop *self = (ov_interconnect_loop *)userdata;
    if (!self)
        return false;

    self->register_timer = OV_TIMER_INVALID;
    self->register_pending = false;

    if (0 > self->socket)
        return true;

    if (!ov_event_loop_set(self->config.loop, self->socket,
                           OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                           self, io_from_mixer)) {

        register_again_later(self);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_loop_register_pending(ov_interconnect_loop *self) {

    if (self && self->register_pending)
        socket_register_again(OV_TIMER_INVALID, self);
}

/*----------------------------------------------------------------------------*/

static bool io_from_mixer(int socket, uint8_t events, void *userdata) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    ov_socket_data remote = {};
    socklen_t src_addr_len = sizeof(remote.sa);

    ov_rtp_frame *frame = NULL;
    ov_rtp_frame *out = NULL;

    ov_interconnect_loop *self = (ov_interconnect_loop *)userdata;
    if (!self || (socket < 0))
        goto error;

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {

        /* This was a debug message which said "closing" - nothing is
         * closed. The socket stays: its port is what the mixer of the loop
         * was told to send to, a new socket had another one. An error
         * which stays is the end of the audio of this loop towards the
         * interconnects, hence it is to be seen in the log - but not once
         * for each run of the event loop. */

        int error = ov_socket_take_error(socket);
        uint64_t unlogged = 0;

        /* A hang up comes without an error: "Undefined error: 0" (or
         * "Success") said nothing about it. The event loop drops the
         * registration of a socket which hung up, it is not called again
         * and again for it - the socket is set again by a timer. */

        if (ignored_due(self, IGNORED_SOCKET_ERROR, &unlogged)) {

            if (0 == error)
                ov_log_error("The socket %i of loop %s hung up, no error "
                             "pending (%" PRIu64 " more without message)",
                             socket, self->config.name, unlogged);
            else {
                char errbuf[128] = {0};
                ov_log_error("Error at the socket %i of loop %s: %s (%" PRIu64
                             " more without message)",
                             socket, self->config.name,
                             ov_arch_strerror(error, errbuf, sizeof(errbuf)),
                             unlogged);
            }
        }

        if (events & OV_EVENT_IO_CLOSE)
            register_again_later(self);

        return true;
    }

    /* recvmsg: a datagram larger than the buffer is truncated, with
     * MSG_TRUNC - it is dropped, not taken cut short */
    struct iovec iov = {.iov_base = buffer, .iov_len = sizeof(buffer)};
    struct msghdr msg = {0};
    ssize_t bytes = 0;

    do {
        memset(&msg, 0, sizeof(msg));
        msg.msg_name = &remote.sa;
        msg.msg_namelen = src_addr_len;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        bytes = recvmsg(socket, &msg, 0);
    } while ((bytes < 0) && (EINTR == errno));

    if (bytes < 0) {

        // nothing to read (any more): no error of the socket
        if ((EAGAIN == errno) || (EWOULDBLOCK == errno))
            return true;

        goto error;
    }

    if (0 == bytes)
        goto error;

    if (msg.msg_flags & MSG_TRUNC) {
        ov_log_debug("%i - dropped datagram larger than %zu bytes of loop %s",
                     socket, sizeof(buffer), self->config.name);
        return true;
    }

    /* Authenticate source address against assigned mixer host: reject all
     * UDP packets when no mixer is assigned or when source IP mismatches.
     *
     * The mixer runs at this host (mixer_is_local). It may be connected with
     * the loopback address, but what it sends to the internal address of
     * this host has that one as source.
     *
     * The port is not compared: mixer.remote is the peer of the signaling
     * connection of the mixer, the media is sent from some other socket
     * of it, whose port is not known here. Any process of the mixer host
     * (or of this host) can reach the socket: socket/internal is to be a
     * loopback address, see docs/configuration.md.
     *
     * The messages are limited by ignored_log_due, the sender decides
     * how many datagrams are ignored. */

    uint64_t suppressed = 0;

    if (0 == self->mixer.remote.host[0]) {

        if (ignored_due(self, IGNORED_UNASSIGNED, &suppressed))
            ov_log_warning("Ignoring UDP packet on unassigned loop %s "
                           "(%" PRIu64 " more ignored without message)",
                           self->config.name, suppressed);
        return true;
    }

    if (!ov_socket_parse_sockaddr_storage(&remote.sa, remote.host,
                                          sizeof(remote.host), &remote.port) ||
        !is_source_of_mixer(self, &remote)) {

        if (ignored_due(self, IGNORED_UNAUTHORIZED, &suppressed))
            ov_log_warning("Ignoring unauthorized UDP packet from %s:%u on "
                           "loop %s (expected mixer host %s, %" PRIu64
                           " more ignored without message)",
                           remote.host, remote.port, self->config.name,
                           self->mixer.remote.host, suppressed);
        return true;
    }

    frame = ov_rtp_frame_decode(buffer, (size_t)bytes);
    if (!frame) {

        if (ignored_due(self, IGNORED_NO_RTP, &suppressed))
            ov_log_warning("Ignoring non-RTP frame on mixer socket %i of "
                           "loop %s (%" PRIu64
                           " more ignored without message)",
                           socket, self->config.name, suppressed);
        return true;
    }

    self->sequence_number++;

    ov_rtp_frame_expansion exp = frame->expanded;
    exp.sequence_number = self->sequence_number;

    out = ov_rtp_frame_encode(&exp);
    if (!out) {
        ov_log_error("Could not encode RTP frame.");
        goto error;
    }

    bool result = ov_interconnect_loop_io(self->config.base, self,
                                          out->bytes.data, out->bytes.length);

    frame = ov_rtp_frame_free(frame);
    out = ov_rtp_frame_free(out);
    return result;
error:
    frame = ov_rtp_frame_free(frame);
    ov_rtp_frame_free(out);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_interconnect_loop *
ov_interconnect_loop_create(ov_interconnect_loop_config config) {

    ov_interconnect_loop *self = NULL;

    if (!config.loop)
        goto error;
    if (0 == config.name[0])
        goto error;
    if (0 == config.multicast.host[0])
        goto error;
    if (0 == config.internal.host[0])
        goto error;
    if (0 == config.multicast.port)
        goto error;

    config.multicast.type = UDP;

    self = calloc(1, sizeof(ov_interconnect_loop));
    if (!self)
        goto error;

    self->config = config;
    self->socket = -1;
    self->register_timer = OV_TIMER_INVALID;

    // strncpy of the caller MAY have left strings unterminated
    self->config.name[OV_HOST_NAME_MAX - 1] = 0;
    self->config.multicast.host[OV_HOST_NAME_MAX - 1] = 0;
    self->config.internal.host[OV_HOST_NAME_MAX - 1] = 0;

    ov_interconnect_i_loop_new_ssrc(self);

    ov_socket_configuration socket = self->config.internal;
    socket.type = UDP;
    socket.port = 0;

    self->socket = ov_socket_create(socket, false, NULL);
    if (-1 == self->socket) {
        ov_log_error("could not open socket at %s", config.internal.host);
        goto error;
    }

    if (!ov_socket_ensure_nonblocking(self->socket))
        goto error;

    if (!ov_socket_get_data(self->socket, &self->local, NULL))
        goto error;

    ov_log_debug("opened LOOP receiver %s | %s:%i for %s:%i", self->config.name,
                 self->local.host, self->local.port,
                 self->config.multicast.host, self->config.multicast.port);

    if (!ov_event_loop_set(self->config.loop, self->socket,
                           OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                           self, io_from_mixer))
        goto error;

    return self;
error:
    ov_interconnect_loop_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

void *ov_interconnect_loop_free(void *data) {

    if (!data)
        return NULL;

    ov_interconnect_loop *self = (ov_interconnect_loop *)data;

    // each one is out of the list before its mixer is dropped
    while (!self->additional && self->lanes) {

        ov_interconnect_loop *lane = self->lanes;
        self->lanes = lane->lanes;
        lane->lanes = NULL;
        ov_interconnect_loop_free(lane);
    }

    if (OV_TIMER_INVALID != self->register_timer) {
        ov_event_loop_timer_unset(self->config.loop, self->register_timer,
                                  NULL);
        self->register_timer = OV_TIMER_INVALID;
    }

    if (-1 != self->socket) {

        ov_event_loop_unset(self->config.loop, self->socket, NULL);
        close(self->socket);
        self->socket = -1;
    }

    ov_mc_sender_close(&self->sender);

    // socket 0 is "no mixer", and not a socket to close
    if (self->mixer.socket > 0)
        ov_interconnect_drop_mixer(self->config.base, self->mixer.socket);

    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_loop_new_ssrc(ov_interconnect_loop *self) {

    if (!self)
        return;

    const uint32_t old = self->ssrc;

    /* 0 is "no SSRC" for the sessions, a loop with that SSRC was never
     * connected. */
    do {
        self->ssrc = ov_random_uint32();
    } while ((0 == self->ssrc) || (old == self->ssrc));
}

/*----------------------------------------------------------------------------*/

ov_interconnect_loop *
ov_interconnect_i_loop_next_lane(const ov_interconnect_loop *self) {

    if (!self)
        return NULL;

    return self->lanes;
}

/*----------------------------------------------------------------------------*/

ov_interconnect_loop *
ov_interconnect_i_loop_get_lane(ov_interconnect_loop *self,
                                const ov_interconnect_session *session) {

    if (!self || !session)
        return NULL;

    for (ov_interconnect_loop *lane = self; lane; lane = lane->lanes) {

        if (session == lane->session)
            return lane;
    }

    if (self->session)
        return NULL;

    self->session = session;
    ov_interconnect_i_lanes_changed(self->config.base);
    return self;
}

/*----------------------------------------------------------------------------*/

const ov_interconnect_session *
ov_interconnect_i_loop_get_session(const ov_interconnect_loop *self) {

    return self ? self->session : NULL;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_interconnect_i_loop_get_ignored(const ov_interconnect_loop *self) {

    return self ? self->ignored_ssrcs : 0;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_loop_set_ignored(ov_interconnect_loop *self,
                                        uint64_t fingerprint) {

    if (self)
        self->ignored_ssrcs = fingerprint;
}

/*----------------------------------------------------------------------------*/

ov_interconnect_loop *
ov_interconnect_i_loop_add_lane(ov_interconnect_loop *self,
                                const ov_interconnect_session *session) {

    if (!self || !session || self->additional)
        return NULL;

    size_t count = 1;
    ov_interconnect_loop *last = self;

    for (; last->lanes; last = last->lanes)
        count++;

    if (count >= IMPL_LOOP_LANES_MAX) {
        ov_log_error("loop %s is used by %zu sessions already",
                     self->config.name, count);
        return NULL;
    }

    ov_interconnect_loop *lane = ov_interconnect_loop_create(self->config);
    if (!lane)
        return NULL;

    lane->additional = true;
    lane->session = session;
    lane->bridges = self->bridges;
    last->lanes = lane;

    ov_interconnect_i_lanes_changed(self->config.base);
    return lane;
}

/*----------------------------------------------------------------------------*/

ov_interconnect_loop *
ov_interconnect_i_loop_release_lane(ov_interconnect_loop *self,
                                    const ov_interconnect_session *session) {

    if (!self || !session)
        return NULL;

    if (session == self->session)
        self->session = NULL;

    for (ov_interconnect_loop *prev = self; prev->lanes; prev = prev->lanes) {

        ov_interconnect_loop *lane = prev->lanes;

        if (session != lane->session)
            continue;

        prev->lanes = lane->lanes;
        lane->lanes = NULL;
        return lane;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_loop_take_lanes(ov_interconnect_loop *self,
                                       ov_interconnect_loop *from) {

    if (!self || !from || (self == from))
        return;

    self->session = from->session;
    self->lanes = from->lanes;

    // it was duplicated to no loop any more after each load of the config
    self->bridges = from->bridges;

    /* The remote of the session was told the SSRC, and does not decrypt any
     * other one. The sequence goes on: a packet with a number which was used
     * is a replay for it, and for SRTP the same key stream again. The lanes
     * send with both as well: without a session of its own the remotes of them
     * got another SSRC. */
    if (self->session || self->lanes) {
        self->ssrc = from->ssrc;
        self->sequence_number = from->sequence_number;
    }

    from->session = NULL;
    from->lanes = NULL;

    for (ov_interconnect_loop *lane = self->lanes; lane; lane = lane->lanes) {

        lane->config.multicast = self->config.multicast;
        lane->mcast_cache.valid = false;
        lane->bridges = self->bridges;

        // joined the multicast group of the former loop
        const int mixer = lane->mixer.socket;
        ov_interconnect_loop_unassign_mixer(lane, mixer);

        if (0 < mixer)
            ov_interconnect_drop_mixer(lane->config.base, mixer);
    }
}

/*----------------------------------------------------------------------------*/

ov_socket_configuration
ov_interconnect_i_loop_get_multicast(const ov_interconnect_loop *self) {

    return self ? self->config.multicast : (ov_socket_configuration){0};
}

/*----------------------------------------------------------------------------*/

void ov_interconnect_i_loop_bridge_moved(ov_interconnect_loop *self,
                                         const char *name,
                                         ov_socket_configuration socket) {

    if (!self || !name)
        return;

    for (size_t i = 0; i < self->bridges.count; i++) {

        bridge *to = &self->bridges.to[i];
        if (0 != strcmp(to->name, name))
            continue;

        struct sockaddr_storage sa = {0};
        socklen_t len = 0;

        if (ov_mc_sender_address(self->local.sa.ss_family, &socket, &sa,
                                 &len)) {
            to->sa = sa;
            to->len = len;
        } else {
            ov_log_error("Loop %s is duplicated to the former address of %s",
                         self->config.name, name);
        }
    }

    for (ov_interconnect_loop *lane = self->lanes; lane; lane = lane->lanes)
        lane->bridges = self->bridges;
}

/*----------------------------------------------------------------------------*/

uint32_t ov_interconnect_loop_get_ssrc(const ov_interconnect_loop *self) {

    if (!self)
        return 0;
    return self->ssrc;
}

/*----------------------------------------------------------------------------*/

const char *ov_interconnect_loop_get_name(const ov_interconnect_loop *self) {

    if (!self)
        return NULL;
    return self->config.name;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_loop_has_mixer(const ov_interconnect_loop *self) {

    if (!self)
        return false;

    if (0 != self->mixer.socket)
        return true;

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_loop_assign_mixer(ov_interconnect_loop *self) {

    if (!self)
        return false;

    if (self->mixer.socket > 0)
        return true;

    if (!self->config.base)
        return false;

    /* The user of a mixer is unique: the loop itself is its name, the
     * additional lanes are told apart by their SSRC */

    char user[OV_HOST_NAME_MAX] = {0};

    if (self->additional)
        snprintf(user, sizeof(user), "%08" PRIx32 " %.*s", self->ssrc,
                 (int)sizeof(user) - 10, self->config.name);
    else
        snprintf(user, sizeof(user), "%s", self->config.name);

    ov_mixer_data data = ov_interconnect_assign_mixer(self->config.base, user);

    if (0 == data.socket)
        goto error;

    self->mixer = data;

    ov_socket_configuration config =
        (ov_socket_configuration){.port = self->local.port, .type = UDP};

    snprintf(config.host, sizeof(config.host), "%s", self->local.host);

    ov_mixer_forward forward = (ov_mixer_forward){
        .socket = config, .ssrc = self->ssrc, .payload_type = 100};

    ov_log_debug("assgined mixer to loop %s", self->config.name);

    if (!ov_interconnect_send_aquire_mixer(self->config.base, data, forward)) {
        self->mixer = (ov_mixer_data){0};
        ov_interconnect_drop_mixer(self->config.base, data.socket);
        goto error;
    }

    ov_interconnect_i_ignore_lane(self->config.base, self);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_loop_unassign_mixer(ov_interconnect_loop *self, int socket) {

    if (!self) goto error;

    if (self->mixer.socket == socket) {
        self->mixer.socket = 0;
        memset(self->mixer.user, 0, sizeof(self->mixer.user));
        self->mixer.remote = (ov_socket_data){0};
        self->ignored_ssrcs = 0;
        ov_log_error("Loop %s lost mixer", self->config.name);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

int ov_interconnect_loop_get_mixer(const ov_interconnect_loop *self) {

    if (!self)
        return -1;
    return self->mixer.socket;
}

/*----------------------------------------------------------------------------*/

ov_mixer_forward
ov_interconnect_loop_get_forward(const ov_interconnect_loop *self) {

    if (!self)
        goto error;

    ov_socket_configuration config =
        (ov_socket_configuration){.port = self->local.port, .type = UDP};
    snprintf(config.host, sizeof(config.host), "%s", self->local.host);

    ov_mixer_forward forward = (ov_mixer_forward){
        .socket = config, .ssrc = self->ssrc, .payload_type = 100};

    return forward;
error:
    return (ov_mixer_forward){0};
}

/*----------------------------------------------------------------------------*/

ov_mc_loop_data
ov_interconnect_loop_get_loop_data(const ov_interconnect_loop *self) {

    if (!self)
        return (ov_mc_loop_data){0};

    uint64_t volume = ov_interconnect_get_volume(self->config.base);

    uint8_t volume_scale = ov_convert_from_vol_percent(
        (uint8_t)((volume > UINT8_MAX) ? UINT8_MAX : volume), 3);

    ov_mc_loop_data data = (ov_mc_loop_data){.socket = self->config.multicast,
                                             .volume = volume_scale};

    snprintf(data.name, sizeof(data.name), "%s", self->config.name);

    return data;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_loop_send(ov_interconnect_loop *self,
                               const uint8_t *buffer, size_t size) {

    if (!self || !buffer || !size)
        goto error;

    // no timer was there to set the socket again (register_again_later)
    if (self->register_pending)
        socket_register_again(OV_TIMER_INVALID, self);

    if (!self->mcast_cache.valid ||
        (self->mcast_cache.port != self->config.multicast.port) ||
        (0 != strcmp(self->mcast_cache.host, self->config.multicast.host))) {

        self->mcast_cache.valid = false;

        if (!ov_mc_sender_address(
                self->local.sa.ss_family, &self->config.multicast,
                &self->mcast_cache.sa, &self->mcast_cache.len))
            goto error;

        snprintf(self->mcast_cache.host, sizeof(self->mcast_cache.host), "%s",
                 self->config.multicast.host);
        self->mcast_cache.port = self->config.multicast.port;
        self->mcast_cache.valid = true;
    }

    /* The result is the one of the loop itself. It was the one of the
     * duplicate if there is one, whatever happened to the frame for the
     * loop. */
    const bool result =
        send_to(self, self->config.name, &self->mcast_cache.sa,
                self->mcast_cache.len, buffer, size);

    for (size_t i = 0; i < self->bridges.count; i++) {

        const bridge *to = &self->bridges.to[i];
        send_to(self, to->name, &to->sa, to->len, buffer, size);
    }

    return result;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_interconnect_loop_duplicate(ov_interconnect_loop *self,
                                    ov_mc_loop_data dest, bool on) {

    if (!self)
        return false;

    bridge to = {0};

    snprintf(to.name, sizeof(to.name), "%.*s", (int)sizeof(dest.name),
             dest.name);

    // each lane has the ones of the loop
    size_t pos = 0;
    while ((pos < self->bridges.count) &&
           (0 != strcmp(self->bridges.to[pos].name, to.name)))
        pos++;

    if (on) {

        if (!ov_mc_sender_address(self->local.sa.ss_family, &dest.socket,
                                  &to.sa, &to.len)) {
            ov_log_error("Loop %s cannot be duplicated to %s: no address",
                         self->config.name, to.name);
            return false;
        }

        if (pos >= IMPL_LOOP_BRIDGES_MAX) {
            ov_log_error("Loop %s is duplicated to %i loops already",
                         self->config.name, IMPL_LOOP_BRIDGES_MAX);
            return false;
        }

        self->bridges.to[pos] = to;
        if (pos == self->bridges.count)
            self->bridges.count++;

    } else if (pos < self->bridges.count) {

        self->bridges.count--;
        self->bridges.to[pos] = self->bridges.to[self->bridges.count];
    }

    for (ov_interconnect_loop *lane = self->lanes; lane; lane = lane->lanes)
        lane->bridges = self->bridges;

    return true;
}
