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

     \file               ov_amr_wb_output.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_internal.h"

#include <math.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

#define GAIN_MIN 0.1f

/* Pauses have more of the high band */
#define GAIN_PAUSE 1.25f

/* The decoder of 3GPP (TS 26.173, fixed point), which all others are measured
 * against, holds the gain of the noise in 16 bit: it ends at 1/16 of what
 * ov_amr_wb_random gives. Without this limit the high band of a loud signal
 * without tilt (noise, fricatives) is louder than the one of other decoders. */
#define NOISE_GAIN_MAX 0.0625f

/*----------------------------------------------------------------------------*/

void ov_amr_wb_output_init(ov_amr_wb_output *self) {

    memset(self, 0, sizeof(*self));
    self->seed = OV_AMR_WB_SEED;
}

/*----------------------------------------------------------------------------*/

/* Noise at 16 kHz with the energy of the excitation */
static void make_noise(int16_t *seed, float const *exc, float *noise) {

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME_16K; ++i) {
        noise[i] = ov_amr_wb_random(seed);
    }

    const float gain =
        fminf(NOISE_GAIN_MAX,
              sqrtf(ov_amr_wb_energy(exc, OV_AMR_WB_SUBFRAME) /
                    (ov_amr_wb_energy(noise, OV_AMR_WB_SUBFRAME_16K) + 1)));

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME_16K; ++i) {
        noise[i] *= gain;
    }
}

/*----------------------------------------------------------------------------*/

/* Voiced speech has a tilt (low frequencies are the strong ones) and next to
 * nothing within the high band */
static float gain_by_tilt(ov_amr_wb_biquad *high_pass, float const *low,
                          bool pause) {

    float signal[OV_AMR_WB_SUBFRAME];

    memcpy(signal, low, sizeof(signal));
    ov_amr_wb_high_pass_400(high_pass, signal, OV_AMR_WB_SUBFRAME);

    const float energy = ov_amr_wb_energy(signal, OV_AMR_WB_SUBFRAME);
    const float correlation =
        ov_amr_wb_dot(signal, signal + 1, OV_AMR_WB_SUBFRAME - 1);

    const float gain = 1 - fmaxf(0, (correlation + 1) / (energy + 1));

    return fmaxf(GAIN_MIN, fminf(1, (pause ? GAIN_PAUSE : 1) * gain));
}

/*----------------------------------------------------------------------------*/

float ov_amr_wb_output_synthesize(ov_amr_wb_output *self, float const *a,
                                  float const *exc, bool pause, float *low,
                                  float *high) {

    ov_amr_wb_synthesis(a, OV_AMR_WB_ORDER, exc, low, OV_AMR_WB_SUBFRAME,
                        self->synthesis);

    ov_amr_wb_deemphasis(low, OV_AMR_WB_SUBFRAME, &self->deemphasis);
    ov_amr_wb_high_pass_50(&self->high_pass_50, low, OV_AMR_WB_SUBFRAME);

    make_noise(&self->seed, exc, high);

    return gain_by_tilt(&self->high_pass_400, low, pause);
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_output_high_band(ov_amr_wb_output *self, float const *a,
                                size_t order, float gamma, float *high) {

    float weighted[OV_AMR_WB_ORDER_HF + 1];

    ov_amr_wb_weight(a, gamma, weighted, order);
    ov_amr_wb_synthesis(weighted, order, high, high, OV_AMR_WB_SUBFRAME_16K,
                        self->noise_synthesis + OV_AMR_WB_ORDER_HF - order);
    ov_amr_wb_fir_31(OV_AMR_WB_FIR_6K_7K, 1.0f / 131072, high,
                     self->noise_band);
}
