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
#include "fuzz.h"

#include <ov_log/ov_log.h>
#include <ov_rtp/ov_rtcp.h>
#include <ov_rtp/ov_rtp_frame.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static bool muted = false;
    if (!muted) {
        ov_log_mute();
        muted = true;
    }

    ov_rtp_frame *frame = ov_rtp_frame_decode(data, size);
    if (frame) {
        ov_rtp_frame *reenc = ov_rtp_frame_encode(&frame->expanded);
        ov_rtp_frame_free(reenc);
        ov_rtp_frame_free(frame);
    }

    const uint8_t *cur = data;
    size_t rem = size;
    for (size_t i = 0; i < 8 && rem > 0; ++i) {
        ov_rtcp_message *msg = ov_rtcp_message_decode(&cur, &rem);
        if (!msg)
            break;
        (void)ov_rtcp_message_type(msg);
        (void)ov_rtcp_message_len_octets(msg);
        (void)ov_rtcp_message_sdes_ssrc(msg, 0);
        (void)ov_rtcp_message_sdes_cname(msg, 0);
        ov_buffer *enc = ov_rtcp_message_encode(msg);
        ov_buffer_free(enc);
        ov_rtcp_message_free(msg);
    }

    return 0;
}
