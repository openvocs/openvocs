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

#include <ov_amr_wb/ov_amr_wb_decoder.h>
#include <ov_amr_wb/ov_amr_wb_encoder.h>
#include <ov_amr_wb/ov_amr_wb_frame.h>

static ov_amr_wb_decoder *g_decoder = 0;
static ov_amr_wb_encoder *g_encoder = 0;

static void init_env(void) {

    if (0 != g_decoder)
        return;

    fuzz_setup();
    g_decoder = ov_amr_wb_decoder_create();
    g_encoder = ov_amr_wb_encoder_create();
    FUZZ_CHECK((0 != g_decoder) && (0 != g_encoder));
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    int16_t pcm[OV_AMR_WB_FRAME_SAMPLES] = {0};

    init_env();

    uint8_t *copy = fuzz_copy(data, size);

    /* 1. Raw frame decode directly on unmodified input (tests malformed,
     *    truncated, reserved frame types, and exact length boundaries) */
    if (size > 0) {
        const uint8_t type = (copy[0] >> 3) & 0x0f;
        const size_t needed = ov_amr_wb_frame_octets(type);
        const bool ok = ov_amr_wb_decoder_decode(g_decoder, copy, size, pcm);
        FUZZ_CHECK(ok == ((0 != needed) && (size >= needed)));
    } else {
        FUZZ_CHECK(!ov_amr_wb_decoder_decode(g_decoder, copy, 0, pcm));
    }

    /* 2. Multi-frame stateful decode sequence spanning all 9 modes, SID
     *    (good + SID_BAD), SPEECH_LOST, and NO_DATA transitions */
    if (size >= 4) {

        static const uint8_t TYPES[] = {0, 1, 2, 3, 4, 5, 6, 7, 8,
                                        OV_AMR_WB_TYPE_SID,
                                        OV_AMR_WB_TYPE_LOST,
                                        OV_AMR_WB_TYPE_NO_DATA};
        const size_t num_types = sizeof(TYPES) / sizeof(TYPES[0]);

        ov_amr_wb_decoder *dec = ov_amr_wb_decoder_create();
        FUZZ_CHECK(0 != dec);

        uint8_t frame[OV_AMR_WB_MAX_FRAME_OCTETS];
        size_t pos = 0;

        for (size_t step = 0; (step < 16) && (pos < size); ++step) {

            const uint8_t ctrl = copy[pos++];
            const uint8_t type = TYPES[ctrl % num_types];
            const uint8_t good = (ctrl & 0x80) ? 0x04 : 0x00;
            const size_t octets = ov_amr_wb_frame_octets(type);
            FUZZ_CHECK((0 < octets) && (octets <= sizeof(frame)));

            memset(frame, 0, sizeof(frame));
            frame[0] = (uint8_t)((type << 3) | good);

            if (octets > 1) {
                size_t avail = size - pos;
                size_t take = (avail < (octets - 1)) ? avail : (octets - 1);
                if (take > 0) {
                    memcpy(frame + 1, copy + pos, take);
                    pos += take;
                }
            }

            FUZZ_CHECK(ov_amr_wb_decoder_decode(dec, frame, octets, pcm));
        }

        ov_amr_wb_decoder_free(dec);
    }

    /* 3. Encoder -> decoder roundtrip across all 9 modes (0..8) and DTX */
    if (size >= 3) {

        const uint8_t mode = data[0] % OV_AMR_WB_NUM_MODES;
        const bool dtx = 0 != (data[0] & 0x10);

        int16_t in_pcm[OV_AMR_WB_FRAME_SAMPLES] = {0};
        size_t pcm_bytes = size - 1;
        if (pcm_bytes > sizeof(in_pcm)) {
            pcm_bytes = sizeof(in_pcm);
        }
        memcpy(in_pcm, copy + 1, pcm_bytes);

        uint8_t encoded[OV_AMR_WB_MAX_FRAME_OCTETS] = {0};
        size_t octets = ov_amr_wb_encoder_encode(g_encoder, mode, dtx, in_pcm,
                                                 encoded, sizeof(encoded));
        FUZZ_CHECK((0 < octets) && (octets <= sizeof(encoded)));
        FUZZ_CHECK(ov_amr_wb_decoder_decode(g_decoder, encoded, octets, pcm));
    }

    free(copy);
    return 0;
}
