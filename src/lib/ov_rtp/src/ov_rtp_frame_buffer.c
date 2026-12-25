/***

Copyright   2018        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.

    This file is part of the openvocs project. http://openvocs.org

***/ /**

     \file               ov_rtp_frame_buffer.c
     @author         Michael Beer
     \date               2018-08-22

     \ingroup            empty

     \brief              empty

     The frame buffer keeps the frames of each stream (SSRC) in a ring of its
     own, ordered oldest first. The streams are found with a hash of their
     SSRC: a frame is added in O(1) for a stream whose frames come in order,
     independent of the number of streams buffered.

     The frames of all streams with the same position in their ring are a
     "stage": stage 0 are the oldest frames of all streams, stage 1 the
     second ones and so on. ov_rtp_frame_buffer_get_current_frames hands out
     stage 0, ordered by SSRC.

     Memory: at most OV_RTP_FRAME_BUFFER_MAX_SSRCS streams are buffered at
     once, each with up to num_frames_to_buffer_per_stream frames.

 **/
/*-------------------------------------------------------------------------*/

#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_utils.h>

#include "../include/ov_rtp_frame_buffer.h"

/******************************************************************************
 *                                 CONSTANTS
 ******************************************************************************/

static size_t const NUM_FRAMES_TO_BUFFER_DEFAULT = 2;
static size_t const NUM_FRAMES_TO_BUFFER_MAX = 4096;

static uint32_t const MAGIC_NUMBER = 0x52664200;

/******************************************************************************
 *                               INTERNAL TYPES
 ******************************************************************************/

/* Streams buffered at once, frames of one more stream are refused */
#define OV_RTP_FRAME_BUFFER_MAX_SSRCS 256

/* Streams whose position is remembered. Streams which ended are kept until
 * they expire. */
#define PLAYED_MAX 512

/* Calls of ov_rtp_frame_buffer_get_current_frames after which a stream of
 * which nothing was handed out is forgotten (10 seconds with 20 ms each) */
static uint64_t const PLAYED_EXPIRES = 500;

/* A frame further behind the last one played is no late frame, but the
 * first one of a stream which started again (2 seconds with 20 ms each), if
 * the frame after it follows it (one duplicate delayed that long is late) */
static int const LATE_FRAMES_MAX = 100;

/* Late frames in a row, each following the one before: the stream started
 * again close behind its former position */
static uint8_t const LATE_FRAMES_RESTART = 5;

/* Calls of ov_rtp_frame_buffer_get_current_frames in a row which left a
 * frame of a stream in the buffer, before that surplus is dropped
 * (10 seconds with 20 ms each) */
static uint16_t const CALM_CALLS = 500;

/* Calls in a row without a frame of a stream after which its next one starts
 * anew, as after a pause of the speaker (200 msec with 20 ms each): more than
 * the longest frames (120 ms) need */
static uint64_t const PAUSE_CALLS = 10;

/* Streams which wait for their start, more are not prebuffered */
#define WAITING_MAX 64

/* Streams known at once: buffered ones and the ones remembered */
#define STREAMS_MAX (PLAYED_MAX + OV_RTP_FRAME_BUFFER_MAX_SSRCS + WAITING_MAX)

/* Slots of the hash of the SSRCs, a power of 2 larger than twice
 * STREAMS_MAX */
#define HASH_BITS 11
#define HASH_SLOTS (1u << HASH_BITS)

/* Initial size of the ring of a ssrc_stream */
#define RING_MIN 4

/**
 * The position of a stream: what was handed out last.
 */
typedef struct {

    uint32_t ssrc;
    uint16_t sequence_number; /* of the last frame played */

    uint16_t late_sequence_number; /* of the last late frame ... */
    uint8_t late;                  /* ... and how many there are in a row */

    /* a frame more than LATE_FRAMES_MAX behind, waiting for the next one
     * to confirm the restart of the stream */
    bool far;
    uint16_t far_sequence_number;

    uint16_t calm; /* calls in a row which left a frame in the buffer */
    uint64_t call; /* the call which handed out the last frame */

} played_stream;

/**
 * A stream whose first frame waits, see prebuffer
 */
typedef struct {

    uint32_t ssrc;
    uint64_t call; /* the first one it was not handed out with */

} waiting_stream;

/**
 * A stream known to the buffer: its frames, and where it is in played.
 */
typedef struct {

    uint32_t ssrc;
    bool used;

    int32_t played;   /* index in internal_frame_buffer.played, -1: none */
    int32_t buffered; /* index in internal_frame_buffer.buffered, -1: none */

    ov_rtp_frame **ring; /* oldest frame first, from head on */
    size_t capacity;
    size_t head;
    size_t count;

    /* each frame younger than all before it, see check_ordered */
    bool ordered;
    uint32_t span; /* distance of the youngest to the oldest one */

} ssrc_stream;

typedef struct {

    ov_rtp_frame_buffer public;

    ov_rtp_frame_buffer_config config;

    /* STREAMS_MAX streams, 0 only if the buffer is broken */
    ssrc_stream *streams;
    uint16_t free_streams[STREAMS_MAX];
    size_t num_free;

    /* index + 1 of a stream in streams, 0: empty */
    uint16_t hash[HASH_SLOTS];

    /* the streams with frames, in no order */
    ssrc_stream *buffered[OV_RTP_FRAME_BUFFER_MAX_SSRCS];
    size_t num_buffered;

    uint64_t calls; /* of ov_rtp_frame_buffer_get_current_frames */

    played_stream played[PLAYED_MAX];
    size_t num_played;

    waiting_stream waiting[WAITING_MAX];
    size_t num_waiting;

    /* random, of hash_home: SSRCs chosen by a sender do not collide */
    uint32_t hash_seed;

    /* work done: slots of the hash probed and frames moved or compared.
     * Allows to check the cost of an operation without a clock. */
    uint64_t steps;

} internal_frame_buffer;

/******************************************************************************
 *                             INTERNAL FUNCTIONS
 ******************************************************************************/

static inline internal_frame_buffer *as_internal_frame_buffer(void *arg) {

    if (0 == arg)
        return 0;
    uint32_t *magic_number = arg;
    if (MAGIC_NUMBER != *magic_number)
        return 0;

    return arg;
}

/*----------------------------------------------------------------------------*/

/**
 * The order of two sequence numbers within their 16 bit: 0 follows 65535
 * and is the younger one. Compared as plain numbers, the frames behind the
 * wrap were taken for older ones and handed out in front of the ones
 * buffered.
 *
 * @return < 0 if `a` is older than `b`, 0 if equal, > 0 if younger
 */
static inline int compare_sequence_numbers(uint16_t a, uint16_t b) {

    return (int16_t)(uint16_t)(a - b);
}

/******************************************************************************
 *                              HASH OF THE SSRCS
 ******************************************************************************/

/**
 * The home slot of an SSRC: the SSRCs are chosen by the senders, a plain
 * multiplicative hash let them pick SSRCs of the same slot (each probe of
 * the hash walked all of them). Mixed with the random seed of the buffer
 * (finalizer of MurmurHash3), which a sender does not know.
 */
static inline size_t hash_home(internal_frame_buffer const *self,
                               uint32_t ssrc) {

    uint32_t h = ssrc ^ self->hash_seed;
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    h += self->hash_seed >> 7;
    h *= 2654435761u;

    return (size_t)(h >> (32 - HASH_BITS));
}

/*----------------------------------------------------------------------------*/

/**
 * @return the slot of ssrc in the hash, or the empty one it belongs into
 */
static size_t hash_slot(internal_frame_buffer *self, uint32_t ssrc) {

    size_t slot = hash_home(self, ssrc);

    while (0 != self->hash[slot]) {

        ++self->steps;

        if (ssrc == self->streams[self->hash[slot] - 1].ssrc)
            break;

        slot = (slot + 1) & (HASH_SLOTS - 1);
    }

    return slot;
}

/*----------------------------------------------------------------------------*/

static ssrc_stream *get_stream(internal_frame_buffer *self, uint32_t ssrc) {

    OV_ASSERT(0 != self);

    if (0 == self->streams)
        return 0;

    size_t const SLOT = hash_slot(self, ssrc);

    return (0 == self->hash[SLOT]) ? 0 : self->streams + self->hash[SLOT] - 1;
}

/*----------------------------------------------------------------------------*/

/**
 * @return the stream of ssrc, a new one if there was none. 0 if there is no
 * room.
 */
static ssrc_stream *get_or_create_stream(internal_frame_buffer *self,
                                         uint32_t ssrc) {

    OV_ASSERT(0 != self);

    if (0 == self->streams)
        return 0;

    size_t const SLOT = hash_slot(self, ssrc);

    if (0 != self->hash[SLOT])
        return self->streams + self->hash[SLOT] - 1;

    if (0 == self->num_free)
        return 0;

    uint16_t const INDEX = self->free_streams[--self->num_free];

    ssrc_stream *s = self->streams + INDEX;

    *s = (ssrc_stream){
        .ssrc = ssrc,
        .used = true,
        .played = -1,
        .buffered = -1,
    };

    self->hash[SLOT] = INDEX + 1;

    return s;
}

/*----------------------------------------------------------------------------*/

/**
 * Forget a stream without frames and position.
 */
static void release_stream(internal_frame_buffer *self, ssrc_stream *s) {

    if ((0 == s) || (!s->used) || (0 != s->count) || (0 <= s->played))
        return;

    OV_ASSERT(0 > s->buffered);

    size_t slot = hash_slot(self, s->ssrc);
    OV_ASSERT(self->streams + self->hash[slot] - 1 == s);

    /* backward shift: no slot of the probe sequence of another stream
     * becomes empty */
    self->hash[slot] = 0;

    size_t next = slot;

    while (true) {

        next = (next + 1) & (HASH_SLOTS - 1);

        if (0 == self->hash[next])
            break;

        ++self->steps;

        size_t const HOME =
            hash_home(self, self->streams[self->hash[next] - 1].ssrc);

        bool const MOVE = (slot <= next) ? ((HOME <= slot) || (HOME > next))
                                         : ((HOME <= slot) && (HOME > next));

        if (MOVE) {
            self->hash[slot] = self->hash[next];
            self->hash[next] = 0;
            slot = next;
        }
    }

    free(s->ring);

    self->free_streams[self->num_free++] = (uint16_t)(s - self->streams);
    *s = (ssrc_stream){0};
}

/******************************************************************************
 *                           FRAMES OF A STREAM
 ******************************************************************************/

static inline ov_rtp_frame **ring_at(ssrc_stream *s, size_t i) {

    return s->ring + ((s->head + i) % s->capacity);
}

/*----------------------------------------------------------------------------*/

static bool ring_grow(ssrc_stream *s, size_t max) {

    if (s->count < s->capacity)
        return true;

    size_t capacity = (0 == s->capacity) ? RING_MIN : 2 * s->capacity;
    if (capacity > max)
        capacity = max;

    if (capacity <= s->count)
        return false;

    ov_rtp_frame **ring = calloc(capacity, sizeof(ov_rtp_frame *));
    if (0 == ring)
        return false;

    for (size_t i = 0; i < s->count; ++i)
        ring[i] = *ring_at(s, i);

    free(s->ring);
    s->ring = ring;
    s->capacity = capacity;
    s->head = 0;

    return true;
}

/*----------------------------------------------------------------------------*/

static void set_buffered(internal_frame_buffer *self, ssrc_stream *s) {

    OV_ASSERT(0 > s->buffered);
    OV_ASSERT(OV_RTP_FRAME_BUFFER_MAX_SSRCS > self->num_buffered);

    s->buffered = (int32_t)self->num_buffered;
    self->buffered[self->num_buffered++] = s;
}

/*----------------------------------------------------------------------------*/

static void unset_buffered(internal_frame_buffer *self, ssrc_stream *s) {

    OV_ASSERT(0 <= s->buffered);

    ssrc_stream *last = self->buffered[--self->num_buffered];
    self->buffered[s->buffered] = last;
    last->buffered = s->buffered;
    s->buffered = -1;
}

/*----------------------------------------------------------------------------*/

static inline uint16_t sequence_number_at(ssrc_stream *s, size_t i) {

    return (*ring_at(s, i))->expanded.sequence_number;
}

/*----------------------------------------------------------------------------*/

/* distance from a to b, b following a */
static inline uint32_t distance(uint16_t a, uint16_t b) {

    return (uint16_t)(b - a);
}

/*----------------------------------------------------------------------------*/

/**
 * Are the frames of the stream in order, each one younger than all before
 * it? They are, if they follow each other and span less than half of the
 * sequence numbers.
 */
static void check_ordered(internal_frame_buffer *self, ssrc_stream *s) {

    s->ordered = true;
    s->span = 0;

    for (size_t i = 1; i < s->count; ++i) {

        ++self->steps;

        uint32_t const D =
            distance(sequence_number_at(s, i - 1), sequence_number_at(s, i));

        s->span += D;

        if ((0 == D) || (0x8000 <= D) || (0x8000 <= s->span))
            s->ordered = false;
    }
}

/*----------------------------------------------------------------------------*/

static void ring_insert_at(internal_frame_buffer *self, ssrc_stream *s,
                           size_t pos, ov_rtp_frame *frame) {

    OV_ASSERT(s->count < s->capacity);
    OV_ASSERT(pos <= s->count);

    // the younger ones move on by one
    for (size_t i = s->count; i > pos; --i) {
        ++self->steps;
        *ring_at(s, i) = *ring_at(s, i - 1);
    }

    *ring_at(s, pos) = frame;
    ++s->count;
}

/*----------------------------------------------------------------------------*/

static ov_rtp_frame *ring_remove_front(ssrc_stream *s) {

    OV_ASSERT(0 < s->count);

    if (s->ordered && (1 < s->count))
        s->span -= distance(sequence_number_at(s, 0), sequence_number_at(s, 1));

    ov_rtp_frame *frame = *ring_at(s, 0);
    *ring_at(s, 0) = 0;
    s->head = (s->head + 1) % s->capacity;
    --s->count;

    return frame;
}

/*----------------------------------------------------------------------------*/

/**
 * One pass over the frames of the stream, oldest first: a frame younger than
 * the one carried is swapped with it. This is what the stages of the frame
 * buffer did, each stage holding one frame of a stream; it sorts in a frame
 * of a stream in order. For frames which are not in order (more than half of
 * the sequence numbers apart) it decides the same as ever.
 *
 * @param carry frame to sort in, the frame carried behind the youngest one
 * after it
 * @return true if a frame of the same sequence number as the one carried
 * stopped the pass: *carry is in no stage then
 */
static bool bubble(internal_frame_buffer *self, ssrc_stream *s,
                   ov_rtp_frame **carry) {

    for (size_t i = 0; i < s->count; ++i) {

        ++self->steps;

        ov_rtp_frame **current = ring_at(s, i);

        int const ORDER =
            compare_sequence_numbers((*carry)->expanded.sequence_number,
                                     (*current)->expanded.sequence_number);

        if (0 < ORDER)
            continue;

        if (0 == ORDER)
            return true;

        ov_rtp_frame *younger = *current;
        *current = *carry;
        *carry = younger;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/**
 * true if a frame of the stream has the sequence number
 */
static bool has_sequence_number(internal_frame_buffer *self, ssrc_stream *s,
                                uint16_t sequence_number) {

    for (size_t i = 0; i < s->count; ++i) {

        ++self->steps;

        if (sequence_number == sequence_number_at(s, i))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/**
 * stream_insert for frames of a stream which are not in order: one pass over
 * all of them.
 *
 * Out of order, the comparison of sequence numbers is not transitive (a < b,
 * b < c, c < a): the pass of bubble may swap the frame carried past a frame of
 * the same sequence number without meeting it. A duplicate is looked for
 * first: it is refused, as in order.
 */
static ov_rtp_frame *insert_unordered(internal_frame_buffer *self,
                                      ssrc_stream *s, ov_rtp_frame *frame,
                                      size_t max) {

    ov_rtp_frame *carry = frame;
    ov_rtp_frame *dropped = 0;

    if (has_sequence_number(self, s, frame->expanded.sequence_number))
        goto done;

    if (bubble(self, s, &carry))
        goto done;

    if (s->count < max) {

        // no memory: kept as before
        if (ring_grow(s, max)) {
            ring_insert_at(self, s, s->count, carry);
            carry = 0;
        }

        goto done;
    }

    /* no room for the frame carried behind the youngest one: the oldest one
     * is dropped, and the one carried sorted in again */
    dropped = ring_remove_front(s);

    if (bubble(self, s, &carry)) {
        carry = ov_rtp_frame_free(carry);
    } else {
        ring_insert_at(self, s, s->count, carry);
        carry = 0;
    }

    carry = dropped;

done:

    check_ordered(self, s);
    return carry;
}

/*----------------------------------------------------------------------------*/

/**
 * Sort a frame into the frames of its stream. If there are `max` frames of
 * the stream already, the oldest one of them and the frame is dropped.
 *
 * For frames of a stream in order, the frame is sorted in from the youngest
 * one on: in constant time for a frame in order.
 *
 * @return the frame which is not in the buffer (the frame itself, if it was
 * refused, or the one dropped), 0 if none
 */
static ov_rtp_frame *stream_insert(internal_frame_buffer *self, ssrc_stream *s,
                                   ov_rtp_frame *frame, size_t max) {

    OV_ASSERT(0 != self);
    OV_ASSERT(0 != s);
    OV_ASSERT(0 != frame);

    if (0 == max)
        return frame;

    if (0 == s->count) {

        if (OV_RTP_FRAME_BUFFER_MAX_SSRCS <= self->num_buffered)
            return frame;

        if (!ring_grow(s, max))
            return frame;

        ring_insert_at(self, s, 0, frame);
        s->ordered = true;
        s->span = 0;
        set_buffered(self, s);
        return 0;
    }

    if (!s->ordered)
        return insert_unordered(self, s, frame, max);

    uint16_t const SEQUENCE_NUMBER = frame->expanded.sequence_number;
    size_t const LAST = s->count - 1;

    ++self->steps;
    int const TO_OLDEST =
        compare_sequence_numbers(SEQUENCE_NUMBER, sequence_number_at(s, 0));

    if (0 == TO_OLDEST)
        return frame;

    ++self->steps;
    int const TO_YOUNGEST =
        compare_sequence_numbers(SEQUENCE_NUMBER, sequence_number_at(s, LAST));

    ov_rtp_frame *dropped = 0;

    if (0 > TO_OLDEST) {

        // in front of all of them
        if (s->count >= max)
            return frame;

        if (!ring_grow(s, max))
            return frame;

        s->span += distance(SEQUENCE_NUMBER, sequence_number_at(s, 0));
        ring_insert_at(self, s, 0, frame);

    } else if (0 < TO_YOUNGEST) {

        // younger than all of them
        uint32_t const STEP =
            distance(sequence_number_at(s, LAST), SEQUENCE_NUMBER);

        if (s->count >= max) {
            dropped = ring_remove_front(s);
        } else if (!ring_grow(s, max)) {
            return frame;
        }

        s->span = (0 == s->count) ? 0 : s->span + STEP;
        ring_insert_at(self, s, s->count, frame);

    } else {

        /* between the oldest and the youngest one: the first one it is not
         * younger than, searched from the youngest one on */
        size_t pos = LAST;

        while (true) {

            ++self->steps;

            if (0 < compare_sequence_numbers(SEQUENCE_NUMBER,
                                             sequence_number_at(s, pos - 1)))
                break;

            --pos;
        }

        if (SEQUENCE_NUMBER == sequence_number_at(s, pos))
            return frame;

        if (s->count >= max) {
            dropped = ring_remove_front(s);
            --pos;
        } else if (!ring_grow(s, max)) {
            return frame;
        }

        if ((0 == pos) && (0 < s->count))
            s->span += distance(SEQUENCE_NUMBER, sequence_number_at(s, 0));

        ring_insert_at(self, s, pos, frame);
    }

    if (0x8000 <= s->span)
        s->ordered = false;

    return dropped;
}

/*----------------------------------------------------------------------------*/

/**
 * Take the oldest frame of a stream out.
 *
 * @return 0 if there is none
 */
static ov_rtp_frame *stream_take(internal_frame_buffer *self, ssrc_stream *s) {

    if ((0 == s) || (0 == s->count))
        return 0;

    ov_rtp_frame *frame = ring_remove_front(s);

    if (!s->ordered)
        check_ordered(self, s);

    if (0 == s->count)
        unset_buffered(self, s);

    return frame;
}

/*----------------------------------------------------------------------------*/

/**
 * @return the number of stages: frames of the stream with the most
 */
static size_t count_stages(internal_frame_buffer const *self) {

    size_t stages = 0;

    for (size_t i = 0; i < self->num_buffered; ++i) {
        if (stages < self->buffered[i]->count)
            stages = self->buffered[i]->count;
    }

    return stages;
}

/*----------------------------------------------------------------------------*/

static int compare_streams(void const *a, void const *b) {

    uint32_t const A = (*(ssrc_stream *const *)a)->ssrc;
    uint32_t const B = (*(ssrc_stream *const *)b)->ssrc;

    return (A > B) - (A < B);
}

/*----------------------------------------------------------------------------*/

/**
 * The streams with frames, ordered by SSRC.
 *
 * @return their number
 */
static size_t
sorted_buffered(internal_frame_buffer const *self,
                ssrc_stream *sorted[OV_RTP_FRAME_BUFFER_MAX_SSRCS]) {

    size_t const COUNT = self->num_buffered;

    memcpy(sorted, self->buffered, COUNT * sizeof(ssrc_stream *));
    qsort(sorted, COUNT, sizeof(ssrc_stream *), compare_streams);

    return COUNT;
}

/*----------------------------------------------------------------------------*/

static void free_frames(internal_frame_buffer *self) {

    OV_ASSERT(0 != self);

    while (0 < self->num_buffered) {

        ssrc_stream *s = self->buffered[0];
        ov_rtp_frame *frame = stream_take(self, s);

        while (0 != frame) {
            frame = ov_rtp_frame_free(frame);
            frame = stream_take(self, s);
        }

        release_stream(self, s);
    }
}

/******************************************************************************
 *                           POSITION OF THE STREAMS
 ******************************************************************************/

static void forget_played(internal_frame_buffer *self) {

    OV_ASSERT(0 != self);

    for (size_t i = 0; i < self->num_played; ++i) {

        ssrc_stream *s = get_stream(self, self->played[i].ssrc);
        if (0 == s)
            continue;

        s->played = -1;
        release_stream(self, s);
    }

    self->num_played = 0;
    self->num_waiting = 0;
}

/*----------------------------------------------------------------------------*/

static bool is_expired(internal_frame_buffer const *self,
                       played_stream const *stream) {

    return PLAYED_EXPIRES < self->calls - stream->call;
}

/*----------------------------------------------------------------------------*/

static played_stream *get_played(internal_frame_buffer *self, uint32_t ssrc) {

    OV_ASSERT(0 != self);

    ssrc_stream const *s = get_stream(self, ssrc);

    if ((0 == s) || (0 > s->played))
        return 0;

    played_stream *played = self->played + s->played;

    return is_expired(self, played) ? 0 : played;
}

/*----------------------------------------------------------------------------*/

/**
 * Remember `frame` as the one its stream was played up to. If there is no
 * room, the stream which was not played for the longest time is forgotten.
 *
 * @return 0 if there is no room for the stream
 */
static played_stream *set_played(internal_frame_buffer *self,
                                 ov_rtp_frame const *frame) {

    OV_ASSERT(0 != self);
    OV_ASSERT(0 != frame);

    uint32_t const SSRC = frame->expanded.ssrc;

    ssrc_stream *s = get_or_create_stream(self, SSRC);
    if (0 == s)
        return 0;

    played_stream *played = (0 > s->played) ? 0 : self->played + s->played;

    if ((0 == played) || is_expired(self, played)) {

        if ((0 == played) && (PLAYED_MAX > self->num_played)) {
            s->played = (int32_t)self->num_played;
            played = self->played + self->num_played;
            ++self->num_played;
        }

        if (0 == played) {

            played_stream *oldest = self->played;

            for (size_t i = 0; i < self->num_played; ++i) {
                if (oldest->call > self->played[i].call)
                    oldest = self->played + i;
            }

            ssrc_stream *evicted = get_stream(self, oldest->ssrc);

            if (0 != evicted) {
                evicted->played = -1;
                release_stream(self, evicted);
            }

            played = oldest;
            s->played = (int32_t)(oldest - self->played);
        }

        *played = (played_stream){.ssrc = SSRC};
    }

    played->sequence_number = frame->expanded.sequence_number;
    played->call = self->calls;

    return played;
}

/*----------------------------------------------------------------------------*/

/**
 * Forget the position of a stream.
 */
static void unset_played(internal_frame_buffer *self, ssrc_stream *s) {

    OV_ASSERT(0 <= s->played);
    OV_ASSERT(0 < self->num_played);

    size_t const LAST = self->num_played - 1;

    if ((size_t)s->played != LAST) {

        self->played[s->played] = self->played[LAST];

        ssrc_stream *moved = get_stream(self, self->played[s->played].ssrc);
        if (0 != moved)
            moved->played = s->played;
    }

    --self->num_played;
    s->played = -1;
}

/*----------------------------------------------------------------------------*/

/**
 * Drop the oldest frame of a stream.
 *
 * @return false if there is none
 */
static bool skip_frame(internal_frame_buffer *self, ssrc_stream *s,
                       uint16_t *sequence_number) {

    ov_rtp_frame *frame = stream_take(self, s);

    if (0 == frame)
        return false;

    if (0 != sequence_number)
        *sequence_number = frame->expanded.sequence_number;

    frame = ov_rtp_frame_free(frame);

    return true;
}

/*----------------------------------------------------------------------------*/

/**
 * A frame is late if its stream was played up to it or beyond already.
 *
 * A stream which started again is no late stream: it is recognized by its
 * distance together with the frame following (one frame far behind alone
 * is a delayed duplicate and late), or by several late frames in order. What is left of the former
 * stream is dropped, it would be taken for the younger one.
 */
static bool is_late(internal_frame_buffer *self, ov_rtp_frame const *frame) {

    OV_ASSERT(0 != self);
    OV_ASSERT(0 != frame);

    uint32_t const SSRC = frame->expanded.ssrc;
    uint16_t const SEQUENCE_NUMBER = frame->expanded.sequence_number;

    played_stream *played = get_played(self, SSRC);

    if (0 == played)
        return false;

    int const ORDER =
        compare_sequence_numbers(SEQUENCE_NUMBER, played->sequence_number);

    if (0 < ORDER) {
        played->late = 0;
        played->far = false;
        return false;
    }

    /* Far behind: a stream which started again, or one duplicate delayed.
     * The restart is taken with the frame following it. */

    bool const FAR_FOLLOWS =
        played->far &&
        ((uint16_t)(played->far_sequence_number + 1) == SEQUENCE_NUMBER);

    if (FAR_FOLLOWS) {

        played->far = false;

    } else if (-LATE_FRAMES_MAX > ORDER) {

        played->far = true;
        played->far_sequence_number = SEQUENCE_NUMBER;
        return true;

    } else {

        // the same frame over another loop: neither one more nor a gap
        if ((0 != played->late) &&
            (played->late_sequence_number == SEQUENCE_NUMBER))
            return true;

        bool const FOLLOWS =
            (0 != played->late) &&
            ((uint16_t)(played->late_sequence_number + 1) == SEQUENCE_NUMBER);

        played->late = FOLLOWS ? played->late + 1 : 1;
        played->late_sequence_number = SEQUENCE_NUMBER;

        if (LATE_FRAMES_RESTART > played->late)
            return true;
    }

    ssrc_stream *s = get_stream(self, SSRC);
    OV_ASSERT(0 != s);

    while (skip_frame(self, s, 0)) {
    }

    // nothing of the stream as it is now was played yet
    unset_played(self, s);
    release_stream(self, s);

    return false;
}

/*----------------------------------------------------------------------------*/

/**
 * The frames handed out are the position of their streams.
 *
 * Whatever is still buffered of a stream after its frame was taken delays
 * the stream. This is required as long as the buffer runs empty now and
 * then. If it did not for CALM_CALLS, one frame is dropped, and the stream
 * is played that much earlier.
 */
static void update_played(internal_frame_buffer *self, ov_list *current) {

    OV_ASSERT(0 != self);

    ov_rtp_frame *frame = 0;
    void *iter = (0 == current) ? 0 : current->iter(current);

    while (0 != iter) {

        iter = current->next(current, iter, (void **)&frame);

        if (0 == frame)
            continue;

        played_stream *played = set_played(self, frame);
        if (0 == played)
            continue;

        ssrc_stream *s = get_stream(self, played->ssrc);

        if ((0 == s) || (0 == s->count)) {
            played->calm = 0;
            continue;
        }

        if (CALM_CALLS > ++played->calm)
            continue;

        played->calm = 0;
        skip_frame(self, s, &played->sequence_number);
    }
}

/*----------------------------------------------------------------------------*/

static size_t count_buffered(internal_frame_buffer *self, uint32_t const SSID) {

    ssrc_stream const *s = get_stream(self, SSID);
    return (0 == s) ? 0 : s->count;
}

/*----------------------------------------------------------------------------*/

/**
 * Has the first frame of a stream to wait? The buffer holds the frames
 * following it.
 */
static bool waits_for_start(internal_frame_buffer *self, uint32_t const SSRC) {

    size_t const PREBUFFER = self->config.prebuffer;

    size_t i = 0;
    while ((i < self->num_waiting) && (SSRC != self->waiting[i].ssrc))
        ++i;

    bool const KNOWN = (i < self->num_waiting);

    // left behind by a stream whose frames were dropped meanwhile
    if (KNOWN && (PAUSE_CALLS < self->calls - self->waiting[i].call))
        self->waiting[i].call = self->calls;

    uint64_t const WAITED = KNOWN ? self->calls - self->waiting[i].call : 0;

    if ((PREBUFFER > WAITED) && (PREBUFFER > count_buffered(self, SSRC))) {

        if (KNOWN)
            return true;

        // no room: whatever is here is older than this call
        if (WAITING_MAX <= self->num_waiting)
            return false;

        self->waiting[self->num_waiting++] =
            (waiting_stream){.ssrc = SSRC, .call = self->calls};
        return true;
    }

    if (KNOWN)
        self->waiting[i] = self->waiting[--self->num_waiting];

    return false;
}

/*----------------------------------------------------------------------------*/

static bool has_to_wait(internal_frame_buffer *self, ov_rtp_frame const *frame) {

    uint32_t const SSRC = frame->expanded.ssrc;
    played_stream const *stream = get_played(self, SSRC);

    // calls without a frame of this stream, between the last one and this
    uint64_t const MISSED =
        (0 == stream) ? PAUSE_CALLS : self->calls - stream->call - 1;

    if (PAUSE_CALLS <= MISSED)
        return (0 < self->config.prebuffer) && waits_for_start(self, SSRC);

    int const GAP = compare_sequence_numbers(frame->expanded.sequence_number,
                                             stream->sequence_number) -
                    1;

    return (0 < GAP) && ((size_t)GAP <= self->config.hold_gaps) &&
           (MISSED < (uint64_t)GAP);
}

/*----------------------------------------------------------------------------*/

/**
 * Put the frames which have to wait back, as the oldest of their streams.
 */
static void put_back_waiting(internal_frame_buffer *self, ov_list *current) {

    if ((0 == current) ||
        ((0 == self->config.prebuffer) && (0 == self->config.hold_gaps)))
        return;

    for (size_t i = current->count(current); 0 < i; --i) {

        ov_rtp_frame *frame = ov_list_get(current, i);

        if ((0 == frame) || (!has_to_wait(self, frame)))
            continue;

        frame = ov_list_remove(current, i);

        /* There is room for it, the frame was within just before */
        ssrc_stream *s = get_or_create_stream(self, frame->expanded.ssrc);

        if (0 != s) {
            frame = stream_insert(self, s, frame,
                                  self->config.num_frames_to_buffer_per_stream);
            release_stream(self, s);
        }

        // no memory
        frame = ov_rtp_frame_free(frame);
    }
}

/******************************************************************************
 *                          INTERFACE IMPLEMENTATION
 ******************************************************************************/

static void *impl_free(void *arg) {

    internal_frame_buffer *internal = as_internal_frame_buffer(arg);

    if (0 == internal) {

        goto error;
    }

    arg = 0;

    if (0 != internal->streams) {

        free_frames(internal);

        for (size_t i = 0; i < STREAMS_MAX; ++i)
            free(internal->streams[i].ring);

        free(internal->streams);
    }

    internal->streams = 0;
    internal->public.magic_number = 0;

    free(internal);
    internal = 0;

error:

    return arg;
}

/******************************************************************************
 *                              PUBLIC FUNCTIONS
 ******************************************************************************/

ov_rtp_frame_buffer *
ov_rtp_frame_buffer_create(ov_rtp_frame_buffer_config config) {

    internal_frame_buffer *buffer = calloc(1, sizeof(internal_frame_buffer));
    if (0 == buffer) {
        return 0;
    }
    buffer->public = (ov_rtp_frame_buffer){
        .magic_number = MAGIC_NUMBER,
        .free = impl_free,
    };

    if (0 == config.num_frames_to_buffer_per_stream) {
        config.num_frames_to_buffer_per_stream = NUM_FRAMES_TO_BUFFER_DEFAULT;
    } else if (NUM_FRAMES_TO_BUFFER_MAX <
               config.num_frames_to_buffer_per_stream) {
        config.num_frames_to_buffer_per_stream = NUM_FRAMES_TO_BUFFER_MAX;
    }

    buffer->config = config;
    buffer->streams = calloc(STREAMS_MAX, sizeof(ssrc_stream));
    if (0 == buffer->streams) {
        free(buffer);
        return 0;
    }

    for (size_t i = 0; i < STREAMS_MAX; ++i)
        buffer->free_streams[i] = (uint16_t)(STREAMS_MAX - 1 - i);

    buffer->num_free = STREAMS_MAX;

    buffer->hash_seed = ov_random_uint32();

    return (ov_rtp_frame_buffer *)buffer;
}

/*----------------------------------------------------------------------------*/

ov_rtp_frame_buffer *ov_rtp_frame_buffer_free(ov_rtp_frame_buffer *self) {

    if ((0 != as_internal_frame_buffer(self)) && (0 != self->free)) {

        return self->free(self);

    } else {

        return self;
    }
}

/*----------------------------------------------------------------------------*/

ov_rtp_frame *ov_rtp_frame_buffer_add(ov_rtp_frame_buffer *restrict self,
                                      ov_rtp_frame *frame) {

    if (0 == frame)
        return 0;

    internal_frame_buffer *internal = as_internal_frame_buffer(self);

    if ((0 == internal) || (0 == internal->streams))
        return frame;

    if (is_late(internal, frame))
        return frame;

    ssrc_stream *s = get_or_create_stream(internal, frame->expanded.ssrc);

    if (0 == s)
        return frame;

    ov_rtp_frame *remainder = stream_insert(
        internal, s, frame, internal->config.num_frames_to_buffer_per_stream);

    release_stream(internal, s);

    return remainder;
}

/*----------------------------------------------------------------------------*/

ov_rtp_frame *ov_rtp_frame_buffer_find(ov_rtp_frame_buffer *self, uint32_t ssrc,
                                       uint16_t sequence_number) {

    internal_frame_buffer *internal = as_internal_frame_buffer(self);

    if ((0 == internal) || (0 == internal->streams))
        return 0;

    ssrc_stream *s = get_stream(internal, ssrc);

    for (size_t i = 0; (0 != s) && (i < s->count); ++i) {

        ov_rtp_frame *frame = *ring_at(s, i);

        if (sequence_number == frame->expanded.sequence_number)
            return frame;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_list *
ov_rtp_frame_buffer_get_current_frames(ov_rtp_frame_buffer *restrict self) {

    ov_list *current = 0;

    internal_frame_buffer *internal = as_internal_frame_buffer(self);

    // internal, not self: 0 for an object which is no frame buffer
    if ((0 == internal) || (0 == internal->streams))
        return 0;

    if (0 < internal->num_buffered) {

        current = ov_linked_list_create((ov_list_config){0});

        if (0 == current)
            return 0;

        ssrc_stream *sorted[OV_RTP_FRAME_BUFFER_MAX_SSRCS];
        size_t const COUNT = sorted_buffered(internal, sorted);

        for (size_t i = 0; i < COUNT; ++i) {

            ov_rtp_frame *frame = stream_take(internal, sorted[i]);

            if (!current->push(current, frame))
                frame = ov_rtp_frame_free(frame);
        }
    }

    ++internal->calls;
    put_back_waiting(internal, current);
    update_played(internal, current);

    return current;
}

/*----------------------------------------------------------------------------*/

ov_rtp_frame *ov_rtp_frame_buffer_pop_frame(ov_rtp_frame_buffer *self,
                                            uint32_t ssrc) {

    internal_frame_buffer *internal = as_internal_frame_buffer(self);

    if ((0 == internal) || (0 == internal->streams))
        return 0;

    ssrc_stream *s = get_stream(internal, ssrc);
    ov_rtp_frame *frame = stream_take(internal, s);

    if (0 == frame)
        return 0;

    played_stream *played = set_played(internal, frame);

    /* What is left now is the delay of the stream: update_played counted a
     * frame which is taken now */
    if ((0 != played) && (0 == s->count))
        played->calm = 0;

    release_stream(internal, s);

    return frame;
}

/*----------------------------------------------------------------------------*/

void ov_rtp_frame_buffer_print(FILE *stream,
                               ov_rtp_frame_buffer const *buffer) {

    if (0 == stream) {
        stream = stdout;
    }

    /* Cast away the const, but we WONT modify ! */
    internal_frame_buffer *internal = as_internal_frame_buffer((void *)buffer);

    if (0 == internal) {
        fprintf(stream, "NULL\n");
        return;
    }

    fprintf(stream, "FRAME BUFFER %p\n", buffer);

    if (0 == internal->streams) {
        fprintf(stream, "STAGES == NULL\n");
        return;
    }

    // as stages: the frames of each position, ordered by SSRC
    ssrc_stream *sorted[OV_RTP_FRAME_BUFFER_MAX_SSRCS];
    size_t const COUNT = sorted_buffered(internal, sorted);
    size_t const STAGES = count_stages(internal);

    for (size_t i = 0; i < STAGES; ++i) {

        fprintf(stream, "        STAGE [%zu]:   \n", i);

        size_t j = 0;

        for (size_t k = 0; k < COUNT; ++k) {

            if (sorted[k]->count <= i)
                continue;

            ov_rtp_frame const *frame = *ring_at(sorted[k], i);

            fprintf(stream,
                    "                [%zu]:   SSID == %" PRIu32
                    " SEQ == %" PRIu16 "\n",
                    j++, frame->expanded.ssrc, frame->expanded.sequence_number);
        }
    }
}

/*----------------------------------------------------------------------------*/

bool ov_rtp_frame_buffer_clear(ov_rtp_frame_buffer *self) {

    internal_frame_buffer *internal = as_internal_frame_buffer((void *)self);

    if ((0 == internal) || (0 == internal->streams))
        return false;

    forget_played(internal);
    free_frames(internal);

    return true;
}
