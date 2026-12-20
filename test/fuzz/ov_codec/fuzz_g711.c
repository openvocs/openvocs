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
#include <ov_codec/ov_codec_g711.h>
#include <ov_value/ov_value.h>

static ov_codec_factory *g_factory = NULL;
static ov_codec *g_alaw = NULL;
static ov_codec *g_ulaw = NULL;

static void init_env(void) {

    if (g_alaw)
        return;

    fuzz_setup();
    g_factory = ov_codec_factory_create_standard();
    FUZZ_CHECK(g_factory);

    ov_value *alaw_cfg = ov_value_json_decode("{\"law\":\"alaw\"}");
    g_alaw = ov_codec_factory_get_codec(g_factory, ov_codec_g711_id(), 1,
                                        alaw_cfg);
    ov_value_free(alaw_cfg);
    FUZZ_CHECK(g_alaw);

    ov_value *ulaw_cfg = ov_value_json_decode("{\"law\":\"ulaw\"}");
    g_ulaw = ov_codec_factory_get_codec(g_factory, ov_codec_g711_id(), 2,
                                        ulaw_cfg);
    ov_value_free(ulaw_cfg);
    FUZZ_CHECK(g_ulaw);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    init_env();

    uint8_t out[16384];
    uint8_t *copy = fuzz_copy(data, size);

    /* Normal & odd output sizes */
    size_t max_out = sizeof(out);
    if (size > 0 && (copy[0] & 1))
        max_out = (size_t)(copy[0] % 65);

    int32_t r1 = ov_codec_decode(g_alaw, 1, copy, size, out, max_out);
    FUZZ_CHECK(r1 <= (int32_t)max_out);
    int32_t r2 = ov_codec_encode(g_alaw, copy, size, out, max_out);
    FUZZ_CHECK(r2 <= (int32_t)max_out);

    int32_t r3 = ov_codec_decode(g_ulaw, 1, copy, size, out, max_out);
    FUZZ_CHECK(r3 <= (int32_t)max_out);
    int32_t r4 = ov_codec_encode(g_ulaw, copy, size, out, max_out);
    FUZZ_CHECK(r4 <= (int32_t)max_out);

    free(copy);
    return 0;
}
