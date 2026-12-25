/***
        ------------------------------------------------------------------------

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
        @file           ov_merge_core.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "../include/ov_merge_core.h"

#include <ov_arch/ov_arch.h>
#include <ov_base/ov_constants.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>
#include <ov_net/ov_mc_socket.h>

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#define OV_MERGE_CORE_MAGIC_BYTES 0xf347

#define CHECK_USEC (1000ULL * 1000)
#define SPARE_USEC (5 * CHECK_USEC)

/* Sockets which could not be opened, or failed, are tried again */
#define RETRY_USEC (5ULL * 1000 * 1000)

/* A talker who was silent for this time is forgotten: as the mixers do it */
#define SILENT_USEC (5ULL * 1000 * 1000)

/* A talker who sent to a group within this time does not need the copies of
 * the other one: 10 frames of 20 ms */
#define DIRECT_USEC (200ULL * 1000)

#define LOG_USEC (60ULL * 1000 * 1000)

/* A buffer which is full for FULL_USEC, asked again within FULL_PAUSE_USEC each
 * time, is a socket which does not work */
#define FULL_USEC (1000ULL * 1000)
#define FULL_PAUSE_USEC (500ULL * 1000)

/* Datagrams read at once from one socket, the others have their turn then */
#define READ_MAX 16

#define RTP_HEADER 12

/* Sequence numbers of a talker which are remembered, bits of Window.sent */
#define SENT_MAX 64

/* Who sent nothing for PAUSE_USEC may have started again. His numbers start
 * again once within RESTART_USEC at most, see is_first() */
#define PAUSE_USEC (200ULL * 1000)
#define RESTART_USEC (1000ULL * 1000)

/*----------------------------------------------------------------------------*/

typedef struct {

    uint64_t sent;   // forwarded: bit n is the number newest - n, 0: unused
    uint64_t last;   // something of it was forwarded
    uint16_t newest; // sequence number forwarded

} Window;

typedef struct {

    bool used;
    uint32_t ssrc;
    struct sockaddr_in source;
    uint64_t last;      // from source, to any of the groups
    uint64_t direct[2]; // from source, to this group (0: never)

    Window window[2];   // the one in use, and the one before it
    size_t current;     // the one in use
    uint64_t restarted; // the numbers started again (0: never)

} Talker;

typedef struct Merge Merge;

typedef struct {

    Merge *merge;
    size_t index; // within Merge.side

    ov_socket_configuration group;
    int receiver;              // member of the group
    int sender;                // to the group
    struct sockaddr_in source; // of what sender sends
    uint64_t full;             // its buffer is full since then, 0: it is not
    uint64_t full_last;        // and was at last

} Side;

struct Merge {

    ov_merge_core *core;
    Merge *next;

    char *id;
    Side side[2];
    Talker talker[OV_MERGE_CORE_MAX_TALKERS];

    bool active;
    bool kept;      // added since update_begin
    uint64_t retry; // not opened before
    uint64_t member; // when the groups were last seen to be joined

    ov_merge_core_stats stats;
    uint64_t logged; // the last time talkers were refused
};

struct ov_merge_core {

    uint16_t magic_bytes;
    ov_merge_core_config config;

    uint32_t timer;
    uint32_t spare; // see set_timer
    Merge *merges;
};

/*----------------------------------------------------------------------------*/

static uint64_t now_usec(void) {

    // not the wall clock, which may be set
    struct timespec now = {0};
    if (0 != clock_gettime(OV_CLOCK_ID, &now)) return 0;

    return (uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_nsec / 1000;
}

static bool same_address(const struct sockaddr_in *a,
                         const struct sockaddr_in *b) {

    return (a->sin_port == b->sin_port) &&
           (a->sin_addr.s_addr == b->sin_addr.s_addr);
}

static bool same_group(const ov_socket_configuration *a,
                       const ov_socket_configuration *b) {

    return (a->port == b->port) && (0 == strcmp(a->host, b->host));
}

/* host as inet_ntop spells it, so groups can be compared */
static bool take_group(ov_socket_configuration *out,
                       ov_socket_configuration in) {

    struct in_addr address = {0};

    in.host[sizeof(in.host) - 1] = 0;

    if ((0 == in.port) || (1 != inet_pton(AF_INET, in.host, &address)) ||
        !IN_MULTICAST(ntohl(address.s_addr)))
        return false;

    *out = (ov_socket_configuration){.type = UDP, .port = in.port};
    return NULL != inet_ntop(AF_INET, &address, out->host, sizeof(out->host));
}

/*
 *      ------------------------------------------------------------------------
 *
 *      FORWARD
 *
 *      ------------------------------------------------------------------------
 */

static bool is_silent(const Talker *talker, uint64_t now) {

    return !talker->used || (now - talker->last >= SILENT_USEC);
}

/* The talker with this SSRC, from now on the one of source if it is new or was
 * silent. NULL: not to be forwarded */
static Talker *get_talker(Merge *merge, uint32_t ssrc,
                          const struct sockaddr_in *source, uint64_t now) {

    Talker *room = NULL;

    for (size_t i = 0; i < OV_MERGE_CORE_MAX_TALKERS; i++) {

        Talker *talker = &merge->talker[i];

        if (talker->used && (ssrc == talker->ssrc)) {

            if (same_address(&talker->source, source)) return talker;

            if (!is_silent(talker, now)) {
                merge->stats.foreign++;
                return NULL;
            }

            room = talker;
            break;
        }

        if (!room && is_silent(talker, now)) room = talker;
    }

    if (!room) {

        merge->stats.refused++;

        if ((0 == merge->logged) || (now - merge->logged >= LOG_USEC)) {
            merge->logged = now;
            ov_log_warning("merge %s has %i talkers already, others are not "
                           "forwarded",
                           merge->id, OV_MERGE_CORE_MAX_TALKERS);
        }

        return NULL;
    }

    *room = (Talker){.used = true, .ssrc = ssrc, .source = *source};
    return room;
}

/*----------------------------------------------------------------------------*/

static unsigned count_sent(const Window *window) {

    unsigned count = 0;
    for (uint64_t sent = window->sent; 0 != sent; sent &= sent - 1) ++count;
    return count;
}

/*----------------------------------------------------------------------------*/

/* @returns true if the talker sent this sequence number to be forwarded for the
 * first time. pause: since the last datagram of the talker.
 *
 * The source of a datagram is not enough to keep it from going in circles: two
 * instances which forward the same groups (two installations in one network)
 * do not take each other for the talker, unless one of them stood still for
 * longer than SILENT_USEC (a virtual machine which was paused): what had
 * waited for it was sent when the other one had forgotten the talker. The
 * datagrams went back and forth then without end, as fast as the network was.
 *
 * SENT_MAX numbers are remembered, and more may have waited: they arrive again
 * as numbers which are far off, as those of a talker who started again do. A
 * talker does this now and then, a circle all the time: once within
 * RESTART_USEC they are taken, then not. What is not forwarded is gone, so a
 * circle of any length ends with its second round.
 *
 * The window before is kept, and what continues it is forwarded: without, one
 * datagram a second with the address and SSRC of a talker and a number far off
 * took the restart, and nobody heard the talker. A window only goes on, so a
 * circle does not get another round out of it. (Who knows the numbers of a
 * talker and sends the next ones first is taken for the talker still.) */
static bool is_first(Talker *talker, uint16_t sequence, uint64_t pause,
                     uint64_t now) {

    const bool again = (0 == talker->restarted) ||
                       (now - talker->restarted >= RESTART_USEC);

    const bool known = (0 != talker->window[talker->current].sent);

    for (size_t i = 0; i < 2; i++) {

        const size_t index = (talker->current + i) % 2;
        Window *window = &talker->window[index];

        if (0 == window->sent) continue;

        const uint32_t ahead =
            ((uint32_t)sequence - window->newest) & 0xffffu;
        const uint32_t behind =
            ((uint32_t)window->newest - sequence) & 0xffffu;

        if ((0 != ahead) && (ahead < SENT_MAX)) {

            window->sent = (window->sent << ahead) | 1;
            window->newest = sequence;

        } else if (behind < SENT_MAX) {

            // what he sent before he started again does not matter for long
            if ((0 != i) && (now - window->last >= RESTART_USEC)) continue;

            if (again && (pause >= PAUSE_USEC)) {
                memset(talker->window, 0, sizeof(talker->window));
                break;
            }

            const uint64_t bit = (uint64_t)1 << behind;
            if (window->sent & bit) return false;

            window->sent |= bit; // late, but new

        } else {
            continue;
        }

        window->last = now;
        talker->current = index;
        return true;
    }

    if (known) {

        if (!again) return false;

        talker->restarted = now;

        // the one before goes, but if both are in use the one with less in it
        const Window *current = &talker->window[talker->current];
        const Window *other = &talker->window[1 - talker->current];

        if ((now - other->last >= PAUSE_USEC) ||
            (count_sent(other) <= count_sent(current)))
            talker->current = 1 - talker->current;
    }

    talker->window[talker->current] =
        (Window){.sent = 1, .last = now, .newest = sequence};
    return true;
}

/*----------------------------------------------------------------------------*/

/* @returns true if the datagram, received from the group of side, is to be sent
 * to the other one */
static bool is_to_forward(Side *side, const uint8_t *data, size_t size,
                          const struct sockaddr_in *source, uint64_t now) {

    Merge *merge = side->merge;

    // first of all: whatever it is, it must never go back
    if (same_address(source, &merge->side[0].source) ||
        same_address(source, &merge->side[1].source)) {
        merge->stats.own++;
        return false;
    }

    // RTP version 2, no RTCP (RFC 5761)
    if ((RTP_HEADER > size) || (2 != (data[0] >> 6)) ||
        ((192 <= data[1]) && (223 >= data[1]))) {
        merge->stats.invalid++;
        return false;
    }

    const uint32_t ssrc = ((uint32_t)data[8] << 24) |
                          ((uint32_t)data[9] << 16) |
                          ((uint32_t)data[10] << 8) | (uint32_t)data[11];

    Talker *talker = get_talker(merge, ssrc, source, now);
    if (!talker) return false;

    const uint64_t pause = now - talker->last;

    talker->last = now;
    talker->direct[side->index] = now;

    const uint64_t other = talker->direct[1 - side->index];

    if ((0 != other) && (now - other < DIRECT_USEC)) {
        merge->stats.both++;
        return false;
    }

    if (!is_first(talker, (uint16_t)(((unsigned)data[2] << 8) | data[3]),
                  pause, now)) {
        merge->stats.repeated++;
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void merge_lost(Merge *merge, const char *what, int error);

/* The sender of side had no room again. @returns true if this does not end */
static bool stays_full(Side *side, uint64_t now) {

    if ((0 == side->full) || (now - side->full_last >= FULL_PAUSE_USEC))
        side->full = now;

    side->full_last = now;
    return now - side->full >= FULL_USEC;
}

static void forward(Side *side, const uint8_t *data, size_t size) {

    Merge *merge = side->merge;
    Side *to = &merge->side[1 - side->index];
    ssize_t sent = 0;

    do {
        sent = send(to->sender, data, size, 0);
    } while ((0 > sent) && (EINTR == errno));

    if (0 <= sent) {
        merge->stats.forwarded++;
        to->full = 0;
        return;
    }

    // an ICMP message, or no room right now: this datagram is lost, as any may
    if ((ECONNREFUSED == errno) || (EMSGSIZE == errno)) return;

    if (((EAGAIN == errno) || (EWOULDBLOCK == errno) || (ENOBUFS == errno)) &&
        !stays_full(to, now_usec()))
        return;

    // e.g. the address of the interface is another one now
    merge_lost(merge, "send", errno);
}

/*----------------------------------------------------------------------------*/

static void set_timer(ov_merge_core *self);

static bool cb_io(int socket, uint8_t events, void *userdata) {

    Side *side = userdata;
    Merge *merge = side->merge;

    // (closed by a former event of this round)
    if (socket != side->receiver) return false;

    if (events & (OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE)) {
        merge_lost(merge, "socket", ov_socket_take_error(socket));
        return true;
    }

    // the timer could not be set: once more
    set_timer(merge->core);

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS];

    for (size_t i = 0; (i < READ_MAX) && (socket == side->receiver); i++) {

        struct sockaddr_in source = {0};
        struct iovec iov = {.iov_base = buffer, .iov_len = sizeof(buffer)};
        struct msghdr msg = {.msg_name = &source,
                             .msg_namelen = sizeof(source),
                             .msg_iov = &iov,
                             .msg_iovlen = 1};

        ssize_t bytes = recvmsg(socket, &msg, 0);

        if (0 > bytes) {

            if (EINTR == errno) continue;

            if ((EAGAIN != errno) && (EWOULDBLOCK != errno))
                merge_lost(merge, "receive", errno);
            break;
        }

        // a datagram which was cut is no RTP of a loop
        if ((msg.msg_flags & MSG_TRUNC) || (AF_INET != source.sin_family)) {
            merge->stats.invalid++;
            continue;
        }

        if (is_to_forward(side, buffer, (size_t)bytes, &source, now_usec()))
            forward(side, buffer, (size_t)bytes);
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKETS OF A MERGE
 *
 *      ------------------------------------------------------------------------
 */

static void set_active(Merge *merge, bool active) {

    if (active == merge->active) return;

    merge->active = active;

    if (merge->core->config.callbacks.state)
        merge->core->config.callbacks.state(
            merge->core->config.callbacks.userdata, merge->id, active);
}

/*----------------------------------------------------------------------------*/

static void close_sockets(Merge *merge) {

    for (size_t i = 0; i < 2; i++) {

        Side *side = &merge->side[i];

        if (-1 != side->receiver) {
            ov_event_loop_unset(merge->core->config.loop, side->receiver, NULL);
            ov_mc_socket_drop_membership(side->receiver);
            close(side->receiver);
        }

        if (-1 != side->sender) close(side->sender);

        side->receiver = -1;
        side->sender = -1;
        side->source = (struct sockaddr_in){0};
        side->full = side->full_last = 0;
    }
}

/*----------------------------------------------------------------------------*/

static void merge_lost(Merge *merge, const char *what, int error) {

    ov_log_error("merge %s of %s:%i and %s:%i lost (%s, errno %i), opened "
                 "again later",
                 merge->id, merge->side[0].group.host,
                 merge->side[0].group.port, merge->side[1].group.host,
                 merge->side[1].group.port, what, error);

    close_sockets(merge);
    merge->retry = now_usec() + RETRY_USEC;
    set_active(merge, false);
}

/*----------------------------------------------------------------------------*/

/* Some merge which runs has a group of this one */
static const Merge *get_conflict(const Merge *merge) {

    for (const Merge *other = merge->core->merges; other; other = other->next) {

        if ((other == merge) || !other->active) continue;

        for (size_t i = 0; i < 4; i++)
            if (same_group(&merge->side[i / 2].group,
                           &other->side[i % 2].group))
                return other;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The source is what keeps the datagrams from going in circles: not without it.
 * @returns why it is none, NULL if it is one */
static const char *source_missing(const struct sockaddr_in *source) {

    if ((0 != source->sin_port) &&
        (htonl(INADDR_ANY) != source->sin_addr.s_addr))
        return NULL;

    return "no source address, the route to the group is not one of a network "
           "interface with an address";
}

static bool open_senders(Merge *merge, const char **why) {

    for (size_t i = 0; i < 2; i++) {

        Side *side = &merge->side[i];
        socklen_t length = sizeof(side->source);

        side->sender = ov_mc_socket_sender(side->group);

        if ((-1 == side->sender) ||
            (0 != getsockname(side->sender, (struct sockaddr *)&side->source,
                              &length)))
            return false;

        *why = source_missing(&side->source);
        if (*why) return false;
    }

    return true;
}

static bool open_receivers(Merge *merge) {

    for (size_t i = 0; i < 2; i++) {

        Side *side = &merge->side[i];

        side->receiver = ov_mc_socket(side->group);
        if (-1 == side->receiver) return false;

        if (!ov_event_loop_set(
                merge->core->config.loop, side->receiver,
                OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE, side,
                cb_io))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* The interface of a group may have been deleted and created again: the sockets
 * tell nothing of it, and no datagram arrives any more. If so the groups can be
 * joined now, so the merge is opened again at once. The senders are asked
 * nothing: they are opened again with the receivers. */
static void check_member(Merge *merge, uint64_t now) {

    if (!merge->active || (now - merge->member < RETRY_USEC)) return;

    merge->member = now;

    // (told once only: it joins the group again, with the old socket)
    if (ov_mc_socket_membership_lost(merge->side[0].receiver) ||
        ov_mc_socket_membership_lost(merge->side[1].receiver)) {
        merge_lost(merge, "membership", 0);
        merge->retry = now;
    }
}

static void open_merge(Merge *merge, uint64_t now) {

    check_member(merge, now);

    if (merge->active || (now < merge->retry)) return;

    // logged the first time only
    const bool first = (0 == merge->retry);
    merge->retry = now + RETRY_USEC;

    const Merge *other = get_conflict(merge);

    if (other) {
        if (first)
            ov_log_error("merge %s has a multicast group of merge %s, it "
                         "waits until that one ends",
                         merge->id, other->id);
        return;
    }

    const char *why = NULL;
    errno = 0;

    // all senders first: their sources are known once something is received
    if (!open_senders(merge, &why) || !open_receivers(merge)) {
        const int error = why ? 0 : errno;
        if (first)
            ov_log_error("merge %s: no sockets for %s:%i and %s:%i (%s, errno "
                         "%i), tried again",
                         merge->id, merge->side[0].group.host,
                         merge->side[0].group.port, merge->side[1].group.host,
                         merge->side[1].group.port, why ? why : "not opened",
                         error);
        close_sockets(merge);
        return;
    }

    memset(merge->talker, 0, sizeof(merge->talker));
    merge->member = now;

    ov_log_info("merge %s: %s:%i and %s:%i are merged", merge->id,
                merge->side[0].group.host, merge->side[0].group.port,
                merge->side[1].group.host, merge->side[1].group.port);

    set_active(merge, true);
}

static void open_merges(ov_merge_core *self) {

    const uint64_t now = now_usec();

    for (Merge *merge = self->merges; merge; merge = merge->next)
        open_merge(merge, now);
}

/*----------------------------------------------------------------------------*/

static bool cb_check(uint32_t timer, void *userdata) {

    ov_merge_core *self = ov_merge_core_cast(userdata);
    if (!self) return false;

    if (timer == self->timer) self->timer = OV_TIMER_INVALID;
    if (timer == self->spare) self->spare = OV_TIMER_INVALID;

    open_merges(self);
    set_timer(self);
    return true;
}

/* Each timer sets both anew when it fires. If the event loop has none left for
 * one of them, the other one is still there and tries it again: without any, a
 * merge whose sockets receive nothing was never opened again. */
static void set_timer(ov_merge_core *self) {

    if (OV_TIMER_INVALID == self->timer)
        self->timer = ov_event_loop_timer_set(self->config.loop, CHECK_USEC,
                                              self, cb_check);

    if (OV_TIMER_INVALID == self->spare)
        self->spare = ov_event_loop_timer_set(self->config.loop, SPARE_USEC,
                                              self, cb_check);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SET OF MERGES
 *
 *      ------------------------------------------------------------------------
 */

static Merge *find(const ov_merge_core *self, const char *id) {

    if (!ov_merge_core_cast(self) || !id) return NULL;

    Merge *merge = self->merges;
    while (merge && (0 != strcmp(merge->id, id))) merge = merge->next;
    return merge;
}

static Merge *merge_free(Merge *merge) {

    if (!merge) return NULL;

    close_sockets(merge);
    free(merge->id);
    free(merge);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_merge_core_update_begin(ov_merge_core *self) {

    if (!ov_merge_core_cast(self)) return false;

    for (Merge *merge = self->merges; merge; merge = merge->next)
        merge->kept = false;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_merge_core_add(ov_merge_core *self, const char *id,
                       ov_socket_configuration a, ov_socket_configuration b) {

    ov_socket_configuration group[2] = {0};

    if (!ov_merge_core_cast(self) || !id || (0 == id[0]) ||
        !take_group(&group[0], a) || !take_group(&group[1], b) ||
        same_group(&group[0], &group[1]))
        return false;

    Merge *merge = find(self, id);

    if (!merge) {

        // at the end: the ones which are there first keep their groups
        Merge **last = &self->merges;
        size_t kept = 0;

        for (; *last; last = &(*last)->next)
            if ((*last)->kept) kept++;

        if (OV_MERGE_CORE_MAX_MERGES <= kept) return false;

        merge = calloc(1, sizeof(Merge));
        if (!merge) return false;

        merge->id = ov_string_dup(id);
        if (!merge->id) {
            free(merge);
            return false;
        }

        merge->core = self;

        for (size_t i = 0; i < 2; i++)
            merge->side[i] = (Side){.merge = merge,
                                    .index = i,
                                    .group = group[i],
                                    .receiver = -1,
                                    .sender = -1};
        *last = merge;

    } else if (!same_group(&group[0], &merge->side[0].group) ||
               !same_group(&group[1], &merge->side[1].group)) {

        // the group of a loop was changed: started again by update_end
        close_sockets(merge);
        set_active(merge, false); // told: it may not start again
        merge->retry = 0;
        merge->side[0].group = group[0];
        merge->side[1].group = group[1];
    }

    merge->kept = true;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_merge_core_update_end(ov_merge_core *self) {

    if (!ov_merge_core_cast(self)) return false;

    bool removed = false;
    Merge **pos = &self->merges;

    while (*pos) {

        Merge *merge = *pos;

        if (merge->kept) {
            pos = &merge->next;
            continue;
        }

        ov_log_info("merge %s ended", merge->id);
        *pos = merge->next;
        merge_free(merge);
        removed = true;
    }

    // some other merge may have waited for a group of it
    if (removed)
        for (Merge *merge = self->merges; merge; merge = merge->next)
            merge->retry = 0;

    open_merges(self);

    // the timer could not be set: once more
    set_timer(self);
    return true;
}

/*----------------------------------------------------------------------------*/

void ov_merge_core_report(ov_merge_core *self) {

    if (!ov_merge_core_cast(self) || !self->config.callbacks.state) return;

    for (const Merge *merge = self->merges; merge; merge = merge->next)
        self->config.callbacks.state(self->config.callbacks.userdata, merge->id,
                                     merge->active);
}

/*----------------------------------------------------------------------------*/

size_t ov_merge_core_count(const ov_merge_core *self) {

    size_t count = 0;

    if (ov_merge_core_cast(self))
        for (const Merge *merge = self->merges; merge; merge = merge->next)
            count++;

    return count;
}

bool ov_merge_core_is_active(const ov_merge_core *self, const char *id) {

    const Merge *merge = find(self, id);
    return merge && merge->active;
}

bool ov_merge_core_get_stats(const ov_merge_core *self, const char *id,
                             ov_merge_core_stats *stats) {

    const Merge *merge = find(self, id);
    if (!merge || !stats) return false;

    *stats = merge->stats;
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_merge_core *ov_merge_core_create(ov_merge_core_config config) {

    if (!config.loop) return NULL;

    ov_merge_core *self = calloc(1, sizeof(ov_merge_core));
    if (!self) return NULL;

    self->magic_bytes = OV_MERGE_CORE_MAGIC_BYTES;
    self->config = config;
    self->timer = OV_TIMER_INVALID;
    self->spare = OV_TIMER_INVALID;

    set_timer(self);
    if (OV_TIMER_INVALID != self->timer) return self;

    ov_log_error("no timer for the merges");
    return ov_merge_core_free(self);
}

/*----------------------------------------------------------------------------*/

ov_merge_core *ov_merge_core_free(ov_merge_core *self) {

    if (!ov_merge_core_cast(self)) return self;

    if (OV_TIMER_INVALID != self->timer)
        ov_event_loop_timer_unset(self->config.loop, self->timer, NULL);

    if (OV_TIMER_INVALID != self->spare)
        ov_event_loop_timer_unset(self->config.loop, self->spare, NULL);

    while (self->merges) {
        Merge *merge = self->merges;
        self->merges = merge->next;
        merge_free(merge);
    }

    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_merge_core *ov_merge_core_cast(const void *data) {

    if (!data || (OV_MERGE_CORE_MAGIC_BYTES != ov_magic_u16(data))) return NULL;

    return (ov_merge_core *)data;
}
