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

     \file               ov_amr_wb_decoder_test.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_decoder.c"

#include "../include/ov_amr_wb_encoder.h"
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

#define SAMPLES OV_AMR_WB_FRAME_SAMPLES
#define MAX_OCTETS OV_AMR_WB_MAX_FRAME_OCTETS

static const uint8_t LOST[1] = {(OV_AMR_WB_TYPE_LOST << 3) | 0x04};
static const uint8_t NO_DATA[1] = {(OV_AMR_WB_TYPE_NO_DATA << 3) | 0x04};

/*----------------------------------------------------------------------------*/

static void get_sine(size_t frame, int16_t *pcm) {

    for (size_t i = 0; i < SAMPLES; ++i) {
        pcm[i] = (int16_t)(8000 * sin(2 * OV_AMR_WB_PI * 440 / 16000 *
                                      (double)(frame * SAMPLES + i)));
    }
}

/*----------------------------------------------------------------------------*/

static double rms(int16_t const *pcm) {

    double sum = 0;

    for (size_t i = 0; i < SAMPLES; ++i) {
        sum += (double)pcm[i] * pcm[i];
    }

    return sqrt(sum / SAMPLES);
}

/*----------------------------------------------------------------------------*/

/* The sine, num frames of it
 * @return false in case of an error */
static bool decode_sine(ov_amr_wb_decoder *decoder, uint8_t mode, size_t num,
                        int16_t *pcm) {

    ov_amr_wb_encoder *encoder = ov_amr_wb_encoder_create();
    bool ok = 0 != encoder;

    for (size_t i = 0; ok && (i < num); ++i) {

        uint8_t frame[MAX_OCTETS] = {0};

        get_sine(i, pcm);

        const size_t octets = ov_amr_wb_encoder_encode(
            encoder, mode, false, pcm, frame, sizeof(frame));
        ok = ov_amr_wb_decoder_decode(decoder, frame, octets, pcm);
    }

    ov_amr_wb_encoder_free(encoder);
    return ok;
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_decoder_create(void) {

    ov_amr_wb_decoder *decoder = ov_amr_wb_decoder_create();

    testrun(decoder);
    testrun(0 == ov_amr_wb_decoder_free(decoder));
    testrun(0 == ov_amr_wb_decoder_free(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_decoder_decode(void) {

    ov_amr_wb_decoder *decoder = ov_amr_wb_decoder_create();
    testrun(decoder);

    ov_amr_wb_decoder before;
    memcpy(&before, decoder, sizeof(before));

    uint8_t frame[MAX_OCTETS + 1] = {0};
    int16_t pcm[SAMPLES];
    memset(pcm, 0x55, sizeof(pcm));

    testrun(!ov_amr_wb_decoder_decode(0, LOST, 1, pcm));
    testrun(!ov_amr_wb_decoder_decode(decoder, 0, 1, pcm));
    testrun(!ov_amr_wb_decoder_decode(decoder, LOST, 1, 0));
    testrun(!ov_amr_wb_decoder_decode(decoder, LOST, 0, pcm));

    /* Too short, unknown */
    for (uint8_t type = 0; type < 16; ++type) {

        frame[0] = (uint8_t)((type << 3) | 0x04);
        const size_t octets = ov_amr_wb_frame_octets(type);

        testrun(!ov_amr_wb_decoder_decode(
            decoder, frame, (0 == octets) ? MAX_OCTETS : octets - 1, pcm));
    }

    testrun(0 == memcmp(&before, decoder, sizeof(before)));

    for (size_t i = 0; i < SAMPLES; ++i) {
        testrun(0x5555 == pcm[i]);
    }

    /* Nothing but lost frames: silence */
    for (size_t i = 0; i < 20; ++i) {
        testrun(ov_amr_wb_decoder_decode(decoder, LOST, 1, pcm));
        testrun(50 > rms(pcm));
    }

    /* More octets than needed do not matter */
    for (uint8_t type = 0; type < 16; ++type) {
        frame[0] = (uint8_t)((type << 3) | 0x04);
        testrun((0 != ov_amr_wb_frame_octets(type)) ==
                ov_amr_wb_decoder_decode(decoder, frame, sizeof(frame), pcm));
    }

    ov_amr_wb_decoder_free(decoder);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_lost(void) {

    for (uint8_t mode = 0; mode < OV_AMR_WB_NUM_MODES; ++mode) {

        ov_amr_wb_decoder *decoder = ov_amr_wb_decoder_create();
        testrun(decoder);

        int16_t pcm[SAMPLES] = {0};

        testrun(decode_sine(decoder, mode, 10, pcm));
        testrun(4500 < rms(pcm));
        testrun(6500 > rms(pcm));

        /* It goes on, and fades out */
        testrun(ov_amr_wb_decoder_decode(decoder, LOST, 1, pcm));
        testrun(1000 < rms(pcm));

        for (size_t i = 0; i < 20; ++i) {
            testrun(ov_amr_wb_decoder_decode(decoder, LOST, 1, pcm));
            testrun(7000 > rms(pcm));
        }

        testrun(100 > rms(pcm));

        /* ... and is there again */
        testrun(decode_sine(decoder, mode, 10, pcm));
        testrun(4500 < rms(pcm));
        testrun(6500 > rms(pcm));

        ov_amr_wb_decoder_free(decoder);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Quality 0: the same as a lost one */
static int test_damaged(void) {

    ov_amr_wb_decoder *a = ov_amr_wb_decoder_create();
    ov_amr_wb_decoder *b = ov_amr_wb_decoder_create();
    testrun(a && b);

    int16_t pcm_a[SAMPLES] = {0};
    int16_t pcm_b[SAMPLES] = {0};

    testrun(decode_sine(a, 8, 5, pcm_a));
    testrun(decode_sine(b, 8, 5, pcm_b));
    testrun(0 == memcmp(pcm_a, pcm_b, sizeof(pcm_a)));

    uint8_t frame[MAX_OCTETS];
    memset(frame, 0xff, sizeof(frame));
    frame[0] = 8 << 3;

    testrun(ov_amr_wb_decoder_decode(a, frame, sizeof(frame), pcm_a));
    testrun(ov_amr_wb_decoder_decode(b, LOST, 1, pcm_b));
    testrun(0 == memcmp(pcm_a, pcm_b, sizeof(pcm_a)));

    ov_amr_wb_decoder_free(a);
    ov_amr_wb_decoder_free(b);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_noise(void) {

    ov_amr_wb_decoder *decoder = ov_amr_wb_decoder_create();
    testrun(decoder);

    int16_t pcm[SAMPLES] = {0};

    /* Any entry of the 5 books. The level is the one of the excitation:
     * 2^(40 / 5.25 - 1) */
    ov_amr_wb_bits bits = {0};

    for (size_t i = 0; i < 5; ++i) {
        ov_amr_wb_bits_write(&bits, 11, (i < 3) ? 6 : 5);
    }

    ov_amr_wb_bits_write(&bits, 40, 6);

    uint8_t sid[6] = {(OV_AMR_WB_TYPE_SID << 3) | 0x04};
    ov_amr_wb_bits_pack(&bits, OV_AMR_WB_TYPE_SID, sid + 1);
    sid[5] |= 0x10;

    for (size_t i = 0; i < 80; ++i) {
        const bool update = 0 == i % 8;
        testrun(ov_amr_wb_decoder_decode(decoder, update ? sid : NO_DATA,
                                         update ? sizeof(sid) : 1, pcm));
    }

    const double level = rms(pcm);
    testrun(1000 < level);
    testrun(2000 > level);

    /* Nothing comes any more: the noise fades out */
    for (size_t i = 0; i < 400; ++i) {
        testrun(ov_amr_wb_decoder_decode(decoder, NO_DATA, 1, pcm));
    }

    testrun(level / 100 > rms(pcm));

    ov_amr_wb_decoder_free(decoder);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Whatever comes in: the decoder stays usable */
static int test_random(void) {

    int16_t seed = OV_AMR_WB_SEED;
    int16_t pcm[SAMPLES] = {0};

    ov_amr_wb_decoder *decoder = ov_amr_wb_decoder_create();
    testrun(decoder);

    for (size_t i = 0; i < 20000; ++i) {

        uint8_t frame[MAX_OCTETS];

        for (size_t k = 0; k < sizeof(frame); ++k) {
            frame[k] = (uint8_t)((uint16_t)ov_amr_wb_random(&seed) >> 8);
        }

        /* One mode for some time, or a mix */
        if (0 != (i / 500) % 2) {
            frame[0] = (uint8_t)((((i / 1000) % 9) << 3) | 0x04);
        }

        const uint8_t type = (frame[0] >> 3) & 0x0f;

        testrun((0 != ov_amr_wb_frame_octets(type)) ==
                ov_amr_wb_decoder_decode(decoder, frame, sizeof(frame), pcm));
    }

    for (size_t i = 0; i < OV_AMR_WB_PAST; ++i) {
        testrun(isfinite(decoder->exc[i]));
    }

    for (size_t i = 0; i < OV_AMR_WB_ORDER; ++i) {
        testrun(isfinite(decoder->output.synthesis[i]));
    }

    testrun(decode_sine(decoder, 8, 50, pcm));
    testrun(4500 < rms(pcm));
    testrun(6500 > rms(pcm));

    ov_amr_wb_decoder_free(decoder);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_synthesis_recovery_and_dither_order(void) {

    /* 1) Synthesis filter recovers from NaN/Inf/huge corrupted IIR memory */
    float a[OV_AMR_WB_ORDER + 1] = {1.0f};
    a[1] = -0.9f;
    float x[OV_AMR_WB_SUBFRAME] = {0};
    x[0] = 1.0f;
    float y[OV_AMR_WB_SUBFRAME] = {0};

    const float poison[] = {NAN, INFINITY, -INFINITY, 1e20f};
    for (size_t p = 0; p < sizeof(poison) / sizeof(poison[0]); ++p) {
        float mem[OV_AMR_WB_ORDER] = {0};
        mem[OV_AMR_WB_ORDER - 1] = poison[p];

        ov_amr_wb_synthesis(a, OV_AMR_WB_ORDER, x, y, OV_AMR_WB_SUBFRAME, mem);

        for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
            testrun(isfinite(y[i]));
            testrun(fabsf(y[i]) <= 1e8f);
        }
        for (size_t i = 0; i < OV_AMR_WB_ORDER; ++i) {
            testrun(isfinite(mem[i]));
            testrun(fabsf(mem[i]) <= 1e8f);
        }
    }

    /* 2) noise_dither preserves strictly ordered ISFs even from extreme values */
    comfort_noise cn = {.dither_seed = OV_AMR_WB_SEED};
    float isf[OV_AMR_WB_ORDER];
    for (size_t i = 0; i < OV_AMR_WB_ORDER - 1; ++i) {
        isf[i] = 16000.0f + (float)i * 100.0f;
    }
    isf[OV_AMR_WB_ORDER - 1] = 9000.0f;
    float level = 1.0f;

    noise_dither(&cn, isf, &level);

    for (size_t i = 0; i < OV_AMR_WB_ORDER - 1; ++i) {
        testrun(0 < isf[i]);
        testrun(16384 > isf[i]);
        testrun((0 == i) || (isf[i] > isf[i - 1]));
    }
    testrun(0 < isf[OV_AMR_WB_ORDER - 1]);
    testrun(8192 > isf[OV_AMR_WB_ORDER - 1]);

    /* 3) Mode-0 HF extrapolate_filter clamps end >= high[LAST] + 1 and guards
     *    against non-finite or non-increasing ISFs */
    float high_a[OV_AMR_WB_ORDER_HF + 1] = {0};
    float high_isf[OV_AMR_WB_ORDER];
    for (size_t i = 0; i < OV_AMR_WB_ORDER - 1; ++i) {
        high_isf[i] = 19000.0f + (float)i * 60.0f; /* high[LAST] > 19456 */
    }
    high_isf[OV_AMR_WB_ORDER - 1] = 4000.0f;
    extrapolate_filter(high_isf, high_a);
    for (size_t i = 0; i <= OV_AMR_WB_ORDER_HF; ++i) {
        testrun(isfinite(high_a[i]));
    }

    /* Non-finite ISF falls back to identity filter */
    high_isf[3] = NAN;
    extrapolate_filter(high_isf, high_a);
    testrun(1.0f == high_a[0]);
    for (size_t i = 1; i <= OV_AMR_WB_ORDER_HF; ++i) {
        testrun(0.0f == high_a[i]);
    }

    /* Unordered ISF falls back to identity filter */
    for (size_t i = 0; i < OV_AMR_WB_ORDER - 1; ++i) {
        high_isf[i] = 1000.0f + (float)i * 500.0f;
    }
    high_isf[5] = high_isf[4]; /* duplicate -> not strictly increasing */
    extrapolate_filter(high_isf, high_a);
    testrun(1.0f == high_a[0]);
    for (size_t i = 1; i <= OV_AMR_WB_ORDER_HF; ++i) {
        testrun(0.0f == high_a[i]);
    }

    /* 4) Biquad and deemphasis recover from NaN/Inf state and signal */
    for (size_t p = 0; p < sizeof(poison) / sizeof(poison[0]); ++p) {
        ov_amr_wb_biquad bq = {
            .x1 = poison[p], .x2 = poison[p], .y1 = poison[p], .y2 = poison[p]};
        float sig[16] = {0};
        sig[0] = poison[p];
        sig[1] = 100.0f;
        ov_amr_wb_high_pass_50(&bq, sig, 16);
        for (size_t i = 0; i < 16; ++i) {
            testrun(isfinite(sig[i]));
        }
        testrun(isfinite(bq.x1) && isfinite(bq.x2) && isfinite(bq.y1) &&
                isfinite(bq.y2));

        float dem_mem = poison[p];
        sig[0] = poison[p];
        sig[1] = 50.0f;
        ov_amr_wb_deemphasis(sig, 16, &dem_mem);
        for (size_t i = 0; i < 16; ++i) {
            testrun(isfinite(sig[i]));
        }
        testrun(isfinite(dem_mem));
    }

    /* 5) put_out maps non-finite samples to 0 rather than INT16_MIN */
    ov_amr_wb_decoder *dec = ov_amr_wb_decoder_create();
    testrun(dec);
    dec->upsample[0] = NAN;
    float unit_a[OV_AMR_WB_ORDER + 1] = {1.0f};
    float zero_exc[OV_AMR_WB_SUBFRAME] = {0};
    int16_t out_pcm[OV_AMR_WB_SUBFRAME_16K];
    memset(out_pcm, 0x55, sizeof(out_pcm));
    put_out(dec, unit_a, zero_exc, 0, 0.0f, out_pcm);
    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME_16K; ++i) {
        testrun(INT16_MIN != out_pcm[i]);
    }
    ov_amr_wb_decoder_free(dec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_pause_saturated(void) {

    testrun(0 == pause_after(0, false));
    testrun(1 == pause_after(0, true));
    testrun(3 == pause_after(2, true));
    testrun(0 == pause_after(UINT_MAX, false));
    testrun(UINT_MAX == pause_after(UINT_MAX - 1, true));
    testrun(UINT_MAX == pause_after(UINT_MAX, true));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_amr_wb_decoder_create);
    testrun_test(test_ov_amr_wb_decoder_decode);
    testrun_test(test_lost);
    testrun_test(test_damaged);
    testrun_test(test_noise);
    testrun_test(test_random);
    testrun_test(test_synthesis_recovery_and_dither_order);
    testrun_test(test_pause_saturated);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
