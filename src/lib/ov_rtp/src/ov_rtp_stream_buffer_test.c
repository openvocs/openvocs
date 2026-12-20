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
        @author         Michael Beer

        ------------------------------------------------------------------------
*/
#include "ov_rtp_stream_buffer.c"

#include <ov_base/ov_utils.h>
#include <ov_test/ov_test.h>
#include <ov_test/testrun.h>

/*****************************************************************************
                                    HELPERS
 ****************************************************************************/

static ov_rtp_frame *make_frame(uint32_t ssrc, uint32_t seq,
                                uint32_t timestamp) {

    ov_rtp_frame_expansion ref = {
        .version = 2,
        .ssrc = ssrc,
        .sequence_number = seq,
        .timestamp = timestamp,
    };

    return ov_rtp_frame_encode(&ref);
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_stream_buffer_create(void) {

    testrun(0 == ov_rtp_stream_buffer_create(0));

    ov_rtp_stream_buffer *sb = ov_rtp_stream_buffer_create(1);
    testrun(0 != sb);

    sb = ov_rtp_stream_buffer_free(sb);
    testrun(0 == sb);

    sb = ov_rtp_stream_buffer_create(10);
    testrun(0 != sb);

    sb = ov_rtp_stream_buffer_free(sb);
    testrun(0 == sb);

    sb = ov_rtp_stream_buffer_create(1);
    testrun(0 != sb);

    sb = ov_rtp_stream_buffer_free(sb);
    testrun(0 == sb);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_stream_buffer_free(void) {

    testrun(0 == ov_rtp_stream_buffer_free(0));

    ov_rtp_stream_buffer *sb = ov_rtp_stream_buffer_create(1);
    testrun(0 != sb);

    sb = ov_rtp_stream_buffer_free(sb);
    testrun(0 == sb);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_stream_buffer_accept(void) {

    bool ov_rtp_stream_buffer_accept(ov_rtp_stream_buffer * self,
                                     uint32_t lower, uint32_t upper);

    testrun(!ov_rtp_stream_buffer_accept(0, 0, 0));

    ov_rtp_stream_buffer *buffer = ov_rtp_stream_buffer_create(5);

    testrun(!ov_rtp_stream_buffer_accept(buffer, 0, 0));
    testrun(!ov_rtp_stream_buffer_accept(buffer, 0, 1));

    // Accept effectively only 1
    testrun(ov_rtp_stream_buffer_accept(buffer, 1, 1));

    ov_rtp_frame *frame = make_frame(1, 1, 1);

    testrun(ov_rtp_stream_buffer_put(buffer, frame));

    testrun(!ov_rtp_stream_buffer_accept(buffer, 0, 0));
    testrun(!ov_rtp_stream_buffer_accept(buffer, 0, 1));

    testrun(!ov_rtp_stream_buffer_put(buffer, frame));
    testrun(ov_rtp_stream_buffer_accept(buffer, 1, 1));

    frame = make_frame(1, 1, 1);
    testrun(ov_rtp_stream_buffer_put(buffer, frame));

    frame = make_frame(2, 1, 1);
    testrun(!ov_rtp_stream_buffer_put(buffer, frame));

    frame = ov_rtp_frame_free(frame);
    testrun(0 == frame);

    buffer = ov_rtp_stream_buffer_free(buffer);
    testrun(0 == buffer);

    buffer = ov_rtp_stream_buffer_create(5);

    testrun(ov_rtp_stream_buffer_accept(buffer, 2, 10));

    frame = make_frame(1, 1, 1);
    testrun(!ov_rtp_stream_buffer_put(buffer, frame));
    frame = ov_rtp_frame_free(frame);

    frame = make_frame(11, 11, 11);
    testrun(!ov_rtp_stream_buffer_put(buffer, frame));
    frame = ov_rtp_frame_free(frame);

    frame = make_frame(3, 3, 3);
    testrun(ov_rtp_stream_buffer_put(buffer, frame));

    // Frame outside of sliding window (3 - 8)
    frame = make_frame(10, 10, 10);
    testrun(!ov_rtp_stream_buffer_put(buffer, frame));
    frame = ov_rtp_frame_free(frame);

    frame = make_frame(8, 7, 7);
    testrun(ov_rtp_stream_buffer_put(buffer, frame));

    frame = make_frame(5, 5, 5);
    testrun(ov_rtp_stream_buffer_put(buffer, frame));

    buffer = ov_rtp_stream_buffer_free(buffer);
    testrun(0 == buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_stream_buffer_put(void) {

    ov_rtp_frame *frame = make_frame(1, 10, 320);

    testrun(!ov_rtp_stream_buffer_put(0, 0));
    testrun(!ov_rtp_stream_buffer_put(0, frame));

    ov_rtp_stream_buffer *buffer = ov_rtp_stream_buffer_create(5);
    testrun(ov_rtp_stream_buffer_accept(buffer, 1, 1));

    testrun(!ov_rtp_stream_buffer_put(buffer, 0));

    ov_rtp_stream_buffer_lookahead_info lai =
        ov_rtp_stream_buffer_lookahead(buffer);
    testrun(0 == lai.number_of_frames_ready);

    testrun(ov_rtp_stream_buffer_put(buffer, frame));
    frame = 0;
    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(1 == lai.number_of_frames_ready);
    testrun(10 == lai.sequence_number);

    // buffer after next operation:
    // slot 4: 0
    // slot 3: 0
    // slot 2: 0
    // slot 1: 13
    // slot 0: 10    <= Ready
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 13, 320)));
    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(1 == lai.number_of_frames_ready);
    testrun(10 == lai.sequence_number);

    // Try to insert a frame outside of the sliding window ...

    frame = make_frame(1, 15, 320);
    testrun(!ov_rtp_stream_buffer_put(buffer, frame));
    frame = ov_rtp_frame_free(frame);

    frame = make_frame(1, 9, 320);
    testrun(!ov_rtp_stream_buffer_put(buffer, frame));
    frame = ov_rtp_frame_free(frame);

    // buffer after next operation:
    // slot 4: 0
    // slot 3: 0
    // slot 2: 34
    // slot 1: 13
    // slot 0: 10    <= Ready
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 14, 330)));
    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(1 == lai.number_of_frames_ready);
    testrun(10 == lai.sequence_number);

    // buffer after next operation:
    // slot 4: 0
    // slot 3: 14
    // slot 2: 13
    // slot 1: 11   <= Ready
    // slot 0: 10
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 11, 110)));
    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(2 == lai.number_of_frames_ready);
    testrun(10 == lai.sequence_number);

    // buffer after next op:
    // slot 4: 0
    // slot 3: 14
    // slot 2: 13
    // slot 1: 11   <= Ready
    // slot 0: 10
    //  Same sequence number will not be inserted twice
    frame = make_frame(1, 11, 110);
    testrun(!ov_rtp_stream_buffer_put(buffer, frame));
    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(2 == lai.number_of_frames_ready);
    testrun(10 == lai.sequence_number);

    frame = ov_rtp_frame_free(frame);

    // buffer after next op:
    // slot 4: 14 <= Ready
    // slot 3: 13
    // slot 2: 12
    // slot 1: 11
    // slot 0: 10
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 12, 200)));
    ov_rtp_stream_buffer_print(buffer, stderr);
    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(5 == lai.number_of_frames_ready);
    testrun(10 == lai.sequence_number);

    // buffer:
    // slot 4: 14 <= Ready
    // slot 3: 13
    // slot 2: 12
    // slot 1: 11
    // slot 0: 10
    //
    // Sliding window is 5 frames.
    // 8 wont be inserted since it is outside of the sliding window
    frame = make_frame(1, 8, 80);
    testrun(!ov_rtp_stream_buffer_put(buffer, frame));
    frame = ov_rtp_frame_free(frame);
    ov_rtp_stream_buffer_print(buffer, stderr);
    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(5 == lai.number_of_frames_ready);
    testrun(10 == lai.sequence_number);

    // slot 4: 14 <= Ready
    // slot 3: 13
    // slot 2: 12
    // slot 1: 11
    // slot 0: 10
    //
    // Sliding window is 5 frames.
    // 19 wont be inserted since it is outside of the sliding window
    frame = make_frame(1, 19, 80);
    testrun(!ov_rtp_stream_buffer_put(buffer, frame));
    frame = ov_rtp_frame_free(frame);
    ov_rtp_stream_buffer_print(buffer, stderr);
    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(5 == lai.number_of_frames_ready);
    testrun(10 == lai.sequence_number);

    // Test reset of sliding window after sufficient misses

    frame = make_frame(1, 19, 80);

    // We already have 2 failed insertions
    for (size_t i = 2; i <= buffer->max_sliding_window_misses; ++i) {
        testrun(!ov_rtp_stream_buffer_put(buffer, frame));
    }

    // Next insert should succeed and sliding window start reset to 19

    // slot 4: 0
    // slot 3: 0
    // slot 2: 0
    // slot 1: 0
    // slot 0: 19 <= Ready
    //
    // Sliding window is 5 frames.
    testrun(ov_rtp_stream_buffer_put(buffer, frame));

    buffer = ov_rtp_stream_buffer_free(buffer);
    testrun(0 == buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void clear_array(ov_rtp_frame **array, size_t capacity) {

    if (0 != array) {
        for (size_t i = 0; i < capacity; ++i) {
            array[i] = ov_rtp_frame_free(array[i]);
        }
    }
}

/*----------------------------------------------------------------------------*/

static bool frame_equals(ov_rtp_frame const *frame, uint16_t seq_expected) {

    return (0 != frame) && (seq_expected == frame->expanded.sequence_number);
}

/*----------------------------------------------------------------------------*/

static bool cannot_insert_frame(ov_rtp_stream_buffer *buffer, uint32_t ssrc,
                                uint32_t seq, uint32_t timestamp) {

    ov_rtp_frame *frame = make_frame(ssrc, seq, timestamp);

    bool ok = ov_rtp_stream_buffer_put(buffer, frame);

    frame = ov_rtp_frame_free(frame);

    return !ok;
}

/*----------------------------------------------------------------------------*/

static int test_ov_rtp_stream_buffer_get(void) {

    testrun(0 > ov_rtp_stream_buffer_get(0, 0, 0));

    ov_rtp_stream_buffer *buffer = ov_rtp_stream_buffer_create(5);
    testrun(0 != buffer);

    testrun(ov_rtp_stream_buffer_accept(buffer, 1, 11));

    testrun(0 > ov_rtp_stream_buffer_get(buffer, 0, 0));
    testrun(0 > ov_rtp_stream_buffer_get(0, 0, 0));
    testrun(0 > ov_rtp_stream_buffer_get(buffer, 0, 0));

    ov_rtp_frame *array[5] = {0};

    testrun(0 > ov_rtp_stream_buffer_get(0, array, 0));
    testrun(0 == ov_rtp_stream_buffer_get(buffer, array, 0));
    testrun(0 > ov_rtp_stream_buffer_get(0, 0, 2));
    testrun(0 > ov_rtp_stream_buffer_get(buffer, 0, 2));
    testrun(0 > ov_rtp_stream_buffer_get(0, 0, 2));
    testrun(0 > ov_rtp_stream_buffer_get(buffer, 0, 2));
    testrun(0 > ov_rtp_stream_buffer_get(0, array, 2));

    testrun(0 == ov_rtp_stream_buffer_get(buffer, array, 2));

    // Buffer:
    // Slot 4:   0
    // SLot 3:   4
    // SLot 2:   3
    // SLot 1:   2
    // SLot 0:   1
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 1, 10)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 2, 20)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 3, 30)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 4, 40)));

    testrun(4 == ov_rtp_stream_buffer_get(buffer, array, 5));

    testrun(0 == array[4]);
    testrun(frame_equals(array[3], 4));
    testrun(frame_equals(array[2], 3));
    testrun(frame_equals(array[1], 2));
    testrun(frame_equals(array[0], 1));

    clear_array(array, 5);

    // Sliding window now starts at 5...
    testrun(cannot_insert_frame(buffer, 1, 1, 10));
    testrun(cannot_insert_frame(buffer, 1, 2, 10));
    testrun(cannot_insert_frame(buffer, 1, 3, 10));
    testrun(cannot_insert_frame(buffer, 1, 4, 10));

    // Buffer:
    // Slot 4:   0
    // SLot 3:   8
    // SLot 2:   7
    // SLot 1:   6
    // SLot 0:   5
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 5, 10)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 8, 20)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(11, 7, 30)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(10, 6, 40)));

    testrun(2 == ov_rtp_stream_buffer_get(buffer, array, 2));

    testrun(0 == array[4]);
    testrun(0 == array[3]);
    testrun(0 == array[2]);
    testrun(frame_equals(array[1], 6));
    testrun(frame_equals(array[0], 5));

    clear_array(array, 5);

    testrun(2 == ov_rtp_stream_buffer_get(buffer, array, 2));

    testrun(0 == array[4]);
    testrun(0 == array[3]);
    testrun(0 == array[2]);
    testrun(frame_equals(array[1], 8));
    testrun(frame_equals(array[0], 7));

    clear_array(array, 5);

    buffer = ov_rtp_stream_buffer_free(buffer);
    testrun(0 == buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_wrap_and_lost_frames(void) {

    ov_rtp_frame *array[10] = {0};

    /* ------------------------------------------------------------------
     * The sequence number wraps from 65535 to 0. The frames behind the
     * wrap were outside of the window, the stream was reset and the
     * frames buffered dropped.
     * ------------------------------------------------------------------ */

    ov_rtp_stream_buffer *buffer = ov_rtp_stream_buffer_create(10);
    testrun(buffer);
    testrun(ov_rtp_stream_buffer_accept(buffer, 1, 1));

    uint16_t numbers[] = {65533, 65534, 65535, 0, 1, 2, 3, 4, 5};
    size_t count = sizeof(numbers) / sizeof(numbers[0]);

    for (size_t i = 0; i < count; i++) {
        testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, numbers[i], 0)));
    }

    ov_rtp_stream_buffer_lookahead_info lai =
        ov_rtp_stream_buffer_lookahead(buffer);
    testrun(count == lai.number_of_frames_ready);
    testrun(65533 == lai.sequence_number);

    testrun((ssize_t)count == ov_rtp_stream_buffer_get(buffer, array, 10));

    for (size_t i = 0; i < count; i++) {
        testrun(frame_equals(array[i], numbers[i]));
    }

    clear_array(array, 10);

    // the window starts at 6 now: frames of the past are late
    testrun(cannot_insert_frame(buffer, 1, 5, 0));
    testrun(cannot_insert_frame(buffer, 1, 65535, 0));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 6, 0)));

    buffer = ov_rtp_stream_buffer_free(buffer);

    // out of order across the wrap
    buffer = ov_rtp_stream_buffer_create(5);
    testrun(ov_rtp_stream_buffer_accept(buffer, 1, 1));

    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 65535, 0)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 1, 0)));
    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(1 == lai.number_of_frames_ready);
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 0, 0)));
    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(3 == lai.number_of_frames_ready);

    buffer = ov_rtp_stream_buffer_free(buffer);

    /* ------------------------------------------------------------------
     * One frame lost: 101. Nothing was returned any more, 105 and the
     * frames behind did not fit the window, the reset dropped 102 - 104.
     * ------------------------------------------------------------------ */

    buffer = ov_rtp_stream_buffer_create(4);
    testrun(ov_rtp_stream_buffer_accept(buffer, 1, 1));

    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 100, 0)));
    testrun(1 == ov_rtp_stream_buffer_get(buffer, array, 1));
    testrun(frame_equals(array[0], 100));
    clear_array(array, 10);

    // 101 is lost
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 102, 0)));
    testrun(0 == ov_rtp_stream_buffer_get(buffer, array, 1));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 103, 0)));
    testrun(0 == ov_rtp_stream_buffer_get(buffer, array, 1));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 104, 0)));
    testrun(0 == ov_rtp_stream_buffer_get(buffer, array, 1));

    // the window is full behind the lost frame: it moves on
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 105, 0)));

    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(4 == lai.number_of_frames_ready);
    testrun(102 == lai.sequence_number);

    // the lost frame is late now
    testrun(cannot_insert_frame(buffer, 1, 101, 0));

    for (uint16_t seq = 102; seq < 111; seq++) {

        testrun(1 == ov_rtp_stream_buffer_get(buffer, array, 1));
        testrun(frame_equals(array[0], seq));
        clear_array(array, 10);

        testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, seq + 4, 0)));
    }

    /* Nothing buffered and several frames lost: the window starts at
     * the frame which arrives. */

    testrun(4 == ov_rtp_stream_buffer_get(buffer, array, 10));
    clear_array(array, 10);

    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 200, 0)));
    lai = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(1 == lai.number_of_frames_ready);
    testrun(200 == lai.sequence_number);

    /* The first frame of the window is there, but not fetched: a frame
     * in front of the window is refused, nothing buffered is dropped. */

    testrun(cannot_insert_frame(buffer, 1, 204, 0));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 203, 0)));

    testrun(1 == ov_rtp_stream_buffer_get(buffer, array, 10));
    testrun(frame_equals(array[0], 200));
    clear_array(array, 10);

    buffer = ov_rtp_stream_buffer_free(buffer);
    testrun(0 == buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_stream_buffer_print(void) {

    ov_rtp_stream_buffer_print(0, 0);

    ov_rtp_stream_buffer *buffer = ov_rtp_stream_buffer_create(5);
    testrun(ov_rtp_stream_buffer_accept(buffer, 1, 11));

    ov_rtp_stream_buffer_print(buffer, 0);
    ov_rtp_stream_buffer_print(0, stderr);
    ov_rtp_stream_buffer_print(buffer, stderr);

    // Sliding window is [19 - 23]
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 19, 10000)));
    ov_rtp_stream_buffer_print(buffer, stderr);

    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 23, 10000)));
    ov_rtp_stream_buffer_print(buffer, stderr);

    testrun(cannot_insert_frame(buffer, 1, 35, 10000));
    ov_rtp_stream_buffer_print(buffer, stderr);
    testrun(cannot_insert_frame(buffer, 1, 25, 10000));
    ov_rtp_stream_buffer_print(buffer, stderr);
    testrun(cannot_insert_frame(buffer, 1, 24, 10000));
    ov_rtp_stream_buffer_print(buffer, stderr);

    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 20, 10000)));
    ov_rtp_stream_buffer_print(buffer, stderr);

    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 22, 10000)));
    ov_rtp_stream_buffer_print(buffer, stderr);

    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 21, 10000)));
    ov_rtp_stream_buffer_print(buffer, stderr);

    buffer = ov_rtp_stream_buffer_free(buffer);
    testrun(0 == buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_ssrc_range_and_stream_reset(void) {

    ov_rtp_frame *array[10] = {0};

    testrun(0 == ov_rtp_stream_buffer_create(0));
    testrun(0 == ov_rtp_stream_buffer_create(0x8000));

    ov_rtp_frame *frame = make_frame(1, 1, 0);
    testrun(frame);

    // no buffer
    testrun(!lock(0));
    testrun(!clear_frames(0, 3));
    testrun(0 == ov_rtp_stream_buffer_free(0));
    testrun(!ov_rtp_stream_buffer_accept(0, 1, 2));
    testrun(!ov_rtp_stream_buffer_set_blocked_ssid(0, 1));
    testrun(!ov_rtp_stream_buffer_dont_accept_any(0));
    testrun(!ov_rtp_stream_buffer_put(0, frame));
    testrun(-1 == ov_rtp_stream_buffer_get(0, array, 1));
    testrun(0 == ov_rtp_stream_buffer_lookahead(0).number_of_frames_ready);
    testrun(-1 == high_index_of_current_chunk(0, 4));
    testrun(-1 == high_index_of_current_chunk(
                      (ov_rtp_frame const *const *)array, 4));

    frame = ov_rtp_frame_free(frame);

    ov_rtp_stream_buffer *buffer = ov_rtp_stream_buffer_create(4);
    testrun(buffer);

    testrun(!ov_rtp_stream_buffer_put(buffer, 0));
    testrun(-1 == ov_rtp_stream_buffer_get(buffer, 0, 1));

    /* ------------------------------------------------------------------
     * Range of SSRCs accepted
     * ------------------------------------------------------------------ */

    // nothing accepted yet
    testrun(cannot_insert_frame(buffer, 0, 1, 0));
    testrun(cannot_insert_frame(buffer, 1, 1, 0));
    testrun(!buffer->stream_started);

    // SSRC 0 is not to be used
    testrun(!ov_rtp_stream_buffer_accept(buffer, 0, 5));
    testrun(0 == buffer->top_acceptable_ssid);

    // the bounds in the wrong order
    testrun(ov_rtp_stream_buffer_accept(buffer, 9, 5));
    testrun(5 == buffer->lowest_acceptable_ssid);
    testrun(9 == buffer->top_acceptable_ssid);

    testrun(cannot_insert_frame(buffer, 4, 100, 0));
    testrun(cannot_insert_frame(buffer, 10, 100, 0));
    testrun(!buffer->stream_started);

    testrun(ov_rtp_stream_buffer_set_blocked_ssid(buffer, 7));
    testrun(cannot_insert_frame(buffer, 7, 100, 0));
    testrun(!buffer->stream_started);

    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(5, 100, 0)));
    testrun(buffer->stream_started);
    testrun(100 == buffer->sliding_window_start);

    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(9, 101, 0)));

    ov_rtp_stream_buffer_lookahead_info info =
        ov_rtp_stream_buffer_lookahead(buffer);
    testrun(100 == info.sequence_number);
    testrun(2 == info.number_of_frames_ready);

    // a gap: the frame behind it is not ready
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(6, 103, 0)));
    testrun(2 == ov_rtp_stream_buffer_lookahead(buffer).number_of_frames_ready);

    // the gap is closed, the buffer full: all frames are ready
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(6, 102, 0)));
    testrun(4 == ov_rtp_stream_buffer_lookahead(buffer).number_of_frames_ready);

    testrun(cannot_insert_frame(buffer, 6, 102, 0));
    testrun(0 == buffer->sliding_window_misses);

    /* ------------------------------------------------------------------
     * Late frames (behind the window) are dropped. Too many of them in a
     * row, and the stream starts anew
     * ------------------------------------------------------------------ */

    for (size_t i = 0; i < buffer->max_sliding_window_misses; ++i) {

        testrun(cannot_insert_frame(buffer, 5, 90, 0));
        testrun(i + 1 == buffer->sliding_window_misses);
        testrun(buffer->stream_started);
        testrun(100 == buffer->sliding_window_start);
    }

    testrun(4 == ov_rtp_stream_buffer_lookahead(buffer).number_of_frames_ready);

    testrun(cannot_insert_frame(buffer, 5, 90, 0));
    testrun(!buffer->stream_started);
    testrun(0 == buffer->sliding_window_misses);
    testrun(90 == buffer->sliding_window_start);

    for (size_t i = 0; i < 4; ++i) {
        testrun(0 == buffer->frames[i]);
    }

    testrun(0 == ov_rtp_stream_buffer_lookahead(buffer).number_of_frames_ready);
    testrun(0 == ov_rtp_stream_buffer_get(buffer, array, 10));

    // the next frame starts the stream, wherever it is
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(5, 500, 0)));
    testrun(buffer->stream_started);
    testrun(500 == buffer->sliding_window_start);

    // a frame accepted ends the row of late ones
    testrun(cannot_insert_frame(buffer, 5, 400, 0));
    testrun(cannot_insert_frame(buffer, 5, 401, 0));
    testrun(2 == buffer->sliding_window_misses);
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(5, 501, 0)));
    testrun(0 == buffer->sliding_window_misses);

    // the blocked SSRC is not counted as a miss
    testrun(cannot_insert_frame(buffer, 7, 400, 0));
    testrun(0 == buffer->sliding_window_misses);

    /* ------------------------------------------------------------------
     * Accept nothing any more: what is buffered is dropped
     * ------------------------------------------------------------------ */

    testrun(ov_rtp_stream_buffer_dont_accept_any(buffer));
    testrun(0 == buffer->lowest_acceptable_ssid);
    testrun(0 == buffer->top_acceptable_ssid);
    testrun(!buffer->stream_started);
    testrun(0 == ov_rtp_stream_buffer_lookahead(buffer).number_of_frames_ready);
    testrun(cannot_insert_frame(buffer, 5, 502, 0));

    // ... nor SSRC 0, whatever SSRC is blocked (here: 7)
    testrun(7 == buffer->blocked_ssid);
    testrun(cannot_insert_frame(buffer, 0, 503, 0));
    testrun(ov_rtp_stream_buffer_set_blocked_ssid(buffer, 0));
    testrun(cannot_insert_frame(buffer, 0, 504, 0));
    testrun(ov_rtp_stream_buffer_set_blocked_ssid(buffer, 7));

    /* ------------------------------------------------------------------
     * More frames requested than the buffer holds, across the wrap of the
     * sequence number
     * ------------------------------------------------------------------ */

    testrun(ov_rtp_stream_buffer_set_blocked_ssid(buffer, 0));
    testrun(ov_rtp_stream_buffer_accept(buffer, 1, 1));

    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 65534, 0)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 1, 0)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 0, 0)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 65535, 0)));

    info = ov_rtp_stream_buffer_lookahead(buffer);
    testrun(65534 == info.sequence_number);
    testrun(4 == info.number_of_frames_ready);

    testrun(4 == ov_rtp_stream_buffer_get(buffer, array, 10));
    testrun(frame_equals(array[0], 65534));
    testrun(frame_equals(array[1], 65535));
    testrun(frame_equals(array[2], 0));
    testrun(frame_equals(array[3], 1));
    testrun(0 == array[4]);
    testrun(2 == buffer->sliding_window_start);

    for (size_t i = 0; i < 4; ++i) {
        testrun(0 == buffer->frames[i]);
    }

    clear_array(array, 10);

    buffer = ov_rtp_stream_buffer_free(buffer);
    testrun(0 == buffer);

    /* ------------------------------------------------------------------
     * shift_frames_to_start
     * ------------------------------------------------------------------ */

    ov_rtp_frame *a = (ov_rtp_frame *)(uintptr_t)0x10;
    ov_rtp_frame *b = (ov_rtp_frame *)(uintptr_t)0x20;
    ov_rtp_frame *c = (ov_rtp_frame *)(uintptr_t)0x30;
    ov_rtp_frame *d = (ov_rtp_frame *)(uintptr_t)0x40;

    ov_rtp_frame *slots[4] = {a, b, c, d};

    shift_frames_to_start(slots, 0, 4);
    testrun((a == slots[0]) && (b == slots[1]) && (c == slots[2]) &&
            (d == slots[3]));

    shift_frames_to_start(slots, 3, 4);
    testrun((d == slots[0]) && (0 == slots[1]) && (0 == slots[2]) &&
            (0 == slots[3]));

    slots[1] = b;
    shift_frames_to_start(slots, 4, 4);
    testrun((0 == slots[0]) && (0 == slots[1]) && (0 == slots[2]) &&
            (0 == slots[3]));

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

static int check_print_content(void) {

    FILE *out = tmpfile();
    testrun(out);

    char printed[1024] = {0};

    // more slots than are printed from the stack
    ov_rtp_stream_buffer *buffer = ov_rtp_stream_buffer_create(100);
    testrun(buffer);
    testrun(ov_rtp_stream_buffer_accept(buffer, 1, 11));

    ov_rtp_stream_buffer_print(0, out);
    testrun(0 == read_printed(out, printed, sizeof(printed)));

    // a buffer without capacity is none
    buffer->max_num_frames = 0;
    ov_rtp_stream_buffer_print(buffer, out);
    testrun(0 == read_printed(out, printed, sizeof(printed)));
    buffer->max_num_frames = 100;

    ov_rtp_stream_buffer_print(buffer, out);
    read_printed(out, printed, sizeof(printed));
    testrun(0 == strcmp("RTP Stream buffer contains:\n\n", printed));

    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(3, 10, 0)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(11, 109, 0)));
    testrun(ov_rtp_stream_buffer_put(buffer, make_frame(1, 12, 0)));

    ov_rtp_stream_buffer_print(buffer, out);
    read_printed(out, printed, sizeof(printed));

    // the highest slot first
    testrun(0 == strcmp("RTP Stream buffer contains:\n\n"
                        "Slot 99:   SSID: 11   SEQ 109\n"
                        "Slot 2:   SSID: 1   SEQ 12\n"
                        "Slot 0:   SSID: 3   SEQ 10\n",
                        printed));

    fclose(out);

    buffer = ov_rtp_stream_buffer_free(buffer);
    testrun(0 == buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_rtp_stream_buffer", test_ov_rtp_stream_buffer_create,
            test_ov_rtp_stream_buffer_free, test_ov_rtp_stream_buffer_accept,
            test_ov_rtp_stream_buffer_put, test_ov_rtp_stream_buffer_get,
            test_ov_rtp_stream_buffer_print, check_wrap_and_lost_frames,
            check_ssrc_range_and_stream_reset, check_print_content);
