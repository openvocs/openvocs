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

     \file               ov_amr_wb_vad_test.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_vad.c"

#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static void get_noise(int16_t *seed, float amplitude, float *signal) {

    for (size_t i = 0; i < OV_AMR_WB_FRAME; ++i) {
        signal[i] = amplitude * ov_amr_wb_random(seed) / 32768;
    }
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_vad_detect(void) {

    int16_t seed = OV_AMR_WB_SEED;
    float signal[OV_AMR_WB_FRAME] = {0};
    ov_amr_wb_vad vad;

    ov_amr_wb_vad_init(&vad);

    for (size_t i = 0; i < 100; ++i) {
        testrun(!ov_amr_wb_vad_detect(&vad, signal));
    }

    /* Noise which goes on is no speech, after some time */

    size_t active = 0;

    for (size_t i = 0; i < 500; ++i) {
        get_noise(&seed, 200, signal);
        active = ov_amr_wb_vad_detect(&vad, signal) ? i : active;
    }

    testrun(250 > active);

    /* Something much louder is, and a bit longer than it is there */

    for (size_t i = 0; i < 20; ++i) {
        get_noise(&seed, 8000, signal);
        testrun(ov_amr_wb_vad_detect(&vad, signal));
    }

    active = 0;

    for (size_t i = 0; i < 50; ++i) {
        get_noise(&seed, 200, signal);
        active += ov_amr_wb_vad_detect(&vad, signal) ? 1 : 0;
    }

    testrun(0 < active);
    testrun(25 > active);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Each band of the filter bank gets its part of the spectrum */
static int test_get_levels(void) {

    static const float LIMITS[NUM_BANDS + 1] = {
        0, 200, 400, 600, 800, 1200, 1600, 2000, 2400, 3200, 4000, 4800, 6400};

    for (size_t band = 0; band < NUM_BANDS; ++band) {

        const double hertz = (LIMITS[band] + LIMITS[band + 1]) / 2;

        ov_amr_wb_vad vad;
        ov_amr_wb_vad_init(&vad);

        float levels[NUM_BANDS];

        for (size_t f = 0; f < 5; ++f) {

            float signal[OV_AMR_WB_FRAME];

            for (size_t i = 0; i < OV_AMR_WB_FRAME; ++i) {
                signal[i] =
                    (float)(1000 * sin(2 * OV_AMR_WB_PI * hertz / 12800 *
                                       (double)(f * OV_AMR_WB_FRAME + i)));
            }

            get_levels(&vad, signal, levels);
        }

        for (size_t b = 0; b < NUM_BANDS; ++b) {
            testrun((b == band) || (levels[b] < levels[band]));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_vad_tone(void) {

    ov_amr_wb_vad vad;
    ov_amr_wb_vad_init(&vad);

    ov_amr_wb_vad_tone(&vad, 0.9f);
    testrun(0x4000 == vad.tones);
    ov_amr_wb_vad_tone(&vad, 0.1f);
    testrun(0x2000 == vad.tones);
    ov_amr_wb_vad_tone(&vad, 1);
    testrun(0x5000 == vad.tones);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_get_levels);
    testrun_test(test_ov_amr_wb_vad_tone);
    testrun_test(test_ov_amr_wb_vad_detect);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
