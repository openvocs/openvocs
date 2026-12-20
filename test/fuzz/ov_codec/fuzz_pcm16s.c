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

#include <ov_base/ov_config_keys.h>
#include <ov_codec/ov_codec_factory.h>
#include <ov_codec/ov_codec_pcm16_signed.h>
#include <ov_value/ov_value.h>

static ov_codec_factory *g_factory = NULL;
static ov_codec *g_pcm_be = NULL;
static ov_codec *g_pcm_le = NULL;

static void init_env(void) {

    if (g_pcm_be)
        return;

    fuzz_setup();
    g_factory = ov_codec_factory_create_standard();
    FUZZ_CHECK(g_factory);

    ov_value *be_cfg =
        ov_value_json_decode("{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_BIG_ENDIAN "\"}");
    g_pcm_be = ov_codec_factory_get_codec(
        g_factory, ov_codec_pcm16_signed_id(), 1, be_cfg);
    ov_value_free(be_cfg);
    FUZZ_CHECK(g_pcm_be);

    ov_value *le_cfg = ov_value_json_decode(
        "{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_LITTLE_ENDIAN "\"}");
    g_pcm_le = ov_codec_factory_get_codec(
        g_factory, ov_codec_pcm16_signed_id(), 2, le_cfg);
    ov_value_free(le_cfg);
    FUZZ_CHECK(g_pcm_le);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    init_env();

    uint8_t out[8192];
    uint8_t *copy = fuzz_copy(data, size);

    int32_t r1 = ov_codec_decode(g_pcm_be, 1, copy, size, out, sizeof(out));
    FUZZ_CHECK(r1 <= (int32_t)sizeof(out));
    int32_t r2 = ov_codec_encode(g_pcm_be, copy, size, out, sizeof(out));
    FUZZ_CHECK(r2 <= (int32_t)sizeof(out));

    int32_t r3 = ov_codec_decode(g_pcm_le, 1, copy, size, out, sizeof(out));
    FUZZ_CHECK(r3 <= (int32_t)sizeof(out));
    int32_t r4 = ov_codec_encode(g_pcm_le, copy, size, out, sizeof(out));
    FUZZ_CHECK(r4 <= (int32_t)sizeof(out));

    free(copy);
    return 0;
}
