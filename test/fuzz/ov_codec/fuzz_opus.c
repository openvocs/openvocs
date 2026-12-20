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

#include <ov_codec/ov_codec_factory.h>
#include <ov_codec/ov_codec_opus.h>
#include <ov_value/ov_value.h>

static ov_codec_factory *g_factory = NULL;
static ov_codec *g_opus_48k = NULL;
static ov_codec *g_opus_48k_stereo = NULL;

static void init_env(void) {

    if (g_opus_48k)
        return;

    fuzz_setup();
    g_factory = ov_codec_factory_create_standard();
    FUZZ_CHECK(g_factory);

    g_opus_48k = ov_codec_factory_get_codec(g_factory, ov_codec_opus_id(), 1,
                                            NULL);
    FUZZ_CHECK(g_opus_48k);

    ov_value *stereo_params = ov_value_object();
    FUZZ_CHECK(stereo_params);
    FUZZ_CHECK(ov_codec_parameters_set_channels(stereo_params, 2));
    g_opus_48k_stereo = ov_codec_factory_get_codec(
        g_factory, ov_codec_opus_id(), 2, stereo_params);
    ov_value_free(stereo_params);
    FUZZ_CHECK(g_opus_48k_stereo);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    init_env();

    uint8_t out[16384];
    uint8_t *copy = fuzz_copy(data, size);

    /* 1. Decode arbitrary bytes as Opus packet (mono + stereo) */
    int32_t dec = ov_codec_decode(g_opus_48k, 1, copy, size, out, sizeof(out));
    FUZZ_CHECK(dec <= (int32_t)sizeof(out));

    int32_t dec_stereo =
        ov_codec_decode(g_opus_48k_stereo, 1, copy, size, out, sizeof(out));
    FUZZ_CHECK(dec_stereo <= (int32_t)sizeof(out));
    FUZZ_CHECK(dec_stereo <= 0 || 0 == (dec_stereo % 4));

    /* 2. Also test small output buffer boundary */
    int32_t dec_small = ov_codec_decode(g_opus_48k, 2, copy, size, out, 16);
    FUZZ_CHECK(dec_small <= 16);

    int32_t dec_stereo_small =
        ov_codec_decode(g_opus_48k_stereo, 2, copy, size, out, 16);
    FUZZ_CHECK(dec_stereo_small <= 16);

    free(copy);

    /* 3. Fuzz JSON codec parameter parsing (regression for huge sample_rate OOM) */
    char *str = fuzz_copy_string(data, size);
    ov_value *j = ov_value_json_decode(str);
    free(str);
    if (j) {
        ov_codec *c = ov_codec_factory_get_codec(g_factory, ov_codec_opus_id(),
                                                 2, j);
        if (c)
            ov_codec_free(c);
        ov_value_free(j);
    }

    return 0;
}
