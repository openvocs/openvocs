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
        @file           fuzz_rtcp.c

        RTCP: ov_rtcp_message_decode, message by message of a compound packet.

        Each decoded message must make progress within the buffer, and must
        be encoded again.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_base/ov_buffer.h>
#include <ov_rtp/ov_rtcp.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    uint8_t *input = fuzz_copy(data, size);

    uint8_t const *next = input;
    size_t left = size;

    while (0 < left) {

        uint8_t const *before = next;
        size_t left_before = left;

        ov_rtcp_message *msg = ov_rtcp_message_decode(&next, &left);

        if (0 == msg)
            break;

        /* Progress, and within the buffer */
        FUZZ_CHECK(next > before);
        FUZZ_CHECK(left < left_before);
        FUZZ_CHECK((size_t)(next - before) == left_before - left);
        FUZZ_CHECK(next <= input + size);

        ov_rtcp_message_type(msg);
        ov_rtcp_message_len_octets(msg);

        if (OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(msg)) {

            for (size_t i = 0; i < 4; i++) {
                ov_rtcp_message_sdes_ssrc(msg, i);
            }
        }

        ov_buffer *encoded = ov_rtcp_message_encode(msg);
        ov_buffer_free(encoded);

        ov_rtcp_message_free(msg);
    }

    free(input);
    return 0;
}
