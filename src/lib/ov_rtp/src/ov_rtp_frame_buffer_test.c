/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_rtp_frame_buffer_test.c
        @author         Michael Beer

        @date           2019-02-15

        @ingroup        ov_rtp

        @brief          Unit tests of ov_rtp_frame_buffer_test


        ------------------------------------------------------------------------
*/
#include "ov_rtp_frame_buffer.c"

#include <ov_base/ov_utils.h>
#include <ov_test/ov_test.h>
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static ov_rtp_frame *create_test_frame(uint32_t ssid, uint32_t sequence_number,
                                       ov_list *frame_list) {

    uint8_t input_bytes[1024] = {RTP_VERSION_2 << 6};

    size_t num_bytes = RTP_HEADER_MIN_LENGTH;

    ov_rtp_frame *frame = ov_rtp_frame_decode(input_bytes, num_bytes);

    OV_ASSERT(frame);

    if (0 != frame_list) {
        frame_list->push(frame_list, frame);
    }

    frame->expanded.ssrc = ssid;
    frame->expanded.sequence_number = sequence_number;

    return frame;
}

/*----------------------------------------------------------------------------*/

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

void *free_frame_list(ov_list *list) {

    if (0 == list)
        return 0;

    list->for_each(list, 0, free_rtp_frame);

    return list->free(list);
}

/*----------------------------------------------------------------------------*/

bool gather_ssids(void *arg, void const *key, void *value) {

    UNUSED(value);

    ov_list *list = arg;
    testrun(list);
    list->push(list, (void *)key);

    return true;
}

/*----------------------------------------------------------------------------*/

#define FILL_BUFFER(buffer, ...)                                               \
    fill_buffer(buffer, (uint32_t[][2]){__VA_ARGS__, {0, 0}})

bool fill_buffer(ov_rtp_frame_buffer *buffer, uint32_t const data[][2]) {

    size_t i = 0;

    while ((0 != data[i][1]) || (0 != data[i][0])) {

        ov_rtp_frame_buffer_add(buffer,
                                create_test_frame(data[i][0], data[i][1], 0));

        ++i;
    };

    return true;
}

/*----------------------------------------------------------------------------*/

/**
 * Checks whether `list` contains EXACTLY frames with ssid and sequence_number
 * @param expected array of uint32_t[2]. Last element MUST be {0, 0}
 */
#define LIST_CONTAINS(list, ...)                                               \
    list_contains(list, (uint32_t[][2]){__VA_ARGS__, {0, 0}})

bool list_contains(ov_list *list, uint32_t const expected[][2]) {

    if (0 == list)
        return false;

    size_t i = 0;

    bool found = false;

    while ((0 != expected[i][1]) || (0 != expected[i][0])) {

        found = false;

        size_t const count = list->count(list);

        for (size_t j = 1; count >= j; ++j) {

            ov_rtp_frame const *frame = list->get(list, j);
            uint32_t const ssid = frame->expanded.ssrc;
            uint32_t const sequence_number = frame->expanded.sequence_number;
            found = (ssid == expected[i][0]);
            found = (sequence_number == expected[i][1]);

            if (found) {
                ov_rtp_frame *f = list->remove(list, j);
                f = f->free(f);
                break;
            }
        }

        if (!found)
            return false;

        ++i;
    }

    found = list->count(list) == 0;

    return found;
}

/******************************************************************************
 *                                   TESTS
 ******************************************************************************/

int test_ov_rtp_frame_buffer_create(void) {

    ov_rtp_frame_buffer_config config = {0};

    ov_rtp_frame_buffer *buffer = ov_rtp_frame_buffer_create(config);
    testrun(0 != buffer);
    testrun(0 != buffer->free);

    buffer = buffer->free(buffer);

    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = 3,
    });

    testrun(0 != buffer);

    buffer = buffer->free(buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_frame_buffer_add(void) {

    ov_rtp_frame *frame = create_test_frame(1, 1, 0);

    testrun(frame == ov_rtp_frame_buffer_add(0, frame));

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 1,
        });

    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    /* The same frame cannot be inserted twice */
    testrun(frame == ov_rtp_frame_buffer_add(buffer, frame));
    frame = 0; /* Frame contained in buffer ! */

    frame = create_test_frame(1, 1, 0);
    /* Same SSID and same sequence number cannot be inserted twice */

    ov_rtp_frame *old = ov_rtp_frame_buffer_add(buffer, frame);
    testrun(0 != old);
    old = old->free(old);

    ov_rtp_frame *frame_smaller_sequence_number = create_test_frame(2, 1, 0);
    testrun(0 ==
            ov_rtp_frame_buffer_add(buffer, frame_smaller_sequence_number));

    frame = create_test_frame(2, 2, 0);
    ov_rtp_frame const *remainder = ov_rtp_frame_buffer_add(buffer, frame);
    testrun(0 != remainder);
    testrun(remainder == frame_smaller_sequence_number);

    frame_smaller_sequence_number =
        frame_smaller_sequence_number->free(frame_smaller_sequence_number);

    buffer = buffer->free(buffer);

    /**********************************************************************
     *               buffering 2 frames per stream
     **********************************************************************/

    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = 2,
    });

    frame = create_test_frame(1, 1, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    /* the same frame cannot be inserted twice */
    testrun(frame == ov_rtp_frame_buffer_add(buffer, frame));
    frame = 0; /* Frame contained in frame buffer ! */

    frame = create_test_frame(1, 1, 0);
    /* same ssid and same sequence number cannot be inserted twice */

    testrun(frame == ov_rtp_frame_buffer_add(buffer, frame));
    frame = frame->free(frame);

    frame_smaller_sequence_number = create_test_frame(2, 1, 0);
    testrun(0 ==
            ov_rtp_frame_buffer_add(buffer, frame_smaller_sequence_number));

    frame = create_test_frame(2, 2, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    frame = create_test_frame(2, 3, 0);
    remainder = ov_rtp_frame_buffer_add(buffer, frame);
    testrun(frame_smaller_sequence_number == remainder);

    frame_smaller_sequence_number =
        frame_smaller_sequence_number->free(frame_smaller_sequence_number);
    remainder = 0;

    frame = create_test_frame(2, 2, 0);
    testrun(frame == ov_rtp_frame_buffer_add(buffer, frame));
    frame = frame->free(frame);

    frame = create_test_frame(3, 1, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    buffer = buffer->free(buffer);

    /**********************************************************************
     *               buffering 3 frames per stream
     **********************************************************************/

    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = 3,
    });

    frame = create_test_frame(1, 1, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    /* the same frame cannot be inserted twice */
    testrun(frame == ov_rtp_frame_buffer_add(buffer, frame));
    frame = 0; /* Frame contained in frame buffer */

    frame = create_test_frame(1, 1, 0);
    /* same ssid and same sequence number cannot be inserted twice */

    testrun(frame = ov_rtp_frame_buffer_add(buffer, frame));
    frame = frame->free(frame);

    frame_smaller_sequence_number = create_test_frame(2, 1, 0);
    testrun(0 ==
            ov_rtp_frame_buffer_add(buffer, frame_smaller_sequence_number));

    frame = create_test_frame(2, 2, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    frame = create_test_frame(2, 3, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    frame = create_test_frame(1, 3, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    /* Same again ... */
    frame = create_test_frame(1, 3, 0);
    testrun(frame == ov_rtp_frame_buffer_add(buffer, frame));
    frame = frame->free(frame);

    frame = create_test_frame(3, 3, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    frame = create_test_frame(3, 1, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    frame = create_test_frame(2, 4, 0);

    /* All stages got SSID 2, now add a newer frame -> the oldest
     * (with the lowest SEQUENCE NUMBER) should be dropped */
    frame = ov_rtp_frame_buffer_add(buffer, frame);
    testrun(frame_smaller_sequence_number == frame);
    frame = frame->free(frame);

    frame_smaller_sequence_number = 0;

    frame = create_test_frame(2, 2, 0);
    testrun(frame == ov_rtp_frame_buffer_add(buffer, frame));
    frame = frame->free(frame);

    frame = create_test_frame(3, 2, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    frame = create_test_frame(3, 2, 0);
    testrun(frame == ov_rtp_frame_buffer_add(buffer, frame));
    frame = frame->free(frame);

    frame = create_test_frame(3, 5, 0);
    frame = ov_rtp_frame_buffer_add(buffer, frame);
    testrun(0 != frame);
    frame = frame->free(frame);

    frame = create_test_frame(122, 2, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    frame = create_test_frame(122, 17, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    frame = create_test_frame(122, 1, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    frame = create_test_frame(122, 14, 0);
    frame = ov_rtp_frame_buffer_add(buffer, frame);
    testrun((0 != frame) && (122 == frame->expanded.ssrc) &&
            (1 == frame->expanded.sequence_number));
    frame = frame->free(frame);

    buffer = buffer->free(buffer);

    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = 3,
    });

    frame = create_test_frame(2, 2, 0);
    testrun(0 != frame);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));
    frame = create_test_frame(1, 2, 0);
    testrun(0 != frame);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));
    frame = create_test_frame(2, 1, 0);
    testrun(0 != frame);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));
    frame = create_test_frame(3, 3, 0);
    testrun(0 != frame);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    buffer = buffer->free(buffer);
    testrun(0 == buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_frame_buffer_get_current_frames(void) {

    testrun(0 == ov_rtp_frame_buffer_get_current_frames(0));

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 1,
        });

    ov_list *current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(0 == current);

    /* Now, fill the buffer with stuff. The streams start again with each
     * step: what was played before is forgotten. */
    ov_rtp_frame *frame = create_test_frame(1, 2, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(1 == ov_list_count(current));

    testrun(LIST_CONTAINS(current, {1, 2}));

    current = free_frame_list(current);

    forget_played(as_internal_frame_buffer(buffer));
    FILL_BUFFER(buffer, {1, 2}, {2, 1});

    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(LIST_CONTAINS(current, {1, 2}, {2, 1}));

    current = free_frame_list(current);

    forget_played(as_internal_frame_buffer(buffer));
    FILL_BUFFER(buffer, {1, 2}, {2, 1}, {3, 3});
    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(LIST_CONTAINS(current, {1, 2}, {2, 1}, {3, 3}));

    current = free_frame_list(current);

    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(0 == current);

    buffer = buffer->free(buffer);

    /**********************************************************************
                         Check with more stages
     **********************************************************************/
    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = 3,
    });

    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(0 == current);

    /* Now, fill the buffer with stuff */
    frame = create_test_frame(1, 2, 0);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));

    current = ov_rtp_frame_buffer_get_current_frames(buffer);

    testrun(LIST_CONTAINS(current, {1, 2}));

    current = free_frame_list(current);

    forget_played(as_internal_frame_buffer(buffer));
    FILL_BUFFER(buffer, {1, 2}, {2, 1});

    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(LIST_CONTAINS(current, {1, 2}, {2, 1}));

    current = free_frame_list(current);

    forget_played(as_internal_frame_buffer(buffer));
    FILL_BUFFER(buffer, {1, 2}, {2, 1}, {3, 3});
    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(LIST_CONTAINS(current, {1, 2}, {2, 1}, {3, 3}));

    current = free_frame_list(current);

    forget_played(as_internal_frame_buffer(buffer));
    FILL_BUFFER(buffer, {2, 2}, {1, 2}, {2, 1}, {3, 3});
    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(LIST_CONTAINS(current, {1, 2}, {2, 1}, {3, 3}));

    current = free_frame_list(current);

    forget_played(as_internal_frame_buffer(buffer));
    FILL_BUFFER(buffer, {1, 2}, {2, 1}, {3, 3});
    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(LIST_CONTAINS(current, {1, 2}, {2, 1}, {3, 3}));
    current = free_frame_list(current);

    forget_played(as_internal_frame_buffer(buffer));
    FILL_BUFFER(buffer, {3, 1}, {1, 15}, {1, 2}, {2, 1}, {3, 3});
    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(LIST_CONTAINS(current, {1, 2}, {2, 1}, {3, 1}));
    current = free_frame_list(current);

    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(LIST_CONTAINS(current, {3, 3}, {2, 2}, {1, 15}));
    current = free_frame_list(current);

    /* FILL ALL 3 stages */
    forget_played(as_internal_frame_buffer(buffer));
    FILL_BUFFER(buffer, {3, 1}, {1, 15}, {1, 2}, {2, 1}, {3, 3});
    FILL_BUFFER(buffer, {1, 12}, {2, 10});

    /* STAGE 0 */
    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(LIST_CONTAINS(current, {1, 2}, {2, 1}, {3, 1}));
    current = free_frame_list(current);

    /* STAGE 1 */
    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(LIST_CONTAINS(current, {2, 10}, {1, 12}, {3, 3}));
    current = free_frame_list(current);

    /* STAGE 2 */
    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(LIST_CONTAINS(current, {1, 15}));

    current = free_frame_list(current);

    /* Should not be empty again */
    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(0 == current);

    buffer = buffer->free(buffer);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_free(void) {

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 1,
        });

    testrun(0 == buffer->free(buffer));

    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = 3,
    });

    testrun(0 == buffer->free(buffer));

    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = 1,
    });

    FILL_BUFFER(buffer, {1, 1});
    testrun(0 == buffer->free(buffer));

    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = 1,
    });

    FILL_BUFFER(buffer, {2, 2}, {7, 15}, {1, 1});
    testrun(0 == buffer->free(buffer));

    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = 5,
    });

    FILL_BUFFER(buffer, {1, 1});
    testrun(0 == buffer->free(buffer));

    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = 5,
    });

    FILL_BUFFER(buffer, {2, 2}, {7, 15}, {1, 1});
    testrun(0 == buffer->free(buffer));

    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = 5,
    });

    FILL_BUFFER(buffer, {2, 15}, {1, 11}, {6, 14}, {41, 15}, {19, 3}, {19, 1},
                {6, 11}, {6, 999}, {999, 1}, {2, 1}, {1, 4}, {6, 2}, {6, 13},
                {2, 2}, {7, 15}, {1, 1});
    testrun(0 == buffer->free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_frame_buffer_print(void) {

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 1,
        });

    ov_rtp_frame_buffer_print(NULL, NULL);
    ov_rtp_frame_buffer_print(NULL, buffer);
    ov_rtp_frame_buffer_print(stdout, NULL);

    ov_rtp_frame_buffer_print(stdout, buffer);

    testrun(0 == buffer->free(buffer));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int check_sequence_wrap_and_foreign_object(void) {

    /* 0 follows 65535. The frames behind the wrap were taken for the
     * older ones and handed out first. */

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 3,
        });
    testrun(buffer);

    testrun(0 == ov_rtp_frame_buffer_add(buffer, create_test_frame(1, 65534, 0)));
    testrun(0 == ov_rtp_frame_buffer_add(buffer, create_test_frame(1, 0, 0)));
    testrun(0 == ov_rtp_frame_buffer_add(buffer, create_test_frame(1, 65535, 0)));

    // again: refused
    ov_rtp_frame *frame = create_test_frame(1, 0, 0);
    testrun(frame == ov_rtp_frame_buffer_add(buffer, frame));
    frame = ov_rtp_frame_free(frame);

    // buffer is full: the oldest one is dropped, which is 65534
    frame = ov_rtp_frame_buffer_add(buffer, create_test_frame(1, 1, 0));
    testrun(frame);
    testrun(65534 == frame->expanded.sequence_number);
    frame = ov_rtp_frame_free(frame);

    uint16_t expected[] = {65535, 0, 1};

    for (size_t i = 0; i < 3; i++) {

        ov_list *current = ov_rtp_frame_buffer_get_current_frames(buffer);
        testrun(current);
        testrun(1 == ov_list_count(current));

        frame = ov_list_get(current, 1);
        testrun(frame);
        testrun(expected[i] == frame->expanded.sequence_number);

        current = free_frame_list(current);
    }

    testrun(0 == ov_rtp_frame_buffer_get_current_frames(buffer));

    testrun(0 == ov_rtp_frame_buffer_add(buffer, create_test_frame(1, 7, 0)));
    testrun(ov_rtp_frame_buffer_clear(buffer));
    testrun(0 == ov_rtp_frame_buffer_get_current_frames(buffer));

    buffer = buffer->free(buffer);
    testrun(0 == buffer);

    /* An object which is no frame buffer was dereferenced as one. */

    ov_rtp_frame_buffer foreign = {.magic_number = 0x12345678};

    testrun(0 == ov_rtp_frame_buffer_get_current_frames(&foreign));
    testrun(!ov_rtp_frame_buffer_clear(&foreign));
    testrun(!ov_rtp_frame_buffer_clear(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t read_printed(FILE *stream, char *target, size_t capacity) {

    fflush(stream);
    rewind(stream);

    size_t octets = fread(target, 1, capacity - 1, stream);
    target[octets] = 0;

    rewind(stream);
    return octets;
}

/*----------------------------------------------------------------------------*/

/* Frames of a stage (1: the oldest ones of all streams), 1-based */
static size_t stage_size(internal_frame_buffer *internal, size_t stage) {

    size_t size = 0;

    for (size_t i = 0; i < internal->num_buffered; ++i)
        size += (internal->buffered[i]->count >= stage) ? 1 : 0;

    return size;
}

/*----------------------------------------------------------------------------*/

/* The n-th frame of a stage ordered by SSRC, both 1-based */
static ov_rtp_frame *stage_get(internal_frame_buffer *internal, size_t stage,
                               size_t n) {

    ssrc_stream *sorted[OV_RTP_FRAME_BUFFER_MAX_SSRCS];
    size_t const COUNT = sorted_buffered(internal, sorted);

    for (size_t i = 0; i < COUNT; ++i) {

        if (sorted[i]->count < stage)
            continue;

        if (0 == --n)
            return *ring_at(sorted[i], stage - 1);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

int check_stage_limit_and_refused_frames(void) {

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 2,
        });
    testrun(buffer);

    internal_frame_buffer *internal = as_internal_frame_buffer(buffer);
    testrun(internal);

    ov_rtp_frame *frame = create_test_frame(1, 1, 0);

    // no buffer, something which is none, no frame: the frame is handed
    // back, the caller keeps it
    ov_rtp_frame_buffer foreign = {.magic_number = 0x12345678};

    testrun(frame == ov_rtp_frame_buffer_add(0, frame));
    testrun(frame == ov_rtp_frame_buffer_add(&foreign, frame));
    testrun(0 == ov_rtp_frame_buffer_add(buffer, 0));
    testrun(0 == count_stages(internal));

    /* ------------------------------------------------------------------
     * A stage holds OV_RTP_FRAME_BUFFER_MAX_SSRCS streams at most. A
     * frame of one more stream is refused and handed back - whether its
     * SSRC is in front of, within or behind the ones buffered.
     * ------------------------------------------------------------------ */

    for (uint32_t i = 0; i < OV_RTP_FRAME_BUFFER_MAX_SSRCS; ++i) {

        testrun(0 == ov_rtp_frame_buffer_add(
                         buffer, create_test_frame(10 + 2 * i, 5, 0)));
    }

    testrun(1 == count_stages(internal));

    testrun(OV_RTP_FRAME_BUFFER_MAX_SSRCS == stage_size(internal, 1));

    uint32_t const refused_ssrcs[] = {1, 11, 100000};

    for (size_t i = 0; i < sizeof(refused_ssrcs) / sizeof(refused_ssrcs[0]);
         ++i) {

        frame->expanded.ssrc = refused_ssrcs[i];
        testrun(frame == ov_rtp_frame_buffer_add(buffer, frame));
        testrun(OV_RTP_FRAME_BUFFER_MAX_SSRCS == stage_size(internal, 1));
        testrun(1 == count_stages(internal));
    }

    frame = ov_rtp_frame_free(frame);

    // a frame of a stream which is buffered is not one more stream
    testrun(0 ==
            ov_rtp_frame_buffer_add(buffer, create_test_frame(10, 6, 0)));
    testrun(2 == count_stages(internal));
    testrun(OV_RTP_FRAME_BUFFER_MAX_SSRCS == stage_size(internal, 1));

    // an older frame of a buffered stream replaces the one in the first
    // stage, which moves on to the second one
    testrun(0 ==
            ov_rtp_frame_buffer_add(buffer, create_test_frame(12, 4, 0)));

    testrun(2 == stage_size(internal, 2));

    frame = stage_get(internal, 1, 2);
    testrun(12 == frame->expanded.ssrc);
    testrun(4 == frame->expanded.sequence_number);

    frame = stage_get(internal, 2, 2);
    testrun(12 == frame->expanded.ssrc);
    testrun(5 == frame->expanded.sequence_number);
    frame = 0;

    ov_list *current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(current);
    testrun(OV_RTP_FRAME_BUFFER_MAX_SSRCS == ov_list_count(current));

    // ordered by SSRC
    frame = ov_list_get(current, 1);
    testrun(10 == frame->expanded.ssrc);
    testrun(5 == frame->expanded.sequence_number);
    frame = ov_list_get(current, OV_RTP_FRAME_BUFFER_MAX_SSRCS);
    testrun(10 + 2 * (OV_RTP_FRAME_BUFFER_MAX_SSRCS - 1) ==
            frame->expanded.ssrc);
    frame = 0;

    current = free_frame_list(current);

    // the former second stage is the first one now: room for new streams
    testrun(0 == ov_rtp_frame_buffer_add(buffer, create_test_frame(1, 1, 0)));

    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(current);
    testrun(3 == ov_list_count(current));
    frame = ov_list_get(current, 1);
    testrun(1 == frame->expanded.ssrc);
    frame = 0;
    current = free_frame_list(current);

    testrun(0 == ov_rtp_frame_buffer_get_current_frames(buffer));

    /* ------------------------------------------------------------------
     * A buffer without stages
     * ------------------------------------------------------------------ */

    ssrc_stream *streams = internal->streams;
    internal->streams = 0;

    frame = create_test_frame(1, 1, 0);
    testrun(frame == ov_rtp_frame_buffer_add(buffer, frame));
    testrun(0 == ov_rtp_frame_buffer_get_current_frames(buffer));
    testrun(!ov_rtp_frame_buffer_clear(buffer));

    FILE *out = tmpfile();
    testrun(out);

    char printed[1024] = {0};

    ov_rtp_frame_buffer_print(out, buffer);
    testrun(0 < read_printed(out, printed, sizeof(printed)));
    testrun(0 != strstr(printed, "FRAME BUFFER"));
    testrun(0 != strstr(printed, "STAGES == NULL"));

    internal->streams = streams;
    // 1 of SSRC 1 was played above
    forget_played(internal);
    testrun(0 == ov_rtp_frame_buffer_add(buffer, frame));
    frame = 0;

    fclose(out);

    // freed along with the frame it holds
    testrun(0 == ov_rtp_frame_buffer_free(buffer));
    testrun(0 == ov_rtp_frame_buffer_free(0));

    // freed without stages
    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){0});
    testrun(buffer);

    internal = as_internal_frame_buffer(buffer);
    testrun(NUM_FRAMES_TO_BUFFER_DEFAULT ==
            internal->config.num_frames_to_buffer_per_stream);

    free(internal->streams);
    internal->streams = 0;
    testrun(0 == buffer->free(buffer));

    /* Excessively large frame-buffer count is clamped to NUM_FRAMES_TO_BUFFER_MAX */
    buffer = ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
        .num_frames_to_buffer_per_stream = NUM_FRAMES_TO_BUFFER_MAX + 999999});
    testrun(buffer);
    internal = as_internal_frame_buffer(buffer);
    testrun(NUM_FRAMES_TO_BUFFER_MAX ==
            internal->config.num_frames_to_buffer_per_stream);
    testrun(0 == ov_rtp_frame_buffer_free(buffer));

    // what is no frame buffer is not freed (on the heap: gcc refuses a
    // free function called with an object of the stack)
    ov_rtp_frame_buffer *no_buffer = calloc(1, sizeof(ov_rtp_frame_buffer));
    testrun(0 != no_buffer);
    no_buffer->magic_number = 0x12345678;
    testrun(no_buffer == impl_free(no_buffer));
    testrun(0x12345678 == no_buffer->magic_number);
    free(no_buffer);
    testrun(0 == impl_free(0));

    testrun(free_rtp_frame(0, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_insert_returns_unowned_frame(void) {

    /* stream_insert hands back the frame which the buffer does not own:
     * the caller frees what it gets. */

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 2,
        });
    testrun(buffer);

    internal_frame_buffer *internal = as_internal_frame_buffer(buffer);

    ssrc_stream *s = get_or_create_stream(internal, 7);
    testrun(s);
    testrun(s == get_stream(internal, 7));
    testrun(0 == get_stream(internal, 8));

    // none allowed: the frame is not stored
    ov_rtp_frame *incoming = create_test_frame(7, 3, 0);
    testrun(incoming == stream_insert(internal, s, incoming, 0));
    testrun(0 == s->count);
    testrun(0 == internal->num_buffered);

    ov_rtp_frame *stored = create_test_frame(7, 5, 0);
    testrun(0 == stream_insert(internal, s, stored, 2));
    testrun(1 == internal->num_buffered);

    // older: sorted in front
    testrun(0 == stream_insert(internal, s, incoming, 2));
    testrun(incoming == *ring_at(s, 0));
    testrun(stored == *ring_at(s, 1));

    // buffered already: the frame itself is the one without owner
    ov_rtp_frame *duplicate = create_test_frame(7, 3, 0);
    testrun(duplicate == stream_insert(internal, s, duplicate, 2));
    testrun(incoming == *ring_at(s, 0));
    duplicate = ov_rtp_frame_free(duplicate);

    // full and older than all: refused
    ov_rtp_frame *oldest = create_test_frame(7, 1, 0);
    testrun(oldest == stream_insert(internal, s, oldest, 2));
    testrun(2 == s->count);

    // full, between: the oldest one is dropped
    ov_rtp_frame *between = create_test_frame(7, 4, 0);
    testrun(incoming == stream_insert(internal, s, between, 2));
    testrun(between == *ring_at(s, 0));
    testrun(stored == *ring_at(s, 1));
    incoming = ov_rtp_frame_free(incoming);

    // full, younger: the oldest one is dropped
    oldest = ov_rtp_frame_free(oldest);
    ov_rtp_frame *youngest = create_test_frame(7, 9, 0);
    testrun(between == stream_insert(internal, s, youngest, 2));
    testrun(stored == *ring_at(s, 0));
    testrun(youngest == *ring_at(s, 1));
    between = ov_rtp_frame_free(between);

    // a stream with frames is not released
    release_stream(internal, s);
    testrun(s == get_stream(internal, 7));

    testrun(stored == stream_take(internal, s));
    stored = ov_rtp_frame_free(stored);
    testrun(youngest == stream_take(internal, s));
    youngest = ov_rtp_frame_free(youngest);
    testrun(0 == stream_take(internal, s));
    testrun(0 == internal->num_buffered);

    // without frames and position it is
    release_stream(internal, s);
    testrun(0 == get_stream(internal, 7));
    testrun(STREAMS_MAX == internal->num_free);

    testrun(0 == ov_rtp_frame_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_print_content(void) {

    FILE *out = tmpfile();
    testrun(out);

    char printed[1024] = {0};

    ov_rtp_frame_buffer_print(out, 0);
    testrun(5 == read_printed(out, printed, sizeof(printed)));
    testrun(0 == strcmp("NULL\n", printed));

    ov_rtp_frame_buffer foreign = {.magic_number = 0x12345678};
    ov_rtp_frame_buffer_print(out, &foreign);
    read_printed(out, printed, sizeof(printed));
    testrun(0 == strcmp("NULL\n", printed));

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 2,
        });
    testrun(buffer);

    // no stage yet
    ov_rtp_frame_buffer_print(out, buffer);
    read_printed(out, printed, sizeof(printed));
    testrun(printed == strstr(printed, "FRAME BUFFER"));
    testrun(0 == strstr(printed, "STAGE ["));

    testrun(FILL_BUFFER(buffer, {3, 4}, {1, 17}, {3, 5}));

    ov_rtp_frame_buffer_print(out, buffer);
    read_printed(out, printed, sizeof(printed));

    char const *stage_0 = strstr(printed, "STAGE [0]:");
    char const *stage_1 = strstr(printed, "STAGE [1]:");
    char const *first = strstr(printed, "[0]:   SSID == 1 SEQ == 17\n");
    char const *second = strstr(printed, "[1]:   SSID == 3 SEQ == 4\n");
    char const *third = strstr(printed, "[0]:   SSID == 3 SEQ == 5\n");

    testrun(stage_0);
    testrun(stage_1);
    testrun(first);
    testrun(second);
    testrun(third);

    // in the order of the stages, each stage ordered by SSRC
    testrun(stage_0 < first);
    testrun(first < second);
    testrun(second < stage_1);
    testrun(stage_1 < third);
    testrun(0 == strstr(printed, "STAGE [2]:"));
    testrun(0 == strstr(printed, "NULL"));

    fclose(out);

    testrun(0 == ov_rtp_frame_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Take the frames of one interval. Returns the sequence number of the frame
 * of ssrc, -1 if there is none. */
static int play(ov_rtp_frame_buffer *buffer, uint32_t ssrc) {

    ov_list *current = ov_rtp_frame_buffer_get_current_frames(buffer);

    int sequence_number = -1;

    for (size_t i = 1; (0 != current) && (i <= ov_list_count(current)); ++i) {

        ov_rtp_frame const *frame = ov_list_get(current, i);

        if (ssrc == frame->expanded.ssrc)
            sequence_number = frame->expanded.sequence_number;
    }

    free_frame_list(current);

    return sequence_number;
}

/*----------------------------------------------------------------------------*/

static bool add_accepted(ov_rtp_frame_buffer *buffer, uint32_t ssrc,
                         uint16_t sequence_number) {

    ov_rtp_frame *frame = create_test_frame(ssrc, sequence_number, 0);
    ov_rtp_frame *remainder = ov_rtp_frame_buffer_add(buffer, frame);

    bool const accepted = (remainder != frame);
    ov_rtp_frame_free(remainder);

    return accepted;
}

/*----------------------------------------------------------------------------*/

/* A frame which is not younger than the last one played is dropped */
int check_late_frames(void) {

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 3,
        });
    testrun(buffer);

    internal_frame_buffer *internal = as_internal_frame_buffer(buffer);

    testrun(add_accepted(buffer, 7, 10));
    testrun(10 == play(buffer, 7));
    testrun(add_accepted(buffer, 7, 12));
    testrun(12 == play(buffer, 7));

    testrun(!add_accepted(buffer, 7, 11));
    testrun(!add_accepted(buffer, 7, 12));
    testrun(-1 == play(buffer, 7));

    // other streams have their own position
    testrun(add_accepted(buffer, 8, 11));
    testrun(11 == play(buffer, 8));

    // not played yet: sorted in as before
    testrun(add_accepted(buffer, 7, 15));
    testrun(add_accepted(buffer, 7, 14));
    testrun(14 == play(buffer, 7));
    testrun(15 == play(buffer, 7));

    // the sequence numbers wrap: 65535 is older than 1
    testrun(add_accepted(buffer, 9, 65534));
    testrun(65534 == play(buffer, 9));
    testrun(add_accepted(buffer, 9, 1));
    testrun(1 == play(buffer, 9));
    testrun(!add_accepted(buffer, 9, 65535));
    testrun(!add_accepted(buffer, 9, 0));
    testrun(add_accepted(buffer, 9, 2));
    testrun(2 == play(buffer, 9));

    // ahead by any distance is younger
    testrun(add_accepted(buffer, 9, 30000));
    testrun(30000 == play(buffer, 9));

    // far behind: the stream started again, with the frame following the
    // first one. What is left of the former one is dropped.
    testrun(add_accepted(buffer, 9, 30001));
    testrun(!add_accepted(buffer, 9, 5));
    testrun(add_accepted(buffer, 9, 6));
    testrun(6 == play(buffer, 9));
    testrun(-1 == play(buffer, 9));
    testrun(add_accepted(buffer, 9, 7));
    testrun(7 == play(buffer, 9));

    // one duplicate delayed far behind is late: what is buffered stays
    testrun(add_accepted(buffer, 9, 300));
    testrun(300 == play(buffer, 9));
    testrun(add_accepted(buffer, 9, 301));
    testrun(add_accepted(buffer, 9, 302));
    testrun(!add_accepted(buffer, 9, 150));
    testrun(301 == play(buffer, 9));
    testrun(302 == play(buffer, 9));
    // a frame of the stream in between: no restart either
    testrun(!add_accepted(buffer, 9, 160));
    testrun(add_accepted(buffer, 9, 303));
    testrun(!add_accepted(buffer, 9, 161));
    testrun(303 == play(buffer, 9));
    // far behind and then within LATE_FRAMES_MAX: restarted
    testrun(!add_accepted(buffer, 9, 303 - LATE_FRAMES_MAX - 1));
    testrun(add_accepted(buffer, 9, 303 - LATE_FRAMES_MAX));
    testrun(303 - LATE_FRAMES_MAX == play(buffer, 9));
    testrun(!add_accepted(buffer, 9, 2));
    testrun(add_accepted(buffer, 9, 3));
    testrun(3 == play(buffer, 9));

    // started again close behind: with the 5th frame in order
    testrun(add_accepted(buffer, 9, 60));
    testrun(60 == play(buffer, 9));

    for (uint16_t i = 1; i < 5; ++i)
        testrun(!add_accepted(buffer, 9, i));

    testrun(add_accepted(buffer, 9, 5));
    testrun(5 == play(buffer, 9));
    testrun(add_accepted(buffer, 9, 6));
    testrun(6 == play(buffer, 9));

    // ... also if each frame is received over two loops
    testrun(add_accepted(buffer, 9, 60));
    testrun(60 == play(buffer, 9));

    for (uint16_t i = 1; i < 5; ++i) {
        testrun(!add_accepted(buffer, 9, i));
        testrun(!add_accepted(buffer, 9, i));
    }

    testrun(add_accepted(buffer, 9, 5));
    testrun(5 == play(buffer, 9));

    // late frames out of order, or between the ones of the stream, are late
    testrun(add_accepted(buffer, 9, 60));
    testrun(60 == play(buffer, 9));

    for (uint16_t i = 50; i > 30; --i)
        testrun(!add_accepted(buffer, 9, i));

    for (uint16_t i = 1; i < 20; ++i) {
        testrun(!add_accepted(buffer, 9, 40 + i));
        testrun(add_accepted(buffer, 9, 60 + i));
        testrun(60 + i == play(buffer, 9));
    }

    // a stream not played for long is forgotten
    for (uint64_t i = 0; i < PLAYED_EXPIRES; ++i)
        testrun(-1 == play(buffer, 9));

    testrun(!add_accepted(buffer, 9, 79));
    testrun(-1 == play(buffer, 9));
    testrun(add_accepted(buffer, 9, 79));
    testrun(79 == play(buffer, 9));

    // ... and with what is buffered
    testrun(ov_rtp_frame_buffer_clear(buffer));
    testrun(add_accepted(buffer, 9, 79));
    testrun(79 == play(buffer, 9));

    // the number of streams remembered is limited, the one not played for
    // the longest time is forgotten
    for (uint32_t i = 0; i < PLAYED_MAX; ++i) {
        testrun(add_accepted(buffer, 1000 + i, 5));
        testrun(5 == play(buffer, 1000 + i));
    }

    testrun(PLAYED_MAX == internal->num_played);
    internal->calls = 1 + PLAYED_MAX;

    for (uint32_t i = 0; i < PLAYED_MAX; ++i)
        internal->played[i].call = internal->calls;

    internal->played[17].call--;
    uint32_t const ssrc = internal->played[17].ssrc;

    testrun(add_accepted(buffer, 5000, 5));
    testrun(5 == play(buffer, 5000));
    testrun(PLAYED_MAX == internal->num_played);
    testrun(0 == get_played(internal, ssrc));
    testrun(0 != get_played(internal, 5000));
    testrun(!add_accepted(buffer, 5000, 5));

    testrun(0 == ov_rtp_frame_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Gaps keep their time, and a stream starts with a frame in reserve */
int check_hold_gaps_and_prebuffer(void) {

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 4,
            .hold_gaps = 3,
            .prebuffer = 1,
        });
    testrun(buffer);

    // one waits, two do not
    testrun(add_accepted(buffer, 7, 65534));
    testrun(-1 == play(buffer, 7));
    testrun(65534 == play(buffer, 7));
    testrun(add_accepted(buffer, 8, 1));
    testrun(add_accepted(buffer, 8, 2));
    testrun(1 == play(buffer, 8));
    testrun(2 == play(buffer, 8));

    // two of them are missing, at the wrap. Others are not held.
    testrun(add_accepted(buffer, 7, 65535));
    testrun(add_accepted(buffer, 8, 3));
    testrun(65535 == play(buffer, 7));
    testrun(add_accepted(buffer, 7, 2));
    testrun(add_accepted(buffer, 7, 3));
    testrun(add_accepted(buffer, 7, 5));
    testrun(-1 == play(buffer, 7));
    testrun(ov_rtp_frame_buffer_find(buffer, 7, 2));
    testrun(-1 == play(buffer, 7));
    testrun(2 == play(buffer, 7));
    testrun(3 == play(buffer, 7));
    testrun(-1 == play(buffer, 7));
    testrun(5 == play(buffer, 7));

    // the time of the gap passed already
    testrun(-1 == play(buffer, 7));
    testrun(add_accepted(buffer, 7, 7));
    testrun(7 == play(buffer, 7));

    // the missing one comes meanwhile
    testrun(add_accepted(buffer, 7, 10));
    testrun(-1 == play(buffer, 7));
    testrun(add_accepted(buffer, 7, 8));
    testrun(8 == play(buffer, 7));
    testrun(-1 == play(buffer, 7));
    testrun(10 == play(buffer, 7));

    // too many: nothing to wait for
    testrun(add_accepted(buffer, 7, 15));
    testrun(15 == play(buffer, 7));

    // a full buffer stays full
    for (uint16_t i = 17; i < 21; i++) testrun(add_accepted(buffer, 7, i));
    testrun(-1 == play(buffer, 7));
    for (uint16_t i = 17; i < 21; i++) testrun(i == play(buffer, 7));

    // after a pause it waits again
    for (uint64_t i = 0; i < PAUSE_CALLS; i++) testrun(-1 == play(buffer, 7));
    testrun(add_accepted(buffer, 7, 21));
    testrun(-1 == play(buffer, 7));
    testrun(21 == play(buffer, 7));

    internal_frame_buffer *internal = as_internal_frame_buffer(buffer);
    testrun(0 == internal->num_waiting);

    // more than it remembers: not held for ever
    for (uint32_t i = 0; i < WAITING_MAX + 3; i++)
        testrun(add_accepted(buffer, 100 + i, 1));

    ov_list *current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(3 == ov_list_count(current));
    free_frame_list(current);
    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(WAITING_MAX == ov_list_count(current));
    free_frame_list(current);
    testrun(0 == internal->num_waiting);

    testrun(0 == ov_rtp_frame_buffer_free(buffer));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The delay a burst caused is taken back after a calm time, frame by frame,
 * and only for the stream which does not need it */
int check_depth_shrinks(void) {

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 4,
        });
    testrun(buffer);

    internal_frame_buffer *internal = as_internal_frame_buffer(buffer);

    // stream 1 starts with a burst of 3 frames: 2 frames of delay
    // stream 2 has no delay
    // stream 3 starts with 2 frames, but runs empty now and then

    uint16_t seq = 1;
    uint16_t seq_3 = 1;

    testrun(add_accepted(buffer, 1, seq++));
    testrun(add_accepted(buffer, 1, seq++));
    testrun(add_accepted(buffer, 3, seq_3++));

    size_t skipped = 0;
    int last = 0;
    int last_3 = 0;

    for (size_t i = 0; i < 4 * (size_t)CALM_CALLS; ++i, ++seq) {

        testrun(add_accepted(buffer, 1, seq));
        testrun(add_accepted(buffer, 2, seq));

        if (0 != i % 100) {
            testrun(add_accepted(buffer, 3, seq_3++));
        }

        if (50 == i % 100) {
            testrun(add_accepted(buffer, 3, seq_3++));
        }

        ov_list *current = ov_rtp_frame_buffer_get_current_frames(buffer);
        testrun(current);
        testrun(3 == ov_list_count(current));

        // each stream in order
        ov_rtp_frame const *frame = ov_list_get(current, 1);
        testrun(1 == frame->expanded.ssrc);
        int const played = frame->expanded.sequence_number;
        testrun((last + 1 == played) || (last + 2 == played));
        skipped += played - last - 1;
        last = played;

        // the delay: no shorter than it has to be before the calm time is over
        testrun(seq - 2 + (int)skipped == played);
        testrun(skipped ==
                (size_t)((i >= CALM_CALLS) + (i >= 2 * (size_t)CALM_CALLS)));

        frame = ov_list_get(current, 2);
        testrun(2 == frame->expanded.ssrc);
        testrun(seq == frame->expanded.sequence_number);

        frame = ov_list_get(current, 3);
        testrun(3 == frame->expanded.ssrc);
        testrun(last_3 + 1 == frame->expanded.sequence_number);
        last_3 = frame->expanded.sequence_number;

        free_frame_list(current);
    }

    testrun(2 == skipped);

    // nothing but the one frame of delay of stream 3, at most
    testrun(1 >= count_stages(internal));

    // the frame dropped is played: it is late if it is received again
    testrun(ov_rtp_frame_buffer_clear(buffer));
    testrun(0 == internal->num_played);
    testrun(add_accepted(buffer, 1, 1));
    testrun(add_accepted(buffer, 1, 2));
    testrun(1 == play(buffer, 1));
    internal->played[0].calm = CALM_CALLS - 1;
    testrun(add_accepted(buffer, 1, 3));
    testrun(2 == play(buffer, 1));
    testrun(0 == count_stages(internal));
    testrun(!add_accepted(buffer, 1, 3));
    testrun(add_accepted(buffer, 1, 4));
    testrun(4 == play(buffer, 1));

    testrun(0 == ov_rtp_frame_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_find(void) {

    ov_rtp_frame_buffer *buffer = ov_rtp_frame_buffer_create(
        (ov_rtp_frame_buffer_config){.num_frames_to_buffer_per_stream = 3});

    testrun(!ov_rtp_frame_buffer_find(NULL, 1, 1));
    testrun(!ov_rtp_frame_buffer_find(buffer, 1, 1));

    testrun(add_accepted(buffer, 1, 1));
    testrun(add_accepted(buffer, 1, 2));
    testrun(add_accepted(buffer, 2, 7));

    ov_rtp_frame *frame = ov_rtp_frame_buffer_find(buffer, 1, 2);
    testrun(frame);
    testrun(1 == frame->expanded.ssrc);
    testrun(2 == frame->expanded.sequence_number);
    testrun(ov_rtp_frame_buffer_find(buffer, 2, 7));
    testrun(!ov_rtp_frame_buffer_find(buffer, 2, 1));
    testrun(!ov_rtp_frame_buffer_find(buffer, 3, 1));

    testrun(1 == play(buffer, 1));
    testrun(!ov_rtp_frame_buffer_find(buffer, 1, 1));

    testrun(0 == ov_rtp_frame_buffer_free(buffer));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Streams of short frames take more than one frame per interval */
int check_pop_frame(void) {

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 5,
        });
    testrun(buffer);

    testrun(0 == ov_rtp_frame_buffer_pop_frame(0, 7));
    testrun(0 == ov_rtp_frame_buffer_pop_frame(buffer, 7));

    for (uint16_t seq = 1; seq <= 4; ++seq) {
        testrun(add_accepted(buffer, 7, seq));
        testrun(add_accepted(buffer, 8, seq));
    }

    testrun(1 == play(buffer, 7));

    ov_rtp_frame *frame = ov_rtp_frame_buffer_pop_frame(buffer, 7);
    testrun(frame);
    testrun(7 == frame->expanded.ssrc);
    testrun(2 == frame->expanded.sequence_number);
    frame = ov_rtp_frame_free(frame);

    // the popped stream goes on behind it, the other one stays as it was
    testrun(3 == play(buffer, 7));
    testrun(4 == play(buffer, 7));
    testrun(0 == ov_rtp_frame_buffer_pop_frame(buffer, 7));
    testrun(4 == play(buffer, 8));
    testrun(-1 == play(buffer, 8));

    // played up to the popped frame: an older one is late
    testrun(add_accepted(buffer, 9, 10));
    testrun(add_accepted(buffer, 9, 11));
    frame = ov_rtp_frame_buffer_pop_frame(buffer, 9);
    testrun(10 == frame->expanded.sequence_number);
    frame = ov_rtp_frame_free(frame);
    testrun(!add_accepted(buffer, 9, 10));
    testrun(11 == play(buffer, 9));

    testrun(0 == ov_rtp_frame_buffer_free(buffer));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The work of adding a frame does not grow with the number of streams or of
 * the frames buffered: counted in steps (slots of the hash probed, frames
 * compared or moved), not with a clock. */
int check_cost_independent_of_streams(void) {

    size_t const DEPTH = 64;

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = DEPTH,
        });
    testrun(buffer);

    internal_frame_buffer *internal = as_internal_frame_buffer(buffer);

    // full: all streams, each with DEPTH frames
    for (uint16_t seq = 1; seq <= DEPTH; ++seq) {
        for (uint32_t i = 0; i < OV_RTP_FRAME_BUFFER_MAX_SSRCS; ++i) {
            testrun(0 ==
                    ov_rtp_frame_buffer_add(
                        buffer, create_test_frame(0x1000 + 7 * i, seq, 0)));
        }
    }

    testrun(DEPTH == count_stages(internal));
    testrun(OV_RTP_FRAME_BUFFER_MAX_SSRCS == stage_size(internal, 1));
    testrun(OV_RTP_FRAME_BUFFER_MAX_SSRCS == stage_size(internal, DEPTH));

    // each frame in order drops the oldest one of its stream
    uint64_t const BEFORE = internal->steps;
    size_t adds = 0;

    for (uint16_t seq = DEPTH + 1; seq <= DEPTH + 8; ++seq) {
        for (uint32_t i = 0; i < OV_RTP_FRAME_BUFFER_MAX_SSRCS; ++i) {

            ov_rtp_frame *dropped = ov_rtp_frame_buffer_add(
                buffer, create_test_frame(0x1000 + 7 * i, seq, 0));

            testrun(dropped);
            testrun(seq - DEPTH == dropped->expanded.sequence_number);
            dropped = ov_rtp_frame_free(dropped);
            ++adds;
        }
    }

    // a few slots probed and two frames compared each: not stages x streams
    // (which were 256 x 64 here)
    testrun(8 * adds >= internal->steps - BEFORE);

    // a frame a little out of order moves the younger ones only
    uint64_t const BEFORE_LATE = internal->steps;
    ov_rtp_frame *frame = create_test_frame(0x1000, DEPTH + 9, 0);
    ov_rtp_frame *dropped = ov_rtp_frame_buffer_add(
        buffer, create_test_frame(0x1000, DEPTH + 10, 0));
    testrun(dropped);
    dropped = ov_rtp_frame_free(dropped);
    dropped = ov_rtp_frame_buffer_add(buffer, frame);
    testrun(dropped);
    testrun(dropped != frame);
    dropped = ov_rtp_frame_free(dropped);
    testrun(16 >= internal->steps - BEFORE_LATE);
    testrun(frame == ov_rtp_frame_buffer_find(buffer, 0x1000, DEPTH + 9));

    ov_list *current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(OV_RTP_FRAME_BUFFER_MAX_SSRCS == ov_list_count(current));
    current = free_frame_list(current);

    testrun(0 == ov_rtp_frame_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Frames of a stream more than half of the sequence numbers apart are not in
 * order: each of them is sorted in as the stages did it before, oldest first
 * (a frame "older" than the oldest one goes in front). */
int check_frames_not_in_order(void) {

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 3,
        });
    testrun(buffer);

    internal_frame_buffer *internal = as_internal_frame_buffer(buffer);

    testrun(0 == ov_rtp_frame_buffer_add(buffer, create_test_frame(4, 6, 0)));
    testrun(0 ==
            ov_rtp_frame_buffer_add(buffer, create_test_frame(4, 25803, 0)));

    ssrc_stream *s = get_stream(internal, 4);
    testrun(s);
    testrun(s->ordered);

    // younger than 25803, but older than 6: in front
    testrun(0 ==
            ov_rtp_frame_buffer_add(buffer, create_test_frame(4, 50814, 0)));
    testrun(!s->ordered);
    testrun(50814 == stage_get(internal, 1, 1)->expanded.sequence_number);
    testrun(6 == stage_get(internal, 2, 1)->expanded.sequence_number);
    testrun(25803 == stage_get(internal, 3, 1)->expanded.sequence_number);

    // full: the pass carries 25803 behind, the oldest one is dropped
    ov_rtp_frame *dropped =
        ov_rtp_frame_buffer_add(buffer, create_test_frame(4, 7, 0));
    testrun(dropped);
    testrun(50814 == dropped->expanded.sequence_number);
    dropped = ov_rtp_frame_free(dropped);

    testrun(6 == stage_get(internal, 1, 1)->expanded.sequence_number);
    testrun(7 == stage_get(internal, 2, 1)->expanded.sequence_number);
    testrun(25803 == stage_get(internal, 3, 1)->expanded.sequence_number);
    testrun(s->ordered);
    testrun(25797 == s->span);

    testrun(6 == play(buffer, 4));
    testrun(7 == play(buffer, 4));
    testrun(25803 == play(buffer, 4));
    testrun(0 == internal->num_buffered);

    testrun(0 == ov_rtp_frame_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* SSRCs chosen to share one slot of an unseeded multiplicative hash
 * (k * 244002641) do not collide: the hash is seeded per buffer */
int check_hash_seeded(void) {

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 2,
        });
    testrun(buffer);
    ov_rtp_frame_buffer *other =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){0});
    testrun(other);

    internal_frame_buffer *internal = as_internal_frame_buffer(buffer);
    internal_frame_buffer *second = as_internal_frame_buffer(other);

    // the homes of a buffer differ from the ones of another
    size_t same = 0;
    for (uint32_t k = 1; k <= 64; ++k) {
        if (hash_home(internal, k * 244002641u) ==
            hash_home(second, k * 244002641u))
            ++same;
    }
    testrun(8 > same);

    uint64_t const BEFORE = internal->steps;

    for (uint32_t k = 1; k <= OV_RTP_FRAME_BUFFER_MAX_SSRCS; ++k) {
        testrun(0 == ov_rtp_frame_buffer_add(
                         buffer, create_test_frame(k * 244002641u, 1, 0)));
    }

    for (uint32_t k = 1; k <= OV_RTP_FRAME_BUFFER_MAX_SSRCS; ++k) {
        testrun(0 == ov_rtp_frame_buffer_add(
                         buffer, create_test_frame(k * 244002641u, 2, 0)));
    }

    // a few probes per frame, not one per stream of the same slot (which
    // were some 256 * 256 / 2 per round)
    testrun(8 * 2 * OV_RTP_FRAME_BUFFER_MAX_SSRCS >= internal->steps - BEFORE);

    ov_list *current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(OV_RTP_FRAME_BUFFER_MAX_SSRCS == ov_list_count(current));
    current = free_frame_list(current);

    testrun(0 == ov_rtp_frame_buffer_free(buffer));
    testrun(0 == ov_rtp_frame_buffer_free(other));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Inserting a reordered frame at pos == 1 into a full ring drops seq[0] and
 * inserts the new frame at pos == 0: s->span must include distance(new, seq[1])
 * so draining never underflows s->span and s->ordered stays accurate. */
int check_full_ring_pos1_span(void) {

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = 3,
        });
    testrun(buffer);

    internal_frame_buffer *internal = as_internal_frame_buffer(buffer);
    uint32_t const SSRC = 0x12345678u;

    testrun(0 == ov_rtp_frame_buffer_add(buffer, create_test_frame(SSRC, 10, 0)));
    testrun(0 == ov_rtp_frame_buffer_add(buffer, create_test_frame(SSRC, 20, 0)));
    testrun(0 == ov_rtp_frame_buffer_add(buffer, create_test_frame(SSRC, 30, 0)));

    /* Ring is full [10, 20, 30] (span == 20). Insert 15 -> pos == 1 -> drops 10,
     * ring becomes [15, 20, 30], true span is 15. */
    ov_rtp_frame *dropped =
        ov_rtp_frame_buffer_add(buffer, create_test_frame(SSRC, 15, 0));
    testrun(dropped);
    testrun(10 == dropped->expanded.sequence_number);
    dropped = ov_rtp_frame_free(dropped);

    size_t slot = hash_slot(internal, SSRC);
    testrun(0 != internal->hash[slot]);
    ssrc_stream *s = &internal->streams[internal->hash[slot] - 1];
    testrun(s->ordered);
    testrun(15 == s->span);

    /* Drain all three frames and verify span reaches 0 without uint32 underflow */
    ov_list *current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(1 == ov_list_count(current));
    ov_rtp_frame *f = ov_list_get(current, 1);
    testrun(15 == f->expanded.sequence_number);
    current = free_frame_list(current);
    testrun(10 == s->span);

    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(1 == ov_list_count(current));
    f = ov_list_get(current, 1);
    testrun(20 == f->expanded.sequence_number);
    current = free_frame_list(current);
    testrun(0 == s->span);

    current = ov_rtp_frame_buffer_get_current_frames(buffer);
    testrun(1 == ov_list_count(current));
    f = ov_list_get(current, 1);
    testrun(30 == f->expanded.sequence_number);
    current = free_frame_list(current);

    testrun(0 == ov_rtp_frame_buffer_free(buffer));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Adds the sequence numbers to stream 7 of a buffer of max frames per stream,
 * pops all: true if no sequence number came out twice */
static bool no_duplicate_popped(size_t max, const uint16_t *seq, size_t n) {

    ov_rtp_frame_buffer *buffer =
        ov_rtp_frame_buffer_create((ov_rtp_frame_buffer_config){
            .num_frames_to_buffer_per_stream = max,
        });
    if (!buffer) return false;

    for (size_t i = 0; i < n; ++i) {
        ov_rtp_frame *refused =
            ov_rtp_frame_buffer_add(buffer, create_test_frame(7, seq[i], 0));
        ov_rtp_frame_free(refused);
    }

    bool unique = true;
    uint16_t out[64] = {0};
    size_t popped = 0;
    ov_rtp_frame *frame = 0;

    while ((frame = ov_rtp_frame_buffer_pop_frame(buffer, 7))) {

        for (size_t i = 0; i < popped; ++i) {
            if (out[i] == frame->expanded.sequence_number) unique = false;
        }

        if (popped < sizeof(out) / sizeof(out[0]))
            out[popped++] = frame->expanded.sequence_number;

        frame = ov_rtp_frame_free(frame);
    }

    ov_rtp_frame_buffer_free(buffer);
    return unique;
}

/*----------------------------------------------------------------------------*/

/* Out of order, the comparison of sequence numbers is not transitive: the
 * pass sorting a frame in could pass a frame of its sequence number by */
int check_unordered_duplicates(void) {

    uint16_t const SEQ[] = {49152, 2, 65535, 32769, 2, 49152, 49152};
    testrun(no_duplicate_popped(5, SEQ, sizeof(SEQ) / sizeof(SEQ[0])));

    // sequence numbers far apart, at random
    uint16_t const POOL[] = {0,      1,      2,      0x4000, 0x7fff,
                             0x8000, 0x8001, 0xc000, 0xfffe, 0xffff};
    uint32_t state = 1234567;

    for (size_t run = 0; run < 20000; ++run) {

        state = state * 1103515245u + 12345u;
        size_t max = 2 + (state >> 16) % 5;
        state = state * 1103515245u + 12345u;
        size_t n = 1 + (state >> 16) % 10;

        uint16_t seq[10] = {0};
        for (size_t i = 0; i < n; ++i) {
            state = state * 1103515245u + 12345u;
            seq[i] = POOL[(state >> 16) % 10];
        }

        testrun(no_duplicate_popped(max, seq, n));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_rtp_frame_buffer", test_ov_rtp_frame_buffer_create,
            test_ov_rtp_frame_buffer_add,
            test_ov_rtp_frame_buffer_get_current_frames, test_impl_free,
            test_ov_rtp_frame_buffer_print,
            check_sequence_wrap_and_foreign_object,
            check_stage_limit_and_refused_frames,
            check_insert_returns_unowned_frame, check_print_content,
            check_late_frames, check_hold_gaps_and_prebuffer,
            check_depth_shrinks, check_find, check_pop_frame,
            check_cost_independent_of_streams, check_frames_not_in_order,
            check_hash_seeded, check_full_ring_pos1_span,
            check_unordered_duplicates);
