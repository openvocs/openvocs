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
        @file           fuzz_stream_buffer.c

        Operations on an ov_rtp_stream_buffer, read from the input: frames
        put in any order, of accepted and other SSRCs, frames taken, looked
        ahead, the range accepted and the SSRC blocked changed. Checks what
        the buffer hands out.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_rtp/ov_rtp_frame.h>
#include <ov_rtp/ov_rtp_stream_buffer.h>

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

#define GET_MAX 32

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    input in = {.data = data, .size = size};

    ov_rtp_stream_buffer *buffer =
        ov_rtp_stream_buffer_create(1 + next(&in) % 64);

    FUZZ_CHECK(0 != buffer);

    ov_rtp_stream_buffer_accept(buffer, 1, 1 + next(&in) % 4);

    while (0 < in.size) {

        uint8_t const OP = next(&in);
        uint32_t const SSRC = next(&in) % 6;
        uint16_t sequence_number = next(&in);
        sequence_number = (uint16_t)((sequence_number << 8) | next(&in));

        switch (OP % 8) {

        case 0:
        case 1:
        case 2: {

            ov_rtp_frame *frame = ov_rtp_frame_encode(&(ov_rtp_frame_expansion){
                .version = RTP_VERSION_2,
                .ssrc = SSRC,
                .sequence_number = sequence_number,
            });

            FUZZ_CHECK(0 != frame);

            if (!ov_rtp_stream_buffer_put(buffer, frame))
                ov_rtp_frame_free(frame);

            break;
        }

        case 3:
        case 4: {

            ov_rtp_stream_buffer_lookahead_info const INFO =
                ov_rtp_stream_buffer_lookahead(buffer);

            ov_rtp_frame *frames[GET_MAX] = {0};
            size_t const WANTED = OP % GET_MAX;

            ssize_t const GOT =
                ov_rtp_stream_buffer_get(buffer, frames, WANTED);

            FUZZ_CHECK(GOT <= (ssize_t)WANTED);

            // the frames looked ahead are handed out first, in order
            if ((0 < GOT) && (0 < INFO.number_of_frames_ready)) {
                FUZZ_CHECK(0 != frames[0]);
                FUZZ_CHECK(INFO.sequence_number ==
                           frames[0]->expanded.sequence_number);
            }

            for (ssize_t i = 0; i < GOT; ++i) {
                if (0 != frames[i])
                    ov_rtp_frame_free(frames[i]);
            }

            for (size_t i = (0 > GOT) ? 0 : (size_t)GOT; i < GET_MAX; ++i)
                FUZZ_CHECK(0 == frames[i]);

            break;
        }

        case 5:

            ov_rtp_stream_buffer_accept(buffer, SSRC, SSRC + OP / 8);
            break;

        case 6:

            ov_rtp_stream_buffer_set_blocked_ssid(buffer, SSRC);
            break;

        case 7:

            if (0 == OP % 64)
                ov_rtp_stream_buffer_dont_accept_any(buffer);
            break;
        }
    }

    FUZZ_CHECK(0 == ov_rtp_stream_buffer_free(buffer));

    return 0;
}
