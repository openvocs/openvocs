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
        @file           fuzz_rtp.c

        RTP: ov_rtp_frame_decode.

        A frame which was decoded points into its own copy of the bytes: all
        it points to must be readable, and it must be encoded again.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_rtp/ov_rtp_frame.h>

/* Reads each byte: a pointer behind the frame is reported by the sanitizer */
static uint32_t sum(const uint8_t *bytes, size_t length) {

    uint32_t s = 0;

    for (size_t i = 0; i < length; i++)
        s += bytes[i];

    return s;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    uint8_t *input = fuzz_copy(data, size);

    ov_rtp_frame *frame = ov_rtp_frame_decode(input, size);

    /* The frame must not use the input any more */
    free(input);

    if (0 != frame) {

        ov_rtp_frame_expansion *exp = &frame->expanded;

        volatile uint32_t used = 0;

        used += sum(frame->bytes.data, frame->bytes.length);
        used += sum(exp->payload.data, exp->payload.length);
        used += sum(exp->extension.data, exp->extension.length);

        for (size_t i = 0; i < exp->csrc_count; i++)
            used += exp->csrc_ids[i];

        (void)used;

        ov_rtp_frame *copy = frame->copy(frame);
        FUZZ_CHECK(0 != copy);
        copy->free(copy);

        ov_rtp_frame *encoded = ov_rtp_frame_encode(exp);

        if (0 != encoded) {

            ov_rtp_frame *again =
                ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
            FUZZ_CHECK(0 != again);
            FUZZ_CHECK(again->expanded.ssrc == exp->ssrc);
            FUZZ_CHECK(again->expanded.sequence_number == exp->sequence_number);
            FUZZ_CHECK(again->expanded.payload.length == exp->payload.length);

            again->free(again);
            encoded->free(encoded);
        }

        frame->free(frame);
    }

    return 0;
}
