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

     \file               ov_amr_wb_spectrum_test.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_spectrum.c"

#include <math.h>
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

/* Whatever is received: the frequencies ascend, thus the filter is stable */
static int check_isf(float const *isf) {

    float isp[OV_AMR_WB_ORDER];
    float a[OV_AMR_WB_ORDER + 1];

    for (size_t i = 0; i < OV_AMR_WB_ORDER - 1; ++i) {
        testrun(0 < isf[i]);
        testrun(16384 > isf[i]);
        testrun((0 == i) || (isf[i] > isf[i - 1]));
    }

    testrun(0 < isf[OV_AMR_WB_ORDER - 1]);
    testrun(8192 > isf[OV_AMR_WB_ORDER - 1]);

    ov_amr_wb_isf_to_isp(isf, isp, OV_AMR_WB_ORDER);
    ov_amr_wb_isp_to_lpc(isp, a, OV_AMR_WB_ORDER);

    testrun(1 == a[0]);

    /* The answer to a pulse fades out */
    float memory[OV_AMR_WB_ORDER] = {0};
    float peak = 0;
    float last = 0;

    for (size_t n = 0; n < 200; ++n) {

        float signal[OV_AMR_WB_SUBFRAME] = {0};
        signal[0] = (0 == n) ? 1 : 0;

        ov_amr_wb_synthesis(a, OV_AMR_WB_ORDER, signal, signal,
                            OV_AMR_WB_SUBFRAME, memory);
        last = ov_amr_wb_energy(signal, OV_AMR_WB_SUBFRAME);
        testrun(isfinite(last));
        peak = fmaxf(peak, last);
    }

    testrun(0.01f * peak > last);

    return 1;
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_isf_dequantize(void) {

    int16_t seed = OV_AMR_WB_SEED;

    for (uint8_t mode = 0; mode < OV_AMR_WB_NUM_MODES; ++mode) {

        float past[OV_AMR_WB_ORDER] = {0};
        size_t num = 0;
        ov_amr_wb_codebook const *books = ov_amr_wb_isf_books(mode, &num);

        size_t bits = 0;

        for (size_t b = 0; b < num; ++b) {
            bits += books[b].bits;
        }

        testrun(((0 == mode) ? 36 : 46) == bits);

        for (size_t round = 0; round < 200; ++round) {

            uint16_t indices[OV_AMR_WB_MAX_BOOKS] = {0};
            float isf[OV_AMR_WB_ORDER];

            for (size_t b = 0; b < num; ++b) {
                indices[b] = (uint16_t)((uint16_t)ov_amr_wb_random(&seed) >>
                                        (16 - books[b].bits));
            }

            ov_amr_wb_isf_dequantize(mode, indices, past, isf);
            testrun(0 < check_isf(isf));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_noise_dequantize(void) {

    int16_t seed = OV_AMR_WB_SEED;
    size_t num = 0;
    ov_amr_wb_codebook const *books = ov_amr_wb_noise_books(&num);

    for (size_t round = 0; round < 500; ++round) {

        uint16_t indices[OV_AMR_WB_MAX_BOOKS] = {0};
        float isf[OV_AMR_WB_ORDER];

        for (size_t b = 0; b < num; ++b) {
            indices[b] = (uint16_t)((uint16_t)ov_amr_wb_random(&seed) >>
                                    (16 - books[b].bits));
        }

        ov_amr_wb_noise_dequantize(indices, isf);
        testrun(0 < check_isf(isf));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_isp_interpolate(void) {

    float isp[OV_AMR_WB_ORDER];
    float a[OV_AMR_WB_SUBFRAMES][OV_AMR_WB_ORDER + 1];

    /* Nothing to interpolate */
    ov_amr_wb_isf_to_isp(OV_AMR_WB_ISF_INIT, isp, OV_AMR_WB_ORDER);
    ov_amr_wb_isp_interpolate(isp, isp, a);

    for (size_t s = 0; s < OV_AMR_WB_SUBFRAMES; ++s) {
        testrun(1 == a[s][0]);
        for (size_t i = 1; i <= OV_AMR_WB_ORDER; ++i) {
            testrun(1e-5f > fabsf(a[0][i] - a[s][i]));
        }
    }

    testrun(1 ==
            ov_amr_wb_isf_stability(OV_AMR_WB_ISF_INIT, OV_AMR_WB_ISF_INIT));

    float other[OV_AMR_WB_ORDER];

    for (size_t i = 0; i < OV_AMR_WB_ORDER; ++i) {
        other[i] = OV_AMR_WB_ISF_MEAN[i];
    }

    testrun(0 == ov_amr_wb_isf_stability(OV_AMR_WB_ISF_INIT, other));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_isf_order_clamp(void) {

    const float bad_last[] = {-1000.0f, 0.0f, 8192.0f, 20000.0f, NAN, INFINITY};

    for (size_t k = 0; k < sizeof(bad_last) / sizeof(bad_last[0]); ++k) {
        float isf[OV_AMR_WB_ORDER];
        memcpy(isf, OV_AMR_WB_ISF_INIT, sizeof(isf));
        isf[OV_AMR_WB_ORDER - 1] = bad_last[k];

        ov_amr_wb_isf_order(isf);
        testrun(0 < check_isf(isf));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_amr_wb_isf_dequantize);
    testrun_test(test_ov_amr_wb_noise_dequantize);
    testrun_test(test_ov_amr_wb_isp_interpolate);
    testrun_test(test_ov_amr_wb_isf_order_clamp);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
