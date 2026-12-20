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

     \file               ov_amr_wb_excitation.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_internal.h"

#include <math.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

#define SHARPENING 0.85f

/* Full scale: damaged data must not let the excitation grow endlessly */
#define EXCITATION_MAX 32767.0f

/* Energy of nothing, to divide by it */
#define EPSILON 1e-6f

/******************************************************************************
 *                                    CODE
 ******************************************************************************/

void ov_amr_wb_code_shape(float *code, float tilt, int lag) {

    for (size_t i = OV_AMR_WB_SUBFRAME - 1; i > 0; --i) {
        code[i] -= tilt * code[i - 1];
    }

    for (int i = lag; i < OV_AMR_WB_SUBFRAME; ++i) {
        code[i] += SHARPENING * code[i - lag];
    }
}

/*----------------------------------------------------------------------------*/

float ov_amr_wb_code_norm(float const *code) {

    const float energy = ov_amr_wb_energy(code, OV_AMR_WB_SUBFRAME);
    return sqrtf(OV_AMR_WB_SUBFRAME / (energy + EPSILON));
}

/******************************************************************************
 *                                   PITCH
 ******************************************************************************/

#define FIR_PITCH_HALF 16

void ov_amr_wb_pitch_predict(float *exc, int lag, int fraction) {

    float const *x = exc - lag;

    /* Between this sample and the next one */
    if (0 != fraction) {
        --x;
        fraction = 4 - fraction;
    }

    int16_t const *fir = OV_AMR_WB_FIR_PITCH[3 - fraction];
    x -= FIR_PITCH_HALF - 1;

    /* For short lags this uses what was calculated just before */
    for (size_t n = 0; n <= OV_AMR_WB_SUBFRAME; ++n) {

        float sum = 0;

        for (size_t i = 0; i < 2 * FIR_PITCH_HALF; ++i) {
            sum += fir[i] * x[n + i];
        }

        exc[n] = sum / 16384;
    }
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_pitch_smooth(float const *exc, float *smooth) {

    for (ptrdiff_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
        smooth[i] = 0.18f * (exc[i - 1] + exc[i + 1]) + 0.64f * exc[i];
    }
}

/******************************************************************************
 *                                   GAINS
 ******************************************************************************/

float ov_amr_wb_gain_predict(float const *past) {

    static const float WEIGHTS[OV_AMR_WB_GAIN_PAST] = {0.5f, 0.4f, 0.3f, 0.2f};
    static const float MEAN_DECIBEL = 30;

    const float decibel =
        MEAN_DECIBEL + ov_amr_wb_dot(WEIGHTS, past, OV_AMR_WB_GAIN_PAST);

    return powf(10, decibel / 20);
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_gain_push(float *past, float decibel) {

    memmove(past + 1, past, (OV_AMR_WB_GAIN_PAST - 1) * sizeof(*past));
    past[0] = decibel;
}

/*----------------------------------------------------------------------------*/

float ov_amr_wb_voicing(float const *pitch, float gain_pitch, float const *code,
                        float gain_code) {

    const float energy_pitch =
        gain_pitch * gain_pitch * ov_amr_wb_energy(pitch, OV_AMR_WB_SUBFRAME);
    const float energy_code =
        gain_code * gain_code * ov_amr_wb_energy(code, OV_AMR_WB_SUBFRAME);

    return (energy_pitch - energy_code) /
           (energy_pitch + energy_code + EPSILON);
}

/*----------------------------------------------------------------------------*/

static float limit(float value) {
    return fminf(EXCITATION_MAX, fmaxf(-EXCITATION_MAX, value));
}

void ov_amr_wb_excitation_add(float *exc, float gain_pitch, float const *code,
                              float gain_code) {

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
        exc[i] = limit(gain_pitch * exc[i] + gain_code * code[i]);
    }
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_excitation_enhance(float const *pitch, float gain_pitch,
                                  float const *code, float gain_code,
                                  float voicing, float stability,
                                  float *threshold, float *enhanced) {

    /* 1.5 dB */
    static const float STEP = 0.19f;
    static const float STEP_DOWN = 0.8403f;

    if (gain_code < *threshold) {
        *threshold = fminf(*threshold, gain_code * (1 + STEP));
    } else {
        *threshold = fmaxf(*threshold, gain_code * STEP_DOWN);
    }

    const float noise = stability * 0.5f * (1 - voicing);
    const float gain = (1 - noise) * gain_code + noise * *threshold;
    const float tilt = 0.125f * (1 + voicing);

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {

        const float before = (i > 0) ? code[i - 1] : 0;
        const float after = (i + 1 < OV_AMR_WB_SUBFRAME) ? code[i + 1] : 0;

        enhanced[i] = limit(gain_pitch * pitch[i] +
                            gain * (code[i] - tilt * (before + after)));
    }
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_noise_excitation(int16_t *seed, float level, float *exc) {

    for (size_t i = 0; i < OV_AMR_WB_FRAME; ++i) {
        exc[i] = ov_amr_wb_random(seed);
    }

    const float energy = ov_amr_wb_energy(exc, OV_AMR_WB_FRAME);
    const float gain = level * sqrtf(OV_AMR_WB_FRAME / (energy + EPSILON));

    for (size_t i = 0; i < OV_AMR_WB_FRAME; ++i) {
        exc[i] *= gain;
    }
}
