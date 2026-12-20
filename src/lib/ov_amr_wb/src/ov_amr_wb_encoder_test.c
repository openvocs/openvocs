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

     \file               ov_amr_wb_encoder_test.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_encoder.c"

#include "../include/ov_amr_wb_decoder.h"
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

#define SAMPLES OV_AMR_WB_FRAME_SAMPLES
#define MAX_OCTETS OV_AMR_WB_MAX_FRAME_OCTETS

/* Of encoder and decoder together, in samples */
#define DELAY 94

#define NUM_FRAMES 60

/*----------------------------------------------------------------------------*/

/* Something like a voice: pulses with a changing distance and two formants */
static void get_voice(int16_t *pcm, size_t count) {

    double phase = 0;
    double x[4] = {0};

    for (size_t i = 0; i < count; ++i) {

        const double t = (double)i / 16000;

        phase += (120 + 20 * sin(2 * OV_AMR_WB_PI * 2 * t)) / 16000;

        double y = 0;

        if (phase >= 1) {
            phase -= 1;
            y = 6000;
        }

        /* 600 and 1500 Hz */
        const double first = y + 2 * 0.97 * cos(0.2356) * x[0] - 0.9409 * x[1];
        x[1] = x[0];
        x[0] = first;

        const double second =
            0.1 * first + 2 * 0.95 * cos(0.589) * x[2] - 0.9025 * x[3];
        x[3] = x[2];
        x[2] = second;

        pcm[i] = (int16_t)fmax(-20000, fmin(20000, second));
    }
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_encoder_create(void) {

    ov_amr_wb_encoder *encoder = ov_amr_wb_encoder_create();

    testrun(encoder);
    testrun(0 == ov_amr_wb_encoder_free(encoder));
    testrun(0 == ov_amr_wb_encoder_free(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_encoder_encode(void) {

    static ov_amr_wb_encoder before;

    const int16_t pcm[SAMPLES] = {0};
    uint8_t frame[MAX_OCTETS + 1];
    memset(frame, 0xaa, sizeof(frame));

    ov_amr_wb_encoder *encoder = ov_amr_wb_encoder_create();
    testrun(encoder);
    memcpy(&before, encoder, sizeof(before));

    testrun(0 == ov_amr_wb_encoder_encode(0, 0, false, pcm, frame, 61));
    testrun(0 == ov_amr_wb_encoder_encode(encoder, 0, false, 0, frame, 61));
    testrun(0 == ov_amr_wb_encoder_encode(encoder, 0, false, pcm, 0, 61));
    testrun(0 == ov_amr_wb_encoder_encode(encoder, 9, false, pcm, frame, 61));

    for (uint8_t mode = 0; mode < OV_AMR_WB_NUM_MODES; ++mode) {
        testrun(0 ==
                ov_amr_wb_encoder_encode(encoder, mode, true, pcm, frame,
                                         ov_amr_wb_frame_octets(mode) - 1));
    }

    testrun(0 == memcmp(&before, encoder, sizeof(before)));
    testrun(0xaa == frame[0]);

    /* Just as long as told, the mode may change */
    for (uint8_t mode = 0; mode < OV_AMR_WB_NUM_MODES; ++mode) {

        const size_t octets = ov_amr_wb_frame_octets(mode);
        memset(frame, 0xaa, sizeof(frame));

        testrun(octets == ov_amr_wb_encoder_encode(encoder, mode, false, pcm,
                                                   frame, octets));
        testrun(((mode << 3) | 0x04) == frame[0]);
        testrun(0xaa == frame[octets]);
    }

    ov_amr_wb_encoder_free(encoder);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Encode and decode. @return ratio of signal and error in dB */
static double get_quality(uint8_t mode, int16_t const *pcm, size_t frames) {

    static int16_t decoded[NUM_FRAMES * SAMPLES];

    ov_amr_wb_encoder *encoder = ov_amr_wb_encoder_create();
    ov_amr_wb_decoder *decoder = ov_amr_wb_decoder_create();

    bool ok = (0 != encoder) && (0 != decoder);

    for (size_t i = 0; ok && (i < frames); ++i) {

        uint8_t frame[MAX_OCTETS] = {0};

        const size_t octets = ov_amr_wb_encoder_encode(
            encoder, mode, false, pcm + i * SAMPLES, frame, sizeof(frame));

        ok = (ov_amr_wb_frame_octets(mode) == octets) &&
             ov_amr_wb_decoder_decode(decoder, frame, octets,
                                      decoded + i * SAMPLES);
    }

    ov_amr_wb_encoder_free(encoder);
    ov_amr_wb_decoder_free(decoder);

    double signal = 0;
    double error = 1;

    for (size_t i = 0; i + DELAY < frames * SAMPLES; ++i) {
        const double d = (double)pcm[i] - decoded[i + DELAY];
        signal += (double)pcm[i] * pcm[i];
        error += d * d;
    }

    return ok ? 10 * log10(signal / error) : -100;
}

/*----------------------------------------------------------------------------*/

static int test_quality(void) {

    static int16_t voice[NUM_FRAMES * SAMPLES];
    static int16_t sine[NUM_FRAMES * SAMPLES];

    get_voice(voice, NUM_FRAMES * SAMPLES);

    for (size_t i = 0; i < NUM_FRAMES * SAMPLES; ++i) {
        sine[i] =
            (int16_t)(8000 * sin(2 * OV_AMR_WB_PI * 440 / 16000 * (double)i));
    }

    for (uint8_t mode = 0; mode < OV_AMR_WB_NUM_MODES; ++mode) {

        const double by_voice = get_quality(mode, voice, NUM_FRAMES);
        const double by_sine = get_quality(mode, sine, NUM_FRAMES);

        testrun_log("mode %i: voice %.1f dB, sine %.1f dB", mode, by_voice,
                    by_sine);

        testrun(5 < by_voice);
        testrun(15 < by_sine);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_dtx(void) {

    static int16_t voice[NUM_FRAMES * SAMPLES];
    static const int16_t silence[SAMPLES] = {0};

    get_voice(voice, NUM_FRAMES * SAMPLES);

    ov_amr_wb_encoder *encoder = ov_amr_wb_encoder_create();
    testrun(encoder);

    uint8_t frame[MAX_OCTETS] = {0};

    for (size_t i = 0; i < NUM_FRAMES; ++i) {
        testrun(33 == ov_amr_wb_encoder_encode(encoder, 2, true,
                                               voice + i * SAMPLES, frame,
                                               sizeof(frame)));
        testrun(0x14 == frame[0]);
    }

    /* Some more frames of speech, SID_FIRST, and SID_UPDATE 3 and then each 8
     * frames later */

    size_t speech = 0;

    while ((speech < 50) &&
           (33 == ov_amr_wb_encoder_encode(encoder, 2, true, silence, frame,
                                           sizeof(frame)))) {
        ++speech;
    }

    testrun(OV_AMR_WB_DTX_HANGOVER <= speech);
    testrun(50 > speech);

    static const uint8_t FIRST[6] = {0x4c, 0, 0, 0, 0, 2};
    testrun(0 == memcmp(FIRST, frame, sizeof(FIRST)));

    for (size_t i = 1; i < 60; ++i) {

        const size_t octets = ov_amr_wb_encoder_encode(
            encoder, 2, true, silence, frame, sizeof(frame));

        if ((i >= 3) && (0 == (i - 3) % 8)) {
            testrun(6 == octets);
            testrun(0x4c == frame[0]);
            testrun(0x12 == (frame[5] & 0x1f));
        } else {
            testrun(1 == octets);
            testrun(0x7c == frame[0]);
        }
    }

    /* Speech again: at once */
    testrun(33 == ov_amr_wb_encoder_encode(encoder, 2, true, voice + SAMPLES,
                                           frame, sizeof(frame)));

    ov_amr_wb_encoder_free(encoder);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* As loud as possible, and changes as fast as possible */
static int test_random(void) {

    int16_t seed = OV_AMR_WB_SEED;

    ov_amr_wb_encoder *encoder = ov_amr_wb_encoder_create();
    ov_amr_wb_decoder *decoder = ov_amr_wb_decoder_create();
    testrun(encoder && decoder);

    for (size_t i = 0; i < 3000; ++i) {

        int16_t pcm[SAMPLES];
        const int kind = (ov_amr_wb_random(&seed) & 0x7fff) % 5;

        for (size_t k = 0; k < SAMPLES; ++k) {

            const int16_t x = ov_amr_wb_random(&seed);

            switch (kind) {
            case 0:
                pcm[k] = 0;
                break;
            case 1:
                pcm[k] = INT16_MIN;
                break;
            case 2:
                pcm[k] = (0 == (k / 8) % 2) ? INT16_MAX : INT16_MIN;
                break;
            case 3:
                pcm[k] = x / 8192;
                break;
            default:
                pcm[k] = x;
                break;
            }
        }

        uint8_t frame[MAX_OCTETS] = {0};
        const uint8_t mode = (uint8_t)((ov_amr_wb_random(&seed) & 0x7fff) % 9);

        const size_t octets = ov_amr_wb_encoder_encode(
            encoder, mode, 0 != (i / 100) % 2, pcm, frame, sizeof(frame));

        testrun(octets == ov_amr_wb_frame_octets((frame[0] >> 3) & 0x0f));
        testrun(ov_amr_wb_decoder_decode(decoder, frame, octets, pcm));

        for (size_t k = 0; k < ORDER; ++k) {
            testrun(isfinite(encoder->synthesis[k]));
            testrun(isfinite(encoder->isp[k]));
        }

        testrun(isfinite(encoder->weighting));
        testrun(isfinite(encoder->vad.speech_level));
    }

    ov_amr_wb_encoder_free(encoder);
    ov_amr_wb_decoder_free(decoder);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* From ISPs to the filter and back */
static int test_lpc_to_isp(void) {

    float isp[ORDER];
    float found[ORDER] = {0};
    float isf[ORDER];
    float a[ORDER + 1];

    for (size_t i = 0; i < ORDER; ++i) {
        isf[i] = OV_AMR_WB_ISF_MEAN[i];
    }

    ov_amr_wb_isf_to_isp(isf, isp, ORDER);
    ov_amr_wb_isp_to_lpc(isp, a, ORDER);
    lpc_to_isp(a, found);

    for (size_t i = 0; i < ORDER; ++i) {
        testrun(0.001f > fabsf(found[i] - isp[i]));
    }

    isp_to_isf(found, isf);

    for (size_t i = 0; i < ORDER; ++i) {
        testrun(20 > fabsf(isf[i] - OV_AMR_WB_ISF_MEAN[i]));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_amr_wb_encoder_create);
    testrun_test(test_ov_amr_wb_encoder_encode);
    testrun_test(test_lpc_to_isp);
    testrun_test(test_quality);
    testrun_test(test_dtx);
    testrun_test(test_random);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
