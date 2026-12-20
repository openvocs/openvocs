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

     \file               ov_mp3_quantizer_test.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "ov_mp3_quantizer.c"

#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static ov_mp3_granule g_granule;
static ov_mp3_bands g_bands;

static void create_granule(bool is_short, float loudness) {

    uint32_t random = 7;

    memset(&g_granule, 0, sizeof(g_granule));
    ov_mp3_bands_get(&g_bands, 1, is_short, false);

    g_granule.bands = &g_bands;
    g_granule.block = is_short ? OV_MP3_BLOCK_SHORT : OV_MP3_BLOCK_LONG;

    for (size_t band = 0; band < g_bands.num; ++band) {

        for (size_t i = g_bands.start[band]; i < g_bands.start[band + 1]; ++i) {
            random = random * 1103515245u + 12345u;
            g_granule.lines[i] = loudness *
                                 ((float)((random >> 16) & 0x7fff) - 16384) /
                                 (16384.0f * (float)(i + 1));
            g_granule.energy[band] += g_granule.lines[i] * g_granule.lines[i];
        }

        g_granule.threshold[band] = g_granule.energy[band] / 50 + 1e-12f;
    }

    ov_mp3_granule_prepare(&g_granule);
}

/*----------------------------------------------------------------------------*/

static int test_ov_mp3_quantize(void) {

    ov_mp3_transform_init();
    ov_mp3_quantizer_init();

    const float loudness[] = {0, 1e-6f, 0.01f, 1, 10};

    for (size_t l = 0; l < sizeof(loudness) / sizeof(loudness[0]); ++l) {
        for (size_t kind = 0; kind < 4; ++kind) {

            const uint8_t version =
                (0 == kind % 2) ? OV_MP3_VERSION_1 : OV_MP3_VERSION_2;
            create_granule(1 < kind, loudness[l]);

            for (size_t weak = 0; weak < 2; ++weak) {

                size_t first = 0;
                size_t last = 0;

                for (size_t level = 0; level < OV_MP3_NUM_LEVELS; ++level) {

                    static ov_mp3_quantized out;
                    ov_mp3_quantize(&g_granule, version, level, 1 == weak,
                                    &out);

                    testrun(0 <= out.noise);
                    testrun(0 == out.big_values % 2);
                    testrun(0 == (out.count1 - out.big_values) % 4);
                    testrun(OV_MP3_GRANULE >= out.count1);
                    testrun(out.region_start[0] <= out.region_start[1]);

                    for (size_t i = 0; i < OV_MP3_GRANULE; ++i) {

                        const int16_t value = out.values[i];
                        testrun((0 <= value) && (OV_MP3_MAX_VALUE >= value));
                        testrun((i < out.big_values) || (2 > value));
                        testrun((i < out.count1) || (0 == value));

                        if (i < out.big_values) {
                            const size_t region =
                                (i < out.region_start[0])   ? 0
                                : (i < out.region_start[1]) ? 1
                                                            : 2;
                            ov_mp3_book const *book =
                                OV_MP3_BOOKS + out.table_select[region];
                            testrun(value <
                                    book->size + ((0 < book->linbits)
                                                      ? (1 << book->linbits) - 1
                                                      : 0));
                        }
                    }

                    first = (0 == level) ? out.bits : first;
                    last = out.bits;
                }

                /* the last level always fits */
                testrun(0 == last);
                testrun((loudness[l] < 0.001f) || (2000 < first));
            }
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_code_scalefactors(void) {

    ov_mp3_bands bands;
    ov_mp3_quantized out = {0};
    ov_mp3_bands_get(&bands, 0, false, false);

    testrun(0 == code_scalefactors(OV_MP3_VERSION_1, &bands, &out));
    testrun(0 == code_scalefactors(OV_MP3_VERSION_2, &bands, &out));
    testrun(0 == out.scalefac_compress);

    /* 4 bits for the lower bands go with 2 for the upper ones at least */
    out.scalefactors[0] = 15;
    testrun(11 * 4 + 10 * 2 ==
            code_scalefactors(OV_MP3_VERSION_1, &bands, &out));
    testrun(14 == out.scalefac_compress);
    testrun(6 * 4 == code_scalefactors(OV_MP3_VERSION_2, &bands, &out));
    testrun((5 * 4) << 4 == out.scalefac_compress);

    out.scalefactors[20] = 7;
    testrun(11 * 4 + 10 * 3 ==
            code_scalefactors(OV_MP3_VERSION_1, &bands, &out));
    testrun(6 * 4 + 5 * 3 == code_scalefactors(OV_MP3_VERSION_2, &bands, &out));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_large_step_gain_underflow(void) {

    ov_mp3_transform_init();
    ov_mp3_quantizer_init();

    /* 1) Direct LARGE_STEP underflow case: max=3, wanted[0]=1, gain_min[0]=1.
     * Previously factor = ceil((3-1)/4) = 1 -> gains[0] = 3 - 4 = -1 (OOB). */
    ov_mp3_bands bands;
    ov_mp3_bands_get(&bands, 1, false, false);

    ov_mp3_granule granule = {0};
    granule.bands = &bands;
    granule.block = OV_MP3_BLOCK_LONG;
    for (size_t i = 0; i < OV_MP3_GRANULE; ++i) {
        granule.lines[i] = 1e-10f;
    }
    ov_mp3_granule_prepare(&granule);

    int wanted[OV_MP3_MAX_BANDS] = {0};
    wanted[0] = 1;
    wanted[1] = 3;

    static ov_mp3_quantized out;
    quantize(&granule, OV_MP3_VERSION_1, LARGE_STEP, true, wanted, &out);

    for (size_t i = 0; i < OV_MP3_GRANULE; ++i) {
        testrun((0 <= out.values[i]) && (OV_MP3_MAX_VALUE >= out.values[i]));
    }

    /* 2) High inter-band dynamic range forcing LARGE_STEP where a band sits
     * right at gain_min: quantized values must never exceed OV_MP3_MAX_VALUE. */
    memset(&granule, 0, sizeof(granule));
    granule.bands = &bands;
    granule.block = OV_MP3_BLOCK_LONG;

    /* Band 0: very loud; Band 1: moderately loud (just below band 0);
     * Band 15: tiny signal with tight threshold forcing a very low gain ->
     * triggers LARGE_STEP in ov_mp3_quantize(). */
    for (size_t i = bands.start[0]; i < bands.start[1]; ++i) {
        granule.lines[i] = 10.0f;
        granule.energy[0] += granule.lines[i] * granule.lines[i];
    }
    granule.threshold[0] = granule.energy[0] * 1e-4f;

    for (size_t i = bands.start[1]; i < bands.start[2]; ++i) {
        granule.lines[i] = 7.5f;
        granule.energy[1] += granule.lines[i] * granule.lines[i];
    }
    granule.threshold[1] = granule.energy[1] * 1e-6f;

    for (size_t i = bands.start[15]; i < bands.start[16]; ++i) {
        granule.lines[i] = 1e-5f;
        granule.energy[15] += granule.lines[i] * granule.lines[i];
    }
    granule.threshold[15] = granule.energy[15] * 1e-8f;

    ov_mp3_granule_prepare(&granule);

    /* Also directly verify choose_factors never drops gains[i] below gain_min */
    int check_gains[OV_MP3_MAX_BANDS] = {0};
    check_gains[0] = granule.gain_min[0] + 3;
    check_gains[1] = granule.gain_min[1];
    check_gains[15] = 1;
    choose_factors(&granule, OV_MP3_VERSION_1, LARGE_STEP, true, check_gains,
                   &out);
    testrun(check_gains[0] >= granule.gain_min[0]);
    testrun(check_gains[1] >= granule.gain_min[1]);
    testrun(check_gains[15] >= 1);

    for (size_t level = 0; level < OV_MP3_NUM_LEVELS; ++level) {
        ov_mp3_quantize(&granule, OV_MP3_VERSION_1, level, false, &out);
        for (size_t i = 0; i < OV_MP3_GRANULE; ++i) {
            testrun((0 <= out.values[i]) &&
                    (OV_MP3_MAX_VALUE >= out.values[i]));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_mp3_quantize);
    testrun_test(test_code_scalefactors);
    testrun_test(test_large_step_gain_underflow);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
