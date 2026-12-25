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
        @file           ov_mixer_core.c
        @author         Michael Beer
        @author         Markus Töpfer

        @date           2023-01-21


        ------------------------------------------------------------------------
*/
#include "../include/ov_mixer_core.h"
#include "../include/ov_mixer_loop.h"

#define OV_MIXER_CORE_MAGIC_BYTES 0x3102

#include <math.h>
#include <netdb.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <ov_arch/ov_arch_math.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>

#include <ov_rtp/ov_rtp_frame_buffer.h>
#include <ov_media/ov_frame_data.h>
#include <ov_media/ov_frame_data_list.h>

#include <ov_codec/ov_codec.h>
#include <ov_codec/ov_codec_factory.h>
#include <ov_codec/ov_codec_opus.h>

#include <ov_pcm16s/ov_pcm16_mod.h>
#include <ov_pcm_gen/ov_pcm_gen.h>

/*----------------------------------------------------------------------------*/

/* One frame of 20 ms is mixed each 20 ms - Opus at 48 kHz */
#define FRAME_SAMPLES OV_DEFAULT_FRAME_LENGTH_SAMPLES
#define MIX_INTERVAL_USECS (1000 * OV_DEFAULT_FRAME_LENGTH_MS)

/* Mixes missed are made up for, unless the mixer is late by more than this
 * (e.g. the process was stopped) */
#define MIX_LATE_MAX_USECS (5 * MIX_INTERVAL_USECS)

/* How often the spare timer looks for a mix timer which is missing */
#define SPARE_INTERVAL_USECS (1000 * 1000)

/* The loops are asked whether their groups are still joined */
#define LOOPS_CHECK_INTERVAL_USECS (5ULL * 1000 * 1000)

/* A stream at the limit of streams is replaced, if unused this long */
#define STREAM_IDLE_SECS 2

/* A stream without frames for this long is taken over by a frame of its SSRC
 * from another address. Not longer: who talks in a loop which is merged with
 * another one (ov_merge) is heard there with the address of the merge service,
 * and with the one of his ICE proxy as soon as he talks there himself. With 5
 * seconds nobody heard him for that long, if these are two hosts. */
#define STREAM_TAKEOVER_USECS (100 * 1000)

/* At most one message within, about frames of a known SSRC from another
 * address which are dropped */
#define FOREIGN_LOG_INTERVAL_USECS 60000000

/* Streams unused this long are dropped, checked each GC_INTERVAL_TICKS */
#define STREAM_LIFETIME_SECS 60
#define GC_INTERVAL_TICKS (10 * 1000 / OV_DEFAULT_FRAME_LENGTH_MS)

/* Each new SSRC costs a decoder, and the SSRC is the choice of the sender:
 * at most MAX_NEW_STREAMS new ones within NEW_STREAMS_WINDOW_USECS, and one
 * sender address gets no more than MAX_NEW_STREAMS_PER_SENDER of them. This
 * limits the rate only: the number of streams one sender holds is limited by
 * limit.streams_per_sender of the config. */
#define NEW_STREAMS_WINDOW_USECS 1000000
#define MAX_NEW_STREAMS 32
#define MAX_NEW_STREAMS_PER_SENDER (MAX_NEW_STREAMS / 2)

#define FRAME_BUFFER_DEFAULT 10
#define FRAME_BUFFER_MAX 100
#define OV_MIXER_CORE_MAX_LOOPS 1024

/* Lost or late frames are concealed, for this many mixes in a row. The first
 * one is as loud as the stream was, they are faded out until the last one. */
#define CONCEALED_MAX 3

/* The first frame of a speaker waits for one mix: else the second one, if it
 * is a little late, is a gap right at the start */
#define PREBUFFERED 1

/* Opus frames are 2.5 to 120 ms long. Longer ones are mixed in pieces of
 * FRAME_SAMPLES, shorter ones are collected up to FRAME_SAMPLES. */
#define DECODED_MAX_SAMPLES (120 * OV_DEFAULT_SAMPLERATE / 1000)
#define SHORTEST_FRAME_SAMPLES (OV_DEFAULT_SAMPLERATE / 400)
#define FRAMES_PER_MIX_MAX (FRAME_SAMPLES / SHORTEST_FRAME_SAMPLES)

/* PCM decoded, but not mixed yet: what is left of a long frame, or short
 * frames up to the length of the mix. More delays the stream. */
#define PENDING_MAX_SAMPLES (DECODED_MAX_SAMPLES + FRAME_SAMPLES)

/*----------------------------------------------------------------------------*/

/* The address a frame came from, without the port: the port is as much the
 * choice of the sender as the SSRC is */
typedef struct {

    uint8_t family;
    uint8_t address[16];

} sender_id;

/*----------------------------------------------------------------------------*/

/* Streams of one sender address, counted to make room for a new stream */
typedef struct {

    sender_id id;
    size_t count;
    uint64_t oldest_secs; // last use of its stream unused longest
    intptr_t oldest_key;

} stream_holder;

/*----------------------------------------------------------------------------*/

/* Whose frame it is */
typedef enum {

    FRAME_DROPPED, // no stream for it
    FRAME_OF_STREAM,
    FRAME_OF_ANOTHER_SENDER,

} frame_owner;

/*----------------------------------------------------------------------------*/

/* A copy which came before the frame it is one of, see raise_volume */
#define EARLY_COPIES_MAX 8

typedef struct {

    bool used;
    uint8_t volume;
    uint16_t sequence_number;
    uint32_t timestamp;
    uint64_t hash; // of the payload

} EarlyCopy;

/*----------------------------------------------------------------------------*/

typedef struct {

    ov_codec *codec;

    ov_pcm_agc *agc; // NULL if not enabled, or not used yet

    /* The volume the last frame ended with, < 0 if there was none. The next
     * frame starts with it. */
    double volume;

    uint64_t last_used_secs;
    uint64_t last_frame_usecs; // the last frame of its sender arrived

    uint32_t ssrc;
    sender_id sender; // the address its first frame came from

    /* PCM decoded but not mixed yet, allocated with the first frame which is
     * not of the length of the mix */
    int16_t *pending;
    size_t pending_samples;
    uint8_t pending_volume; // of the frame decoded last
    uint16_t pending_sequence_number;
    uint32_t pending_timestamp;

    uint64_t tick; // the mix it got a frame for last
    bool heard;    // the last frame was decoded, and is not muted
    size_t concealed; // mixes in a row without frame
    bool undecodable_logged;

    /* The last copies of other senders which came before the frame of the
     * stream itself, see raise_volume. The frames are not kept. */
    struct {

        EarlyCopy copies[EARLY_COPIES_MAX];
        size_t next;  // the oldest one
        size_t count; // those used

    } early;

} RtpStream;

/*----------------------------------------------------------------------------*/

struct ov_mixer_core {

    uint16_t magic_bytes;

    ov_mixer_core_config config;
    ov_mixer_forward forward;

    struct {

        bool (*accept)(void *userdata, uint32_t ssrc); // NULL: all
        void *userdata;

    } filter;

    /* The SSRCs which are not mixed: open addressing, a slot which is 0 is
     * free. It is asked for each frame, of each loop. */
    struct {

        uint32_t *slots; // NULL: none
        size_t mask;     // slots - 1
        size_t count;    // slots used

    } ignored;

    struct {

        ov_mixer_core_pcm pcm; // NULL: none
        void *userdata;

    } sink;

    int socket;
    ov_socket_data local;

    struct sockaddr_storage dest;
    socklen_t dest_len;

    char *name;

    ov_dict *loops;

    ov_rtp_frame_buffer *frame_buffer;

    uint32_t mix_timer;
    uint32_t spare_timer; // see spare_timer_set
    uint64_t loops_checked_usecs;
    uint64_t next_mix_usecs;

    struct {

        ov_codec_factory *factory;
        ov_dict *codecs; // incoming streams by SSRC
        ov_codec *encoder;
        size_t gc_cycle;

    } codec;

    struct output_t {

        uint16_t sequence_number;
        uint32_t timestamp;
        bool mark;

        uint8_t payload_type;
        uint32_t ssid;

    } output;

    /* Sent frame by frame, from comfort_noise_pos (in bytes) on */
    ov_buffer *comfort_noise_32bit;
    size_t comfort_noise_pos;

    double mix_scale; // of the last mix, 0 if there was none

    struct {

        uint64_t since_usecs; // start of the window
        size_t count;         // new streams within the window

        struct {

            sender_id id;
            size_t count;

        } of[MAX_NEW_STREAMS];
        size_t senders;

    } new_streams;

    /* Scratch space of make_room_for_stream */
    struct {

        stream_holder of[OV_MIXER_CORE_MAX_STREAMS];
        size_t count;

        // the stream to be replaced (takeover) does not count
        bool skip;
        intptr_t skip_key;

    } holders;

    uint64_t ticks; // mixes done

    /* When a frame of a known SSRC from another address was logged last, 0
     * if never */
    uint64_t foreign_logged_usecs;

    int16_t decoded[DECODED_MAX_SAMPLES];
};

/*----------------------------------------------------------------------------*/

static uint64_t now_secs(void) {

    struct timespec ts = {0};
    if (0 != clock_gettime(OV_CLOCK_ID, &ts)) return 0;
    return (uint64_t)ts.tv_sec;
}

/*----------------------------------------------------------------------------*/

static uint64_t now_usecs(void) {

    struct timespec ts = {0};
    if (0 != clock_gettime(OV_CLOCK_ID, &ts)) return 0;
    return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}

/*----------------------------------------------------------------------------*/

static ov_list *frame_list_free(ov_list *list) {

    if (!list || !ov_list_cast(list))
        return list;

    ov_rtp_frame *frame = ov_list_pop(list);

    while (frame) {
        frame = ov_rtp_frame_free(frame);
        frame = ov_list_pop(list);
    }

    return ov_list_free(list);
}

/*----------------------------------------------------------------------------*/

static void set_frame_volume(ov_rtp_frame *frame, uint8_t volume) {

    frame->bytes.data[1] &= 0x80;
    frame->bytes.data[1] |= (0x7f & volume);
    frame->expanded.payload_type = volume;
}

/*----------------------------------------------------------------------------*/

static bool set_mix_timer(ov_mixer_core *self);
static RtpStream *rtp_stream_create(ov_mixer_core *self, uint32_t ssrc,
                                    const sender_id *from, bool takeover);

/*----------------------------------------------------------------------------*/

/* Neither IPv4 nor IPv6 (or none): all of those are one sender */
static void sender_id_from_sockaddr(sender_id *id,
                                    const struct sockaddr_storage *from) {

    memset(id, 0, sizeof(*id));

    if (!from) return;

    if (AF_INET == from->ss_family) {

        const struct sockaddr_in *in = (const struct sockaddr_in *)from;
        id->family = 4;
        memcpy(id->address, &in->sin_addr, sizeof(in->sin_addr));

    } else if (AF_INET6 == from->ss_family) {

        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)from;
        id->family = 6;
        memcpy(id->address, &in6->sin6_addr, sizeof(id->address));
    }
}

/*----------------------------------------------------------------------------*/

static bool sender_id_equal(const sender_id *a, const sender_id *b) {

    return (a->family == b->family) &&
           (0 == memcmp(a->address, b->address, sizeof(a->address)));
}

/*----------------------------------------------------------------------------*/

/* @returns true if one more new stream of the sender `id` is allowed at
 * `now`. With `charge`, it is counted then: only once the stream is there,
 * a frame refused for want of room costs nothing of the budget. */
static bool new_stream_allowed(ov_mixer_core *self, const sender_id *id,
                               uint64_t now, bool charge) {

    // (a clock set back starts a window as well)
    if ((now < self->new_streams.since_usecs) ||
        (now - self->new_streams.since_usecs >= NEW_STREAMS_WINDOW_USECS)) {

        self->new_streams.since_usecs = now;
        self->new_streams.count = 0;
        self->new_streams.senders = 0;
    }

    if (self->new_streams.count >= MAX_NEW_STREAMS) return false;

    size_t i = 0;
    for (; i < self->new_streams.senders; ++i) {

        if (sender_id_equal(id, &self->new_streams.of[i].id)) break;
    }

    // a sender not in there has got no new stream yet
    if (i == self->new_streams.senders) {

        if (!charge) return true;

        // there is room: each sender in there got a new stream
        self->new_streams.of[i].id = *id;
        self->new_streams.of[i].count = 0;
        ++self->new_streams.senders;
    }

    if (self->new_streams.of[i].count >= MAX_NEW_STREAMS_PER_SENDER)
        return false;

    if (!charge) return true;

    ++self->new_streams.of[i].count;
    ++self->new_streams.count;
    return true;
}

/*----------------------------------------------------------------------------*/

static void log_foreign_frame(ov_mixer_core *self, uint32_t ssrc,
                              uint64_t now) {

    if ((0 != self->foreign_logged_usecs) &&
        (now >= self->foreign_logged_usecs) &&
        (now - self->foreign_logged_usecs < FOREIGN_LOG_INTERVAL_USECS)) {
        return;
    }

    self->foreign_logged_usecs = now;

    ov_log_warning("Mixer %s: frame of SSRC %" PRIu32 " dropped, SSRC of "
                   "another sender",
                   self->name ? self->name : "-", ssrc);
}

/*----------------------------------------------------------------------------*/

/* The stream of the frame, created for a new SSRC if its sender may have one
 * more. A frame of a known SSRC from another address is dropped: else anybody
 * would talk in a stream (and keep it) which is counted for its first sender.
 * Once it got no frame for STREAM_TAKEOVER_USECS, the other address gets
 * it as a new stream, counted for it: a sender which moved is heard again.
 * The streams of an ICE proxy all come from its address. */
static frame_owner stream_for_frame(ov_mixer_core *self, uint32_t ssrc,
                             const struct sockaddr_storage *from) {

    sender_id id;
    sender_id_from_sockaddr(&id, from);

    const uint64_t now = now_usecs();

    RtpStream *stream =
        ov_dict_get(self->codec.codecs, (void *)(intptr_t)ssrc);

    if (stream && sender_id_equal(&stream->sender, &id)) {
        stream->last_frame_usecs = now;
        return FRAME_OF_STREAM;
    }

    if (stream && (stream->last_frame_usecs + STREAM_TAKEOVER_USECS > now))
        return FRAME_OF_ANOTHER_SENDER;

    /* The budget is checked first (no stream is given up for a frame the
     * budget refuses), but charged only once the stream is there: a frame
     * refused for want of room (make_room_for_stream) costs nothing */
    if (!new_stream_allowed(self, &id, now, false)) return FRAME_DROPPED;

    /* A takeover replaces the old stream only once the new one is there: a
     * new stream refused (no room, out of memory) leaves the old one */
    RtpStream *created = rtp_stream_create(self, ssrc, &id, NULL != stream);
    if (!created) return FRAME_DROPPED;

    created->last_frame_usecs = now;

    // (with each word of somebody in two merged loops: no more than debug)
    if (stream)
        ov_log_debug("Mixer %s: SSRC %" PRIu32 " taken over by another sender",
                    self->name ? self->name : "-", ssrc);

    new_stream_allowed(self, &id, now, true);
    return FRAME_OF_STREAM;
}

/*----------------------------------------------------------------------------*/

/* FNV-1a */
static uint64_t payload_hash(const ov_rtp_frame *frame) {

    uint64_t hash = UINT64_C(14695981039346656037);

    for (size_t i = 0; i < frame->expanded.payload.length; ++i) {
        hash ^= frame->expanded.payload.data[i];
        hash *= UINT64_C(1099511628211);
    }

    return hash;
}

/*----------------------------------------------------------------------------*/

static bool same_audio(const ov_rtp_frame *a, const ov_rtp_frame *b) {

    return (a->expanded.timestamp == b->expanded.timestamp) &&
           (a->expanded.payload.length == b->expanded.payload.length) &&
           ((0 == a->expanded.payload.length) ||
            (0 == memcmp(a->expanded.payload.data, b->expanded.payload.data,
                         a->expanded.payload.length)));
}

/*----------------------------------------------------------------------------*/

typedef enum {

    FOREIGN_FRAME, // of somebody else
    FOREIGN_COPY,  // of a frame which is buffered
    FOREIGN_EARLY  // the frame of the stream may still come

} foreign_result;

/* Who talks in one of two merged loops arrives in the other one from the
 * address of the merge service. If this is another host, its frames are not
 * mixed - but the listener hears this loop as well, maybe louder: without, who
 * had muted the loop of the talker did not hear him in the other one.
 *
 * Nothing of the frame is taken. Its volume is the one the listener set for
 * the loop it came from, and it counts only if the frame is the one of the
 * stream, octet by octet: nobody gets louder than he is in this loop.
 *
 * @returns FOREIGN_EARLY if there is nothing to compare the frame with yet: it
 *          may be a copy, which is no reason to warn of another sender */
static foreign_result raise_volume(ov_mixer_core *self,
                                   const ov_rtp_frame *foreign, uint8_t volume) {

    const uint32_t ssrc = foreign->expanded.ssrc;
    const uint16_t sequence_number = foreign->expanded.sequence_number;

    ov_rtp_frame *frame =
        ov_rtp_frame_buffer_find(self->frame_buffer, ssrc, sequence_number);

    if (frame) {

        if (!same_audio(frame, foreign)) return FOREIGN_FRAME;

        if (frame->expanded.payload_type < volume)
            set_frame_volume(frame, volume);

        return FOREIGN_COPY;
    }

    /* The sockets of the loops are not read in the order the frames arrived:
     * the one of the stream may come next */
    RtpStream *stream =
        ov_dict_get(self->codec.codecs, (void *)(intptr_t)ssrc);

    if (!stream) return FOREIGN_FRAME;

    EarlyCopy *copy = &stream->early.copies[stream->early.next];
    stream->early.next = (stream->early.next + 1) % EARLY_COPIES_MAX;

    /* Nobody came for the one which was here: a sender of its own, with frames
     * the stream never has */
    const bool unclaimed = copy->used;

    if (!copy->used) ++stream->early.count;

    *copy = (EarlyCopy){
        .used = true,
        .volume = volume,
        .sequence_number = sequence_number,
        .timestamp = foreign->expanded.timestamp,
        .hash = payload_hash(foreign),
    };

    return unclaimed ? FOREIGN_FRAME : FOREIGN_EARLY;
}

/*----------------------------------------------------------------------------*/

/* Copies of other senders came first: the loudest one counts */
static void take_early_volume(ov_mixer_core *self, ov_rtp_frame *frame) {

    RtpStream *stream = ov_dict_get(
        self->codec.codecs, (void *)(intptr_t)frame->expanded.ssrc);

    if (!stream || (0 == stream->early.count)) return;

    for (size_t i = 0; i < EARLY_COPIES_MAX; ++i) {

        EarlyCopy *copy = &stream->early.copies[i];

        if (!copy->used ||
            (copy->sequence_number != frame->expanded.sequence_number))
            continue;

        copy->used = false;
        --stream->early.count;

        if ((copy->volume > frame->expanded.payload_type) &&
            (copy->timestamp == frame->expanded.timestamp) &&
            (copy->hash == payload_hash(frame)))
            set_frame_volume(frame, copy->volume);
    }
}

/*----------------------------------------------------------------------------*/

/* The slot of ssrc, or the free one it belongs to. There is always a free
 * one (ov_mixer_core_set_ignored). */
static size_t ignored_slot(const uint32_t *slots, size_t mask, uint32_t ssrc) {

    size_t slot = ((ssrc * UINT32_C(2654435769)) >> 16) & mask;

    while ((0 != slots[slot]) && (ssrc != slots[slot]))
        slot = (slot + 1) & mask;

    return slot;
}

/*----------------------------------------------------------------------------*/

static bool is_ignored(const ov_mixer_core *self, uint32_t ssrc) {

    if (!self->ignored.slots || (0 == ssrc))
        return false;

    return ssrc ==
           self->ignored.slots[ignored_slot(self->ignored.slots,
                                            self->ignored.mask, ssrc)];
}

/*----------------------------------------------------------------------------*/

static void cb_io_multicast(void *userdata, const ov_mc_loop_data *data,
                            const uint8_t *buffer, size_t bytes,
                            const ov_socket_data *remote) {

    ov_mixer_core *mixer = ov_mixer_core_cast(userdata);
    if (!mixer || !data || !buffer || (bytes < 2) || !remote)
        return;

    /* The timer could not be set at the last mix (no file descriptor left): it
     * was never tried again, the mixer stayed silent */
    if ((OV_TIMER_INVALID == mixer->mix_timer) && set_mix_timer(mixer))
        ov_log_info("Mixer %s: mixing again", mixer->name ? mixer->name : "-");

    /* RTCP (RFC 5761 multiplexed packet types 192 to 223) is not used */
    if ((buffer[1] >= 192) && (buffer[1] <= 223))
        return;

    ov_rtp_frame *frame = ov_rtp_frame_decode(buffer, bytes);
    if (!frame)
        return;

    /* kind of a hack to transport volume internaly within the RTP stream
     * set the volume (0 to 100) as the payload type */

    set_frame_volume(frame, data->volume);

    /* Echo cancelation == ignore all incoming frames with the SSRC
     * of the forward destination configured (none without a forward: the
     * mix may go to pcm only). */

    if ((0 != mixer->forward.ssrc) &&
        (frame->expanded.ssrc == mixer->forward.ssrc))
        goto done;

    if (is_ignored(mixer, frame->expanded.ssrc))
        goto done;

    if (mixer->filter.accept &&
        !mixer->filter.accept(mixer->filter.userdata, frame->expanded.ssrc))
        goto done;

    switch (stream_for_frame(mixer, frame->expanded.ssrc, &remote->sa)) {

    case FRAME_OF_STREAM:
        break;

    case FRAME_OF_ANOTHER_SENDER:

        if (FOREIGN_FRAME == raise_volume(mixer, frame, data->volume))
            log_foreign_frame(mixer, frame->expanded.ssrc, now_usecs());
        goto done;

    case FRAME_DROPPED:
    default:
        goto done;
    }

    /* Who talks within several loops sends the same frame to each of them. It
     * is mixed once, as loud as in the loudest loop: the volume of the loop
     * which came first was used, so one muted could mute the others. */
    ov_rtp_frame *copy = ov_rtp_frame_buffer_find(
        mixer->frame_buffer, frame->expanded.ssrc,
        frame->expanded.sequence_number);

    if (copy) {

        if (copy->expanded.payload_type < data->volume)
            set_frame_volume(copy, data->volume);

        goto done;
    }

    take_early_volume(mixer, frame);
    frame = ov_rtp_frame_buffer_add(mixer->frame_buffer, frame);

done:

    frame = ov_rtp_frame_free(frame);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STREAMS - one decoder per SSRC
 *
 *      ------------------------------------------------------------------------
 */

static RtpStream *rtp_stream_free(RtpStream *entry) {

    if (0 != entry) {
        entry->codec = ov_codec_free(entry->codec);
        entry->agc = ov_pcm_agc_free(entry->agc);
        free(entry->pending);
        return ov_free(entry);
    }

    return entry;
}

/*----------------------------------------------------------------------------*/

static void *rtp_stream_free_void(void *rtp_stream) {

    return (void *)rtp_stream_free(rtp_stream);
}

/*----------------------------------------------------------------------------*/

static bool count_stream_of_holder(const void *key, void *value,
                                   void *data) {

    ov_mixer_core *self = data;
    RtpStream *stream = value;
    if (!stream) return true;

    if (self->holders.skip && (self->holders.skip_key == (intptr_t)key))
        return true;

    size_t i = 0;
    for (; i < self->holders.count; ++i) {

        if (sender_id_equal(&stream->sender, &self->holders.of[i].id)) break;
    }

    if (i == self->holders.count) {

        // each holder holds a stream, there are no more holders than streams
        if (i >= OV_MIXER_CORE_MAX_STREAMS) return true;

        self->holders.of[i] = (stream_holder){
            .id = stream->sender,
            .oldest_secs = stream->last_used_secs,
            .oldest_key = (intptr_t)key,
        };

        ++self->holders.count;
    }

    stream_holder *holder = &self->holders.of[i];
    ++holder->count;

    if (stream->last_used_secs < holder->oldest_secs) {

        holder->oldest_secs = stream->last_used_secs;
        holder->oldest_key = (intptr_t)key;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Each SSRC gets a decoder, which is dropped once unused for
 * STREAM_LIFETIME_SECS, and at most MAX_NEW_STREAMS are new within
 * NEW_STREAMS_WINDOW_USECS: else senders of new SSRCs took any memory.
 *
 * At most OV_MIXER_CORE_MAX_STREAMS are kept, and at most
 * limit.streams_per_sender of one sender address. A sender at its share
 * replaces its own stream unused longest, if that is idle for
 * STREAM_IDLE_SECS. At the limit of all streams the one unused longest is
 * replaced if idle, else the sender holding most streams gives up its stream
 * unused longest - if it holds more than the new sender would. So a flood of
 * SSRCs of one sender does not lock out other senders. */
/* (Tests: the stream is not created, as if out of memory) */
static bool g_test_stream_create_fails = false;

/* The room is only chosen: with *evict, *key is the stream to be given up
 * for it, which is done once the new stream is there - a stream which could
 * not be created costs no other one. */
static bool make_room_for_stream(ov_mixer_core *self, const sender_id *from,
                                 uint64_t now, const intptr_t *replace,
                                 bool *evict, intptr_t *key) {

    *evict = false;

    size_t streams = ov_dict_count(self->codec.codecs);
    size_t share = self->config.mixer.limit.streams_per_sender;

    // the stream replaced makes room as if it was gone already
    if (replace && (streams > 0)) --streams;

    if (streams < share) return true;

    self->holders.count = 0;
    self->holders.skip = (NULL != replace);
    self->holders.skip_key = replace ? *replace : 0;
    ov_dict_for_each(self->codec.codecs, self, count_stream_of_holder);
    self->holders.skip = false;

    const stream_holder *own = NULL;
    const stream_holder *oldest = NULL;
    const stream_holder *top = NULL;

    for (size_t i = 0; i < self->holders.count; ++i) {

        const stream_holder *holder = &self->holders.of[i];

        if (sender_id_equal(&holder->id, from)) own = holder;

        if (!oldest || (holder->oldest_secs < oldest->oldest_secs))
            oldest = holder;

        if (!top || (holder->count > top->count)) top = holder;
    }

    size_t own_count = own ? own->count : 0;
    const stream_holder *drop = NULL;

    if (own && (own_count >= share)) {

        if (own->oldest_secs + STREAM_IDLE_SECS > now) return false;
        drop = own;

    } else if (streams < OV_MIXER_CORE_MAX_STREAMS) {

        return true;

    } else if (!oldest) {

        return false;

    } else if (oldest->oldest_secs + STREAM_IDLE_SECS <= now) {

        drop = oldest;

    } else if (top->count > own_count + 1) {

        drop = top;

    } else {

        return false;
    }

    *evict = true;
    *key = drop->oldest_key;
    return true;
}

/*----------------------------------------------------------------------------*/

/* `from` NULL: the sender is not known, the stream counts for the pseudo
 * sender {0} */
/* With takeover, a stream of the SSRC there is replaced by a new one of
 * `from` - only once that is created: else the old one stays. */
static RtpStream *rtp_stream_create(ov_mixer_core *self, uint32_t ssrc,
                                    const sender_id *from, bool takeover) {

    intptr_t key = ssrc;
    uint64_t now = now_secs();

    RtpStream *stream = ov_dict_get(self->codec.codecs, (void *)key);
    if (takeover) stream = NULL;

    if (!stream) {

        sender_id unknown = {0};
        if (!from) from = &unknown;

        bool evict = false;
        intptr_t evict_key = 0;

        if (!make_room_for_stream(self, from, now, takeover ? &key : NULL,
                                  &evict, &evict_key))
            return NULL;

        stream = g_test_stream_create_fails ? NULL
                                            : calloc(1, sizeof(RtpStream));
        if (!stream)
            return NULL;

        stream->volume = -1;
        stream->ssrc = ssrc;
        stream->sender = *from;
        stream->codec = ov_codec_factory_get_codec(self->codec.factory,
                                                   ov_codec_opus_id(), ssrc, 0);

        /* ov_dict_set frees a stream of the key replaced (takeover); the
         * stream to be given up is another one (it did not count) */
        if (!stream->codec ||
            !ov_dict_set(self->codec.codecs, (void *)key, stream, 0)) {
            stream = rtp_stream_free(stream);
            return NULL;
        }

        if (evict && (evict_key != key))
            ov_dict_del(self->codec.codecs, (void *)evict_key);
    }

    stream->last_used_secs = now;
    return stream;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    uint64_t now;
    intptr_t *keys;
    size_t max;
    size_t found;

} gc_args;

/*----------------------------------------------------------------------------*/

static bool collect_stale_stream(const void *key, void *value, void *data) {

    gc_args *args = data;
    RtpStream *stream = value;

    if (stream && (args->found < args->max) &&
        (stream->last_used_secs + STREAM_LIFETIME_SECS <= args->now)) {

        args->keys[args->found++] = (intptr_t)key;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void codec_gc_run(ov_mixer_core *self) {

    int64_t count = ov_dict_count(self->codec.codecs);
    if (count <= 0)
        return;

    gc_args args = {.now = now_secs(),
                    .keys = calloc((size_t)count, sizeof(intptr_t)),
                    .max = (size_t)count};

    if (!args.keys)
        return;

    ov_dict_for_each(self->codec.codecs, &args, collect_stale_stream);

    for (size_t i = 0; i < args.found; ++i) {
        ov_dict_del(self->codec.codecs, (void *)args.keys[i]);
    }

    if (0 < args.found)
        ov_log_debug("Mixer %s: dropped %zu unused streams",
                     self->name ? self->name : "-", args.found);

    free(args.keys);
}

/*----------------------------------------------------------------------------*/

static void run_gc_if_required(ov_mixer_core *self) {

    if (++self->codec.gc_cycle >= GC_INTERVAL_TICKS) {
        self->codec.gc_cycle = 0;
        codec_gc_run(self);
    }
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DECODING
 *
 *      ------------------------------------------------------------------------
 */

static ov_frame_data *frame_data_create(ov_rtp_frame_expansion const *frame,
                                        ov_buffer *pcm32) {

    if (!pcm32)
        return NULL;

    ov_frame_data *data = ov_frame_data_create();

    if (!data) {
        pcm32 = ov_buffer_free(pcm32);
        return NULL;
    }

    data->pcm16s_32bit = pcm32;
    data->ssid = frame->ssrc;
    data->sequence_number = frame->sequence_number;
    data->timestamp = frame->timestamp;
    data->payload_type = frame->payload_type;
    data->num_samples = pcm32->length / sizeof(int32_t);

    return data;
}

/*----------------------------------------------------------------------------*/

/* The agc of the stream, created with its first frame after the config was
 * set. NULL if it is not enabled. */
static ov_pcm_agc *stream_agc(ov_mixer_core *self, RtpStream *stream) {

    if (!stream->agc && self->config.mixer.agc.enabled)
        stream->agc =
            ov_pcm_agc_create(self->config.mixer.agc, OV_DEFAULT_SAMPLERATE, 1);

    return stream->agc;
}

/*----------------------------------------------------------------------------*/

/* Changes of the volume are faded within the frame, they clicked. */
static void apply_volume(int32_t *pcm, size_t samples, double start,
                         double end) {

    if ((0 == samples) || !isfinite(start) || !isfinite(end)) {
        return;
    }

    double step = (end - start) / (double)samples;

    for (size_t i = 0; i < samples; ++i) {
        double scaled = (double)pcm[i] * (start + (double)(i + 1) * step);
        if (!isfinite(scaled)) {
            pcm[i] = 0;
        } else if (scaled >= (double)INT32_MAX) {
            pcm[i] = INT32_MAX;
        } else if (scaled <= (double)INT32_MIN) {
            pcm[i] = INT32_MIN;
        } else {
            pcm[i] = (int32_t)lround(scaled);
        }
    }
}

/*----------------------------------------------------------------------------*/

/* First the level, then the volume: the agc measures what the speaker sent,
 * and does not work against the volume the user wants for the loop.
 *
 * @returns the PCM in 32 bit, NULL if the frame is not to be mixed */
static ov_buffer *level_and_volume(ov_mixer_core *self, RtpStream *stream,
                                   ov_buffer const *decoded, double volume) {

    const ov_mixer_config *config = &self->config.mixer;
    int16_t const *in = (int16_t const *)decoded->start;

    bool voice = true;

    if (config->incoming_vad) {

        ov_vad_parameters params = {0};

        if (!ov_pcm_16_get_audio_params(FRAME_SAMPLES, in, &params, NULL))
            return NULL;

        voice = ov_pcm_vad_detected(OV_DEFAULT_SAMPLERATE, params, config->vad);

        if (!voice && config->drop_no_va)
            return NULL;
    }

    ov_buffer *result = ov_buffer_create(FRAME_SAMPLES * sizeof(int32_t));
    if (!result)
        return NULL;

    result->length = FRAME_SAMPLES * sizeof(int32_t);
    int32_t *out = (int32_t *)result->start;

    ov_pcm_agc *agc = stream_agc(self, stream);

    /* Without voice the gain is kept: the agc would raise the noise of each
     * pause up to the level of speech */
    bool ok = (agc && voice)
                  ? ov_pcm_agc_process_16_to_32(agc, FRAME_SAMPLES, in, out)
                  : ov_pcm_16_scale_to_32_bare(FRAME_SAMPLES, in, out,
                                               ov_pcm_agc_get_gain_linear(agc));

    if (!ok) {
        ov_log_error("Scaling of incoming PCM failed");
        return ov_buffer_free(result);
    }

    apply_volume(out, FRAME_SAMPLES,
                 (stream->volume < 0) ? volume : stream->volume, volume);
    stream->volume = volume;

    return result;
}

/*----------------------------------------------------------------------------*/

/* Append PCM of mixer->decoded to what is pending of the stream */
static bool add_decoded(ov_mixer_core *mixer, RtpStream *stream,
                        size_t samples) {

    if (!stream->pending) {

        stream->pending = calloc(PENDING_MAX_SAMPLES, sizeof(int16_t));
        if (!stream->pending)
            return false;
    }

    /* At most one frame and one mix are pending: a stream which came faster
     * than it was mixed (jitter, or the clock of the sender) would be
     * delayed more and more. The oldest PCM is dropped. */
    size_t keep = OV_MAX(samples, (size_t)FRAME_SAMPLES) + FRAME_SAMPLES;
    keep = (keep > samples) ? keep - samples : 0;

    if (stream->pending_samples > keep) {

        size_t drop = stream->pending_samples - keep;
        memmove(stream->pending, stream->pending + drop,
                keep * sizeof(int16_t));
        stream->pending_samples = keep;
    }

    memcpy(stream->pending + stream->pending_samples, mixer->decoded,
           samples * sizeof(int16_t));
    stream->pending_samples += samples;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Decodes the frame and appends its PCM to what is pending of its stream.
 *
 * @returns false if nothing was added */
static bool decode_frame(ov_mixer_core *mixer, RtpStream *stream,
                         ov_rtp_frame const *frame) {

    if (0 == frame->expanded.payload.length)
        return false;

    /* Not heard, and not before: not decoded */
    if ((0 == frame->expanded.payload_type) && (0 >= stream->volume)) {
        stream->volume = 0;
        stream->pending_samples = 0;
        stream->heard = false;
        return false;
    }

    int32_t bytes = ov_codec_decode(
        stream->codec, frame->expanded.sequence_number,
        frame->expanded.payload.data, frame->expanded.payload.length,
        (uint8_t *)mixer->decoded, sizeof(mixer->decoded));

    if ((0 >= bytes) || (0 != bytes % sizeof(int16_t))) {

        if (!stream->undecodable_logged)
            ov_log_warning("Mixer %s: frames of SSRC %" PRIu32
                           " cannot be decoded, they are not mixed",
                           mixer->name ? mixer->name : "-", stream->ssrc);

        stream->undecodable_logged = true;
        return false;
    }

    if (!add_decoded(mixer, stream, (size_t)bytes / sizeof(int16_t)))
        return false;

    stream->pending_volume = frame->expanded.payload_type;
    stream->pending_sequence_number = frame->expanded.sequence_number;
    stream->pending_timestamp = frame->expanded.timestamp;
    stream->heard = (0 < frame->expanded.payload_type);
    stream->concealed = 0;

    return true;
}


/*----------------------------------------------------------------------------*/

/* The next FRAME_SAMPLES pending of the stream, levelled and with the volume
 * of the frame they came from. NULL if less is pending. */
static ov_frame_data *take_pending(ov_mixer_core *mixer, RtpStream *stream) {

    if (stream->pending_samples < FRAME_SAMPLES)
        return NULL;

    ov_buffer *pcm = ov_buffer_create(FRAME_SAMPLES * sizeof(int16_t));
    if (!pcm)
        return NULL;

    memcpy(pcm->start, stream->pending, FRAME_SAMPLES * sizeof(int16_t));
    pcm->length = FRAME_SAMPLES * sizeof(int16_t);

    stream->pending_samples -= FRAME_SAMPLES;
    memmove(stream->pending, stream->pending + FRAME_SAMPLES,
            stream->pending_samples * sizeof(int16_t));

    ov_rtp_frame_expansion source = {
        .ssrc = stream->ssrc,
        .sequence_number = stream->pending_sequence_number,
        .timestamp = stream->pending_timestamp,
        .payload_type = stream->pending_volume,
    };

    /* Scale volume to percent */
    double volume = stream->pending_volume / 100.0;

    if (1 < stream->concealed)
        volume *= (double)(CONCEALED_MAX - stream->concealed) /
                  (CONCEALED_MAX - 1);

    ov_frame_data *data = frame_data_create(
        &source, level_and_volume(mixer, stream, pcm, volume));

    pcm = ov_buffer_free(pcm);

    // faded out: whoever talks again later is not faded in
    if (CONCEALED_MAX <= stream->concealed)
        stream->volume = -1;

    return data;
}

/*----------------------------------------------------------------------------*/

/* Nothing of a stream which was heard is there for this mix: its frame is lost
 * or late, or the speaker stopped. Without, there was a gap with hard edges.
 *
 * A lost frame has its follower in the buffer, which waits for this (see
 * hold_gaps). If the frame is just late it is played with the next mix. */
static bool conceal(ov_mixer_core *mixer, RtpStream *stream) {

    if (!stream->heard || (CONCEALED_MAX <= stream->concealed))
        return false;

    // enough for this mix is there: nothing to conceal
    if (FRAME_SAMPLES <= stream->pending_samples)
        return false;

    // the ones before were concealed already
    const uint16_t lost = (uint16_t)(stream->pending_sequence_number + 1 +
                                     stream->concealed);

    const ov_rtp_frame *next =
        ov_rtp_frame_buffer_find(mixer->frame_buffer, stream->ssrc,
                                 (uint16_t)(lost + 1));

    int32_t bytes = -1;

    if (next)
        bytes = ov_codec_opus_decode_lost(
            stream->codec, lost, next->expanded.payload.data,
            next->expanded.payload.length, (uint8_t *)mixer->decoded,
            sizeof(mixer->decoded));

    if (0 >= bytes)
        bytes = ov_codec_decode(stream->codec, lost, NULL, 0,
                                (uint8_t *)mixer->decoded,
                                sizeof(mixer->decoded));

    if (0 >= bytes) return false;

    size_t samples = (size_t)bytes / sizeof(int16_t);

    // shorter frames: as many as the mix needs
    while (samples + stream->pending_samples < FRAME_SAMPLES) {

        bytes = ov_codec_decode(
            stream->codec, lost, NULL, 0,
            (uint8_t *)(mixer->decoded + samples),
            sizeof(mixer->decoded) - samples * sizeof(int16_t));

        if (0 >= bytes) return false;
        samples += (size_t)bytes / sizeof(int16_t);
    }

    // not more than this mix needs: the next frame may be there by then
    if (samples + stream->pending_samples > FRAME_SAMPLES)
        samples = FRAME_SAMPLES - stream->pending_samples;

    if (!add_decoded(mixer, stream, samples)) return false;

    ++stream->concealed;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Only frames of 20 ms were mixed, others were silent. Now longer frames are
 * mixed in pieces of 20 ms over the next mixes, and for shorter ones the
 * frames following are taken from the buffer up to 20 ms. */
static ov_frame_data *frame_data_extract(ov_mixer_core *mixer,
                                         ov_rtp_frame *const frame) {

    if (!frame || (0 == frame->expanded.payload.length))
        return NULL;

    /* The stream was created when the frame came in. Without it, it was
     * replaced since: its frames are dropped, else they made room for it
     * again without the limits of its sender. */
    RtpStream *rtp_stream = ov_dict_get(
        mixer->codec.codecs, (void *)(intptr_t)frame->expanded.ssrc);
    if (!rtp_stream)
        return NULL;

    rtp_stream->last_used_secs = now_secs();

    rtp_stream->tick = mixer->ticks;

    /* Without, what is pending of a long frame before is mixed still */
    bool decoded = decode_frame(mixer, rtp_stream, frame);

    for (size_t i = 1; decoded && (i < FRAMES_PER_MIX_MAX) &&
                       (rtp_stream->pending_samples < FRAME_SAMPLES);
         ++i) {

        ov_rtp_frame *next = ov_rtp_frame_buffer_pop_frame(
            mixer->frame_buffer, frame->expanded.ssrc);

        if (!next)
            break;

        decoded = decode_frame(mixer, rtp_stream, next);
        next = ov_rtp_frame_free(next);
    }

    const bool enough = (FRAME_SAMPLES <= rtp_stream->pending_samples);

    ov_frame_data *data = take_pending(mixer, rtp_stream);

    /* A frame which cannot be decoded: concealed as one which is lost, else
     * there was a gap with hard edges (add_pending skips the stream, it had a
     * frame for this mix). A short one decoded waits for its follower. What was
     * there, but is not mixed for lack of voice (drop_no_va), is no gap. */
    if (!enough && !decoded && conceal(mixer, rtp_stream))
        data = take_pending(mixer, rtp_stream);

    return data;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    ov_mixer_core *mixer;
    ov_frame_data_list *list;
    size_t added;

} pending_args;

/* Streams without a frame now: the next piece of the last one if it was longer
 * than a mix, else it is concealed */
static bool add_pending(const void *key, void *value, void *data) {

    UNUSED(key);

    pending_args *args = data;
    RtpStream *stream = value;

    if (!stream || (stream->tick == args->mixer->ticks))
        return true;

    if ((stream->pending_samples < FRAME_SAMPLES) &&
        !conceal(args->mixer, stream))
        return true;

    ov_frame_data *frame_data = take_pending(args->mixer, stream);
    if (!frame_data)
        return true;

    ov_frame_data *old = ov_frame_data_list_push_data(args->list, frame_data);

    if (!old)
        ++args->added;

    old = ov_frame_data_free(old);
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      MIXING
 *
 *      ------------------------------------------------------------------------
 */

static double frame_energy(const ov_frame_data *frame) {

    const int32_t *pcm = (const int32_t *)frame->pcm16s_32bit->start;
    double energy = 0;

    for (size_t i = 0; i < FRAME_SAMPLES; i++)
        energy += (double)pcm[i] * (double)pcm[i];

    return energy;
}

/*----------------------------------------------------------------------------*/

/* Drop the quietest until `count` of the `used` frames are left */
static void keep_loudest(ov_frame_data_list *list, size_t used, size_t count) {

    double stack_energy[64] = {0};
    double *heap_energy = NULL;
    double *energy = stack_energy;

    if (list->capacity > (sizeof(stack_energy) / sizeof(stack_energy[0]))) {
        heap_energy = calloc(list->capacity, sizeof(double));
        if (!heap_energy) return; // all of them are mixed
        energy = heap_energy;
    }

    for (size_t i = 0; i < list->capacity; i++)
        if (list->frames[i]) energy[i] = frame_energy(list->frames[i]);

    for (; used > count; --used) {

        size_t quietest = list->capacity;

        for (size_t i = 0; i < list->capacity; i++)
            if (list->frames[i] && ((quietest == list->capacity) ||
                                    (energy[i] < energy[quietest])))
                quietest = i;

        if (quietest == list->capacity) break;
        list->frames[quietest] = ov_frame_data_free(list->frames[quietest]);
    }

    free(heap_energy);
}

/*----------------------------------------------------------------------------*/

/* With max_num_frames_to_mix the loudest are mixed: the first ones of the list
 * were, somebody who spoke was not heard for those who were silent. All of them
 * are decoded, as a decoder needs each frame of its stream. */
static void extract_frame_data(ov_mixer_core *self, ov_frame_data_list *list,
                               ov_list *frames) {

    size_t num_frames = 0;
    size_t max_num_frames = self->config.mixer.max_num_frames_to_mix;

    ++self->ticks;

    void *iter = frames ? frames->iter(frames) : NULL;

    while (iter) {

        void *vframe = NULL;
        iter = frames->next(frames, iter, &vframe);

        ov_frame_data *data = frame_data_extract(self, vframe);
        if (!data)
            continue;

        ov_frame_data *old = ov_frame_data_list_push_data(list, data);

        if (!old)
            ++num_frames;

        old = ov_frame_data_free(old);
    }

    pending_args args = {.mixer = self, .list = list};
    ov_dict_for_each(self->codec.codecs, &args, add_pending);
    num_frames += args.added;

    if ((0 != max_num_frames) && (num_frames > max_num_frames))
        keep_loudest(list, num_frames, max_num_frames);
}

/*----------------------------------------------------------------------------*/

/**
 * Input: list of pcm16s frames
 * Output: buffer containing pcm16s wrapped in pcm32s - the mixed pcm, NULL
 * if there was no frame
 */
static ov_buffer *mix(ov_mixer_core *self, ov_frame_data_list const *list) {

    size_t const length_bytes = FRAME_SAMPLES * sizeof(int32_t);
    size_t mixed = 0;

    ov_buffer *result = ov_buffer_create(length_bytes);
    if (!result)
        goto error;

    memset(result->start, 0, result->capacity);
    result->length = length_bytes;

    for (size_t i = 0; list->capacity > i; ++i) {

        ov_frame_data *frame = list->frames[i];

        if (!frame || !frame->pcm16s_32bit ||
            (length_bytes != frame->pcm16s_32bit->length))
            continue;

        if (!ov_pcm_32_add(FRAME_SAMPLES, (int32_t *)result->start,
                           (int32_t *)frame->pcm16s_32bit->start))
            goto error;

        ++mixed;
    }

    if (0 == mixed) {
        self->mix_scale = 0;
        goto error;
    }

    if (self->config.mixer.normalize_mixing_result_by_square_root) {

        /* Faded: the others became quieter at once with each one who began to
         * talk */
        const double scale = 1.0 / sqrt((double)mixed);

        apply_volume((int32_t *)result->start, FRAME_SAMPLES,
                     (0 < self->mix_scale) ? self->mix_scale : scale, scale);
        self->mix_scale = scale;
    }

    return result;

error:
    return ov_buffer_free(result);
}

/*----------------------------------------------------------------------------*/

static ov_buffer *mix_frames(ov_mixer_core *self, ov_list *frames_list,
                             ov_frame_data_list **used_frames) {

    /* Streams without a frame now may have PCM pending */
    int64_t streams = ov_dict_count(self->codec.codecs);
    size_t num_frames =
        ov_list_count(frames_list) + (size_t)((0 < streams) ? streams : 0);

    if (0 == num_frames)
        return NULL;

    ov_frame_data_list *list = ov_frame_data_list_create(num_frames);
    if (!list)
        return NULL;

    *used_frames = list;

    extract_frame_data(self, list, frames_list);

    return mix(self, list);
}

/*----------------------------------------------------------------------------*/

static ov_buffer *get_comfort_noise(ov_mixer_core *self) {

    if (!self->config.mixer.rtp_keepalive || !self->comfort_noise_32bit)
        return NULL;

    const size_t bytes = FRAME_SAMPLES * sizeof(int32_t);
    const ov_buffer *noise = self->comfort_noise_32bit;

    if (self->comfort_noise_pos + bytes > noise->length)
        self->comfort_noise_pos = 0;

    if (bytes > noise->length)
        return NULL;

    ov_buffer *out = ov_buffer_create(bytes);
    if (!out)
        return NULL;

    memcpy(out->start, noise->start + self->comfort_noise_pos, bytes);
    out->length = bytes;

    self->comfort_noise_pos += bytes;
    return out;
}

/*----------------------------------------------------------------------------*/

/* The mix was clipped hard at the 16 bit full scale. Beyond 3/4 of it, it is
 * compressed smoothly now. */
static ov_rtp_frame *encode_frame(ov_frame_data const *frame_data,
                                  ov_codec *codec) {

    if (!codec || !frame_data->pcm16s_32bit)
        return NULL;

    return ov_frame_data_encode_with_limiter(frame_data, codec,
                                             ov_pcm_32_compress_to_16);
}

/*----------------------------------------------------------------------------*/

static bool forward_mixed_frame_to_destination(ov_mixer_core *mixer,
                                               ov_rtp_frame *out) {

    if (!mixer || !out || (-1 == mixer->socket) || (0 == mixer->dest_len))
        return false;

    /* Set the payload type of the forward, keep the marker bit. The marker
     * was set each 100 frames - it marks the start of a talkspurt. */

    out->bytes.data[1] =
        (out->bytes.data[1] & 0x80) | (0x7f & mixer->forward.payload_type);

    ssize_t bytes = sendto(mixer->socket, out->bytes.data, out->bytes.length, 0,
                           (struct sockaddr *)&mixer->dest, mixer->dest_len);

    return (-1 != bytes);
}

/*----------------------------------------------------------------------------*/

/* The mix limited to 16 bit as for the encoder. @returns false without pcm */
static bool hand_pcm(ov_mixer_core *mixer, const ov_buffer *mixed,
                     bool marked) {

    if (!mixer->sink.pcm)
        return false;

    int16_t pcm[FRAME_SAMPLES] = {0};
    size_t samples = mixed->length / sizeof(int32_t);
    if (samples > FRAME_SAMPLES)
        samples = FRAME_SAMPLES;

    if (!ov_pcm_32_compress_to_16(samples, (const int32_t *)mixed->start, pcm))
        return false;

    mixer->sink.pcm(mixer->sink.userdata, pcm, samples, marked);
    return true;
}

/*----------------------------------------------------------------------------*/

static void process_frames(ov_mixer_core *mixer, ov_list *frames) {

    ov_buffer *mixed_payload = NULL;
    ov_frame_data_list *used_frames = NULL;
    ov_rtp_frame *encoded_frame = NULL;

    /* The time goes on within a pause: without, the receiver took the first
     * frames after it for late ones */
    const uint32_t timestamp = mixer->output.timestamp;
    mixer->output.timestamp += FRAME_SAMPLES;

    /* Nothing is decoded and mixed without a destination */

    const bool forward = (-1 != mixer->socket) && mixer->codec.encoder;

    if (!forward && !mixer->sink.pcm)
        goto finish;

    mixed_payload = mix_frames(mixer, frames, &used_frames);

    if (!mixed_payload)
        mixed_payload = get_comfort_noise(mixer);

    if (!mixed_payload) {

        // the next frame starts a talkspurt
        mixer->output.mark = true;
        goto finish;
    }

    ov_frame_data mixed_data = {

        .pcm16s_32bit = mixed_payload,
        .marked = mixer->output.mark,
        .sequence_number = mixer->output.sequence_number,
        .timestamp = timestamp,
        .payload_type = mixer->output.payload_type,
        .ssid = mixer->output.ssid,
        .num_samples = mixed_payload->length / sizeof(int32_t),

    };

    mixer->output.sequence_number += 1;

    bool handed = hand_pcm(mixer, mixed_payload, mixed_data.marked);

    if (forward) {
        encoded_frame = encode_frame(&mixed_data, mixer->codec.encoder);
        if (forward_mixed_frame_to_destination(mixer, encoded_frame))
            handed = true;
    }

    if (handed)
        mixer->output.mark = false;

finish:

    frames = frame_list_free(frames);
    encoded_frame = ov_rtp_frame_free(encoded_frame);
    mixed_payload = ov_buffer_free(mixed_payload);
    used_frames = ov_frame_data_list_free(used_frames);
}

/*----------------------------------------------------------------------------*/

static bool cb_mix(uint32_t id, void *data);

/* The timer was set to 20 ms after each mix: each was late by what the event
 * loop needed, so less than 50 frames a second were sent, and the buffers of
 * the senders filled up. Now each mix has its time, 20 ms after the former. */
static bool set_mix_timer(ov_mixer_core *self) {

    uint64_t now = ov_time_get_current_time_usecs();

    uint64_t next = self->next_mix_usecs + MIX_INTERVAL_USECS;

    if (next + MIX_LATE_MAX_USECS < now)
        next = now + MIX_INTERVAL_USECS;

    uint64_t wait = (next > now) ? next - now : 1;

    self->mix_timer =
        ov_event_loop_timer_set(self->config.loop, wait, self, cb_mix);

    if ((OV_TIMER_INVALID == self->mix_timer) &&
        (OV_TIMER_INVALID != self->spare_timer)) {

        ov_event_loop_timer_unset(self->config.loop, self->spare_timer, NULL);
        self->spare_timer = OV_TIMER_INVALID;

        self->mix_timer =
            ov_event_loop_timer_set(self->config.loop, wait, self, cb_mix);
    }

    if (OV_TIMER_INVALID == self->mix_timer)
        return false;

    /* Only now: it is tried again with each frame received, and the next mix
     * was moved by 20 ms each time, seconds into the future */
    self->next_mix_usecs = next;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool cb_spare(uint32_t id, void *data);

/* A timer which is there when the event loop has no other one for the next
 * mix (set_mix_timer), and which sets the mix timer if there was none: with
 * nobody talking no frame comes which does it. */
static void spare_timer_set(ov_mixer_core *self) {

    if (OV_TIMER_INVALID == self->spare_timer)
        self->spare_timer = ov_event_loop_timer_set(
            self->config.loop, SPARE_INTERVAL_USECS, self, cb_spare);
}

/*----------------------------------------------------------------------------*/

static bool cb_spare(uint32_t id, void *data) {

    UNUSED(id);

    ov_mixer_core *self = ov_mixer_core_cast(data);
    if (!self)
        return false;

    self->spare_timer = OV_TIMER_INVALID;

    if (OV_TIMER_INVALID == self->mix_timer)
        set_mix_timer(self);

    spare_timer_set(self);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool check_loop(const void *key, void *value, void *data) {

    UNUSED(data);

    if (key && value)
        ov_mixer_loop_check(value);

    return true;
}

/*----------------------------------------------------------------------------*/

/* Are the groups still joined? One system call each. */
static void check_loops_if_required(ov_mixer_core *self) {

    const uint64_t now = ov_time_get_current_time_usecs();

    if ((now >= self->loops_checked_usecs) &&
        (now - self->loops_checked_usecs < LOOPS_CHECK_INTERVAL_USECS))
        return;

    self->loops_checked_usecs = now;
    ov_dict_for_each(self->loops, NULL, check_loop);
}

/*----------------------------------------------------------------------------*/

static bool cb_mix(uint32_t id, void *data) {

    UNUSED(id);

    ov_mixer_core *mixer = ov_mixer_core_cast(data);
    if (!mixer)
        return false;

    // (the one which fired is gone, whether there is another one or not)
    mixer->mix_timer = OV_TIMER_INVALID;

    if (!set_mix_timer(mixer)) {
        ov_log_error("Mixer %s: failed to set the mix timer, tried again with "
                     "the next frame received",
                     mixer->name ? mixer->name : "-");
    }

    spare_timer_set(mixer);
    run_gc_if_required(mixer);

    ov_list *frame_list =
        ov_rtp_frame_buffer_get_current_frames(mixer->frame_buffer);

    /* without frames, comfort noise is sent */
    process_frames(mixer, frame_list);

    check_loops_if_required(mixer);

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CONFIGURATION
 *
 *      ------------------------------------------------------------------------
 */

/* 1 second: the same 20 ms again and again are no noise, but a tone of 50 Hz */
static ov_buffer *create_comfort_noise(int16_t max_amplitude) {

    ov_pcm_gen_config cfg = {
        .frame_length_usecs = 1000 * 1000,
        .sample_rate_hertz = OV_DEFAULT_SAMPLERATE,
    };

    ov_pcm_gen_white_noise wnoise = {
        .max_amplitude = max_amplitude,
    };

    ov_pcm_gen *generator = ov_pcm_gen_create(OV_WHITE_NOISE, cfg, &wnoise);
    ov_buffer *buf = ov_pcm_gen_generate_frame(generator);

    generator = ov_pcm_gen_free(generator);

    if (0 == buf) {
        ov_log_error("Could not create comfort noise");
        return 0;
    }

    size_t num_samples = buf->length / sizeof(int16_t);

    ov_buffer *buf32 = ov_buffer_create(num_samples * sizeof(int32_t));

    if (0 == buf32) {
        ov_buffer_free(buf);
        return 0;
    }

    // The buffer now contains PCM16s, we need to convert into
    // PCM16s wrapped in 32bits per sample

    ov_pcm_16_scale_to_32(num_samples, (int16_t const *)buf->start,
                          (int32_t *)buf32->start, 1.0, 0, 0);

    buf = ov_buffer_free(buf);

    buf32->length = num_samples * sizeof(int32_t);

    return buf32;
}

/*----------------------------------------------------------------------------*/

static uint16_t get_max_amplitude(double level_db) {

    // Remember: Weird engineers decided it would be great to have
    // 10 dB in power equal 20 dB in levels...
    double factor = ov_utils_db_to_factor(level_db / 2.0);

    /* The result is kept as int16_t - levels above 0 dB would not fit,
     * and the generator refuses them */
    double level = round(INT16_MAX * factor);

    if (!(level > 0)) {
        return 0;
    }

    if (level > INT16_MAX) {
        return INT16_MAX;
    }

    return (uint16_t)level;
}

/*----------------------------------------------------------------------------*/

static ov_mixer_config set_config_defaults(ov_mixer_config config) {

    ov_mixer_config out = (ov_mixer_config){

        .vad.powerlevel_density_threshold_db =
            OV_DEFAULT_POWERLEVEL_DENSITY_THRESHOLD_DB,
        .vad.zero_crossings_rate_threshold_hertz =
            OV_DEFAULT_ZERO_CROSSINGS_RATE_THRESHOLD_HZ,
        .samplerate_hz = OV_DEFAULT_SAMPLERATE,
        .comfort_noise_max_amplitude = OV_DEFAULT_COMFORT_NOISE_LEVEL_DB,
        .limit.frame_buffer_max = FRAME_BUFFER_DEFAULT,
        .limit.streams_per_sender = OV_MIXER_CORE_MAX_STREAMS};

    if (0 != config.vad.powerlevel_density_threshold_db)
        out.vad.powerlevel_density_threshold_db =
            config.vad.powerlevel_density_threshold_db;

    if (0 != config.vad.zero_crossings_rate_threshold_hertz)
        out.vad.zero_crossings_rate_threshold_hertz =
            config.vad.zero_crossings_rate_threshold_hertz;

    /* Opus is decoded at 48 kHz, the mixer runs at it */
    if ((0 != config.samplerate_hz) &&
        (OV_DEFAULT_SAMPLERATE != config.samplerate_hz))
        ov_log_warning("Mixer runs at %i Hz, samplerate %" PRIu64 " ignored",
                       OV_DEFAULT_SAMPLERATE, config.samplerate_hz);

    if (0 != config.comfort_noise_max_amplitude)
        out.comfort_noise_max_amplitude = config.comfort_noise_max_amplitude;

    out.max_num_frames_to_mix = config.max_num_frames_to_mix;

    /* The limit was not copied: always 10 */
    if (0 != config.limit.frame_buffer_max)
        out.limit.frame_buffer_max = config.limit.frame_buffer_max;

    if (out.limit.frame_buffer_max > FRAME_BUFFER_MAX)
        out.limit.frame_buffer_max = FRAME_BUFFER_MAX;

    /* One sender may hold all streams unless limited: the ice proxy sends
     * the streams of all its clients from one address */
    if ((0 != config.limit.streams_per_sender) &&
        (config.limit.streams_per_sender < OV_MIXER_CORE_MAX_STREAMS))
        out.limit.streams_per_sender = config.limit.streams_per_sender;

    out.agc = config.agc;
    out.agc.soft_limiter = true; // the mix is (ov_pcm_32_compress_to_16)

    out.incoming_vad = config.incoming_vad;

    /* Was not copied: frames without voice were never dropped */
    out.drop_no_va = config.drop_no_va;

    out.normalize_input = config.normalize_input;
    out.rtp_keepalive = config.rtp_keepalive;
    out.normalize_mixing_result_by_square_root =
        config.normalize_mixing_result_by_square_root;

    out.comfort_noise_max_amplitude =
        (int16_t)get_max_amplitude(out.comfort_noise_max_amplitude);

    return out;
}

/*----------------------------------------------------------------------------*/

/* Before set_config_defaults: a level above 0 dB was full scale noise */
static bool noise_config_valid(ov_mixer_config config) {

    if (config.comfort_noise_max_amplitude <= 0) return true;

    ov_log_error("Mixer: comfort noise above 0 dB (%i)",
                 config.comfort_noise_max_amplitude);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool agc_config_valid(ov_mixer_config config) {

    if (!config.agc.enabled || ov_pcm_agc_config_valid(config.agc))
        return true;

    ov_log_error("Mixer: invalid agc config, target level %f dBFS",
                 config.agc.target_level_dbfs);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool drop_agc(const void *key, void *value, void *data) {

    UNUSED(key);
    UNUSED(data);

    RtpStream *stream = value;
    if (stream)
        stream->agc = ov_pcm_agc_free(stream->agc);

    return true;
}

/*----------------------------------------------------------------------------*/

static ov_rtp_frame_buffer *create_frame_buffer(size_t frames) {

    return ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = frames,
        .hold_gaps = CONCEALED_MAX,
        .prebuffer = PREBUFFERED});
}

/*----------------------------------------------------------------------------*/

/* Closed, the socket stayed with the event loop, pointing to the mixer */
static void close_forward(ov_mixer_core *self) {

    if (-1 != self->socket) {
        ov_event_loop_unset(self->config.loop, self->socket, NULL);
        close(self->socket);
        self->socket = -1;
    }

    self->codec.encoder = ov_codec_free(self->codec.encoder);
    self->forward = (ov_mixer_forward){0};
    self->local = (ov_socket_data){0};
    self->dest = (struct sockaddr_storage){0};
    self->dest_len = 0;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static void core_free(ov_mixer_core *self);

/*----------------------------------------------------------------------------*/

ov_mixer_core *ov_mixer_core_create(ov_mixer_core_config config) {

    ov_mixer_core *mixer = NULL;

    if (0 == config.loop)
        goto error;

    if (!noise_config_valid(config.mixer))
        goto error;

    config.mixer = set_config_defaults(config.mixer);

    if (!agc_config_valid(config.mixer))
        goto error;

    mixer = calloc(1, sizeof(ov_mixer_core));
    if (!mixer)
        goto error;

    mixer->magic_bytes = OV_MIXER_CORE_MAGIC_BYTES;
    mixer->config = config;
    mixer->output.mark = true;
    mixer->socket = -1;
    mixer->mix_timer = OV_TIMER_INVALID;
    mixer->spare_timer = OV_TIMER_INVALID;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = ov_mixer_loop_free_void;

    mixer->loops = ov_dict_create(d_config);
    if (!mixer->loops)
        goto error;

    mixer->frame_buffer = create_frame_buffer(config.mixer.limit.frame_buffer_max);
    if (!mixer->frame_buffer)
        goto error;

    mixer->codec.factory = ov_codec_factory_create_standard();
    if (!mixer->codec.factory)
        goto error;

    d_config = ov_dict_intptr_key_config(255);
    d_config.value.data_function.free = rtp_stream_free_void;
    mixer->codec.codecs = ov_dict_create(d_config);
    if (!mixer->codec.codecs)
        goto error;

    mixer->comfort_noise_32bit = create_comfort_noise(
        config.mixer.comfort_noise_max_amplitude);
    if (!mixer->comfort_noise_32bit)
        goto error;

    /* Set last: on errors before, the timer called the freed mixer */
    mixer->next_mix_usecs = ov_time_get_current_time_usecs();

    if (!set_mix_timer(mixer))
        goto error;

    return mixer;

error:
    if (mixer)
        core_free(mixer);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool config_equal(const ov_mixer_config *a, const ov_mixer_config *b) {

    return (a->vad.zero_crossings_rate_threshold_hertz ==
            b->vad.zero_crossings_rate_threshold_hertz) &&
           (a->vad.powerlevel_density_threshold_db ==
            b->vad.powerlevel_density_threshold_db) &&
           (a->incoming_vad == b->incoming_vad) &&
           (a->drop_no_va == b->drop_no_va) &&
           (a->agc.enabled == b->agc.enabled) &&
           (a->agc.target_level_dbfs == b->agc.target_level_dbfs) &&
           (a->agc.min_gain_db == b->agc.min_gain_db) &&
           (a->agc.max_gain_db == b->agc.max_gain_db) &&
           (a->agc.noise_gate_dbfs == b->agc.noise_gate_dbfs) &&
           (a->agc.attack_ms == b->agc.attack_ms) &&
           (a->agc.release_ms == b->agc.release_ms) &&
           (a->agc.soft_limiter == b->agc.soft_limiter) &&
           (a->samplerate_hz == b->samplerate_hz) &&
           (a->comfort_noise_max_amplitude == b->comfort_noise_max_amplitude) &&
           (a->normalize_input == b->normalize_input) &&
           (a->rtp_keepalive == b->rtp_keepalive) &&
           (a->max_num_frames_to_mix == b->max_num_frames_to_mix) &&
           (a->normalize_mixing_result_by_square_root ==
            b->normalize_mixing_result_by_square_root) &&
           (a->limit.frame_buffer_max == b->limit.frame_buffer_max) &&
           (a->limit.streams_per_sender == b->limit.streams_per_sender);
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_core_reconfigure(ov_mixer_core *self, ov_mixer_config config) {

    ov_rtp_frame_buffer *buffer = NULL;

    if (!ov_mixer_core_cast(self))
        goto error;

    if (!noise_config_valid(config))
        goto error;

    config = set_config_defaults(config);

    if (!agc_config_valid(config))
        goto error;

    /* Sent again with each registration at the manager: nothing to interrupt
     * what is mixed for */
    if (config_equal(&config, &self->config.mixer))
        return true;

    if (config.limit.frame_buffer_max !=
        self->config.mixer.limit.frame_buffer_max) {

        buffer = create_frame_buffer(config.limit.frame_buffer_max);
        if (!buffer)
            goto error;
    }

    ov_buffer *comfort_noise = create_comfort_noise(
        config.comfort_noise_max_amplitude);

    // nothing is changed until all of it is there
    if (!comfort_noise)
        goto error;

    if (buffer) {
        ov_rtp_frame_buffer_free(self->frame_buffer);
        self->frame_buffer = buffer;
    }

    ov_buffer_free(self->comfort_noise_32bit);
    self->comfort_noise_32bit = comfort_noise;
    self->config.mixer = config;

    // created again with the new config
    ov_dict_for_each(self->codec.codecs, NULL, drop_agc);

    ov_rtp_frame_buffer_clear(self->frame_buffer);

    return true;
error:
    ov_rtp_frame_buffer_free(buffer);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_mixer_core *ov_mixer_core_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != OV_MIXER_CORE_MAGIC_BYTES)
        return NULL;

    return (ov_mixer_core *)data;
}

/*----------------------------------------------------------------------------*/

/* Frees all of it, without checking what it is: for a mixer of
 * ov_mixer_core_create, of which the analyzer cannot tell it */
static void core_free(ov_mixer_core *self) {

    /* The timer was kept: it called the freed mixer 20 ms later */

    if (OV_TIMER_INVALID != self->mix_timer)
        ov_event_loop_timer_unset(self->config.loop, self->mix_timer, NULL);

    self->mix_timer = OV_TIMER_INVALID;

    if (OV_TIMER_INVALID != self->spare_timer)
        ov_event_loop_timer_unset(self->config.loop, self->spare_timer, NULL);

    self->spare_timer = OV_TIMER_INVALID;

    close_forward(self);

    if (self->frame_buffer)
        self->frame_buffer = ov_rtp_frame_buffer_free(self->frame_buffer);

    self->ignored.slots = ov_data_pointer_free(self->ignored.slots);
    self->name = ov_data_pointer_free(self->name);
    self->loops = ov_dict_free(self->loops);
    self->codec.codecs = ov_dict_free(self->codec.codecs);
    self->codec.factory = ov_codec_factory_free(self->codec.factory);
    self->comfort_noise_32bit = ov_buffer_free(self->comfort_noise_32bit);

    self->magic_bytes = 0;
    free(self);
}

/*----------------------------------------------------------------------------*/

ov_mixer_core *ov_mixer_core_free(ov_mixer_core *self) {

    if (!ov_mixer_core_cast(self))
        return self;

    core_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_core_set_name(ov_mixer_core *self, const char *name) {

    if (!ov_mixer_core_cast(self) || !name)
        goto error;

    char *copy = ov_string_dup(name);
    if (!copy)
        goto error;

    self->name = ov_data_pointer_free(self->name);
    self->name = copy;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

const char *ov_mixer_core_get_name(const ov_mixer_core *self) {

    if (!ov_mixer_core_cast(self))
        return NULL;
    return self->name;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_core_set_volume(ov_mixer_core *self, const char *name,
                                 uint8_t vol) {

    if (!ov_mixer_core_cast(self) || !name)
        goto error;

    ov_mixer_loop *l = ov_dict_get(self->loops, name);
    if (!l)
        goto error;

    if (vol > 100)
        vol = 100;

    return ov_mixer_loop_set_volume(l, vol);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

uint8_t ov_mixer_core_get_volume(const ov_mixer_core *self,
                                    const char *name) {

    if (!ov_mixer_core_cast(self) || !name)
        goto error;

    ov_mixer_loop *l = ov_dict_get(self->loops, name);
    if (!l)
        goto error;

    return ov_mixer_loop_get_volume(l);

error:
    return 0;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_core_join(ov_mixer_core *self, ov_mc_loop_data loop) {

    if (!ov_mixer_core_cast(self) || (0 == loop.socket.host[0]) ||
        (0 == loop.socket.port) || (0 == loop.name[0]))
        goto error;

    if (!ov_dict_is_set(self->loops, loop.name) &&
        (ov_dict_count(self->loops) >= OV_MIXER_CORE_MAX_LOOPS)) {
        ov_log_error("Mixer %s reached maximum loop limit (%u)",
                     self->name ? self->name : "-", OV_MIXER_CORE_MAX_LOOPS);
        goto error;
    }

    if (loop.volume > 100)
        loop.volume = 100;

    ov_mixer_loop_config config = (ov_mixer_loop_config){

        .loop = self->config.loop,
        .data = loop,
        .callback.userdata = self,
        .callback.io = cb_io_multicast};

    /* Joined again, the loop is joined anew (group or volume may change). The
     * one which is there is replaced by ov_dict_set: it stays, if the new one
     * cannot be joined. */
    ov_mixer_loop *l = ov_mixer_loop_create(config);
    if (!l)
        goto error;

    char *key = ov_string_dup(loop.name);

    if (!key || !ov_dict_set(self->loops, key, l, NULL)) {

        key = ov_data_pointer_free(key);
        l = ov_mixer_loop_free(l);
        goto error;
    }

    ov_log_info("Mixer %s joins loop %s at %s:%i",
                self->name ? self->name : "-", loop.name,
                loop.socket.host, loop.socket.port);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_core_leave(ov_mixer_core *self, const char *name) {

    if (!ov_mixer_core_cast(self) || !name)
        goto error;

    if (!ov_dict_del(self->loops, name))
        goto error;

    ov_log_info("Mixer %s left loop %s", self->name ? self->name : "-", name);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_core_release(ov_mixer_core *self) {

    if (!ov_mixer_core_cast(self))
        goto error;

    ov_log_info("Mixer release %s", self->name ? self->name : "-");

    if (!ov_dict_clear(self->loops))
        goto error;

    if (!ov_dict_clear(self->codec.codecs))
        goto error;

    self->name = ov_data_pointer_free(self->name);

    self->filter.accept = NULL;
    self->filter.userdata = NULL;

    ov_mixer_core_set_ignored(self, NULL, 0);

    self->sink.pcm = NULL;
    self->sink.userdata = NULL;

    close_forward(self);

    ov_rtp_frame_buffer_clear(self->frame_buffer);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_core_forward_data_is_valid(
    const ov_mixer_forward *data) {

    if (!data || (0 == data->ssrc) || (0 == data->payload_type) ||
        (data->payload_type > 127) || (0 == data->socket.port) ||
        (UDP != data->socket.type) || (0 == data->socket.host[0])) {

        ov_log_error("Invalid forward data.");
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool cb_io_forwarding_socket(int socket, uint8_t events, void *data) {

    ov_mixer_core *self = ov_mixer_core_cast(data);
    if (!self)
        return false;

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {

        /* Nobody listens at the proxy (any more): the socket stays in use,
         * and is not reported again for the same error */
        ov_log_debug("Forwarding socket %i error %i", socket,
                     ov_socket_take_error(socket));
        return true;
    }

    /* ignore any incoming IO at forwarding socket - read to drop it */

    if (events & OV_EVENT_IO_IN) {
        uint8_t buffer[OV_UDP_PAYLOAD_OCTETS];
        for (size_t i = 0;
             (i < 64) && (0 < recv(socket, buffer, sizeof(buffer), 0)); ++i) {
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_core_set_filter(ov_mixer_core *self,
                              bool (*accept)(void *userdata, uint32_t ssrc),
                              void *userdata) {

    if (!ov_mixer_core_cast(self))
        return false;

    self->filter.accept = accept;
    self->filter.userdata = userdata;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_core_set_ignored(ov_mixer_core *self, const uint32_t *ssrcs,
                               size_t count) {

    if (!ov_mixer_core_cast(self) || (count > OV_MIXER_MSG_IGNORE_MAX) ||
        (!ssrcs && (0 < count)))
        return false;

    uint32_t *slots = NULL;
    size_t mask = 0;
    size_t used = 0;

    if (0 < count) {

        // one of four slots is used at most: a few steps for a miss
        size_t size = 8;
        while (size < 4 * count)
            size *= 2;

        slots = calloc(size, sizeof(uint32_t));
        if (!slots)
            return false;

        mask = size - 1;
    }

    for (size_t i = 0; i < count; i++) {

        if (0 == ssrcs[i]) {
            free(slots);
            return false;
        }

        const size_t slot = ignored_slot(slots, mask, ssrcs[i]);

        if (0 == slots[slot])
            used++;

        slots[slot] = ssrcs[i];
    }

    free(self->ignored.slots);
    self->ignored.slots = slots;
    self->ignored.mask = mask;
    self->ignored.count = used;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_core_set_pcm(ov_mixer_core *self, ov_mixer_core_pcm pcm,
                           void *userdata) {

    if (!ov_mixer_core_cast(self))
        return false;

    self->sink.pcm = pcm;
    self->sink.userdata = pcm ? userdata : NULL;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_core_set_forward(ov_mixer_core *self,
                                  ov_mixer_forward data) {

    if (!ov_mixer_core_cast(self))
        return false;

    /* Forward data should be correct */
    if (!ov_mixer_core_forward_data_is_valid(&data))
        return false;

    close_forward(self);

    /* The destination was parsed in the family of the local socket (IPv4)
     * for each frame: names and IPv6 failed each 20 ms, unlogged. It must
     * be an address, resolved once. */

    struct sockaddr_storage dest = {0};
    sa_family_t family = AF_INET;

    if (!ov_socket_fill_sockaddr_storage(&dest, AF_INET, data.socket.host,
                                         data.socket.port)) {

        family = AF_INET6;
        dest = (struct sockaddr_storage){0};

        if (!ov_socket_fill_sockaddr_storage(&dest, AF_INET6, data.socket.host,
                                             data.socket.port)) {

            ov_log_error("Forward host %s is no IP address", data.socket.host);
            goto error;
        }
    }

    ov_socket_configuration socket_config =
        (ov_socket_configuration){.port = 0, .type = UDP};

    strncpy(socket_config.host, (AF_INET6 == family) ? "::" : "0.0.0.0",
            sizeof(socket_config.host) - 1);

    self->socket = ov_socket_create(socket_config, false, NULL);
    if (-1 == self->socket)
        goto error;

    if (!ov_socket_ensure_nonblocking(self->socket))
        goto error;

    if (!ov_socket_get_data(self->socket, &self->local, NULL))
        goto error;

    if (!ov_event_loop_set(self->config.loop, self->socket,
                           OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                           self, cb_io_forwarding_socket)) {

        /* not registered - closed without unset */
        close(self->socket);
        self->socket = -1;
        goto error;
    }

    self->codec.encoder = ov_codec_factory_get_codec(
        self->codec.factory, ov_codec_opus_id(), data.ssrc, 0);

    if (!self->codec.encoder)
        goto error;

    self->forward = data;
    self->dest = dest;
    self->dest_len = (AF_INET6 == family) ? sizeof(struct sockaddr_in6)
                                          : sizeof(struct sockaddr_in);

    self->output.payload_type = data.payload_type;
    self->output.ssid = data.ssrc;
    self->output.mark = true;

    return true;
error:
    /* No half forward: the data was set, the socket not */
    close_forward(self);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_mixer_forward ov_mixer_core_get_forward(ov_mixer_core *self) {

    if (!ov_mixer_core_cast(self))
        return (ov_mixer_forward){0};
    return self->forward;
}

/*----------------------------------------------------------------------------*/

static bool add_loop_data(const void *key, void *val, void *data) {

    if (!key)
        return true;
    ov_mixer_loop *loop = (ov_mixer_loop *)val;
    ov_value *store = ov_value_cast(data);
    if (!loop || !store)
        goto error;

    val = ov_mixer_loop_to_value(loop);
    if (!ov_value_object_set(store, (const char *)key, val)) {
        val = ov_value_free(val);
        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_core_state(ov_mixer_core *self) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!ov_mixer_core_cast(self))
        goto error;

    pid_t pid = getpid();

    out = ov_value_object();

    val = ov_value_number(pid);
    if (!ov_value_object_set(out, "pid", val))
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_KEY_FORWARD, val))
        goto error;

    ov_value *temp = val;

    val = ov_value_number(self->forward.ssrc);
    if (!ov_value_object_set(temp, OV_KEY_SSRC, val))
        goto error;

    val = ov_value_number(self->forward.socket.port);
    if (!ov_value_object_set(temp, OV_KEY_PORT, val))
        goto error;

    val = ov_value_string(self->forward.socket.host);
    if (!ov_value_object_set(temp, OV_KEY_HOST, val))
        goto error;

    val = ov_value_number((double)self->ignored.count);
    if (!ov_value_object_set(out, "ignored", val))
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_KEY_LOOPS, val))
        goto error;

    ov_value *loops_obj = val;
    val = NULL;

    if (!ov_dict_for_each(self->loops, loops_obj, add_loop_data))
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_KEY_OUTPUT, val))
        goto error;

    temp = val;
    val = NULL;

    val = ov_value_number(self->output.sequence_number);
    if (!ov_value_object_set(temp, OV_KEY_SEQUENCE_NUMBER, val))
        goto error;
    val = NULL;

    val = ov_value_number(self->output.timestamp);
    if (!ov_value_object_set(temp, OV_KEY_TIMESTAMP, val))
        goto error;
    val = NULL;

    val = ov_value_number(self->output.payload_type);
    if (!ov_value_object_set(temp, OV_KEY_PAYLOAD_TYPE, val))
        goto error;
    val = NULL;

    val = ov_value_number(self->output.ssid);
    if (!ov_value_object_set(temp, OV_KEY_SSRC, val))
        goto error;
    val = NULL;

    return out;
error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}
