/***
        ------------------------------------------------------------------------

        Copyright (c) 2025 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_vad_core.c
        @author         Markus Töpfer

        @date           2025-01-10


        ------------------------------------------------------------------------
*/
#include "../include/ov_vad_core.h"

#include <inttypes.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_linked_list.h>
#include <ov_net/ov_mc_socket.h>
#include <ov_rtp/ov_rtp_frame.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_codec/ov_codec.h>
#include <ov_codec/ov_codec_opus.h>
#include <ov_pcm16s/ov_pcm16_mod.h>

#define OV_VAD_CORE_MAGIC_BYTES 0xfe21
#define OV_VAD_LOOP_MAGIC_BYTES 0xfe22

/* A talker we did not get frames from for that long is silent */
#define TALKER_SILENT_USECS 200000

/* A talker we did not get frames from for that long is forgotten */
#define TALKER_OUTDATED_USECS 5000000

#define GC_INTERVAL_USECS 5000000
#define IDLE_CHECK_INTERVAL_USECS 500000

/* At most one message within, for each loop, about frames which are dropped */
#define DROP_LOG_INTERVAL_USECS 60000000

/* A loop which lost its socket tries to open it again that often */
#define REOPEN_INTERVAL_USECS 5000000

/* An error of recvmsg of a loop is logged at most once per this time */
#define RECV_ERROR_LOG_INTERVAL_USECS (10ULL * 1000 * 1000)

/* Whoever sends with a new SSRC becomes a talker. To limit what a flood of
 * SSRCs costs us, the silent talker we did not hear for the longest time is
 * replaced if there are more. If all of them are on, the sender holding most
 * talkers gives up its talker heard least recently, if it holds more than
 * the new sender would - else the new SSRC is not listened to. */
#define MAX_TALKERS_PER_LOOP OV_VAD_CORE_MAX_TALKERS_PER_LOOP

/* One sender address holds at most limits.talkers_per_sender talkers of a
 * loop (all of them by default: the ice proxy sends for all its clients from
 * one address). With a share, a sender with a new SSRC in each frame, all of
 * them with voice, does not lock out the others. A sender at its share
 * replaces its own silent talkers only. */

/* Each new SSRC costs a decoder, and the SSRC is the choice of the sender:
 * a loop takes at most MAX_TALKERS_PER_LOOP new talkers within this time.
 * Whoever is not taken is so with one of its next frames. */
#define NEW_TALKERS_WINDOW_USECS 1000000

/* The limit above is one for the whole loop: a single sender with a new SSRC
 * in each of its frames took all the new talkers of each window, and
 * somebody else who started to talk was not listened to for as long as that
 * went on. One sender address gets no more than this share of a window: a
 * quarter, so that one or two flooding addresses still leave most of the
 * window to the senders without a talker. */
#define MAX_NEW_TALKERS_PER_SENDER                                             \
    ((MAX_TALKERS_PER_LOOP / 4) > 0 ? (MAX_TALKERS_PER_LOOP / 4) : 1)

/* The longest frame opus knows: 120 ms */
#define MAX_FRAME_SAMPLES ((OV_DEFAULT_SAMPLERATE / 1000) * 120)

#define DEFAULT_FRAMES_ACTIVATE 3
#define DEFAULT_FRAMES_DEACTIVATE 25

#define OV_VAD_CORE_MAX_LOOPS 1024

/*---------------------------------------------------------------------------*/

struct ov_vad_core {

    uint16_t magic_bytes;
    ov_vad_core_config config;

    /* Loops by their name */
    ov_dict *loops;

    ov_codec_factory *factory;

    uint32_t idle_check;
    uint32_t gc_timer;

    /* Counts the callbacks.vad running: the loops must not change then */
    unsigned in_callback;

    /* Per-instance scratch buffers (thread-safe across multiple cores) */
    int16_t pcm16[MAX_FRAME_SAMPLES];
    uint8_t rx_buf[OV_UDP_PAYLOAD_OCTETS];
};

/*---------------------------------------------------------------------------*/

/* The address a frame came from, without the port: the port is as much the
 * choice of the sender as the SSRC is */
typedef struct {
    uint8_t family;
    uint8_t address[16];
} sender_id;

/*---------------------------------------------------------------------------*/

/* Someone who sends into a loop. Decoders keep state - hence each talker of
 * each loop has a decoder of its own. */
typedef struct talker {

    struct talker *next;

    uint32_t ssrc;
    ov_codec *codec;

    /* The address its first frame came from */
    sender_id sender;

    /* Number of consecutive frames with / without voice */
    uint32_t on;
    uint32_t off;

    uint64_t last_frame_usecs;
    bool active;

} talker;

/*---------------------------------------------------------------------------*/

typedef struct vad_loop {

    uint16_t magic_bytes;

    ov_vad_core *core;

    int socket;
    ov_socket_configuration config;

    char *name;

    /* What we told our user last */
    bool on;

    /* For the log: some frame was decoded, and when one was dropped last */
    bool heard;
    uint64_t dropped_usecs;

    /* Not contained in the update of the loops which is going on */
    bool stale;

    talker *talkers;
    size_t num_talkers;

    /* Without socket: When to try to open it again */
    uint64_t reopen_usecs;

    /* When the socket was opened */
    uint64_t opened_usecs;

    /* When it was last seen to be a member of its group */
    uint64_t member_usecs;

    /* When an error of recvmsg was logged last (0: never), and how many were
     * not since */
    uint64_t recv_error_usecs;
    uint64_t recv_errors;

    /* New talkers since the start of the current window */
    uint64_t new_talkers_since_usecs;
    size_t new_talkers;

    /* ... and how many of them each sender got. There are no more senders
     * with a new talker in a window than new talkers. */
    struct {
        sender_id id;
        size_t new_talkers;
    } new_talkers_of[MAX_TALKERS_PER_LOOP];
    size_t num_senders;

} vad_loop;

/*---------------------------------------------------------------------------*/

static uint64_t now_usecs(void) {

    struct timespec now = {0};

    /* Not the wall clock - that one might be set while we are running */
    if (0 != clock_gettime(OV_CLOCK_ID, &now)) {
        return 0;
    }

    return (uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_nsec / 1000;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TALKERS
 *
 *      ------------------------------------------------------------------------
 */

static talker *talker_free(talker *self) {

    if (0 != self) {
        self->codec = ov_codec_free(self->codec);
        free(self);
    }

    return 0;
}

/*---------------------------------------------------------------------------*/

static void talker_reset(talker *self) {

    self->on = 0;
    self->off = 0;
    self->active = false;
}

/*---------------------------------------------------------------------------*/

static void talkers_free(vad_loop *loop) {

    talker *t = loop->talkers;

    while (0 != t) {

        talker *next = t->next;
        talker_free(t);
        t = next;
    }

    loop->talkers = 0;
    loop->num_talkers = 0;
}

/*---------------------------------------------------------------------------*/

/**
 * Removes the talkers `drop` wants to get rid of
 */
static void talkers_drop_outdated(vad_loop *loop, uint64_t now) {

    talker **link = &loop->talkers;

    while (0 != *link) {

        talker *t = *link;

        if ((now >= t->last_frame_usecs) &&
            (now - t->last_frame_usecs > TALKER_OUTDATED_USECS)) {

            *link = t->next;
            talker_free(t);
            --loop->num_talkers;

        } else {

            link = &t->next;
        }
    }
}

/*---------------------------------------------------------------------------*/

static void talker_drop(vad_loop *loop, talker *self) {

    talker **link = &loop->talkers;

    while ((0 != *link) && (self != *link)) {
        link = &(*link)->next;
    }

    if (0 != *link) {
        *link = self->next;
        talker_free(self);
        --loop->num_talkers;
    }
}

/*---------------------------------------------------------------------------*/

static talker *talker_find(vad_loop *loop, uint32_t ssrc) {

    for (talker *t = loop->talkers; 0 != t; t = t->next) {

        if (ssrc == t->ssrc) {
            return t;
        }
    }

    return 0;
}

/*---------------------------------------------------------------------------*/

static bool sender_id_equal(sender_id const *a, sender_id const *b) {

    return (a->family == b->family) &&
           (0 == memcmp(a->address, b->address, sizeof(a->address)));
}

/*---------------------------------------------------------------------------*/

/**
 * @param of the sender, 0 for talkers of any sender
 * @param silent_only true to skip talkers which are on
 * @return the talker we did not hear for the longest time, 0 if none
 */
static talker *talker_oldest(vad_loop *loop, sender_id const *of,
                             bool silent_only) {

    talker *oldest = 0;

    for (talker *t = loop->talkers; 0 != t; t = t->next) {

        if (silent_only && t->active) {
            continue;
        }

        if ((0 != of) && !sender_id_equal(of, &t->sender)) {
            continue;
        }

        if ((0 == oldest) || (t->last_frame_usecs < oldest->last_frame_usecs)) {
            oldest = t;
        }
    }

    return oldest;
}

/*---------------------------------------------------------------------------*/

static size_t talkers_of(vad_loop *loop, sender_id const *id) {

    size_t count = 0;

    for (talker *t = loop->talkers; 0 != t; t = t->next) {

        if (sender_id_equal(id, &t->sender)) {
            ++count;
        }
    }

    return count;
}

/*---------------------------------------------------------------------------*/

/**
 * For a loop with MAX_TALKERS_PER_LOOP talkers.
 *
 * @param own the number of talkers of the new sender
 * @return the silent talker we did not hear for the longest time. If all of
 * them are on, the talker heard least recently of the sender holding most
 * talkers, if that one holds more than own + 1. 0 else.
 */
static talker *talker_to_replace(vad_loop *loop, size_t own) {

    talker *oldest = talker_oldest(loop, 0, true);

    if (0 != oldest) {
        return oldest;
    }

    talker *top = 0;
    size_t top_count = 0;

    for (talker *t = loop->talkers; 0 != t; t = t->next) {

        size_t count = talkers_of(loop, &t->sender);

        if (count > top_count) {
            top = t;
            top_count = count;
        }
    }

    if ((0 == top) || (top_count <= own + 1)) {
        return 0;
    }

    return talker_oldest(loop, &top->sender, false);
}

/*---------------------------------------------------------------------------*/

/**
 * @return false if `from` is no IPv4 or IPv6 address
 */
static bool sender_id_from_sockaddr(sender_id *id,
                                    struct sockaddr_storage const *from) {

    memset(id, 0, sizeof(*id));

    if (0 == from) {
        return false;
    }

    if (AF_INET == from->ss_family) {

        struct sockaddr_in const *in = (struct sockaddr_in const *)from;
        id->family = 4;
        memcpy(id->address, &in->sin_addr, sizeof(in->sin_addr));
        return true;
    }

    if (AF_INET6 == from->ss_family) {

        struct sockaddr_in6 const *in6 = (struct sockaddr_in6 const *)from;
        id->family = 6;
        memcpy(id->address, &in6->sin6_addr, sizeof(id->address));
        return true;
    }

    return false;
}

/*---------------------------------------------------------------------------*/

/* (Tests: no codec for a new talker, as if out of memory) */
static bool g_test_codec_fails = false;

/*---------------------------------------------------------------------------*/

/**
 * @param from the sender of the frame. 0 (or an address which is neither
 * IPv4 nor IPv6) if not known: all of those are one sender.
 * @param charge false: only checked, nothing counted. true: the new talker
 * is counted - called so once it is there (its codec created), a talker
 * which could not be created costs nothing of the budget.
 * @return true if the loop may get one more new talker of that sender at
 * `now`
 */
static bool new_talker_allowed(vad_loop *loop,
                               struct sockaddr_storage const *from,
                               uint64_t now, bool charge) {

    /* (a clock which was set back starts a window as well) */
    if ((now < loop->new_talkers_since_usecs) ||
        (now - loop->new_talkers_since_usecs >= NEW_TALKERS_WINDOW_USECS)) {

        loop->new_talkers_since_usecs = now;
        loop->new_talkers = 0;
        loop->num_senders = 0;
    }

    if (loop->new_talkers >= MAX_TALKERS_PER_LOOP) {
        return false;
    }

    sender_id id;
    sender_id_from_sockaddr(&id, from);

    size_t i = 0;

    for (; i < loop->num_senders; ++i) {

        if (sender_id_equal(&id, &loop->new_talkers_of[i].id)) {
            break;
        }
    }

    if (i == loop->num_senders) {

        if (!charge) {
            return true;
        }

        /* There is room: each sender in there got a new talker, and there
         * are less than MAX_TALKERS_PER_LOOP of those */
        loop->new_talkers_of[i].id = id;
        loop->new_talkers_of[i].new_talkers = 0;
        ++loop->num_senders;
    }

    if (loop->new_talkers_of[i].new_talkers >= MAX_NEW_TALKERS_PER_SENDER) {
        return false;
    }

    if (!charge) {
        return true;
    }

    ++loop->new_talkers_of[i].new_talkers;
    ++loop->new_talkers;

    return true;
}

/*---------------------------------------------------------------------------*/

/**
 * @param from the sender of the frame. 0 (or an address which is neither
 * IPv4 nor IPv6) if not known: all of those are one sender.
 */
static talker *talker_get(vad_loop *loop, uint32_t ssrc,
                          struct sockaddr_storage const *from, uint64_t now) {

    talker *t = talker_find(loop, ssrc);

    if (0 != t) {
        return t;
    }

    sender_id id;
    sender_id_from_sockaddr(&id, from);

    talker *replace = 0;
    size_t own = talkers_of(loop, &id);

    if (own >= loop->core->config.limits.talkers_per_sender) {

        replace = talker_oldest(loop, &id, true);

        if (0 == replace) {
            return 0;
        }

    } else if (loop->num_talkers >= MAX_TALKERS_PER_LOOP) {

        replace = talker_to_replace(loop, own);

        if (0 == replace) {
            return 0;
        }
    }

    if (!new_talker_allowed(loop, from, now, false)) {
        return 0;
    }

    /* All streams are opus at the internal sample rate - the payload type
     * of our RTP does not tell the codec */
    ov_codec *codec = g_test_codec_fails
                          ? 0
                          : ov_codec_factory_get_codec(loop->core->factory,
                                                       ov_codec_opus_id(),
                                                       ssrc, 0);

    if (0 == codec) {
        return 0;
    }

    if (0 != replace) {

        new_talker_allowed(loop, from, now, true);

        t = replace;

        t->codec = ov_codec_free(t->codec);
        t->codec = codec;
        t->ssrc = ssrc;
        t->sender = id;
        t->last_frame_usecs = 0;
        talker_reset(t);

        return t;
    }

    t = calloc(1, sizeof(talker));

    if (0 == t) {
        codec = ov_codec_free(codec);
        return 0;
    }

    new_talker_allowed(loop, from, now, true);

    t->ssrc = ssrc;
    t->codec = codec;
    t->sender = id;
    t->next = loop->talkers;

    loop->talkers = t;
    ++loop->num_talkers;

    return t;
}

/*---------------------------------------------------------------------------*/

/**
 * One more frame of the talker - with or without voice
 */
static void talker_update(talker *t, bool voice, ov_vad_core_config const *cfg,
                          char const *loop_name) {

    if (voice) {

        t->off = 0;

        if (t->active) {
            return;
        }

        ++t->on;

        if (t->on >= cfg->limits.frames_activate) {

            ov_log_debug("VAD on %s SSRC %" PRIu32, loop_name, t->ssrc);

            t->active = true;
            t->on = 0;
        }

        return;
    }

    /* The frames which activate a talker are consecutive ones */
    t->on = 0;

    if (!t->active) {
        return;
    }

    ++t->off;

    if (t->off >= cfg->limits.frames_deactivate) {

        ov_log_debug("VAD off %s SSRC %" PRIu32, loop_name, t->ssrc);

        talker_reset(t);
    }
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LOOPS
 *
 *      ------------------------------------------------------------------------
 */

static vad_loop *loop_cast(void *data) {

    if ((0 == data) || (OV_VAD_LOOP_MAGIC_BYTES != ov_magic_u16(data))) {
        return 0;
    }

    return (vad_loop *)data;
}

/*---------------------------------------------------------------------------*/

static bool callback_io_loop(int socket, uint8_t events, void *userdata);
static void timers_ensure(ov_vad_core *self);

/*---------------------------------------------------------------------------*/

static void loop_close_socket(vad_loop *loop) {

    if (0 > loop->socket) {
        return;
    }

    if (0 != loop->core) {
        ov_event_loop_unset(loop->core->config.loop, loop->socket, NULL);
    }

    ov_mc_socket_drop_membership(loop->socket);
    close(loop->socket);
    loop->socket = -1;
}

/*---------------------------------------------------------------------------*/

static bool loop_open_socket(ov_vad_core *self, vad_loop *loop,
                             uint64_t now) {

    int socket = ov_mc_socket(loop->config);

    if (-1 == socket) {
        return false;
    }

    if (!ov_socket_ensure_nonblocking(socket) ||
        !ov_event_loop_set(self->config.loop, socket,
                           OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                           loop, callback_io_loop)) {

        ov_mc_socket_drop_membership(socket);
        close(socket);
        return false;
    }

    loop->socket = socket;
    loop->opened_usecs = now;
    loop->member_usecs = now;
    return true;
}

/*---------------------------------------------------------------------------*/

/* A socket which is lost is opened again at once - unless it was opened
 * less than REOPEN_INTERVAL_USECS ago: a socket which can be opened but
 * fails right away was closed, opened and logged as fast as the event loop
 * turns. That one is left to the timer, as a socket which cannot be opened.
 * (A clock which was set back: left to the timer as well) */
static bool reopen_at_once(uint64_t opened_usecs, uint64_t now) {

    return (now >= opened_usecs) &&
           (now - opened_usecs >= REOPEN_INTERVAL_USECS);
}

/*---------------------------------------------------------------------------*/

static void loop_release(vad_loop *loop);

/* Called by the dict - for slots which are empty, too */
static void *loop_free(void *self) {

    vad_loop *loop = loop_cast(self);

    if (0 != loop) {
        loop_release(loop);
    }

    return 0;
}

/*---------------------------------------------------------------------------*/

static void loop_release(vad_loop *loop) {

    loop_close_socket(loop);
    talkers_free(loop);

    loop->name = ov_data_pointer_free(loop->name);
    loop->magic_bytes = 0;

    free(loop);
}

/*---------------------------------------------------------------------------*/

static void loop_tell_state(ov_vad_core *self, vad_loop *loop, bool on) {

    loop->on = on;

    if (0 != self->config.callbacks.vad) {
        ++self->in_callback;
        self->config.callbacks.vad(self->config.callbacks.userdata, loop->name,
                                   on);
        --self->in_callback;
    }
}

/*---------------------------------------------------------------------------*/

/* The callback is called while the loops are walked through, or while one
 * of them is at work: a loop removed or replaced by it was used after it
 * had been freed. Changes of the loops are refused within the callback. */
static bool loops_may_change(ov_vad_core const *self) {

    if (0 != self->in_callback) {
        ov_log_error("VAD loops cannot be changed from within the VAD "
                     "callback");
        return false;
    }

    return true;
}

/*---------------------------------------------------------------------------*/

/**
 * A loop is on as long as one of its talkers is active. Talkers whose
 * frames stopped coming are silent.
 */
static void loop_update_state(ov_vad_core *self, vad_loop *loop, uint64_t now) {

    bool on = false;

    for (talker *t = loop->talkers; 0 != t; t = t->next) {

        if ((now >= t->last_frame_usecs) &&
            (now - t->last_frame_usecs > TALKER_SILENT_USECS)) {
            talker_reset(t);
        }

        on = on || t->active;
    }

    if (on != loop->on) {
        loop_tell_state(self, loop, on);
    }
}

/*---------------------------------------------------------------------------*/

static bool loop_remove(ov_vad_core *self, vad_loop *loop) {

    if (loop->on) {
        loop_tell_state(self, loop, false);
    }

    ov_log_debug("VAD removed loop %s", loop->name);

    return ov_dict_del(self->loops, loop->name);
}

/*---------------------------------------------------------------------------*/

/* Why nothing is detected in a loop: without, a loop which is not heard looked
 * as one which is silent */
static void log_dropped(vad_loop *loop, char const *why, uint32_t ssrc,
                        uint64_t now) {

    if ((0 != loop->dropped_usecs) && (now >= loop->dropped_usecs) &&
        (now - loop->dropped_usecs < DROP_LOG_INTERVAL_USECS)) {
        return;
    }

    loop->dropped_usecs = now;

    ov_log_warning("VAD loop %s: frame of SSRC %" PRIu32 " dropped, %s",
                   loop->name, ssrc, why);
}

/*---------------------------------------------------------------------------*/

/* from: the sender of the frame, 0 if not known */
static bool handle_loop_io(ov_vad_core *self, vad_loop *loop,
                           uint8_t const *buf, size_t size,
                           struct sockaddr_storage const *from, uint64_t now) {

    int16_t *pcm16 = self->pcm16;
    const size_t pcm16_bytes = sizeof(self->pcm16);

    /* RTCP (RFC 5761 multiplexed packet types 192 to 223) is no voice, the
     * mixer ignores it too: a report was read as frame of another talker */
    if ((2 <= size) && (192 <= buf[1]) && (223 >= buf[1])) {
        return false;
    }

    ov_rtp_frame *frame = ov_rtp_frame_decode(buf, size);

    if (0 == frame) {
        return false;
    }

    /* A codec which gets no payload makes up a frame to conceal a lost one.
     * We want to know what has been sent, not what could have been sent */
    if ((0 == frame->expanded.payload.data) ||
        (0 == frame->expanded.payload.length)) {
        goto done;
    }

    /* A talker is the one of the address its first frame came from: else
     * anybody would talk (and keep it on) for a talker counted for another
     * sender. The talkers of an ICE proxy all come from its address.
     * Once he is silent another address takes over: who talks in one of two
     * loops which are merged is heard in the other one with the address of
     * the merge service, until he talks there himself. */
    talker *known = talker_find(loop, frame->expanded.ssrc);
    sender_id id;
    sender_id_from_sockaddr(&id, from);

    if ((0 != known) && !sender_id_equal(&known->sender, &id)) {

        if ((now < known->last_frame_usecs) ||
            (now - known->last_frame_usecs <= TALKER_SILENT_USECS)) {
            log_dropped(loop, "SSRC of another sender", frame->expanded.ssrc,
                        now);
            goto done;
        }

        talker_drop(loop, known);
    }

    talker *t = talker_get(loop, frame->expanded.ssrc, from, now);

    if (0 == t) {
        log_dropped(loop, "too many (new) talkers", frame->expanded.ssrc, now);
        goto done;
    }

    int32_t length_bytes = ov_codec_decode(
        t->codec, frame->expanded.sequence_number, frame->expanded.payload.data,
        frame->expanded.payload.length, (uint8_t *)pcm16, pcm16_bytes);

    if ((int32_t)sizeof(int16_t) > length_bytes) {
        /* No audio - as if we did not receive anything */
        log_dropped(loop, "not decoded", frame->expanded.ssrc, now);
        goto done;
    }

    if (!loop->heard) {
        loop->heard = true;
        ov_log_info("VAD loop %s: first frame received", loop->name);
    }

    ov_vad_parameters vad_params = {0};

    bool voice =
        ov_pcm_16_get_vad_parameters((size_t)length_bytes / sizeof(int16_t),
                                     pcm16, &vad_params) &&
        ov_pcm_vad_detected(OV_DEFAULT_SAMPLERATE, vad_params,
                            self->config.vad);

    t->last_frame_usecs = now;

    talker_update(t, voice, &self->config, loop->name);

done:

    loop_update_state(self, loop, now);

    frame = ov_rtp_frame_free(frame);

    return true;
}

/*---------------------------------------------------------------------------*/

/* The loop is still there - only our socket is gone: Whoever talked is not
 * heard any more, the socket is opened anew */
static void loop_socket_lost(ov_vad_core *self, vad_loop *loop, uint64_t now) {

    ov_log_error("Lost VAD socket for loop %s", loop->name);

    bool at_once = reopen_at_once(loop->opened_usecs, now);

    loop_close_socket(loop);
    talkers_free(loop);
    loop_update_state(self, loop, now);

    if (at_once && loop_open_socket(self, loop, now)) {
        return;
    }

    if (at_once) {
        ov_log_error("VAD cannot open socket for loop %s - trying again",
                     loop->name);
    }

    loop->reopen_usecs = now + REOPEN_INTERVAL_USECS;
}

/*---------------------------------------------------------------------------*/

/* At most once per RECV_ERROR_LOG_INTERVAL_USECS, as the mixer does */
static void log_recv_error(vad_loop *loop, int error, uint64_t now) {

    if ((0 != loop->recv_error_usecs) && (now >= loop->recv_error_usecs) &&
        (now - loop->recv_error_usecs < RECV_ERROR_LOG_INTERVAL_USECS)) {
        loop->recv_errors++;
        return;
    }

    ov_log_error("VAD recv failed on loop %s (fd %d): errno %d, %" PRIu64
                 " more not logged",
                 loop->name ? loop->name : "(null)", loop->socket, error,
                 loop->recv_errors);

    loop->recv_error_usecs = now;
    loop->recv_errors = 0;
}

/*---------------------------------------------------------------------------*/

static bool callback_io_loop(int socket, uint8_t events, void *userdata) {

    vad_loop *loop = loop_cast(userdata);

    if ((0 == loop) || (0 == ov_vad_core_cast(loop->core)) ||
        (socket != loop->socket)) {
        return false;
    }

    ov_vad_core *self = loop->core;

    if ((events & OV_EVENT_IO_ERR) || (events & OV_EVENT_IO_CLOSE)) {

        loop_socket_lost(self, loop, now_usecs());
        return true;
    }

    timers_ensure(self);

    struct sockaddr_storage from = {0};

    /* recvmsg: a datagram larger than the buffer is cut, which recvfrom
     * does not tell. A cut one is dropped, it is no RTP frame of a loop. */

    struct iovec iov = {.iov_base = self->rx_buf,
                        .iov_len = sizeof(self->rx_buf)};
    struct msghdr msg = {0};

    ssize_t bytes = 0;
    do {
        memset(&msg, 0, sizeof(msg));
        msg.msg_name = &from;
        msg.msg_namelen = (socklen_t)sizeof(from);
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        bytes = recvmsg(socket, &msg, 0);
    } while ((bytes < 0) && (EINTR == errno));

    if ((0 < bytes) && (msg.msg_flags & MSG_TRUNC)) {
        ov_log_debug("VAD loop %s - dropped datagram larger than %zu bytes",
                     loop->name ? loop->name : "(null)", sizeof(self->rx_buf));
    } else if (0 < bytes) {
        handle_loop_io(self, loop, self->rx_buf, (size_t)bytes, &from,
                       now_usecs());
    } else if ((0 > bytes) && (EINTR != errno) && (EAGAIN != errno) &&
               (EWOULDBLOCK != errno)) {
        log_recv_error(loop, errno, now_usecs());
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TIMERS
 *
 *      ------------------------------------------------------------------------
 */

static bool run_gc(uint32_t timer, void *userdata);
static bool check_idle_loops(uint32_t timer, void *userdata);

/*---------------------------------------------------------------------------*/

/* Each timer sets itself anew when it fires. If that fails once, the timer
 * was gone for good: no idle detection any more, the loops stayed on. Hence
 * whoever comes by - the other timer, or a frame received - sets a timer
 * which is missing. */
static void timers_ensure(ov_vad_core *self) {

    if (OV_TIMER_INVALID == self->gc_timer) {
        self->gc_timer = ov_event_loop_timer_set(
            self->config.loop, GC_INTERVAL_USECS, self, run_gc);
    }

    if (OV_TIMER_INVALID == self->idle_check) {
        self->idle_check = ov_event_loop_timer_set(
            self->config.loop, IDLE_CHECK_INTERVAL_USECS, self,
            check_idle_loops);
    }
}

/*---------------------------------------------------------------------------*/

static bool gc_loop(const void *key, void *val, void *data) {

    vad_loop *loop = loop_cast(val);

    if ((0 == key) || (0 == loop) || (0 == data)) {
        return true;
    }

    talkers_drop_outdated(loop, *(uint64_t *)data);

    return true;
}

/*---------------------------------------------------------------------------*/

static bool run_gc(uint32_t timer, void *userdata) {

    ov_vad_core *self = ov_vad_core_cast(userdata);

    if (0 == self) {
        return false;
    }

    uint64_t now = now_usecs();

    ov_dict_for_each(self->loops, &now, gc_loop);

    /* Only the timer which fired is gone: a run otherwise keeps the pending
     * timer, which the core still knows and unsets when freed */
    if (timer == self->gc_timer) {
        self->gc_timer = OV_TIMER_INVALID;
    }

    timers_ensure(self);

    if (OV_TIMER_INVALID == self->gc_timer) {
        ov_log_error("VAD could not set its garbage collection timer");
    }

    return true;
}

/*---------------------------------------------------------------------------*/

static bool check_idle(const void *key, void *val, void *data) {

    vad_loop *loop = loop_cast(val);

    if ((0 == key) || (0 == loop) || (0 == data)) {
        return true;
    }

    uint64_t now = *(uint64_t *)data;

    loop_update_state(loop->core, loop, now);

    if ((0 > loop->socket) && (now >= loop->reopen_usecs)) {

        if (loop_open_socket(loop->core, loop, now)) {
            ov_log_info("VAD opened socket for loop %s again", loop->name);
        } else {
            loop->reopen_usecs = now + REOPEN_INTERVAL_USECS;
        }

    } else if ((0 <= loop->socket) &&
               ((now < loop->member_usecs) ||
                (now - loop->member_usecs >= REOPEN_INTERVAL_USECS))) {

        /* The interface may have been deleted and created again, the socket
         * tells nothing of it */

        loop->member_usecs = now;

        if (ov_mc_socket_membership_lost(loop->socket))
            loop_socket_lost(loop->core, loop, now);
    }

    return true;
}

/*---------------------------------------------------------------------------*/

static bool check_idle_loops(uint32_t timer, void *userdata) {

    ov_vad_core *self = ov_vad_core_cast(userdata);

    if (0 == self) {
        return false;
    }

    uint64_t now = now_usecs();

    ov_dict_for_each(self->loops, &now, check_idle);

    /* Only the timer which fired is gone: a check run otherwise keeps the
     * pending timer, which the core still knows and unsets when freed */
    if (timer == self->idle_check) {
        self->idle_check = OV_TIMER_INVALID;
    }

    timers_ensure(self);

    if (OV_TIMER_INVALID == self->idle_check) {
        ov_log_error("VAD could not set its idle check timer");
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static ov_vad_config vad_config_with_defaults(ov_vad_config vad) {

    /* 0 means 'not set' - as in ov_vad_config_to_value */

    if (0 == vad.zero_crossings_rate_threshold_hertz) {
        vad.zero_crossings_rate_threshold_hertz =
            OV_DEFAULT_ZERO_CROSSINGS_RATE_THRESHOLD_HZ;
    }

    if (0 == vad.powerlevel_density_threshold_db) {
        vad.powerlevel_density_threshold_db =
            OV_DEFAULT_POWERLEVEL_DENSITY_THRESHOLD_DB;
    }

    return vad;
}

/*---------------------------------------------------------------------------*/

static void core_release(ov_vad_core *self);

ov_vad_core *ov_vad_core_create(ov_vad_core_config config) {

    ov_vad_core *vad = NULL;

    if (0 == config.loop) {
        ov_log_error("VAD requires an event loop");
        goto error;
    }

    if (0 == config.callbacks.vad) {
        ov_log_error("VAD requires a callback to report to");
        goto error;
    }

    if (0 == config.limits.frames_activate) {
        config.limits.frames_activate = DEFAULT_FRAMES_ACTIVATE;
    }

    if (0 == config.limits.frames_deactivate) {
        config.limits.frames_deactivate = DEFAULT_FRAMES_DEACTIVATE;
    }

    if ((0 == config.limits.talkers_per_sender) ||
        (config.limits.talkers_per_sender > MAX_TALKERS_PER_LOOP)) {
        config.limits.talkers_per_sender = MAX_TALKERS_PER_LOOP;
    }

    if ((!isfinite(config.vad.zero_crossings_rate_threshold_hertz)) ||
        (!isfinite(config.vad.powerlevel_density_threshold_db))) {
        ov_log_error("VAD thresholds must be finite numbers");
        goto error;
    }

    config.vad = vad_config_with_defaults(config.vad);

    vad = calloc(1, sizeof(ov_vad_core));
    if (!vad)
        goto error;

    vad->magic_bytes = OV_VAD_CORE_MAGIC_BYTES;
    vad->config = config;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = loop_free;

    vad->loops = ov_dict_create(d_config);
    if (!vad->loops)
        goto error;

    vad->factory = ov_codec_factory_create_standard();
    if (!vad->factory)
        goto error;

    vad->gc_timer = ov_event_loop_timer_set(vad->config.loop, GC_INTERVAL_USECS,
                                            vad, run_gc);

    vad->idle_check = ov_event_loop_timer_set(
        vad->config.loop, IDLE_CHECK_INTERVAL_USECS, vad, check_idle_loops);

    if ((OV_TIMER_INVALID == vad->gc_timer) ||
        (OV_TIMER_INVALID == vad->idle_check)) {
        ov_log_error("VAD could not set its timers");
        goto error;
    }

    return vad;
error:
    /* Not within callbacks.vad: it was never called */
    if (0 != vad) {
        core_release(vad);
    }
    return NULL;
}

/*---------------------------------------------------------------------------*/

ov_vad_core *ov_vad_core_free(ov_vad_core *self) {

    if (!ov_vad_core_cast(self))
        return self;

    /* Freed from within callbacks.vad, the core went on with the loop and
     * the dict of the loops it was at work on - after both were gone. */
    if (0 != self->in_callback) {
        ov_log_error("VAD core cannot be freed from within the VAD "
                     "callback");
        return self;
    }

    core_release(self);
    return NULL;
}

/*---------------------------------------------------------------------------*/

static void core_release(ov_vad_core *self) {

    /* The timers refer to us */

    if (OV_TIMER_INVALID != self->gc_timer) {
        ov_event_loop_timer_unset(self->config.loop, self->gc_timer, NULL);
        self->gc_timer = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != self->idle_check) {
        ov_event_loop_timer_unset(self->config.loop, self->idle_check, NULL);
        self->idle_check = OV_TIMER_INVALID;
    }

    /* The loops own the codecs, the codecs must be gone before their
     * factory */
    self->loops = ov_dict_free(self->loops);
    self->factory = ov_codec_factory_free(self->factory);

    self->magic_bytes = 0;

    free(self);
}

/*---------------------------------------------------------------------------*/

ov_vad_core *ov_vad_core_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != OV_VAD_CORE_MAGIC_BYTES)
        return NULL;

    return (ov_vad_core *)data;
}

/*---------------------------------------------------------------------------*/

static uint32_t frames_from_value(ov_value const *value) {

    if (!ov_value_is_number(value)) {
        return 0;
    }

    double number = ov_value_get_number(value);

    /* Whatever is no sane number of frames means 'use the default' */
    if (!(number >= 1)) {
        return 0;
    }

    if (number >= (double)UINT32_MAX) {
        return UINT32_MAX;
    }

    return (uint32_t)number;
}

/*---------------------------------------------------------------------------*/

ov_vad_core_config ov_vad_core_config_from_value(const ov_value *in) {

    ov_vad_core_config config = {0};

    config.limits.frames_activate = frames_from_value(
        ov_value_pointer_get(in, "/" OV_KEY_LIMITS "/" OV_KEY_ACTIVATE));

    config.limits.frames_deactivate = frames_from_value(
        ov_value_pointer_get(in, "/" OV_KEY_LIMITS "/" OV_KEY_DEACTIVATE));

    config.limits.talkers_per_sender = frames_from_value(ov_value_pointer_get(
        in, "/" OV_KEY_LIMITS "/" OV_KEY_TALKERS_PER_SENDER));

    if (0 != ov_value_pointer_get(in, "/" OV_KEY_VAD)) {
        config.vad = ov_vad_config_from_value(in);
    }

    return config;
}

/*---------------------------------------------------------------------------*/

static bool same_socket(ov_socket_configuration a, ov_socket_configuration b) {

    return (a.type == b.type) && (a.port == b.port) &&
           (0 == strncmp(a.host, b.host, sizeof(a.host)));
}

/*---------------------------------------------------------------------------*/

bool ov_vad_core_has_loop(const ov_vad_core *self, const char *loop) {

    if (!ov_vad_core_cast(self) || !loop)
        return false;

    return (0 != ov_dict_get(self->loops, loop));
}

/*---------------------------------------------------------------------------*/

static bool find_stale(const void *key, void *val, void *data) {

    vad_loop *loop = loop_cast(val);

    if ((0 == key) || (0 == loop) || !loop->stale) {
        return true;
    }

    *(vad_loop **)data = loop;
    return false;
}

/* A loop more: During an update, the ones not told yet make room for it. They
 * are dropped at its end anyway, but counted until then - of 600 others told
 * instead of 600 loops 176 were refused. */
static bool make_room(ov_vad_core *self) {

    if (ov_dict_count(self->loops) < OV_VAD_CORE_MAX_LOOPS) {
        return true;
    }

    vad_loop *stale = 0;
    ov_dict_for_each(self->loops, &stale, find_stale);

    return (0 != stale) && loop_remove(self, stale);
}

/*---------------------------------------------------------------------------*/

bool ov_vad_core_add_loop(ov_vad_core *self, const char *name,
                          ov_socket_configuration config) {

    char *key = 0;
    vad_loop *loop = 0;

    if (!ov_vad_core_cast(self) || !name || !loops_may_change(self))
        goto error;

    vad_loop *known = loop_cast(ov_dict_get(self->loops, name));

    if ((0 != known) && same_socket(known->config, config)) {

        /* We listen to that one already */
        known->stale = false;
        return true;
    }

    if ((0 == known) && !make_room(self)) {
        ov_log_error("VAD reached maximum loop limit (%u)",
                     OV_VAD_CORE_MAX_LOOPS);
        goto error;
    }

    loop = calloc(1, sizeof(vad_loop));
    if (0 == loop)
        goto error;

    loop->magic_bytes = OV_VAD_LOOP_MAGIC_BYTES;
    loop->core = self;
    loop->socket = -1;
    loop->config = config;

    key = ov_string_dup(name);
    if (0 == key)
        goto error;

    loop->name = ov_string_dup(name);

    if (0 == loop->name)
        goto error;

    /* Nothing to listen to at all will not become better */
    if (0 == config.host[0])
        goto error;

    /* A socket which is not to be had right now (e.g. the network is not
     * up yet) is tried again like one which was lost later on - the loop
     * was dropped for good otherwise. */
    if (!loop_open_socket(self, loop, now_usecs())) {

        ov_log_error("VAD cannot open socket for loop %s - trying again",
                     ov_string_sanitize(name));

        loop->reopen_usecs = now_usecs() + REOPEN_INTERVAL_USECS;
    }

    /* Replace the entry atomically so an OOM on ov_dict_set never tears down
     * the existing active loop before the replacement is stored. */
    void *replaced = 0;
    if (!ov_dict_set(self->loops, key, loop, &replaced))
        goto error;

    const char *added_name = loop->name;
    key = 0;
    loop = 0;

    if (0 != replaced) {
        vad_loop *old = loop_cast(replaced);
        if ((0 != old) && old->on) {
            loop_tell_state(self, old, false);
        }
        loop_free(replaced);
    }

    ov_log_debug("VAD added loop %s", added_name);

    return true;
error:

    if (0 != loop) {
        loop_release(loop);
    }
    free(key);

    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_vad_core_remove_loop(ov_vad_core *self, const char *name) {

    if (!ov_vad_core_cast(self) || !name || !loops_may_change(self))
        return false;

    vad_loop *loop = loop_cast(ov_dict_get(self->loops, name));

    if (0 == loop)
        return false;

    return loop_remove(self, loop);
}

/*---------------------------------------------------------------------------*/

static bool mark_stale(const void *key, void *val, void *data) {

    UNUSED(data);

    vad_loop *loop = loop_cast(val);

    if ((0 != key) && (0 != loop)) {
        loop->stale = true;
    }

    return true;
}

/*---------------------------------------------------------------------------*/

bool ov_vad_core_update_loops_begin(ov_vad_core *self) {

    if (!ov_vad_core_cast(self) || !loops_may_change(self))
        return false;

    return ov_dict_for_each(self->loops, NULL, mark_stale);
}

/*---------------------------------------------------------------------------*/

static bool collect_stale(const void *key, void *val, void *data) {

    vad_loop *loop = loop_cast(val);

    if ((0 != key) && (0 != loop) && loop->stale) {
        ov_list_push(data, loop);
    }

    return true;
}

/*---------------------------------------------------------------------------*/

static bool remove_collected(void *item, void *data) {

    vad_loop *loop = loop_cast(item);
    ov_vad_core *self = ov_vad_core_cast(data);

    if ((0 != loop) && (0 != self)) {
        loop_remove(self, loop);
    }

    return true;
}

/*---------------------------------------------------------------------------*/

bool ov_vad_core_update_loops_end(ov_vad_core *self) {

    if (!ov_vad_core_cast(self) || !loops_may_change(self))
        return false;

    /* A dict must not change while we walk through it */
    ov_list *stale = ov_linked_list_create((ov_list_config){0});

    if (0 == stale)
        return false;

    ov_dict_for_each(self->loops, stale, collect_stale);
    ov_list_for_each(stale, self, remove_collected);

    stale = ov_list_free(stale);

    return true;
}

/*---------------------------------------------------------------------------*/

static bool tell_if_on(const void *key, void *val, void *data) {

    UNUSED(data);

    vad_loop *loop = loop_cast(val);

    if ((0 != key) && (0 != loop) && loop->on) {
        loop_tell_state(loop->core, loop, true);
    }

    return true;
}

/*---------------------------------------------------------------------------*/

bool ov_vad_core_report_active_loops(ov_vad_core *self) {

    if (!ov_vad_core_cast(self))
        return false;

    return ov_dict_for_each(self->loops, NULL, tell_if_on);
}

/*---------------------------------------------------------------------------*/

size_t ov_vad_core_count_loops(const ov_vad_core *self) {

    if (!ov_vad_core_cast(self))
        return 0;

    int64_t count = ov_dict_count(self->loops);

    return (0 < count) ? (size_t)count : 0;
}

/*---------------------------------------------------------------------------*/

ov_vad_config ov_vad_core_get_vad(const ov_vad_core *self) {

    if (!ov_vad_core_cast(self))
        return (ov_vad_config){0};

    return self->config.vad;
}

/*---------------------------------------------------------------------------*/

bool ov_vad_core_set_vad(ov_vad_core *self, ov_vad_config config) {

    if (!ov_vad_core_cast(self))
        return false;

    /* Anything which is no finite number would switch the VAD off
     * silently */
    if (!isfinite(config.zero_crossings_rate_threshold_hertz) ||
        !isfinite(config.powerlevel_density_threshold_db)) {
        return false;
    }

    config = vad_config_with_defaults(config);

    ov_log_debug("Set vad config %f %f ",
                 config.zero_crossings_rate_threshold_hertz,
                 config.powerlevel_density_threshold_db);

    self->config.vad = config;
    return true;
}
