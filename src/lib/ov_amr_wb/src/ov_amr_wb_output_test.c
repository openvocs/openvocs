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

     \file               ov_amr_wb_output_test.c
     \date               2026-12-18

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_output.c"

#include <math.h>
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

/* Noise of the high band for an excitation of this root mean square */
static void noise_for(float level, float *high) {

    ov_amr_wb_output output;
    ov_amr_wb_output_init(&output);

    float a[OV_AMR_WB_ORDER + 1] = {1};
    float exc[OV_AMR_WB_SUBFRAME];
    float low[OV_AMR_WB_SUBFRAME];
    int16_t seed = 1;

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
        exc[i] = ov_amr_wb_random(&seed);
    }

    const float gain = level / sqrtf(ov_amr_wb_energy(exc, OV_AMR_WB_SUBFRAME) /
                                     OV_AMR_WB_SUBFRAME);

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
        exc[i] *= gain;
    }

    ov_amr_wb_output_synthesize(&output, a, exc, false, low, high);
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_output_synthesize(void) {

    float high[OV_AMR_WB_SUBFRAME_16K];

    /* The noise has the energy of the excitation */
    for (float level = 1; level < 1000; level *= 3) {

        noise_for(level, high);

        const float expected = level * level * OV_AMR_WB_SUBFRAME;
        const float energy = ov_amr_wb_energy(high, OV_AMR_WB_SUBFRAME_16K);

        testrun(fabsf(energy - expected) < 0.01f * expected);
    }

    /* up to 1/16 of the noise as it is generated, which is what the decoder
     * of 3GPP gives at most: opencore-amrwb decoded the noise of
     * test/conformance 3 dB lower within the high band before there was
     * this limit (SNR 18 dB, now 54 dB) */
    for (float level = 1500; level < 40000; level *= 2) {

        noise_for(level, high);

        float peak = 0;
        for (size_t i = 0; i < OV_AMR_WB_SUBFRAME_16K; ++i) {
            peak = fmaxf(peak, fabsf(high[i]));
        }

        testrun(peak <= 32768.0f / 16);

        const float root_mean_square =
            sqrtf(ov_amr_wb_energy(high, OV_AMR_WB_SUBFRAME_16K) /
                  OV_AMR_WB_SUBFRAME_16K);

        /* (noise of even distribution: peak / sqrt(3)) */
        testrun(root_mean_square < 1250);
        testrun(root_mean_square > 1100);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_amr_wb_output_synthesize);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
