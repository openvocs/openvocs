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

     \file               ov_amr_wb_pulses_test.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_pulses.c"

#include <math.h>
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

/* Any pulses come out as they went in */
static int test_ov_amr_wb_pulses_write(void) {

    static const size_t BITS[OV_AMR_WB_NUM_MODES] = {12, 20, 36, 44, 52,
                                                     64, 72, 88, 88};

    int16_t seed = OV_AMR_WB_SEED;

    for (uint8_t mode = 0; mode < OV_AMR_WB_NUM_MODES; ++mode) {

        const uint8_t num_tracks = (0 == mode) ? 2 : 4;

        for (size_t round = 0; round < 5000; ++round) {

            uint8_t positions[OV_AMR_WB_MAX_PULSES] = {0};
            float expected[OV_AMR_WB_SUBFRAME] = {0};
            size_t num = 0;

            /* Sometimes all of them are close together, or at the same place */
            const int spread =
                (0 == round % 3) ? 1 : ((1 == round % 3) ? 3 : 64);

            for (uint8_t track = 0; track < num_tracks; ++track) {

                /* A place has one sign only */
                bool negative[OV_AMR_WB_SUBFRAME];

                for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
                    negative[i] = ov_amr_wb_random(&seed) < 0;
                }

                const int start = ov_amr_wb_random(&seed) & 0x3f;

                for (size_t i = 0; i < OV_AMR_WB_PULSES[mode][track]; ++i) {

                    const int n =
                        start + (ov_amr_wb_random(&seed) & 0x7fff) % spread;
                    const int places = OV_AMR_WB_SUBFRAME / num_tracks;
                    const int p = (n % places) * num_tracks + track;

                    positions[num++] =
                        (uint8_t)(p | (negative[p] ? OV_AMR_WB_NEGATIVE : 0));
                    expected[p] += negative[p] ? -1 : 1;
                }
            }

            ov_amr_wb_bits bits = {0};
            float code[OV_AMR_WB_SUBFRAME];

            ov_amr_wb_pulses_write(&bits, mode, positions);
            testrun(BITS[mode] == bits.position);

            bits.position = 0;
            ov_amr_wb_pulses_read(&bits, mode, code);
            testrun(BITS[mode] == bits.position);

            for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
                testrun(expected[i] == code[i]);
            }
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Any bits are pulses: as many as there should be, never too much at once */
static int test_ov_amr_wb_pulses_read(void) {

    int16_t seed = OV_AMR_WB_SEED;

    for (uint8_t mode = 0; mode < OV_AMR_WB_NUM_MODES; ++mode) {
        for (size_t round = 0; round < 5000; ++round) {

            ov_amr_wb_bits bits = {0};

            for (size_t i = 0; i < sizeof(bits.values); ++i) {
                bits.values[i] = (ov_amr_wb_random(&seed) >> 8) & 1;
            }

            float code[OV_AMR_WB_SUBFRAME];
            ov_amr_wb_pulses_read(&bits, mode, code);

            for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
                testrun(OV_AMR_WB_MAX_PULSES / 4 >= fabsf(code[i]));
                testrun(code[i] == floorf(code[i]));
            }
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_amr_wb_pulses_write);
    testrun_test(test_ov_amr_wb_pulses_read);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
