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

#include <ov_codec/ov_codec_amr_wb.h>
#include <ov_codec/ov_codec_factory.h>
#include <ov_value/ov_value.h>

#define FRAME_OCTETS 1920 // 20 ms at 48 kHz
#define NUM_MODES 9

static ov_codec_factory *g_factory = 0;
static ov_codec *g_codec[NUM_MODES] = {0};

static void init_env(void) {

    if (g_codec[0])
        return;

    fuzz_setup();

    g_factory = ov_codec_factory_create_standard();
    FUZZ_CHECK(g_factory);

    /* Cover all 9 AMR-WB encoder modes (0..8) with both bandwidth-efficient
     * and octet-aligned framing and DTX on/off */
    for (size_t mode = 0; mode < NUM_MODES; mode++) {

        char cfg[128];
        snprintf(cfg, sizeof(cfg),
                 "{\"mode\":%zu,\"octet_align\":%s,\"dtx\":%s}", mode,
                 (0 != (mode % 2)) ? "true" : "false",
                 (0 == (mode % 3)) ? "true" : "false");

        ov_value *json = ov_value_json_decode(cfg);
        g_codec[mode] = ov_codec_factory_get_codec(
            g_factory, ov_codec_amr_wb_id(), 1, json);
        FUZZ_CHECK(g_codec[mode]);
        ov_value_free(json);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static uint64_t seq = 0;
    static uint8_t out[12 * FRAME_OCTETS];

    init_env();

    /* Exercise JSON parameter parsing & codec creation on fuzzed JSON */
    if ((size > 0) && (size <= 1024)) {
        ov_value *params = ov_value_json_parse((const char *)data, size,
                                               ov_value_config_default(), NULL);
        if (params) {
            ov_codec *dyn = ov_codec_factory_get_codec(
                g_factory, ov_codec_amr_wb_id(), 1, params);
            if (dyn) {
                ov_value *p = ov_codec_get_parameters(dyn);
                ov_value_free(p);
                FUZZ_CHECK(16000 == ov_codec_get_samplerate_hertz(dyn));
                dyn = ov_codec_free(dyn);
                FUZZ_CHECK(0 == dyn);
            }
            ov_value_free(params);
        }
    }

    /* Exercise a bandwidth-efficient mode and an octet-aligned mode, rotating
     * across all 9 modes 0..8 based on input bytes */
    const size_t m0 = (size > 0) ? (data[0] % NUM_MODES) : 8;
    const size_t m1 = (m0 + 1) % NUM_MODES;
    const size_t indices[2] = {m0, m1};

    for (size_t k = 0; k < 2; k++) {

        ov_codec *codec = g_codec[indices[k]];

        /* Any payload, also behind a gap: whole frames, or an error */
        uint8_t *copy = fuzz_copy(data, size);
        seq += 1 + size % 4;

        int32_t bytes =
            ov_codec_decode(codec, seq, copy, size, out, sizeof(out));
        FUZZ_CHECK((-1 == bytes) ||
                   ((0 < bytes) && (bytes <= (int32_t)sizeof(out))));

        FUZZ_CHECK(-1 == ov_codec_decode(codec, seq, copy, size, out, 16));

        /* Any PCM: what the encoder writes is a valid payload */
        uint8_t payload[1000];
        int32_t encoded =
            ov_codec_encode(codec, copy, size, payload, sizeof(payload));
        free(copy);

        FUZZ_CHECK((-1 <= encoded) && (encoded <= (int32_t)sizeof(payload)));

        if (0 < encoded)
            FUZZ_CHECK(0 < ov_codec_decode(codec, ++seq, payload,
                                           (size_t)encoded, out, sizeof(out)));
    }

    return 0;
}
