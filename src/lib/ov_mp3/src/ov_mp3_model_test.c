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

     \file               ov_mp3_model_test.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "ov_mp3_model.c"

#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static int test_ov_mp3_model_thresholds(void) {

    for (size_t rate = 0; rate < OV_MP3_NUM_RATES; ++rate) {
        for (size_t is_short = 0; is_short < 2; ++is_short) {

            static ov_mp3_model model;
            ov_mp3_model_init(&model, rate, 0 < is_short);

            float lines[OV_MP3_GRANULE] = {0};
            float energy[OV_MP3_MAX_BANDS] = {0};
            float threshold[OV_MP3_MAX_BANDS] = {0};

            /* silence needs nothing */
            ov_mp3_model_thresholds(&model, lines, energy, threshold);

            for (size_t i = 0; i < model.bands.num; ++i) {
                testrun(0 < threshold[i]);
                testrun(energy[i] < threshold[i]);
            }

            testrun(
                !(0 < ov_mp3_model_demand(&model.bands, energy, threshold)));

            /* a loud line is above its threshold and raises the one of its
             * neighbours */
            const size_t loud = 5 * model.step;
            float quiet[OV_MP3_MAX_BANDS] = {0};
            memcpy(quiet, threshold, sizeof(quiet));

            lines[model.bands.start[loud]] = 0.5f;
            ov_mp3_model_thresholds(&model, lines, energy, threshold);

            testrun(energy[loud] > 10 * threshold[loud]);
            testrun(energy[loud] < 1000 * threshold[loud]);
            testrun(threshold[loud + model.step] > quiet[loud + model.step]);
            testrun(threshold[loud - model.step] > quiet[loud - model.step]);
            testrun(threshold[loud + model.step] < threshold[loud]);
            testrun(0 < ov_mp3_model_demand(&model.bands, energy, threshold));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_mp3_model_thresholds);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
