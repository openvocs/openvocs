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

     \file               ov_amr_wb_decoder.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "../include/ov_amr_wb_decoder.h"
#include "ov_amr_wb_internal.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

/* Subframes which are remembered to conceal lost ones */
#define HISTORY 5

/* ISFs of frames which are remembered to conceal lost ones */
#define ISF_HISTORY 3

/* The higher the more got lost recently */
#define MAX_LOSS 6
#define LOSS_AFTER_PAUSE 5

/* Frames without any sign of the encoder until the comfort noise fades out */
#define MAX_SILENT_FRAMES 50

/* Comfort noise is interpolated over not more than that */
#define MAX_SID_PERIOD 32

/* Samples at 12.8 kHz the resampler needs before and after the current one */
#define UPSAMPLE_HALF 12

/* What the decoder does at the moment */
typedef enum {
    STATE_SPEECH,
    STATE_NOISE,
    /* Noise fades out */
    STATE_FADE
} decoder_state;

/* What came in */
typedef enum {
    INPUT_SPEECH,
    INPUT_LOST,
    /* The pause starts: noise as the one within the last frames */
    INPUT_SID_FIRST,
    INPUT_SID_UPDATE,
    INPUT_NO_DATA
} input_type;

/*----------------------------------------------------------------------------*/

/* Levels are the logarithm to base 2 of an amplitude, and this offset */
#define LEVEL_OFFSET 1

/* Comfort noise */
typedef struct {

    decoder_state state;

    /* Last speech frames */
    float isf_history[OV_AMR_WB_DTX_HISTORY][OV_AMR_WB_ORDER];
    float level_history[OV_AMR_WB_DTX_HISTORY];
    size_t newest;

    /* From the last SID to the current one */
    float old_isf[OV_AMR_WB_ORDER];
    float isf[OV_AMR_WB_ORDER];
    float old_level;
    float level;

    int since_sid;
    float step;
    bool seen_sid;
    bool dither;

    /* The same the encoder does: whether there was a hangover */
    int hangover;
    int elapsed;

    int16_t seed;
    int16_t dither_seed;

} comfort_noise;

/*----------------------------------------------------------------------------*/

struct ov_amr_wb_decoder_struct {

    /* Mode of the last speech frame */
    uint8_t mode;

    /* 1: the last frame was lost */
    bool was_lost;
    unsigned loss;

    /* Frames of pause so far, for the encoder tells so */
    unsigned pause;

    /* Spectrum */
    bool first_frame;
    float isp[OV_AMR_WB_ORDER];
    float isf[OV_AMR_WB_ORDER];
    float isf_residual[OV_AMR_WB_ORDER];
    float isf_history[ISF_HISTORY][OV_AMR_WB_ORDER];

    /* Excitation */
    float exc[OV_AMR_WB_PAST + OV_AMR_WB_FRAME + 1];
    float tilt;
    float gain_threshold;

    /* Gains, newest at the end */
    float gain_past[OV_AMR_WB_GAIN_PAST];
    float pitch_gains[HISTORY];
    float code_gains[HISTORY];
    float last_code_gain;

    /* Of received subframes only, the newest lag first */
    float received_pitch_gains[HISTORY];
    int lags[HISTORY];

    /* Phase dispersion */
    int dispersion;
    float dispersion_code_gain;
    float dispersion_pitch_gains[HISTORY];

    int16_t code_seed;
    int16_t lag_seed;

    comfort_noise noise;

    ov_amr_wb_output output;
    float upsample[2 * UPSAMPLE_HALF];
    float low_pass[30];
};

/*----------------------------------------------------------------------------*/

/* What a pause resets */
static void reset_speech(ov_amr_wb_decoder *self) {

    memset(self->exc, 0, sizeof(self->exc));
    memset(self->isf_residual, 0, sizeof(self->isf_residual));
    memset(self->dispersion_pitch_gains, 0,
           sizeof(self->dispersion_pitch_gains));

    self->first_frame = true;
    self->gain_threshold = 0;
    self->tilt = 0;
    self->dispersion = 0;
    self->dispersion_code_gain = 0;
}

/*----------------------------------------------------------------------------*/

static void init_noise(comfort_noise *self) {

    static const float LEVEL = 3500.0f / 1024;

    self->level = LEVEL;
    self->old_level = LEVEL;
    self->step = 0.25f;
    self->hangover = OV_AMR_WB_DTX_HANGOVER;
    self->elapsed = INT16_MAX;
    self->seed = OV_AMR_WB_SEED;
    self->dither_seed = OV_AMR_WB_SEED;

    memcpy(self->isf, OV_AMR_WB_ISF_INIT, sizeof(self->isf));
    memcpy(self->old_isf, OV_AMR_WB_ISF_INIT, sizeof(self->old_isf));

    for (size_t i = 0; i < OV_AMR_WB_DTX_HISTORY; ++i) {
        self->level_history[i] = LEVEL;
        memcpy(self->isf_history[i], OV_AMR_WB_ISF_INIT,
               sizeof(self->isf_history[i]));
    }
}

/*----------------------------------------------------------------------------*/

ov_amr_wb_decoder *ov_amr_wb_decoder_create(void) {

    ov_amr_wb_decoder *self = calloc(1, sizeof(*self));

    if (0 == self) {
        return 0;
    }

    reset_speech(self);
    init_noise(&self->noise);
    ov_amr_wb_output_init(&self->output);

    self->code_seed = OV_AMR_WB_SEED;
    self->lag_seed = OV_AMR_WB_SEED;

    memcpy(self->isf, OV_AMR_WB_ISF_INIT, sizeof(self->isf));

    for (size_t i = 0; i < ISF_HISTORY; ++i) {
        memcpy(self->isf_history[i], OV_AMR_WB_ISF_INIT,
               sizeof(self->isf_history[i]));
    }

    for (size_t i = 0; i < OV_AMR_WB_GAIN_PAST; ++i) {
        self->gain_past[i] = OV_AMR_WB_GAIN_PAST_INIT;
    }

    for (size_t i = 0; i < HISTORY; ++i) {
        self->lags[i] = OV_AMR_WB_SUBFRAME;
    }

    return self;
}

/*----------------------------------------------------------------------------*/

ov_amr_wb_decoder *ov_amr_wb_decoder_free(ov_amr_wb_decoder *self) {

    free(self);
    return 0;
}

/******************************************************************************
 *                                  HISTORY
 ******************************************************************************/

static void push(float *history, float value) {

    memmove(history, history + 1, (HISTORY - 1) * sizeof(*history));
    history[HISTORY - 1] = value;
}

/*----------------------------------------------------------------------------*/

static int compare(void const *a, void const *b) {

    const float x = *(float const *)a;
    const float y = *(float const *)b;

    return (x > y) - (x < y);
}

static void sort(float const *history, float *sorted) {

    memcpy(sorted, history, HISTORY * sizeof(*sorted));
    qsort(sorted, HISTORY, sizeof(*sorted), compare);
}

/*----------------------------------------------------------------------------*/

static float median(float const *history) {

    float sorted[HISTORY];
    sort(history, sorted);
    return sorted[HISTORY / 2];
}

/******************************************************************************
 *                                  SPECTRUM
 ******************************************************************************/

static void read_isf(ov_amr_wb_decoder *self, ov_amr_wb_bits *bits,
                     float *isf) {

    size_t num = 0;
    uint16_t indices[OV_AMR_WB_MAX_BOOKS] = {0};
    ov_amr_wb_codebook const *books = ov_amr_wb_isf_books(self->mode, &num);

    for (size_t i = 0; i < num; ++i) {
        indices[i] = (uint16_t)ov_amr_wb_bits_read(bits, books[i].bits);
    }

    ov_amr_wb_isf_dequantize(self->mode, indices, self->isf_residual, isf);

    memmove(self->isf_history[1], self->isf_history[0],
            (ISF_HISTORY - 1) * sizeof(self->isf_history[0]));
    memcpy(self->isf_history[0], isf, sizeof(self->isf_history[0]));
}

/*----------------------------------------------------------------------------*/

/* Lost: the last one, moved a bit to the mean */
static void conceal_isf(ov_amr_wb_decoder *self, float *isf) {

    for (size_t i = 0; i < OV_AMR_WB_ORDER; ++i) {

        float mean = OV_AMR_WB_ISF_MEAN[i];

        for (size_t h = 0; h < ISF_HISTORY; ++h) {
            mean += self->isf_history[h][i];
        }

        mean /= ISF_HISTORY + 1;

        isf[i] = 0.9f * self->isf[i] + 0.1f * mean;
        self->isf_residual[i] = (isf[i] - mean - self->isf_residual[i] / 3) / 2;
    }

    ov_amr_wb_isf_order(isf);
}

/******************************************************************************
 *                                   PITCH
 ******************************************************************************/

typedef struct {

    int lag;

    /* Quarters of a sample */
    int fraction;

    /* The least lag the following subframes may have */
    int least;

} pitch;

/*----------------------------------------------------------------------------*/

static bool has_low_rate(uint8_t mode) { return mode < 2; }

/*----------------------------------------------------------------------------*/

static void read_lag(uint8_t mode, size_t subframe, ov_amr_wb_bits *bits,
                     pitch *self) {

    const bool low_rate = has_low_rate(mode);
    const bool absolute = (0 == subframe) || ((2 == subframe) && (0 != mode));

    if (!absolute) {

        const int index = (int)ov_amr_wb_bits_read(bits, low_rate ? 5 : 6);
        const int steps = low_rate ? 2 : 4;

        self->lag = self->least + index / steps;
        self->fraction = (index % steps) * (4 / steps);
        return;
    }

    int index = (int)ov_amr_wb_bits_read(bits, low_rate ? 8 : 9);
    int start = OV_AMR_WB_LAG_MIN;
    const int half = low_rate ? OV_AMR_WB_LAG_HALF_8 : OV_AMR_WB_LAG_HALF_9;

    self->fraction = 0;

    if (!low_rate) {

        const int quarters = 4 * (OV_AMR_WB_LAG_QUARTER_9 - OV_AMR_WB_LAG_MIN);

        if (index < quarters) {
            self->lag = start + index / 4;
            self->fraction = index % 4;
        }

        index -= quarters;
        start = OV_AMR_WB_LAG_QUARTER_9;
    }

    if (index >= 2 * (half - start)) {
        self->lag = half + index - 2 * (half - start);
    } else if (index >= 0) {
        self->lag = start + index / 2;
        self->fraction = 2 * (index % 2);
    }

    self->least = self->lag - OV_AMR_WB_LAG_WINDOW / 2;

    if (self->least < OV_AMR_WB_LAG_MIN) {
        self->least = OV_AMR_WB_LAG_MIN;
    } else if (self->least > OV_AMR_WB_LAG_MAX - OV_AMR_WB_LAG_WINDOW + 1) {
        self->least = OV_AMR_WB_LAG_MAX - OV_AMR_WB_LAG_WINDOW + 1;
    }
}

/*----------------------------------------------------------------------------*/

/* Lost: if the pitch was strong or steady it goes on, else take one of the long
 * ones by chance */
static int conceal_lag(ov_amr_wb_decoder *self) {

    static const float STRONG = 0.5f;
    static const int STEADY = 10;
    static const int MAX_SPREAD = 40;

    float const *gains = self->received_pitch_gains;

    float lags[HISTORY];
    float sorted[HISTORY];

    for (size_t i = 0; i < HISTORY; ++i) {
        lags[i] = (float)self->lags[i];
    }

    sort(gains, sorted);
    const float least_gain = sorted[0];

    sort(lags, sorted);
    const int least = (int)sorted[0];
    const int most = (int)sorted[HISTORY - 1];

    const bool steady = (least_gain > STRONG) && (most - least < STEADY);
    const bool strong =
        (gains[HISTORY - 1] > STRONG) && (gains[HISTORY - 2] > STRONG);

    if (steady || strong) {
        return self->lags[0];
    }

    int spread = most - (int)sorted[2];
    spread = (spread > MAX_SPREAD) ? MAX_SPREAD : spread;

    const float chance = ov_amr_wb_random(&self->lag_seed) / 32768.0f;
    const float mean = (sorted[2] + sorted[3] + sorted[4]) / 3;
    const int half = spread / 2;
    const int lag = (int)(mean + (float)half * chance);

    return (lag < least) ? least : ((lag > most) ? most : lag);
}

/******************************************************************************
 *                                   GAINS
 ******************************************************************************/

typedef struct {
    float pitch;
    float code;
} gains;

/*----------------------------------------------------------------------------*/

static gains read_gains(ov_amr_wb_decoder *self, ov_amr_wb_bits *bits,
                        float const *code) {

    /* After a lost frame the gain of the code must not rise too fast */
    static const float MAX_RISE = 1.25f;
    static const float RISE_ALLOWED_TO = 100;

    int16_t const *entry = has_low_rate(self->mode)
                               ? OV_AMR_WB_GAINS_6[ov_amr_wb_bits_read(
                                     bits, OV_AMR_WB_GAINS_6_BITS)]
                               : OV_AMR_WB_GAINS_7[ov_amr_wb_bits_read(
                                     bits, OV_AMR_WB_GAINS_7_BITS)];

    const float factor = entry[1] / 2048.0f;

    gains result = {.pitch = entry[0] / 16384.0f,
                    .code = factor * ov_amr_wb_gain_predict(self->gain_past)};

    const float most = MAX_RISE * self->last_code_gain;

    if (self->was_lost && (result.code > most) &&
        (result.code > RISE_ALLOWED_TO)) {
        result.code = most;
    }

    self->last_code_gain = result.code;
    push(self->code_gains, result.code);
    push(self->pitch_gains, result.pitch);
    push(self->received_pitch_gains, result.pitch);
    ov_amr_wb_gain_push(self->gain_past, 20 * log10f(factor));

    result.code *= ov_amr_wb_code_norm(code);
    return result;
}

/*----------------------------------------------------------------------------*/

static gains conceal_gains(ov_amr_wb_decoder *self, float const *code) {

    static const float FADE_PITCH[MAX_LOSS + 1] = {1,     0.95f, 0.9f, 0.75f,
                                                   0.23f, 0.05f, 0.01f};
    static const float FADE_CODE[MAX_LOSS + 1] = {1,     0.5f,  0.25f, 0.25f,
                                                  0.25f, 0.15f, 0.1f};
    static const float MAX_PITCH = 0.95f;

    const float pitch = fminf(MAX_PITCH, median(self->pitch_gains));
    float gain = median(self->code_gains);

    /* The noise of a pause does not fade */
    if (self->pause <= 2) {
        gain *= FADE_CODE[self->loss];
    }

    push(self->pitch_gains, pitch);
    push(self->code_gains, gain);

    float mean = 0;

    for (size_t i = 0; i < OV_AMR_WB_GAIN_PAST; ++i) {
        mean += self->gain_past[i] / OV_AMR_WB_GAIN_PAST;
    }

    ov_amr_wb_gain_push(self->gain_past,
                        fmaxf(mean - 3, OV_AMR_WB_GAIN_PAST_INIT));

    return (gains){.pitch = FADE_PITCH[self->loss] * pitch,
                   .code = gain * ov_amr_wb_code_norm(code)};
}

/******************************************************************************
 *                              POST PROCESSING
 ******************************************************************************/

/*
 * Few pulses sound harsh. For the low rates they are spread over the subframe,
 * the less the more pitch there is.
 */
static void disperse(ov_amr_wb_decoder *self, gains const *gain, float *code) {

    static const float WEAK = 0.6f;
    static const float STRONG = 0.9f;

    int state = (gain->pitch < WEAK) ? 0 : ((gain->pitch < STRONG) ? 1 : 2);

    if (gain->code > 3 * self->dispersion_code_gain) {

        /* Onset */
        state += (state < 2) ? 1 : 0;

    } else {

        size_t num_weak = (gain->pitch < WEAK) ? 1 : 0;

        for (size_t i = 0; i < HISTORY; ++i) {
            num_weak += (self->dispersion_pitch_gains[i] < WEAK) ? 1 : 0;
        }

        if (num_weak > 2) {
            state = 0;
        }

        if (state > self->dispersion + 1) {
            --state;
        }
    }

    push(self->dispersion_pitch_gains, gain->pitch);
    self->dispersion_code_gain = gain->code;
    self->dispersion = state;

    state += self->mode;

    if (state > 1) {
        return;
    }

    int16_t const *impulse =
        (0 == state) ? OV_AMR_WB_IMPULSE_LOW : OV_AMR_WB_IMPULSE_MID;

    float spread[OV_AMR_WB_SUBFRAME] = {0};

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {

        if (0 == code[i]) {
            continue;
        }

        for (size_t j = 0; j < OV_AMR_WB_SUBFRAME; ++j) {
            spread[(i + j) % OV_AMR_WB_SUBFRAME] += code[i] * impulse[j];
        }
    }

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
        code[i] = spread[i] / 32768;
    }
}

/*----------------------------------------------------------------------------*/

/* Low rates with a lot of pitch: a bit more of it, with the same energy */
static void sharpen_pitch(float const *pitch, float gain_pitch, float *exc) {

    if (gain_pitch <= 0.5f) {
        return;
    }

    const float before = ov_amr_wb_energy(exc, OV_AMR_WB_SUBFRAME);
    const float gain = fminf(1, gain_pitch) * gain_pitch / 32;

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
        exc[i] += gain * pitch[i];
    }

    const float after = ov_amr_wb_energy(exc, OV_AMR_WB_SUBFRAME);
    const float scale = (after > 0) ? sqrtf(before / after) : 1;

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
        exc[i] *= scale;
    }
}

/******************************************************************************
 *                                   OUTPUT
 ******************************************************************************/

/*
 * Mode 0 has the least to say about the high band: the frequencies of the
 * filter are continued up to 8 kHz, the way they are spaced up to 6.4 kHz.
 */
static void extrapolate_filter(float const *isf, float *a) {

    enum { LAST = OV_AMR_WB_ORDER - 2, NEW = OV_AMR_WB_ORDER_HF - 2 };

    static const float GAP = 1280;

    float high[OV_AMR_WB_ORDER_HF];
    float difference[LAST];
    float mean = 0;

    for (size_t i = 0; i < OV_AMR_WB_ORDER; ++i) {
        if (!isfinite(isf[i])) {
            a[0] = 1.0f;
            memset(a + 1, 0, OV_AMR_WB_ORDER_HF * sizeof(*a));
            return;
        }
    }

    for (size_t i = 1; i <= LAST; ++i) {
        if (isf[i] <= isf[i - 1]) {
            a[0] = 1.0f;
            memset(a + 1, 0, OV_AMR_WB_ORDER_HF * sizeof(*a));
            return;
        }
    }

    memcpy(high, isf, (LAST + 1) * sizeof(*high));
    high[OV_AMR_WB_ORDER_HF - 1] = isf[OV_AMR_WB_ORDER - 1];

    for (size_t i = 0; i < LAST; ++i) {
        difference[i] = isf[i + 1] - isf[i];
    }

    for (size_t i = 2; i < LAST; ++i) {
        mean += difference[i] / (LAST - 2);
    }

    /* How many frequencies after that does the pattern repeat? */
    size_t period = 2;
    float best = -1;

    for (size_t p = 2; p <= 4; ++p) {

        float similarity = 0;

        for (size_t i = 7; i < LAST; ++i) {
            const float product =
                (difference[i] - mean) * (difference[i - p] - mean);
            similarity += product * product;
        }

        if (similarity > best) {
            best = similarity;
            period = p;
        }
    }

    for (size_t i = LAST + 1; i <= NEW; ++i) {
        high[i] = high[i - 1] + high[i - period] - high[i - period - 1];
    }

    const float span = high[NEW] - high[LAST];
    if (!isfinite(span) || (span <= 0.0f)) {
        a[0] = 1.0f;
        memset(a + 1, 0, OV_AMR_WB_ORDER_HF * sizeof(*a));
        return;
    }

    /* Where the highest one shall be, up to 7.6 kHz.
     * Clamp end >= high[LAST] + 1.0f so stretch can never go negative. */
    float end =
        fminf(19456.0f, 20390.0f + (high[2] - high[3] - high[4]) / 6.0f);
    if (!isfinite(end) || (end < high[LAST] + 1.0f)) {
        end = high[LAST] + 1.0f;
    }
    const float stretch = (end - high[LAST]) / span;

    float step[NEW - LAST];

    for (size_t i = 0; i < NEW - LAST; ++i) {
        step[i] = stretch * (high[LAST + 1 + i] - high[LAST + i]);
    }

    for (size_t i = 1; i < NEW - LAST; ++i) {

        if (step[i] + step[i - 1] >= GAP) {
            continue;
        }

        if (step[i] > step[i - 1]) {
            step[i - 1] = GAP - step[i];
        } else {
            step[i] = GAP - step[i - 1];
        }
    }

    for (size_t i = 0; i < NEW - LAST; ++i) {
        high[LAST + 1 + i] = high[LAST + i] + step[i];
    }

    /* From 12.8 to 16 kHz */
    for (size_t i = 0; i <= NEW; ++i) {
        high[i] *= 0.8f;
    }

    ov_amr_wb_isf_to_isp(high, high, OV_AMR_WB_ORDER_HF);
    ov_amr_wb_isp_to_lpc(high, a, OV_AMR_WB_ORDER_HF);
}

/*----------------------------------------------------------------------------*/

static void upsample(ov_amr_wb_decoder *self, float const *low, float *pcm) {

    float x[2 * UPSAMPLE_HALF + OV_AMR_WB_SUBFRAME];

    memcpy(x, self->upsample, sizeof(self->upsample));
    memcpy(x + 2 * UPSAMPLE_HALF, low, OV_AMR_WB_SUBFRAME * sizeof(*x));

    for (size_t n = 0; n < OV_AMR_WB_SUBFRAME_16K; ++n) {

        float const *start = x + 1 + n * 4 / 5;
        const size_t phase = n % 5;

        if (0 == phase) {
            pcm[n] = start[UPSAMPLE_HALF - 1];
            continue;
        }

        float sum = 0;

        for (size_t i = 0; i < 2 * UPSAMPLE_HALF; ++i) {
            sum += OV_AMR_WB_FIR_UP[phase - 1][i] * start[i];
        }

        pcm[n] = sum / 16384;
    }

    memcpy(self->upsample, x + OV_AMR_WB_SUBFRAME, sizeof(self->upsample));
}

/*----------------------------------------------------------------------------*/

/*
 * @param high_isf   for the high band, 0: a is taken
 * @param high_gain  for the high band, less than 0: there is none
 */
static void put_out(ov_amr_wb_decoder *self, float const *a, float const *exc,
                    float const *high_isf, float high_gain, int16_t *pcm) {

    float low[OV_AMR_WB_SUBFRAME];
    float high[OV_AMR_WB_SUBFRAME_16K];
    float speech[OV_AMR_WB_SUBFRAME_16K];

    const float estimated = ov_amr_wb_output_synthesize(
        &self->output, a, exc, self->pause > 0, low, high);

    const float gain = (high_gain < 0) ? estimated : high_gain;

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME_16K; ++i) {
        high[i] *= gain;
    }

    if (0 != high_isf) {

        float high_a[OV_AMR_WB_ORDER_HF + 1];

        extrapolate_filter(high_isf, high_a);
        ov_amr_wb_output_high_band(&self->output, high_a, OV_AMR_WB_ORDER_HF,
                                   0.9f, high);
    } else {
        ov_amr_wb_output_high_band(&self->output, a, OV_AMR_WB_ORDER, 0.6f,
                                   high);
    }

    if (OV_AMR_WB_NUM_MODES - 1 == self->mode) {
        ov_amr_wb_fir_31(OV_AMR_WB_FIR_7K, 1.0f / 32768, high, self->low_pass);
    }

    upsample(self, low, speech);

    for (size_t i = 0; i < OV_AMR_WB_SUBFRAME_16K; ++i) {
        const float sample = speech[i] + high[i];
        if (!isfinite(sample)) {
            pcm[i] = 0;
        } else {
            pcm[i] = (int16_t)lrintf(fminf(INT16_MAX, fmaxf(INT16_MIN, sample)));
        }
    }
}

/******************************************************************************
 *                               COMFORT NOISE
 ******************************************************************************/

/* Frames of speech are what the noise is made of, if there is no SID yet */
static void noise_learn(comfort_noise *self, float const *isf,
                        float const *exc) {

    self->newest = (self->newest + 1) % OV_AMR_WB_DTX_HISTORY;

    const float energy =
        fmaxf(1, ov_amr_wb_energy(exc, OV_AMR_WB_FRAME)) / OV_AMR_WB_FRAME;

    self->level_history[self->newest] = 0.5f * log2f(energy) + LEVEL_OFFSET;
    memcpy(self->isf_history[self->newest], isf, sizeof(self->isf_history[0]));
}

/*----------------------------------------------------------------------------*/

/* @return whether this frame ends a hangover */
static bool noise_next_state(comfort_noise *self, input_type input) {

    const bool sid = (INPUT_SID_FIRST == input) || (INPUT_SID_UPDATE == input);

    if (sid || ((STATE_SPEECH != self->state) && (INPUT_SPEECH != input))) {

        if ((STATE_FADE != self->state) || (INPUT_SID_UPDATE == input)) {
            self->state = STATE_NOISE;
        }

        if (++self->since_sid > MAX_SILENT_FRAMES) {
            self->state = STATE_FADE;
        }

    } else {
        self->state = STATE_SPEECH;
        self->since_sid = 0;
    }

    if ((!self->seen_sid) && (INPUT_SID_UPDATE == input)) {
        self->elapsed = 0;
    }

    if (self->elapsed < INT16_MAX) {
        ++self->elapsed;
    }

    if ((INPUT_SPEECH == input) || (INPUT_LOST == input)) {
        self->hangover = OV_AMR_WB_DTX_HANGOVER;
        return false;
    }

    if (self->elapsed > OV_AMR_WB_DTX_ELAPSED) {
        self->elapsed = 0;
        self->hangover = 0;
        return true;
    }

    if (0 == self->hangover) {
        self->elapsed = 0;
    } else {
        --self->hangover;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static void noise_from_history(comfort_noise *self) {

    /* The last frame counts twice: it takes the place of the oldest one */
    const size_t next = (self->newest + 1) % OV_AMR_WB_DTX_HISTORY;

    memcpy(self->isf_history[next], self->isf_history[self->newest],
           sizeof(self->isf_history[0]));
    self->level_history[next] = self->level_history[self->newest];

    self->level = 0;
    memset(self->isf, 0, sizeof(self->isf));

    for (size_t h = 0; h < OV_AMR_WB_DTX_HISTORY; ++h) {

        self->level += self->level_history[h] / OV_AMR_WB_DTX_HISTORY;

        for (size_t i = 0; i < OV_AMR_WB_ORDER; ++i) {
            self->isf[i] += self->isf_history[h][i] / OV_AMR_WB_DTX_HISTORY;
        }
    }

    self->level = fmaxf(0, self->level);
}

/*----------------------------------------------------------------------------*/

/* Level of a SID: 6 bits */
#define LEVEL_STEPS 5.25f

static void noise_read(comfort_noise *self, ov_amr_wb_bits *bits) {

    size_t num = 0;
    uint16_t indices[OV_AMR_WB_MAX_BOOKS] = {0};
    ov_amr_wb_codebook const *books = ov_amr_wb_noise_books(&num);

    for (size_t i = 0; i < num; ++i) {
        indices[i] = (uint16_t)ov_amr_wb_bits_read(bits, books[i].bits);
    }

    ov_amr_wb_noise_dequantize(indices, self->isf);
    self->level = (float)ov_amr_wb_bits_read(bits, 6) / LEVEL_STEPS;
    self->dither = 0 != ov_amr_wb_bits_read(bits, 1);
}

/*----------------------------------------------------------------------------*/

/* Triangular noise within +-1 */
static float dither(int16_t *seed) {

    const int first = ov_amr_wb_random(seed);
    const int second = ov_amr_wb_random(seed);

    return (float)(first + second) / 65536;
}

/*----------------------------------------------------------------------------*/

static void noise_dither(comfort_noise *self, float *isf, float *level) {

    static const float LEVEL_RANGE = 150.0f / 1024;
    static const float ISF_RANGE = 256;
    static const float ISF_GAP = 448;

    *level = fmaxf(0, *level + LEVEL_RANGE * dither(&self->dither_seed));

    float least = 128;

    for (size_t i = 0; i < OV_AMR_WB_ORDER - 1; ++i) {

        const float range = ISF_RANGE + 2 * (float)i;

        isf[i] = fmaxf(least, isf[i] + range * dither(&self->dither_seed));
        least = isf[i] + ISF_GAP;
    }

    isf[OV_AMR_WB_ORDER - 2] = fminf(16383, isf[OV_AMR_WB_ORDER - 2]);
    ov_amr_wb_isf_order(isf);
}

/*----------------------------------------------------------------------------*/

static float sid_step(int period) {
    return 1.0f / (float)((period > MAX_SID_PERIOD) ? MAX_SID_PERIOD : period);
}

/*----------------------------------------------------------------------------*/

/* A frame of noise: its filter and excitation */
static void noise_generate(comfort_noise *self, input_type input,
                           bool after_hangover, decoder_state before,
                           ov_amr_wb_bits *bits, float *isf, float *exc) {

    /* For each frame less, if nothing is heard from the encoder */
    static const float FADE = 64.0f / 1024;

    const bool sid = (INPUT_SID_FIRST == input) || (INPUT_SID_UPDATE == input);

    if (after_hangover && sid) {
        noise_from_history(self);
    }

    if (sid) {
        memcpy(self->old_isf, self->isf, sizeof(self->old_isf));
        self->old_level = self->level;
    }

    if (INPUT_SID_UPDATE == input) {

        self->step = (self->since_sid < 2) ? 0.5f : sid_step(self->since_sid);

        noise_read(self, bits);

        if ((!self->seen_sid) || (STATE_SPEECH == before)) {
            memcpy(self->old_isf, self->isf, sizeof(self->old_isf));
            self->old_level = self->level;
        }

        self->since_sid = 0;
    }

    const float weight = fminf(1, (float)self->since_sid * self->step);
    float level = weight * self->level + (1 - weight) * self->old_level;

    for (size_t i = 0; i < OV_AMR_WB_ORDER; ++i) {
        isf[i] = weight * self->isf[i] + (1 - weight) * self->old_isf[i];
    }

    if (self->dither) {
        noise_dither(self, isf, &level);
    }

    ov_amr_wb_noise_excitation(&self->seed, exp2f(level - LEVEL_OFFSET), exc);

    if (STATE_FADE == self->state) {
        self->step = (self->since_sid > 0) ? sid_step(self->since_sid) : 1;
        self->since_sid = 0;
        self->old_level = self->level;
        self->level = fmaxf(0, self->level - FADE);
    }

    if ((INPUT_SID_UPDATE == input) || (sid && after_hangover)) {
        self->since_sid = 0;
        self->seen_sid = true;
    }
}

/******************************************************************************
 *                                   FRAMES
 ******************************************************************************/

static void decode_pause(ov_amr_wb_decoder *self, input_type input,
                         bool after_hangover, decoder_state before,
                         ov_amr_wb_bits *bits, int16_t *pcm) {

    float isf[OV_AMR_WB_ORDER];
    float isp[OV_AMR_WB_ORDER];
    float a[OV_AMR_WB_ORDER + 1];
    float exc[OV_AMR_WB_FRAME];

    noise_generate(&self->noise, input, after_hangover, before, bits, isf, exc);

    ov_amr_wb_isf_to_isp(isf, isp, OV_AMR_WB_ORDER);
    ov_amr_wb_isp_to_lpc(isp, a, OV_AMR_WB_ORDER);

    for (size_t s = 0; s < OV_AMR_WB_SUBFRAMES; ++s) {
        put_out(self, a, exc + s * OV_AMR_WB_SUBFRAME, 0, -1,
                pcm + s * OV_AMR_WB_SUBFRAME_16K);
    }

    reset_speech(self);
    memcpy(self->isf, isf, sizeof(self->isf));
}

/*----------------------------------------------------------------------------*/

static void decode_subframe(ov_amr_wb_decoder *self, size_t subframe, bool lost,
                            ov_amr_wb_bits *bits, pitch *lag, float const *a,
                            float const *isf, float const *high_isf,
                            int16_t *pcm) {

    float *exc = self->exc + OV_AMR_WB_PAST + subframe * OV_AMR_WB_SUBFRAME;

    float code[OV_AMR_WB_SUBFRAME];
    float pitch_exc[OV_AMR_WB_SUBFRAME];
    float enhanced[OV_AMR_WB_SUBFRAME];

    bool smooth = false;

    if (lost) {
        lag->lag = conceal_lag(self);
        lag->fraction = 0;
    } else {
        read_lag(self->mode, subframe, bits, lag);
        smooth =
            has_low_rate(self->mode) || (0 == ov_amr_wb_bits_read(bits, 1));
    }

    ov_amr_wb_pitch_predict(exc, lag->lag, lag->fraction);

    if (smooth) {
        ov_amr_wb_pitch_smooth(exc, pitch_exc);
        memcpy(exc, pitch_exc, sizeof(pitch_exc));
    } else {
        memcpy(pitch_exc, exc, sizeof(pitch_exc));
    }

    if (lost) {
        for (size_t i = 0; i < OV_AMR_WB_SUBFRAME; ++i) {
            code[i] = (float)ov_amr_wb_random(&self->code_seed) / 4096;
        }
    } else {
        ov_amr_wb_pulses_read(bits, self->mode, code);
    }

    ov_amr_wb_code_shape(code, self->tilt,
                         lag->lag + ((lag->fraction > 2) ? 1 : 0));

    const gains gain =
        lost ? conceal_gains(self, code) : read_gains(self, bits, code);

    if (!lost) {
        memmove(self->lags + 1, self->lags,
                (HISTORY - 1) * sizeof(*self->lags));
        self->lags[0] = lag->lag;
    }

    const float voicing =
        ov_amr_wb_voicing(pitch_exc, gain.pitch, code, gain.code);

    self->tilt = 0.25f * (1 + voicing);

    ov_amr_wb_excitation_add(exc, gain.pitch, code, gain.code);

    /* From here on it is about the output only, the following subframes are
     * made of exc */

    if (has_low_rate(self->mode)) {
        disperse(self, &gain, code);
    }

    ov_amr_wb_excitation_enhance(pitch_exc, gain.pitch, code, gain.code,
                                 voicing,
                                 ov_amr_wb_isf_stability(isf, self->isf),
                                 &self->gain_threshold, enhanced);

    if (has_low_rate(self->mode)) {
        sharpen_pitch(pitch_exc, gain.pitch, enhanced);
    }

    float high_gain = -1;

    if ((OV_AMR_WB_NUM_MODES - 1 == self->mode) && (!lost)) {
        high_gain = OV_AMR_WB_GAINS_HF[ov_amr_wb_bits_read(
                        bits, OV_AMR_WB_GAINS_HF_BITS)] /
                    16384.0f;
    }

    put_out(self, a, enhanced, high_isf, high_gain, pcm);
}

/*----------------------------------------------------------------------------*/

/* The frames of pause, one more if the pause goes on (saturated: a pause
 * long enough did not wrap to 0, which is speech) */
static unsigned pause_after(unsigned pause, bool goes_on) {

    if (!goes_on) return 0;
    return (pause < UINT_MAX) ? pause + 1 : UINT_MAX;
}

/*----------------------------------------------------------------------------*/

static void decode_speech(ov_amr_wb_decoder *self, bool lost,
                          ov_amr_wb_bits *bits, int16_t *pcm) {

    float isf[OV_AMR_WB_ORDER];
    float isp[OV_AMR_WB_ORDER];
    float a[OV_AMR_WB_SUBFRAMES][OV_AMR_WB_ORDER + 1];

    if (lost) {
        conceal_isf(self, isf);
    } else {
        self->pause =
            pause_after(self->pause, 0 == ov_amr_wb_bits_read(bits, 1));
        read_isf(self, bits, isf);
    }

    ov_amr_wb_isf_to_isp(isf, isp, OV_AMR_WB_ORDER);

    if (self->first_frame) {
        self->first_frame = false;
        memcpy(self->isp, isp, sizeof(self->isp));
    }

    ov_amr_wb_isp_interpolate(self->isp, isp, a);
    memcpy(self->isp, isp, sizeof(self->isp));

    pitch lag = {.lag = OV_AMR_WB_SUBFRAME, .least = OV_AMR_WB_LAG_MIN};

    for (size_t s = 0; s < OV_AMR_WB_SUBFRAMES; ++s) {

        const float weight = OV_AMR_WB_INTERPOLATION[s];
        float high_isf[OV_AMR_WB_ORDER];

        for (size_t i = 0; i < OV_AMR_WB_ORDER; ++i) {
            high_isf[i] = (1 - weight) * self->isf[i] + weight * isf[i];
        }

        decode_subframe(self, s, lost, bits, &lag, a[s], isf,
                        (0 == self->mode) ? high_isf : 0,
                        pcm + s * OV_AMR_WB_SUBFRAME_16K);
    }

    memcpy(self->isf, isf, sizeof(self->isf));
    noise_learn(&self->noise, isf, self->exc + OV_AMR_WB_PAST);
    memmove(self->exc, self->exc + OV_AMR_WB_FRAME,
            OV_AMR_WB_PAST * sizeof(*self->exc));
}

/*----------------------------------------------------------------------------*/

static input_type get_input(uint8_t const *frame) {

    /* Within the octet after the 35 bits of the noise */
    static const uint8_t SID_UPDATE = 0x10;

    const bool good = 0 != (frame[0] & 0x04);

    switch ((frame[0] >> 3) & 0x0f) {
    case OV_AMR_WB_TYPE_SID:
        if (!good) {
            return INPUT_NO_DATA;
        }
        return (frame[5] & SID_UPDATE) ? INPUT_SID_UPDATE : INPUT_SID_FIRST;
    case OV_AMR_WB_TYPE_LOST:
        return INPUT_LOST;
    case OV_AMR_WB_TYPE_NO_DATA:
        return INPUT_NO_DATA;
    default:
        return good ? INPUT_SPEECH : INPUT_LOST;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_amr_wb_decoder_decode(ov_amr_wb_decoder *self, uint8_t const *frame,
                              size_t length,
                              int16_t pcm[OV_AMR_WB_FRAME_SAMPLES]) {

    if ((0 == self) || (0 == frame) || (0 == length) || (0 == pcm)) {
        return false;
    }

    const uint8_t type = (frame[0] >> 3) & 0x0f;
    const size_t octets = ov_amr_wb_frame_octets(type);

    if ((0 == octets) || (length < octets)) {
        return false;
    }

    ov_amr_wb_bits bits;
    ov_amr_wb_bits_unpack(&bits, type, frame + 1);

    const input_type input = get_input(frame);
    const decoder_state before = self->noise.state;
    const bool after_hangover = noise_next_state(&self->noise, input);
    const bool lost = (INPUT_LOST == input) || (INPUT_NO_DATA == input);

    if (INPUT_SPEECH == input) {
        self->mode = type;
    }

    /* (by the state of the last frame) */
    if (STATE_SPEECH != before) {
        self->loss = LOSS_AFTER_PAUSE;
        self->was_lost = STATE_FADE == before;
    } else if (lost) {
        self->loss = (self->loss < MAX_LOSS) ? self->loss + 1 : MAX_LOSS;
    } else {
        self->loss /= 2;
    }

    if (STATE_SPEECH == self->noise.state) {
        decode_speech(self, lost, &bits, pcm);
    } else {
        decode_pause(self, input, after_hangover, before, &bits, pcm);
    }

    self->was_lost = lost;
    return true;
}
