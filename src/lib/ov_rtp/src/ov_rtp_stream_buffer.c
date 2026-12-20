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

#include "../include/ov_rtp_stream_buffer.h"

/*----------------------------------------------------------------------------*/

#ifdef __STDC_NO_ATOMICS__
#error("Require atomics to be present")
#endif

#include <ov_base/ov_utils.h>
#include <pthread.h>
#include <stdlib.h>

/*----------------------------------------------------------------------------*/

struct ov_rtp_stream_buffer {

    pthread_mutex_t lock;
    uint32_t lowest_acceptable_ssid;
    uint32_t top_acceptable_ssid;

    uint32_t blocked_ssid;

    // This defines the size of the buffer as well as our sliding window
    size_t max_num_frames;
    ov_rtp_frame **frames;

    bool stream_started;
    uint16_t sliding_window_start;

    size_t sliding_window_misses;
    size_t max_sliding_window_misses;
};

/*----------------------------------------------------------------------------*/

ov_rtp_stream_buffer *ov_rtp_stream_buffer_create(size_t max_num_frames) {

    if ((0 < max_num_frames && max_num_frames < 0x8000)) {

        ov_rtp_stream_buffer *self = calloc(1, sizeof(ov_rtp_stream_buffer));

        if (0 == self)
            return 0;

        self->max_num_frames = max_num_frames;
        self->frames = calloc(max_num_frames, sizeof(ov_rtp_frame *));

        if (0 == self->frames)
            return ov_free(self);
        self->sliding_window_start = 0;
        self->stream_started = false;
        self->max_sliding_window_misses = 5;

        if (0 != pthread_mutex_init(&self->lock, NULL)) {
            self->frames = ov_free(self->frames);
            return ov_free(self);
        }

        return self;

    } else {

        return 0;
    }
}

/*----------------------------------------------------------------------------*/

static bool lock(ov_rtp_stream_buffer const *self) {

    ov_rtp_stream_buffer *self_mut = (ov_rtp_stream_buffer *)self;

    if (0 != self_mut) {

        return (0 == pthread_mutex_lock(&self_mut->lock));

    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static void unlock(ov_rtp_stream_buffer const *self) {

    ov_rtp_stream_buffer *self_mut = (ov_rtp_stream_buffer *)self;

    if (0 != self_mut) {
        pthread_mutex_unlock(&self_mut->lock);
    }
}

/*----------------------------------------------------------------------------*/

static bool clear_frames(ov_rtp_frame **frames_array, size_t array_capacity) {

    if (0 != frames_array) {

        for (size_t i = 0; i < array_capacity; ++i) {
            frames_array[i] = ov_rtp_frame_free(frames_array[i]);
        }

        return true;
    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

ov_rtp_stream_buffer *ov_rtp_stream_buffer_free(ov_rtp_stream_buffer *self) {

    if (!lock(self))
        return self;

    if (!clear_frames(self->frames, self->max_num_frames)) {
        unlock(self);
        return self;
    }

    self->frames = ov_free(self->frames);
    unlock(self);
    pthread_mutex_destroy(&self->lock);
    return ov_free(self);
}

/*----------------------------------------------------------------------------*/

static void reset_stream(ov_rtp_stream_buffer *self,
                         uint16_t sliding_window_start) {

    if (0 != self) {

        self->sliding_window_start = sliding_window_start;
        self->sliding_window_misses = 0;

        self->stream_started = false;

        clear_frames(self->frames, self->max_num_frames);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_rtp_stream_buffer_accept(ov_rtp_stream_buffer *self,
                                 uint32_t bottom_ssid, uint32_t top_ssid) {

    if (bottom_ssid > top_ssid) {
        uint32_t temp = top_ssid;
        top_ssid = bottom_ssid;
        bottom_ssid = temp;
    }

    if ((0 < bottom_ssid) && lock(self)) {

        self->lowest_acceptable_ssid = bottom_ssid;
        self->top_acceptable_ssid = top_ssid;

        reset_stream(self, 0);

        unlock(self);

        return true;

    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_rtp_stream_buffer_set_blocked_ssid(ov_rtp_stream_buffer *self,
                                           uint32_t blocked_ssid) {

    if (lock(self)) {

        self->blocked_ssid = blocked_ssid;
        unlock(self);

        return true;

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_rtp_stream_buffer_dont_accept_any(ov_rtp_stream_buffer *self) {

    if (lock(self)) {

        self->lowest_acceptable_ssid = 0;
        self->top_acceptable_ssid = 0;

        reset_stream(self, 0);

        unlock(self);
        return true;

    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static size_t index_for(uint16_t sequence_number,
                        uint16_t sliding_window_start) {

    /* The distance within the 16 bit of a sequence number: 3 for the
     * number 1 and a window which starts at 65534. Without the cast the
     * difference is a negative int, as a size_t far outside of each
     * window: the frames behind the wrap of the sequence number were
     * dropped, and the stream reset. */
    return (uint16_t)(sequence_number - sliding_window_start);
}

/*----------------------------------------------------------------------------*/

/**
 * A frame in front of the window - the half of the number space in front
 * of its start - which the window has to move to. A frame behind the window
 * is late.
 */
static bool is_in_front_of_window(size_t index, size_t capacity) {

    return (index >= capacity) && (index < 0x8000);
}

/*----------------------------------------------------------------------------*/

static void shift_frames_to_start(ov_rtp_frame **array,
                                  size_t offset_from_start, size_t capacity);

/**
 * Called for a frame in front of the window, if the first slot of the window
 * is empty: the frame for it was lost (or is that late that newer frames do
 * not fit any more). The window moves to the first frame buffered, or - if
 * there is none - to the new frame. No frame buffered is dropped.
 *
 * Without, the window only moved if its first frame was fetched. One frame
 * lost, and nothing was fetched any more, each further frame ended up outside
 * of the window, until the stream was reset and everything buffered dropped.
 */
static void skip_lost_frames(ov_rtp_stream_buffer *self,
                             uint16_t sequence_number) {

    size_t capacity = self->max_num_frames;

    if (0 != self->frames[0])
        return;

    size_t first = 0;

    while ((first < capacity) && (0 == self->frames[first]))
        ++first;

    if (first == capacity) {

        self->sliding_window_start = sequence_number;

    } else {

        shift_frames_to_start(self->frames, first, capacity);
        self->sliding_window_start =
            (uint16_t)(self->sliding_window_start + first);
    }
}

/*----------------------------------------------------------------------------*/

typedef enum { IR_OK, IR_DOUBLETTE, IR_OUT_OF_RANGE } insertion_result;

static insertion_result insert_into_frames_array(ov_rtp_frame *frame,
                                                 uint16_t sliding_window_start,
                                                 ov_rtp_frame **frames,
                                                 size_t capacity) {

    size_t index =
        index_for(frame->expanded.sequence_number, sliding_window_start);

    if (index >= capacity) {

        return IR_OUT_OF_RANGE;

    } else if (0 != frames[index]) {

        return IR_DOUBLETTE;

    } else {

        frames[index] = frame;
        return IR_OK;
    }
}

/*----------------------------------------------------------------------------*/

static bool is_frame_accepted(ov_rtp_stream_buffer const *self, uint32_t ssrc) {

    OV_ASSERT(0 != self);

    /* Nothing is accepted (ov_rtp_stream_buffer_dont_accept_any): kept as
     * the range 0 - 0, which SSRC 0 is part of. It was refused only as
     * long as the blocked SSRC happened to be 0 as well. */
    if (0 == self->top_acceptable_ssid)
        return false;

    return (ssrc != self->blocked_ssid) &&
           (self->lowest_acceptable_ssid <= ssrc) &&
           (ssrc <= self->top_acceptable_ssid);
}

/*----------------------------------------------------------------------------*/

static void treat_out_of_range_frame(ov_rtp_stream_buffer *self,
                                     uint16_t sliding_window_start) {

    if ((0 != self) &&
        (++self->sliding_window_misses > self->max_sliding_window_misses)) {

        reset_stream(self, sliding_window_start);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_rtp_stream_buffer_put(ov_rtp_stream_buffer *self, ov_rtp_frame *frame) {

    if ((0 != frame) && lock(self)) {

        bool ok = false;

        uint32_t ssrc = frame->expanded.ssrc;

        if (is_frame_accepted(self, ssrc)) {

            size_t capacity = self->max_num_frames;
            ov_rtp_frame **frames = self->frames;

            if (!self->stream_started) {

                OV_ASSERT(0 == frames[0]);

                self->stream_started = true;
                self->sliding_window_start = frame->expanded.sequence_number;
                frames[0] = frame;
                ok = true;

            } else {

                if (is_in_front_of_window(
                        index_for(frame->expanded.sequence_number,
                                  self->sliding_window_start),
                        capacity)) {

                    skip_lost_frames(self, frame->expanded.sequence_number);
                }

                switch (insert_into_frames_array(
                    frame, self->sliding_window_start, frames, capacity)) {

                case IR_OK:
                    ok = true;
                    self->sliding_window_misses = 0;
                    break;

                case IR_DOUBLETTE:
                    ok = false;
                    break;

                case IR_OUT_OF_RANGE:
                    treat_out_of_range_frame(self,
                                             frame->expanded.sequence_number);
                    break;
                };
            }
        }

        unlock(self);

        return ok;

    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static ssize_t high_index_of_current_chunk(ov_rtp_frame const *const *frames,
                                           size_t capacity) {

    if ((0 != frames) && (0 != frames[0])) {

        uint16_t seq = frames[0]->expanded.sequence_number;

        size_t index = 0;
        for (size_t i = 1; (i < capacity) && (0 != frames[i]); ++i) {

            // 65535 is followed by 0
            if ((uint16_t)(seq + 1) == frames[i]->expanded.sequence_number) {
                ++seq;
                ++index;
            } else {
                break;
            }
        }

        return (ssize_t)index;

    } else {
        return -1;
    }
}

/*----------------------------------------------------------------------------*/

ov_rtp_stream_buffer_lookahead_info
ov_rtp_stream_buffer_lookahead(ov_rtp_stream_buffer const *self) {

    ov_rtp_stream_buffer_lookahead_info lai = {0};

    if (lock(self)) {

        if (0 != self->frames[0]) {

            lai.sequence_number = self->frames[0]->expanded.sequence_number;
            lai.number_of_frames_ready =
                (size_t)(1 + high_index_of_current_chunk(
                        (ov_rtp_frame const *const *)self->frames,
                        self->max_num_frames));
        }

        unlock(self);
    }

    return lai;
}

/*----------------------------------------------------------------------------*/

static void shift_frames_to_start(ov_rtp_frame **array,
                                  size_t offset_from_start, size_t capacity) {

    if ((0 < offset_from_start) && (0 != array)) {

        for (size_t i = 0; i < capacity; ++i) {
            if (i + offset_from_start < capacity) {
                array[i] = array[i + offset_from_start];
            } else {
                array[i] = 0;
            }
        }
    }
}

/*----------------------------------------------------------------------------*/

ssize_t ov_rtp_stream_buffer_get(ov_rtp_stream_buffer *self,
                                 ov_rtp_frame **array,
                                 size_t frames_to_return) {

    ssize_t result = -1;

    if (lock(self)) {

        if (0 != array) {

            size_t number_of_returned_frames = 0;

            for (size_t i = 0;
                 (i < frames_to_return) && (i < self->max_num_frames) &&
                 (0 != self->frames[i]);
                 ++number_of_returned_frames, ++i) {

                array[i] = self->frames[i];
                self->frames[i] = 0;
            }

            shift_frames_to_start(self->frames, number_of_returned_frames,
                                  self->max_num_frames);

            /* Might and is totally fine to overflow */
            self->sliding_window_start += number_of_returned_frames;

            result = (ssize_t)number_of_returned_frames;
        }

        unlock(self);
    }

    return result;
}

/*----------------------------------------------------------------------------*/

typedef struct {
    size_t slot;
    uint32_t ssrc;
    uint16_t seq;
} print_slot_entry;

void ov_rtp_stream_buffer_print(ov_rtp_stream_buffer const *self, FILE *out) {

    if ((0 == self) || (0 == out) || !(self->max_num_frames > 0))
        return;

    print_slot_entry stack_entries[64];
    print_slot_entry *entries = stack_entries;
    size_t count = 0;

    if (!lock(self))
        return;

    size_t cap = self->max_num_frames;
    if (cap > 64) {
        entries = calloc(cap, sizeof(print_slot_entry));
        if (!entries) {
            entries = stack_entries;
            cap = 64;
        }
    }

    for (ssize_t i = (ssize_t)self->max_num_frames - 1; i >= 0; --i) {
        if (0 != self->frames[i] && count < cap) {
            entries[count].slot = (size_t)i;
            entries[count].ssrc = self->frames[i]->expanded.ssrc;
            entries[count].seq = self->frames[i]->expanded.sequence_number;
            count++;
        }
    }

    unlock(self);

    fprintf(out, "RTP Stream buffer contains:\n\n");
    for (size_t i = 0; i < count; ++i) {
        fprintf(out, "Slot %zu:   SSID: %" PRIu32 "   SEQ %" PRIu16 "\n",
                entries[i].slot, entries[i].ssrc, entries[i].seq);
    }

    if (entries != stack_entries)
        free(entries);
}

/*----------------------------------------------------------------------------*/
