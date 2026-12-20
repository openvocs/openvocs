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

     \file               ov_amr_wb_search_test.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_search.c"

#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

/* A filter which does nothing, and one which fades out */
static void get_filter(float *h, float factor) {

    h[0] = 1;

    for (size_t i = 1; i < LENGTH; ++i) {
        h[i] = factor * h[i - 1];
    }
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_search_lag(void) {

    /* The target is the excitation some samples ago: this is to be found */

    int16_t seed = OV_AMR_WB_SEED;
    float signal[OV_AMR_WB_PAST + LENGTH + 1];
    float h[LENGTH];

    get_filter(h, 0.5f);

    for (int expected = OV_AMR_WB_LAG_MIN + 1; expected < OV_AMR_WB_LAG_MAX;
         ++expected) {

        float *exc = signal + OV_AMR_WB_PAST;

        for (size_t i = 0; i < OV_AMR_WB_PAST + LENGTH + 1; ++i) {
            signal[i] = ov_amr_wb_random(&seed) / 32.0f;
        }

        ov_amr_wb_pitch_predict(exc, expected, 0);

        float target[LENGTH];
        ov_amr_wb_convolve(exc, h, target);

        int least = expected - 7;
        const int most = OV_AMR_WB_LAG_MAX - OV_AMR_WB_LAG_WINDOW + 1;
        least = (least < OV_AMR_WB_LAG_MIN) ? OV_AMR_WB_LAG_MIN : least;
        least = (least > most) ? most : least;

        for (uint8_t mode = 1; mode < 3; ++mode) {

            int fraction = -1;
            const int lag = ov_amr_wb_search_lag(exc, target, h, mode, true,
                                                 least, &fraction);

            testrun((0 <= fraction) && (4 > fraction));
            testrun(0.5f >=
                    fabsf((float)(lag - expected) + (float)fraction / 4));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_search_code(void) {

    int16_t seed = OV_AMR_WB_SEED;
    float h[LENGTH];

    get_filter(h, 0.6f);

    for (uint8_t mode = 0; mode < OV_AMR_WB_NUM_MODES; ++mode) {

        float matched = 0;
        const size_t rounds = 50;

        for (size_t round = 0; round < rounds; ++round) {

            float residual[LENGTH];
            float target[LENGTH];

            for (size_t i = 0; i < LENGTH; ++i) {
                residual[i] = ov_amr_wb_random(&seed) / 100.0f;
            }

            ov_amr_wb_convolve(residual, h, target);

            uint8_t positions[OV_AMR_WB_MAX_PULSES] = {0};
            float code[LENGTH];
            float filtered[LENGTH];
            float expected[LENGTH];

            ov_amr_wb_search_code(mode, target, residual, h, positions, code,
                                  filtered);

            ov_amr_wb_convolve(code, h, expected);

            float pulses = 0;

            for (size_t i = 0; i < LENGTH; ++i) {
                testrun(0.01f > fabsf(expected[i] - filtered[i]));
                pulses += fabsf(code[i]);
            }

            testrun(PLANS[mode].num_pulses == pulses);

            /* The receiver gets the same pulses */
            ov_amr_wb_bits bits = {0};
            float received[LENGTH];

            ov_amr_wb_pulses_write(&bits, mode, positions);
            bits.position = 0;
            ov_amr_wb_pulses_read(&bits, mode, received);

            testrun(0 == memcmp(code, received, sizeof(code)));

            const float match = ov_amr_wb_dot(target, filtered, LENGTH);
            matched += match * match / ov_amr_wb_energy(filtered, LENGTH) /
                       ov_amr_wb_energy(target, LENGTH) / (float)rounds;
        }

        /* How much of the target the pulses are */
        static const float LEAST[OV_AMR_WB_NUM_MODES] = {
            0.15f, 0.3f, 0.5f, 0.6f, 0.6f, 0.7f, 0.7f, 0.8f, 0.8f};

        testrun(LEAST[mode] < matched);
    }

    /* Silence */
    const float nothing[LENGTH] = {0};
    uint8_t positions[OV_AMR_WB_MAX_PULSES] = {0};
    float code[LENGTH];
    float filtered[LENGTH];

    for (uint8_t mode = 0; mode < OV_AMR_WB_NUM_MODES; ++mode) {
        ov_amr_wb_search_code(mode, nothing, nothing, h, positions, code,
                              filtered);
        for (size_t i = 0; i < LENGTH; ++i) {
            testrun(isfinite(code[i]) && isfinite(filtered[i]));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_search_gains(void) {

    int16_t seed = OV_AMR_WB_SEED;
    float pitch[LENGTH];
    float code[LENGTH];

    for (size_t i = 0; i < LENGTH; ++i) {
        pitch[i] = ov_amr_wb_random(&seed) / 32.0f;
        code[i] = ov_amr_wb_random(&seed) / 32768.0f;
    }

    static const float PREDICTED = 100;

    /* The target is made with these gains: the entry is to be found again */
    for (uint8_t mode = 1; mode < 3; ++mode) {

        int16_t const(*book)[2] =
            (1 == mode) ? OV_AMR_WB_GAINS_6 : OV_AMR_WB_GAINS_7;

        for (size_t i = 0; i < ((1 == mode) ? 64 : 128); ++i) {

            const float gp = book[i][0] / 16384.0f;
            const float gc = book[i][1] / 2048.0f * PREDICTED;

            float target[LENGTH];

            for (size_t k = 0; k < LENGTH; ++k) {
                target[k] = gp * pitch[k] + gc * code[k];
            }

            testrun(i == ov_amr_wb_search_gains(mode, target, pitch, code, gp,
                                                PREDICTED, false));

            const size_t clipped = ov_amr_wb_search_gains(
                mode, target, pitch, code, gp, PREDICTED, true);

            testrun(((1 == mode) ? 48 : 101) > clipped);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_amr_wb_search_lag);
    testrun_test(test_ov_amr_wb_search_code);
    testrun_test(test_ov_amr_wb_search_gains);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
