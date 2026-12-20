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

     \file               ov_mp3_transform.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "ov_mp3_internal.h"

#include <math.h>
#include <pthread.h>
#include <string.h>

/*
 * Hybrid filter bank of layer III: a polyphase filter bank of 32 subbands, and
 * a MDCT of each of them. The cosines are products with matrices, in loops the
 * compiler turns into vector instructions: some percent of what Huffman codes
 * and quantization need, a fast transform would not pay.
 */

#define BLOCK_INPUT (2 * OV_MP3_SLOTS)

#define SHORT_LINES 6
_Static_assert(OV_MP3_SLOTS == SHORT_LINES * OV_MP3_WINDOWS,
               "lines of a short block");
#define SHORT_INPUT (2 * SHORT_LINES)

#define NUM_BUTTERFLIES 8

/* These are long ones within a mixed block */
#define MIXED_SUBBANDS 2

#define PROTOTYPE_SCALE 65536.0

/*----------------------------------------------------------------------------*/

static pthread_once_t g_once = PTHREAD_ONCE_INIT;

/* Window of the polyphase filter bank, the D of the standard */
static float g_window[2 * OV_MP3_PROTOTYPE_HALF];

/* cos(n (2 k + 1) pi / 64) by n, k */
static float g_cosine[OV_MP3_SUBBANDS][OV_MP3_SUBBANDS];

/* MDCT with its window by block type, line and time. For short blocks the line
 * k of window w is 3 * k + w. */
static float g_mdct[4][OV_MP3_SLOTS][BLOCK_INPUT];

static float g_butterfly_cs[NUM_BUTTERFLIES];
static float g_butterfly_ca[NUM_BUTTERFLIES];

static float g_power_4_3[OV_MP3_MAX_VALUE + 1];

/*----------------------------------------------------------------------------*/

static double block_window(ov_mp3_block block, size_t time) {

    const double at = (double)time + 0.5;
    const double wide = sin(OV_MP3_PI / BLOCK_INPUT * at);
    const bool rising = time < OV_MP3_SLOTS;

    if ((OV_MP3_BLOCK_LONG == block) ||
        (rising && (OV_MP3_BLOCK_START == block)) ||
        ((!rising) && (OV_MP3_BLOCK_STOP == block))) {
        return wide;
    }

    /* The other half of start is the one of stop, mirrored */
    const size_t distance = rising ? time : BLOCK_INPUT - 1 - time;

    if (distance < SHORT_LINES) {
        return 0;
    }

    if (distance < 2 * SHORT_LINES) {
        return sin(OV_MP3_PI / SHORT_INPUT *
                   ((double)(distance - SHORT_LINES) + 0.5));
    }

    return 1;
}

/*----------------------------------------------------------------------------*/

static void init_mdct(void) {

    const ov_mp3_block wide[] = {OV_MP3_BLOCK_LONG, OV_MP3_BLOCK_START,
                                 OV_MP3_BLOCK_STOP};

    for (size_t b = 0; b < sizeof(wide) / sizeof(wide[0]); ++b) {
        for (size_t k = 0; k < OV_MP3_SLOTS; ++k) {
            for (size_t i = 0; i < BLOCK_INPUT; ++i) {

                g_mdct[wide[b]][k][i] =
                    (float)(block_window(wide[b], i) *
                            cos(OV_MP3_PI / (2 * BLOCK_INPUT) *
                                (double)((2 * i + 1 + OV_MP3_SLOTS) *
                                         (2 * k + 1))));
            }
        }
    }

    for (size_t window = 0; window < OV_MP3_WINDOWS; ++window) {
        for (size_t k = 0; k < SHORT_LINES; ++k) {

            float *line =
                g_mdct[OV_MP3_BLOCK_SHORT][OV_MP3_WINDOWS * k + window];

            for (size_t i = 0; i < SHORT_INPUT; ++i) {

                line[SHORT_LINES * (window + 1) + i] =
                    (float)(sin(OV_MP3_PI / SHORT_INPUT * ((double)i + 0.5)) *
                            cos(OV_MP3_PI / (2 * SHORT_INPUT) *
                                (double)((2 * i + 1 + SHORT_LINES) *
                                         (2 * k + 1))));
            }
        }
    }
}

/*----------------------------------------------------------------------------*/

static void init_tables(void) {

    const size_t num = 2 * OV_MP3_PROTOTYPE_HALF;

    for (size_t i = 0; i < num; ++i) {

        const int32_t value =
            OV_MP3_PROTOTYPE[(i <= OV_MP3_PROTOTYPE_HALF) ? i : num - i];

        /* The cosines change their sign each 64 samples */
        const double sign = (0 == ((i / 64) % 2)) ? 1 : -1;
        g_window[i] = (float)(sign * value / PROTOTYPE_SCALE);
    }

    for (size_t n = 0; n < OV_MP3_SUBBANDS; ++n) {
        for (size_t k = 0; k < OV_MP3_SUBBANDS; ++k) {
            g_cosine[n][k] =
                (float)cos(OV_MP3_PI / 64 * (double)(n * (2 * k + 1)));
        }
    }

    const double butterflies[NUM_BUTTERFLIES] = {
        -0.6, -0.535, -0.33, -0.185, -0.095, -0.041, -0.0142, -0.0037};

    for (size_t i = 0; i < NUM_BUTTERFLIES; ++i) {
        const double c = butterflies[i];
        g_butterfly_cs[i] = (float)(1 / sqrt(1 + c * c));
        g_butterfly_ca[i] = (float)(c / sqrt(1 + c * c));
    }

    for (size_t i = 0; i <= OV_MP3_MAX_VALUE; ++i) {
        g_power_4_3[i] = (float)pow((double)i, 4.0 / 3.0);
    }

    init_mdct();
}

/*----------------------------------------------------------------------------*/

void ov_mp3_transform_init(void) { pthread_once(&g_once, init_tables); }

/*----------------------------------------------------------------------------*/

float const *ov_mp3_power_4_3(void) { return g_power_4_3; }

/*----------------------------------------------------------------------------*/

/* Odd subbands are upside down */
static void invert_frequencies(float subbands[OV_MP3_SUBBANDS][OV_MP3_SLOTS]) {

    for (size_t band = 1; band < OV_MP3_SUBBANDS; band += 2) {
        for (size_t slot = 1; slot < OV_MP3_SLOTS; slot += 2) {
            subbands[band][slot] = -subbands[band][slot];
        }
    }
}

/******************************************************************************
 *                                  ANALYSIS
 ******************************************************************************/

/* @param newest  32 new samples start here, the newest one is first */
static void analyse_slot(float const *newest, float out[OV_MP3_SUBBANDS]) {

    /* cos((2 k + 1) (n - 16) pi / 64) for n of 0 .. 63 has 32 different values
     * but for the sign: 0 at n = 48, then those of before, negative */
    float folded[OV_MP3_SUBBANDS] = {0};

    for (size_t n = 0; n < 64; ++n) {

        float sum = 0;

        for (size_t i = n; i < 2 * OV_MP3_PROTOTYPE_HALF; i += 64) {
            sum += g_window[i] * newest[i];
        }

        if (n < 48) {
            folded[(n < 16) ? 16 - n : n - 16] += sum;
        } else if (n > 48) {
            folded[80 - n] -= sum;
        }
    }

    memset(out, 0, OV_MP3_SUBBANDS * sizeof(float));

    for (size_t n = 0; n < OV_MP3_SUBBANDS; ++n) {
        /* (the window of the standard for the analysis is D / 32) */
        const float value = folded[n] / OV_MP3_SUBBANDS;
        for (size_t k = 0; k < OV_MP3_SUBBANDS; ++k) {
            out[k] += value * g_cosine[n][k];
        }
    }
}

/*----------------------------------------------------------------------------*/

void ov_mp3_analysis_subbands(ov_mp3_analysis *self, float const *pcm,
                              float subbands[OV_MP3_SUBBANDS][OV_MP3_SLOTS]) {

    memmove(self->pcm + OV_MP3_GRANULE, self->pcm,
            OV_MP3_ANALYSIS_HISTORY * sizeof(float));

    for (size_t i = 0; i < OV_MP3_GRANULE; ++i) {
        self->pcm[OV_MP3_GRANULE - 1 - i] = pcm[i];
    }

    for (size_t slot = 0; slot < OV_MP3_SLOTS; ++slot) {

        float out[OV_MP3_SUBBANDS];
        analyse_slot(self->pcm + OV_MP3_GRANULE - OV_MP3_SUBBANDS * (slot + 1),
                     out);

        for (size_t band = 0; band < OV_MP3_SUBBANDS; ++band) {
            subbands[band][slot] = out[band];
        }
    }

    invert_frequencies(subbands);
}

/*----------------------------------------------------------------------------*/

void ov_mp3_analysis_spectrum(
    ov_mp3_analysis *self, const float subbands[OV_MP3_SUBBANDS][OV_MP3_SLOTS],
    ov_mp3_block block, float *spectrum) {

    const float scale = (OV_MP3_BLOCK_SHORT == block) ? 1.0f / 3 : 1.0f / 9;

    for (size_t band = 0; band < OV_MP3_SUBBANDS; ++band) {

        float const *previous = self->previous[band];
        float const *current = subbands[band];

        for (size_t k = 0; k < OV_MP3_SLOTS; ++k) {

            float const *mdct = g_mdct[block][k];
            float sum = 0;

            for (size_t i = 0; i < OV_MP3_SLOTS; ++i) {
                sum +=
                    previous[i] * mdct[i] + current[i] * mdct[OV_MP3_SLOTS + i];
            }

            spectrum[band * OV_MP3_SLOTS + k] = sum * scale;
        }
    }

    memcpy(self->previous, subbands, sizeof(self->previous));

    if (OV_MP3_BLOCK_SHORT == block) {
        return;
    }

    for (size_t at = OV_MP3_SLOTS; at < OV_MP3_GRANULE; at += OV_MP3_SLOTS) {
        for (size_t i = 0; i < NUM_BUTTERFLIES; ++i) {

            const float below = spectrum[at - 1 - i];
            const float above = spectrum[at + i];

            spectrum[at - 1 - i] =
                below * g_butterfly_cs[i] + above * g_butterfly_ca[i];
            spectrum[at + i] =
                above * g_butterfly_cs[i] - below * g_butterfly_ca[i];
        }
    }
}

/******************************************************************************
 *                                  SYNTHESIS
 ******************************************************************************/

static int16_t to_pcm(float value) {

    if (!isfinite(value)) {
        if (isnan(value)) {
            return 0;
        }
        return (value > 0) ? INT16_MAX : INT16_MIN;
    }

    value *= 32768;

    if (!isfinite(value)) {
        return (value > 0) ? INT16_MAX : INT16_MIN;
    }

    if (value >= 32767) {
        return 32767;
    }

    if (value <= -32768) {
        return -32768;
    }

    return (int16_t)lrintf(value);
}

/*----------------------------------------------------------------------------*/

static void synthesise_slot(ov_mp3_synthesis *self,
                            float const in[OV_MP3_SUBBANDS], int16_t *pcm,
                            size_t step) {

    float cosines[OV_MP3_SUBBANDS + 1] = {0};

    for (size_t k = 0; k < OV_MP3_SUBBANDS; ++k) {

        if (FP_ZERO == fpclassify(in[k])) {
            continue;
        }

        for (size_t n = 0; n < OV_MP3_SUBBANDS; ++n) {
            cosines[n] += in[k] * g_cosine[n][k];
        }
    }

    self->newest = (self->newest + 15) % 16;
    float *vector = self->vectors[self->newest];

    /* The same as with the analysis: cos((2 k + 1) (16 + i) pi / 64) */
    for (size_t i = 0; i < 64; ++i) {
        if (i <= 16) {
            vector[i] = cosines[16 + i];
        } else if (i <= 48) {
            vector[i] = -cosines[48 - i];
        } else {
            vector[i] = -cosines[i - 48];
        }
    }

    float out[OV_MP3_SUBBANDS] = {0};

    for (size_t i = 0; i < 16; ++i) {

        float const *source = self->vectors[(self->newest + i) % 16] +
                              ((0 == i % 2) ? 0 : OV_MP3_SUBBANDS);
        float const *window = g_window + i * OV_MP3_SUBBANDS;

        for (size_t j = 0; j < OV_MP3_SUBBANDS; ++j) {
            out[j] += source[j] * window[j];
        }
    }

    for (size_t j = 0; j < OV_MP3_SUBBANDS; ++j) {
        pcm[j * step] = to_pcm(out[j]);
    }
}

/*----------------------------------------------------------------------------*/

void ov_mp3_synthesis_pcm(ov_mp3_synthesis *self, float *spectrum,
                          ov_mp3_block block, bool mixed, int16_t *pcm,
                          size_t step) {

    const bool is_short = (OV_MP3_BLOCK_SHORT == block);
    const size_t num_long =
        (!is_short) ? OV_MP3_SUBBANDS : (mixed ? MIXED_SUBBANDS : 0);

    for (size_t band = 1; band < num_long; ++band) {

        const size_t at = band * OV_MP3_SLOTS;

        for (size_t i = 0; i < NUM_BUTTERFLIES; ++i) {

            const float below = spectrum[at - 1 - i];
            const float above = spectrum[at + i];

            spectrum[at - 1 - i] =
                below * g_butterfly_cs[i] - above * g_butterfly_ca[i];
            spectrum[at + i] =
                above * g_butterfly_cs[i] + below * g_butterfly_ca[i];
        }
    }

    float subbands[OV_MP3_SUBBANDS][OV_MP3_SLOTS];

    for (size_t band = 0; band < OV_MP3_SUBBANDS; ++band) {

        const ov_mp3_block type =
            (mixed && (band < MIXED_SUBBANDS)) ? OV_MP3_BLOCK_LONG : block;

        float out[BLOCK_INPUT] = {0};

        for (size_t k = 0; k < OV_MP3_SLOTS; ++k) {

            const float value = spectrum[band * OV_MP3_SLOTS + k];

            /* (most of the upper lines are 0) */
            if (FP_ZERO == fpclassify(value)) {
                continue;
            }

            float const *mdct = g_mdct[type][k];

            for (size_t i = 0; i < BLOCK_INPUT; ++i) {
                out[i] += value * mdct[i];
            }
        }

        for (size_t i = 0; i < OV_MP3_SLOTS; ++i) {
            subbands[band][i] = out[i] + self->overlap[band][i];
            self->overlap[band][i] = out[OV_MP3_SLOTS + i];
        }
    }

    invert_frequencies(subbands);

    for (size_t slot = 0; slot < OV_MP3_SLOTS; ++slot) {

        float in[OV_MP3_SUBBANDS];

        for (size_t band = 0; band < OV_MP3_SUBBANDS; ++band) {
            in[band] = subbands[band][slot];
        }

        synthesise_slot(self, in, pcm + slot * OV_MP3_SUBBANDS * step, step);
    }
}
