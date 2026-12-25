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
*/
/**
        @file           fuzz_frame_buffer.c

        Operations on an ov_rtp_frame_buffer, read from the input: frames
        of a few streams in any order, intervals taken, frames popped,
        found and the buffer cleared. Checks what the buffer hands out and,
        after each operation, the invariants of each stream buffered (it
        includes ov_rtp_frame_buffer.c): no more frames than configured, no
        sequence number twice, the frames of a stream in order sorted and
        their span right, the index of the buffered streams.

        The buffer is kept for the next input of the same configuration,
        cleared (and checked to be as new): a buffer is a large allocation,
        made and zeroed for each input before.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include "../../../src/lib/ov_rtp/src/ov_rtp_frame_buffer.c"

#include <ov_base/ov_list.h>
#include <ov_rtp/ov_rtp_frame.h>
#include <ov_rtp/ov_rtp_frame_buffer.h>

/*----------------------------------------------------------------------------*/

typedef struct {
    const uint8_t *data;
    size_t size;
} input;

static uint8_t next(input *in) {

    if (0 == in->size)
        return 0;

    --in->size;
    return *in->data++;
}

/*----------------------------------------------------------------------------*/

static ov_rtp_frame *frame_of(uint32_t ssrc, uint16_t sequence_number) {

    ov_rtp_frame *frame = ov_rtp_frame_encode(&(ov_rtp_frame_expansion){
        .version = RTP_VERSION_2,
        .ssrc = ssrc,
        .sequence_number = sequence_number,
    });

    FUZZ_CHECK(0 != frame);
    return frame;
}

/*----------------------------------------------------------------------------*/

/* One frame per stream, ordered by SSRC */
static void check_and_free_current(ov_list *current) {

    if (0 == current)
        return;

    bool first = true;
    uint32_t last = 0;

    ov_rtp_frame *frame = ov_list_pop(current);

    // popped from the end: descending
    while (0 != frame) {

        FUZZ_CHECK(first || (frame->expanded.ssrc < last));
        first = false;
        last = frame->expanded.ssrc;

        frame = ov_rtp_frame_free(frame);
        frame = ov_list_pop(current);
    }

    ov_list_free(current);
}

/*----------------------------------------------------------------------------*/

static void check_stream(internal_frame_buffer *self, ssrc_stream *s) {

    FUZZ_CHECK(s->used);
    FUZZ_CHECK(0 < s->count);
    FUZZ_CHECK(s->count <= s->capacity);
    FUZZ_CHECK(s->count <= self->config.num_frames_to_buffer_per_stream);
    FUZZ_CHECK(s == get_stream(self, s->ssrc));

    uint32_t span = 0;
    bool ordered = true;

    for (size_t i = 0; i < s->count; ++i) {

        ov_rtp_frame const *frame = *ring_at(s, i);
        FUZZ_CHECK(0 != frame);
        FUZZ_CHECK(s->ssrc == frame->expanded.ssrc);

        // a sequence number once only, in order or not
        for (size_t k = i + 1; k < s->count; ++k)
            FUZZ_CHECK(sequence_number_at(s, i) != sequence_number_at(s, k));

        if (0 == i)
            continue;

        uint32_t const D =
            distance(sequence_number_at(s, i - 1), sequence_number_at(s, i));
        span += D;
        if ((0 == D) || (0x8000 <= D) || (0x8000 <= span))
            ordered = false;
    }

    // ordered as set: each frame younger than the one before
    FUZZ_CHECK(s->ordered == ordered);
    FUZZ_CHECK(!ordered || (span == s->span));
}

/*----------------------------------------------------------------------------*/

static void check_invariants(internal_frame_buffer *self) {

    FUZZ_CHECK(self->num_buffered <= OV_RTP_FRAME_BUFFER_MAX_SSRCS);
    FUZZ_CHECK(self->num_free <= STREAMS_MAX);

    for (size_t i = 0; i < self->num_buffered; ++i) {

        ssrc_stream *s = self->buffered[i];
        FUZZ_CHECK(0 != s);
        FUZZ_CHECK((int32_t)i == s->buffered);
        check_stream(self, s);
    }
}

/*----------------------------------------------------------------------------*/

/* Kept for the next input of the same configuration */
static ov_rtp_frame_buffer *g_buffer = 0;
static ov_rtp_frame_buffer_config g_config = {0};

static ov_rtp_frame_buffer *buffer_for(ov_rtp_frame_buffer_config config) {

    if ((0 != g_buffer) &&
        (g_config.num_frames_to_buffer_per_stream ==
         config.num_frames_to_buffer_per_stream) &&
        (g_config.hold_gaps == config.hold_gaps) &&
        (g_config.prebuffer == config.prebuffer))
        return g_buffer;

    if (0 != g_buffer)
        FUZZ_CHECK(0 == ov_rtp_frame_buffer_free(g_buffer));

    g_config = config;
    g_buffer = ov_rtp_frame_buffer_create(config);
    FUZZ_CHECK(0 != g_buffer);
    return g_buffer;
}

/*----------------------------------------------------------------------------*/

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    input in = {.data = data, .size = size};

    ov_rtp_frame_buffer *buffer =
        buffer_for((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 1 + next(&in) % 16,
            .hold_gaps = next(&in) % 4,
            .prebuffer = next(&in) % 4,
        });

    internal_frame_buffer *internal = as_internal_frame_buffer(buffer);
    FUZZ_CHECK(0 != internal);

    /* SSRCs: a few, to hit the same streams, or many of them for the limit
     * of streams */
    uint32_t const SPREAD = (next(&in) & 1) ? 300 : 4;

    while (0 < in.size) {

        uint8_t const OP = next(&in);
        uint32_t const SSRC = 1 + (next(&in) * 7) % SPREAD;
        uint16_t sequence_number = next(&in);
        sequence_number = (uint16_t)((sequence_number << 8) | next(&in));

        switch (OP % 8) {

        case 0:
        case 1:
        case 2: {

            ov_rtp_frame *frame = frame_of(SSRC, sequence_number);
            ov_rtp_frame *remainder = ov_rtp_frame_buffer_add(buffer, frame);

            if (0 != remainder)
                ov_rtp_frame_free(remainder);

            break;
        }

        case 3:

            // a burst of frames in order
            for (uint16_t i = 0; i < OP / 8; ++i) {

                ov_rtp_frame *remainder = ov_rtp_frame_buffer_add(
                    buffer, frame_of(SSRC, (uint16_t)(sequence_number + i)));

                if (0 != remainder)
                    ov_rtp_frame_free(remainder);
            }

            break;

        case 4:
        case 5:

            check_and_free_current(
                ov_rtp_frame_buffer_get_current_frames(buffer));
            break;

        case 6: {

            // of a stream in order, the oldest frame is popped
            ssrc_stream *s = get_stream(internal, SSRC);
            bool const ORDERED = (0 != s) && (0 < s->count) && s->ordered;
            uint16_t const OLDEST = ORDERED ? sequence_number_at(s, 0) : 0;

            ov_rtp_frame *frame = ov_rtp_frame_buffer_pop_frame(buffer, SSRC);

            if (0 != frame) {
                FUZZ_CHECK(SSRC == frame->expanded.ssrc);
                FUZZ_CHECK(!ORDERED ||
                           (OLDEST == frame->expanded.sequence_number));
                ov_rtp_frame_free(frame);
            }

            ov_rtp_frame const *found =
                ov_rtp_frame_buffer_find(buffer, SSRC, sequence_number);

            FUZZ_CHECK((0 == found) ||
                       ((SSRC == found->expanded.ssrc) &&
                        (sequence_number == found->expanded.sequence_number)));
            break;
        }

        case 7:

            if (0 == OP % 64)
                FUZZ_CHECK(ov_rtp_frame_buffer_clear(buffer));
            break;
        }

        check_invariants(internal);
    }

    // take what is left, the rest is cleared
    for (size_t i = 0; i < 17; ++i) {
        check_and_free_current(ov_rtp_frame_buffer_get_current_frames(buffer));
        check_invariants(internal);
    }

    // as new for the next input: no frame, no stream known
    FUZZ_CHECK(ov_rtp_frame_buffer_clear(buffer));
    FUZZ_CHECK(0 == internal->num_buffered);
    FUZZ_CHECK(0 == internal->num_played);
    FUZZ_CHECK(0 == internal->num_waiting);
    FUZZ_CHECK(STREAMS_MAX == internal->num_free);

    return 0;
}
