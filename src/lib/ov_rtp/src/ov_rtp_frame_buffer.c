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

     Internally, the frame buffer consists of a list of stages, each
     stage containing a set of RTP frames which have distinct SSIDs,
     sorted from the lowest SSID to the highest SSID.

     It looks like that:

     stages: list [

     stage 0 (oldest frames / smallest sequence numbers) [frame with lowest
 SSID, ..., frame with highest SSID]
     stage 1 (younger frames / higher sequence numbers)  [frame with lowest
 SSID, ..., frame with highest SSID]
     ...
     stage COUNT (youngest frames / highest sequence numbers) [frame with lowest
 SSID, ..., frame with highest SSID]

     ]

 **/
/*-------------------------------------------------------------------------*/

#include <ov_base/ov_utils.h>


#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_utils.h>

#include "../include/ov_rtp_frame_buffer.h"

/******************************************************************************
 *                                 CONSTANTS
 ******************************************************************************/

static size_t const NUM_FRAMES_TO_BUFFER_DEFAULT = 2;
static size_t const NUM_FRAMES_TO_BUFFER_MAX = 4096;

static uint32_t const MAGIC_NUMBER = 0x52664200;

/* Marker address - the address of ALREADY_PRESENT cannot be occupied by any
 * object, since ALREADY_PRESENT is there ... */
static void const *ALREADY_PRESENT = &ALREADY_PRESENT;

/******************************************************************************
 *                               INTERNAL TYPES
 ******************************************************************************/

/* Streams whose position is remembered. The stages hold
 * OV_RTP_FRAME_BUFFER_MAX_SSRCS streams each, streams which ended are kept
 * until they expire. */
#define PLAYED_MAX 512

/* Calls of ov_rtp_frame_buffer_get_current_frames after which a stream of
 * which nothing was handed out is forgotten (10 seconds with 20 ms each) */
static uint64_t const PLAYED_EXPIRES = 500;

/* A frame further behind the last one played is no late frame, but the
 * first one of a stream which started again (2 seconds with 20 ms each) */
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

/**
 * The position of a stream: what was handed out last.
 */
typedef struct {

    uint32_t ssrc;
    uint16_t sequence_number; /* of the last frame played */

    uint16_t late_sequence_number; /* of the last late frame ... */
    uint8_t late;                  /* ... and how many there are in a row */

    uint16_t calm;  /* calls in a row which left a frame in the buffer */
    uint64_t call;  /* the call which handed out the last frame */

} played_stream;

/**
 * A stream whose first frame waits, see prebuffer
 */
typedef struct {

    uint32_t ssrc;
    uint64_t call; /* the first one it was not handed out with */

} waiting_stream;

typedef struct {

    ov_rtp_frame_buffer public;

    /* a list of hashes */
    ov_list *stages;
    ov_rtp_frame_buffer_config config;

    uint64_t calls; /* of ov_rtp_frame_buffer_get_current_frames */

    played_stream played[PLAYED_MAX];
    size_t num_played;

    waiting_stream waiting[WAITING_MAX];
    size_t num_waiting;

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

#define OV_RTP_FRAME_BUFFER_MAX_SSRCS 256

static inline ov_list *add_stage(ov_list *restrict stages,
                                 size_t const MAX_STAGES) {

    OV_ASSERT(stages);
    ov_list *new_stage = 0;

    if (MAX_STAGES <= stages->count(stages)) {
        return 0;
    }

    new_stage = ov_linked_list_create((ov_list_config){0});
    if (0 == new_stage) {
        return 0;
    }

    if (!stages->push(stages, new_stage)) {
        ov_list_free(new_stage);
        return 0;
    }

    return new_stage;
}

/******************************************************************************
 *                                INSET STUFF
 ******************************************************************************/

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

/*----------------------------------------------------------------------------*/

static inline ov_rtp_frame *insert_into_stage(ov_list *stage,
                                              ov_rtp_frame *frame) {

    OV_ASSERT(0 != stage);
    OV_ASSERT(0 != frame);

    uint32_t const SSID = frame->expanded.ssrc;
    uint16_t const SEQUENCE_NUMBER = frame->expanded.sequence_number;

    void *iter = stage->iter(stage);
    ov_rtp_frame *current = 0;

    for (size_t i = 1; 0 != iter; ++i) {

        iter = stage->next(stage, iter, (void **)&current);

        if (0 == current) {
            continue;
        }

        uint32_t const CURRENT_SSID = current->expanded.ssrc;

        if (SSID > CURRENT_SSID) {
            continue;
        }

        OV_ASSERT(SSID <= CURRENT_SSID);

        if (SSID < CURRENT_SSID) {

            if (stage->count(stage) >= OV_RTP_FRAME_BUFFER_MAX_SSRCS) {
                return (ov_rtp_frame *)ALREADY_PRESENT;
            }
            if (!stage->insert(stage, i, frame)) {
                return (ov_rtp_frame *)ALREADY_PRESENT;
            }
            return 0;
        }

        OV_ASSERT(SSID == CURRENT_SSID);

        int const ORDER = compare_sequence_numbers(
            SEQUENCE_NUMBER, current->expanded.sequence_number);

        if (0 < ORDER) {

            /* We cannot insert our frame here */
            return frame;
        }

        if (0 == ORDER) {

            return (ov_rtp_frame *)ALREADY_PRESENT;
        }

        /* Replace current frame with our frame */
        if (stage->set(stage, i, frame, (void **)&current))
            return current;
        return (ov_rtp_frame *)ALREADY_PRESENT;
    }

    if (stage->count(stage) >= OV_RTP_FRAME_BUFFER_MAX_SSRCS) {
        return (ov_rtp_frame *)ALREADY_PRESENT;
    }
    if (!stage->push(stage, frame)) {
        return (ov_rtp_frame *)ALREADY_PRESENT;
    }
    return 0;
}

/*----------------------------------------------------------------------------*/

static inline ov_rtp_frame *insert_into_stages(ov_list *stages,
                                               size_t const MAX_STAGES,
                                               ov_rtp_frame *frame,
                                               bool *stop_out) {

    OV_ASSERT(0 != stages);
    OV_ASSERT(0 != frame);

    if (0 != stop_out)
        *stop_out = false;

    ov_rtp_frame *remainder = frame;

    size_t const COUNT = stages->count(stages);

    if ((0 == COUNT) && (0 == add_stage(stages, MAX_STAGES))) {
        if (0 != stop_out)
            *stop_out = true;
        return remainder;
    }

    OV_ASSERT(0 != remainder);

    void *iter = stages->iter(stages);
    ov_list *stage = 0;

    while (0 != iter) {

        iter = stages->next(stages, iter, (void **)&stage);
        if (0 == stage)
            break;

        OV_ASSERT(0 != stage);
        OV_ASSERT(0 != remainder);

        ov_rtp_frame *retval = insert_into_stage(stage, remainder);

        if (0 == retval) {

            /* Successful inserted */
            return 0;
        }

        OV_ASSERT(0 != retval);

        if (ALREADY_PRESENT == retval) {
            /* Return whichever frame is NOT owned by any stage (either the
             * incoming duplicate/failed frame or a previously displaced
             * remainder), so the caller never frees a frame already stored. */
            if (0 != stop_out)
                *stop_out = true;
            return remainder;
        }

        remainder = retval;
        OV_ASSERT(0 != remainder);
        /* Proceed since we might be able to insert the remainder into
         * another stage */
    };

    return remainder;
}

/*----------------------------------------------------------------------------*/

static inline ov_rtp_frame *drop_frame_from_stage(ov_list *stage,
                                                  uint32_t const SSID) {
    OV_ASSERT(stage);

    void *iter = stage->iter(stage);
    ov_rtp_frame *frame = 0;

    for (size_t i = 1; 0 != iter; ++i) {

        iter = stage->next(stage, iter, (void **)&frame);
        if (!frame)
            continue;

        uint32_t const CURRENT_SSID = frame->expanded.ssrc;
        if (SSID == CURRENT_SSID) {
            return stage->remove(stage, i);
        }

        if (SSID < CURRENT_SSID) {
            /* Since the list is ordered, no SSID found */
            return 0;
        }
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static bool is_buffered(ov_list *stages, uint32_t const SSID) {

    OV_ASSERT(0 != stages);

    // there are no holes: a stream is in the first stage, or in none
    ov_list *stage = ov_list_get(stages, 1);
    void *iter = (0 == stage) ? 0 : stage->iter(stage);
    ov_rtp_frame *frame = 0;

    while (0 != iter) {

        iter = stage->next(stage, iter, (void **)&frame);

        if ((0 != frame) && (SSID <= frame->expanded.ssrc))
            return SSID == frame->expanded.ssrc;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static inline ov_rtp_frame *drop_oldest_frame(ov_list *stages,
                                              ov_rtp_frame const *frame) {

    /* This function is only called when all stages contain
     * a frame with frame->expanded.ssrc */
    OV_ASSERT(0 != stages);
    OV_ASSERT(0 != frame);

    uint32_t const SSID = frame->expanded.ssrc;
    size_t const COUNT = stages->count(stages);

    if (0 == COUNT)
        goto error;

    ov_list *prev_stage = 0;
    void *stage_iter = stages->iter(stages);

    if (0 == stage_iter)
        return 0;

    stage_iter = stages->next(stages, stage_iter, (void **)&prev_stage);

    if (0 == prev_stage)
        return 0;

    OV_ASSERT(0 != prev_stage);

    ov_rtp_frame *remainder = drop_frame_from_stage(prev_stage, SSID);
    OV_ASSERT(0 != remainder);

    while (0 != stage_iter) {

        ov_list *current_stage = 0;
        stage_iter = stages->next(stages, stage_iter, (void **)&current_stage);

        /* There MUST not be holes in our stages list ! */
        OV_ASSERT(0 != current_stage);

        ov_rtp_frame *frame_to_shift =
            drop_frame_from_stage(current_stage, SSID);

        OV_ASSERT(0 != frame_to_shift);

        void *old = insert_into_stage(prev_stage, frame_to_shift);
        if (0 != old) {
            /* Insertion failed (e.g. OOM); free shifted frame instead of
             * aborting or leaking it. */
            if (old != ALREADY_PRESENT)
                ov_rtp_frame_free(old);
            ov_rtp_frame_free(frame_to_shift);
        }

        prev_stage = current_stage;
        current_stage = 0;

        OV_ASSERT(0 != prev_stage);
    }

    return remainder;

error:

    return 0;
}

/******************************************************************************
 *                           POSITION OF THE STREAMS
 ******************************************************************************/

static void forget_played(internal_frame_buffer *self) {

    OV_ASSERT(0 != self);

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

    for (size_t i = 0; i < self->num_played; ++i) {

        if (ssrc != self->played[i].ssrc)
            continue;

        return is_expired(self, self->played + i) ? 0 : self->played + i;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

/**
 * Remember `frame` as the one its stream was played up to. If there is no
 * room, the stream which was not played for the longest time is forgotten.
 */
static played_stream *set_played(internal_frame_buffer *self,
                                 ov_rtp_frame const *frame) {

    OV_ASSERT(0 != self);
    OV_ASSERT(0 != frame);

    uint32_t const SSRC = frame->expanded.ssrc;

    played_stream *stream = 0;
    played_stream *oldest = self->played;

    for (size_t i = 0; (0 == stream) && (i < self->num_played); ++i) {

        if (SSRC == self->played[i].ssrc)
            stream = self->played + i;

        if (oldest->call > self->played[i].call)
            oldest = self->played + i;
    }

    if ((0 == stream) || is_expired(self, stream)) {

        if ((0 == stream) && (PLAYED_MAX > self->num_played)) {
            stream = self->played + self->num_played;
            ++self->num_played;
        }

        if (0 == stream)
            stream = oldest;

        *stream = (played_stream){.ssrc = SSRC};
    }

    stream->sequence_number = frame->expanded.sequence_number;
    stream->call = self->calls;

    return stream;
}

/*----------------------------------------------------------------------------*/

/**
 * Take the oldest frame of a stream out, its younger ones move up by one
 * stage.
 *
 * @return 0 if there is none
 */
static ov_rtp_frame *take_frame(ov_list *stages, uint32_t const SSID) {

    OV_ASSERT(0 != stages);

    void *iter = stages->iter(stages);
    if (0 == iter)
        return 0;

    ov_list *stage = 0;
    iter = stages->next(stages, iter, (void **)&stage);
    ov_rtp_frame *taken = (0 == stage) ? 0 : drop_frame_from_stage(stage, SSID);

    if (0 == taken)
        return 0;

    ov_rtp_frame *frame = 0;

    while (0 != iter) {

        ov_list *next = 0;
        iter = stages->next(stages, iter, (void **)&next);

        frame = (0 == next) ? 0 : drop_frame_from_stage(next, SSID);

        if (0 == frame)
            break;

        // there is room in the stage, the frame was just removed from it
        if (0 != insert_into_stage(stage, frame))
            frame = ov_rtp_frame_free(frame);

        stage = next;
    }

    // no empty stage: it was handed out as a moment without frames
    while (0 < stages->count(stages)) {

        stage = ov_list_get(stages, stages->count(stages));

        if (0 != stage->count(stage))
            break;

        ov_list_free(ov_list_remove(stages, stages->count(stages)));
    }

    return taken;
}

/*----------------------------------------------------------------------------*/

/**
 * Drop the oldest frame of a stream, its younger ones move up by one stage.
 *
 * @return false if there is none
 */
static bool skip_frame(ov_list *stages, uint32_t const SSID,
                       uint16_t *sequence_number) {

    ov_rtp_frame *frame = take_frame(stages, SSID);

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
 * distance, or by several late frames in order. What is left of the former
 * stream is dropped, it would be taken for the younger one.
 */
static bool is_late(internal_frame_buffer *self, ov_rtp_frame const *frame) {

    OV_ASSERT(0 != self);
    OV_ASSERT(0 != frame);

    uint32_t const SSRC = frame->expanded.ssrc;
    uint16_t const SEQUENCE_NUMBER = frame->expanded.sequence_number;

    played_stream *stream = get_played(self, SSRC);

    if (0 == stream)
        return false;

    int const ORDER =
        compare_sequence_numbers(SEQUENCE_NUMBER, stream->sequence_number);

    if (0 < ORDER) {
        stream->late = 0;
        return false;
    }

    if (-LATE_FRAMES_MAX <= ORDER) {

        bool const FOLLOWS =
            (0 != stream->late) &&
            ((uint16_t)(stream->late_sequence_number + 1) == SEQUENCE_NUMBER);

        stream->late = FOLLOWS ? stream->late + 1 : 1;
        stream->late_sequence_number = SEQUENCE_NUMBER;

        if (LATE_FRAMES_RESTART > stream->late)
            return true;
    }

    while (skip_frame(self->stages, SSRC, 0)) {
    }

    // nothing of the stream as it is now was played yet
    *stream = self->played[self->num_played - 1];
    --self->num_played;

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

        played_stream *stream = set_played(self, frame);

        if (!is_buffered(self->stages, stream->ssrc)) {
            stream->calm = 0;
            continue;
        }

        if (CALM_CALLS > ++stream->calm)
            continue;

        stream->calm = 0;
        skip_frame(self->stages, stream->ssrc, &stream->sequence_number);
    }
}

/*----------------------------------------------------------------------------*/

static size_t count_buffered(ov_list *stages, uint32_t const SSID) {

    size_t count = 0;
    void *stage_iter = stages->iter(stages);

    while (0 != stage_iter) {

        ov_list *stage = 0;
        stage_iter = stages->next(stages, stage_iter, (void **)&stage);
        void *iter = (0 == stage) ? 0 : stage->iter(stage);
        ov_rtp_frame *frame = 0;
        bool found = false;

        while ((0 != iter) && (!found)) {
            iter = stage->next(stage, iter, (void **)&frame);
            found = (0 != frame) && (SSID == frame->expanded.ssrc);
        }

        // there are no holes
        if (!found)
            break;

        ++count;
    }

    return count;
}

/*----------------------------------------------------------------------------*/

/**
 * Has the first frame of a stream to wait? `self->stages` hold the frames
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

    if ((PREBUFFER > WAITED) &&
        (PREBUFFER > count_buffered(self->stages, SSRC))) {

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
                                             stream->sequence_number) - 1;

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

        /* It took the place of the next one in the first stage, and that one
         * the place of the one behind: there is room for all of them, as this
         * frame was within just before */
        size_t const MAX_STAGES = self->config.num_frames_to_buffer_per_stream;
        bool stop = false;
        frame = insert_into_stages(self->stages, MAX_STAGES, frame, &stop);

        if ((0 != frame) && (!stop)) {

            ov_list *stage = add_stage(self->stages, MAX_STAGES);

            if ((0 != stage) && (0 == insert_into_stage(stage, frame)))
                frame = 0;
        }

        // no memory
        frame = ov_rtp_frame_free(frame);
    }
}

/******************************************************************************
 *                              TERMINATE STUFF
 ******************************************************************************/

/**
 * Wrapper to rtp_frame->free to be used with for_each()
 */
static bool free_rtp_frame(void *value, void *arg) {

    UNUSED(arg);

    ov_rtp_frame *frame = value;

    if (0 == frame)
        return true;

    return 0 == frame->free(frame);
}

/*----------------------------------------------------------------------------*/

static inline ov_list *free_stages(ov_list *restrict stages) {

    OV_ASSERT(0 != stages);

    ov_list *stage = stages->pop(stages);

    while (0 != stage) {

        /* Terminate all frames in hash */
        stage->for_each(stage, 0, free_rtp_frame);

        stage = stage->free(stage);

        stage = stages->pop(stages);
    };

    stages = stages->free(stages);

    return stages;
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

    ov_list *stages = internal->stages;

    if (0 != stages) {

        stages = free_stages(stages);
    }

    internal->stages = 0;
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
    buffer->stages = ov_linked_list_create((ov_list_config){0});
    if (0 == buffer->stages) {
        free(buffer);
        return 0;
    }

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

    ov_rtp_frame *remainder = frame;

    if (0 == remainder) {

        goto finish;
    }

    internal_frame_buffer *internal = as_internal_frame_buffer(self);

    if (0 == internal) {

        goto finish;
    }

    if (0 == internal->stages) {

        goto finish;
    }

    if (is_late(internal, frame)) {

        goto finish;
    }

    size_t const MAX_STAGES = internal->config.num_frames_to_buffer_per_stream;

    bool stop = false;
    remainder = insert_into_stages(internal->stages, MAX_STAGES, frame, &stop);

    if ((0 == remainder) || stop) {

        goto finish;
    }

    /* Ok, we got one frame too much, and its the one with the
     * topmost sequence number of SSID
     * We can try to add another stage at the end of the stages...*/

    ov_list *new_stage = add_stage(internal->stages, MAX_STAGES);

    if (0 != new_stage) {
        if (0 == insert_into_stage(new_stage, remainder)) {
            remainder = 0;
            goto finish;
        }
        /* Insertion into fresh stage failed (e.g. OOM): remove empty stage
         * so stages stay dense and return remainder to caller. */
        size_t count = internal->stages->count(internal->stages);
        if (count > 0) {
            ov_list *removed = internal->stages->remove(internal->stages, count);
            if (removed)
                removed->free(removed);
        }
        goto finish;
    }

    /* Ok, thus we have to drop the frame with the lowest sequence
     * number
     * to clear space for the frame ...
     */

    ov_rtp_frame *dropped_frame =
        drop_oldest_frame(internal->stages, remainder);

    if (0 == dropped_frame) {
        goto finish;
    }

    ov_rtp_frame *reinsert =
        insert_into_stages(internal->stages, MAX_STAGES, remainder, NULL);
    if (0 != reinsert) {
        reinsert->free(reinsert);
    }
    remainder = dropped_frame;

finish:

    return remainder;
}

/*----------------------------------------------------------------------------*/

ov_rtp_frame *ov_rtp_frame_buffer_find(ov_rtp_frame_buffer *self, uint32_t ssrc,
                                       uint16_t sequence_number) {

    internal_frame_buffer *internal = as_internal_frame_buffer(self);

    if ((0 == internal) || (0 == internal->stages))
        return 0;

    ov_list *stages = internal->stages;
    ov_list *stage = 0;
    void *stage_iter = stages->iter(stages);

    while (0 != stage_iter) {

        stage_iter = stages->next(stages, stage_iter, (void **)&stage);

        void *iter = (0 == stage) ? 0 : stage->iter(stage);
        ov_rtp_frame *frame = 0;

        while (0 != iter) {

            iter = stage->next(stage, iter, (void **)&frame);

            if ((0 != frame) && (ssrc == frame->expanded.ssrc) &&
                (sequence_number == frame->expanded.sequence_number))
                return frame;
        }
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_list *
ov_rtp_frame_buffer_get_current_frames(ov_rtp_frame_buffer *restrict self) {

    ov_list *current = 0;

    internal_frame_buffer *internal = as_internal_frame_buffer(self);

    // internal, not self: 0 for an object which is no frame buffer
    if ((0 != internal) && (0 != internal->stages)) {

        ov_list *stages = internal->stages;
        current = ov_list_cast(stages->remove(stages, 1));

        ++internal->calls;
        put_back_waiting(internal, current);
        update_played(internal, current);
    }

    return current;
}

/*----------------------------------------------------------------------------*/

ov_rtp_frame *ov_rtp_frame_buffer_pop_frame(ov_rtp_frame_buffer *self,
                                            uint32_t ssrc) {

    internal_frame_buffer *internal = as_internal_frame_buffer(self);

    if ((0 == internal) || (0 == internal->stages))
        return 0;

    ov_rtp_frame *frame = take_frame(internal->stages, ssrc);

    if (0 == frame)
        return 0;

    played_stream *stream = set_played(internal, frame);

    /* What is left now is the delay of the stream: update_played counted a
     * frame which is taken now */
    if (!is_buffered(internal->stages, ssrc))
        stream->calm = 0;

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
        goto finish;
    }

    fprintf(stream, "FRAME BUFFER %p\n", buffer);

    ov_list *stages = internal->stages;

    if (0 == stages) {
        fprintf(stream, "STAGES == NULL\n");
        goto finish;
    }

    ov_list *stage = 0;
    void *iter = stages->iter(stages);

    for (size_t i = 0; 0 != iter; ++i) {

        iter = stages->next(stages, iter, (void **)&stage);

        fprintf(stream, "        STAGE [%zu]:   ", i);

        if (0 == stage) {
            fprintf(stream, "NULL\n");
            continue;
        }

        fprintf(stream, "\n");

        ov_rtp_frame *frame = 0;
        void *frame_iter = stage->iter(stage);

        for (size_t j = 0; 0 != frame_iter; ++j) {

            frame_iter = stage->next(stage, frame_iter, (void **)&frame);

            fprintf(stream, "                [%zu]:   ", j);

            if (0 == frame) {
                fprintf(stream, " NULL\n");
                continue;
            }

            fprintf(stream, "SSID == %" PRIu32 " SEQ == %" PRIu16 "\n",
                    frame->expanded.ssrc, frame->expanded.sequence_number);
        }
    }

finish:

    NOP;
}

/*----------------------------------------------------------------------------*/

bool ov_rtp_frame_buffer_clear(ov_rtp_frame_buffer *self){

    if (!self) goto error;

    internal_frame_buffer *internal = as_internal_frame_buffer((void *)self);

    if ((0 == internal) || (0 == internal->stages))
        goto error;

    forget_played(internal);

    ov_list *stages = internal->stages;
    ov_list *frames = ov_list_pop(stages);
    
    while(frames){

        ov_rtp_frame *frame = ov_list_pop(frames);

        while(frame){

            frame = ov_rtp_frame_free(frame);
            frame = ov_list_pop(frames);
        }

        frames = ov_list_free(frames);
        frames = ov_list_pop(stages);

    }

    return true;

error:
    return false;
}