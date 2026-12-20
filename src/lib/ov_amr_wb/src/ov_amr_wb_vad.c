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

     \file               ov_amr_wb_vad.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_vad.h"

#include <math.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

#define NUM_BANDS OV_AMR_WB_VAD_BANDS

/* The newest frame, and the ones before together with it */
#define NEWEST 0x4000
#define NEWEST_4 0x7800
#define NEWEST_5_TONES 0x7c00
#define NEWEST_8 0x7f80

#define LEVEL_MAX 32767.0f

#define NOISE_INIT 150
#define NOISE_MIN 40
#define NOISE_MAX 20000

#define SPEECH_INIT 2050

/* Frames a signal must not change for to be taken as noise */
#define STATIONARY 20

/*----------------------------------------------------------------------------*/

void ov_amr_wb_vad_init(ov_amr_wb_vad *self) {

    memset(self, 0, sizeof(*self));

    for (size_t b = 0; b < NUM_BANDS; ++b) {
        self->last[b] = NOISE_INIT;
        self->average[b] = NOISE_INIT;
        self->noise[b] = NOISE_INIT;
    }

    self->speech_level = SPEECH_INIT;
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_vad_tone(ov_amr_wb_vad *self, float periodicity) {

    self->tones >>= 1;

    if (periodicity > 0.65f) {
        self->tones |= NEWEST;
    }
}

/******************************************************************************
 *                                FILTER BANK
 ******************************************************************************/

/* Both split into a lower (a) and an upper half (b) of the band */

static void split_5(float *a, float *b, float *memory) {

    static const float C1 = 0.670013f;
    static const float C2 = 0.195007f;

    const float x = *a - C1 * memory[0];
    const float y = *b - C2 * memory[1];
    const float lower = memory[0] + C1 * x;
    const float upper = memory[1] + C2 * y;

    memory[0] = x;
    memory[1] = y;

    *a = 0.5f * (lower + upper);
    *b = 0.5f * (lower - upper);
}

/*----------------------------------------------------------------------------*/

static void split_3(float *a, float *b, float *memory) {

    static const float C = 0.407806f;

    const float x = *b - C * *memory;
    const float y = *memory + C * x;

    *memory = x;
    *b = 0.5f * (*a - y);
    *a = 0.5f * (*a + y);
}

/*----------------------------------------------------------------------------*/

/* Samples of the bands are at first + n * step then */
typedef struct {
    uint8_t first;
    uint8_t step;
} band;

static const band BANDS[NUM_BANDS] = {{0, 32},  {16, 32}, {24, 32}, {8, 32},
                                      {12, 16}, {4, 16},  {6, 16},  {14, 16},
                                      {2, 8},   {3, 8},   {7, 8},   {1, 4}};

/*----------------------------------------------------------------------------*/

static void get_levels(ov_amr_wb_vad *self, float const *signal,
                       float *levels) {

    float x[OV_AMR_WB_FRAME];

    for (size_t i = 0; i < OV_AMR_WB_FRAME; ++i) {
        x[i] = 0.5f * signal[i];
    }

    for (size_t i = 0; i < OV_AMR_WB_FRAME; i += 2) {
        split_5(x + i, x + i + 1, self->stage_5[0]);
    }

    for (size_t i = 0; i < OV_AMR_WB_FRAME; i += 4) {
        split_5(x + i, x + i + 2, self->stage_5[1]);
        split_5(x + i + 1, x + i + 3, self->stage_5[2]);
    }

    for (size_t i = 0; i < OV_AMR_WB_FRAME; i += 8) {
        split_5(x + i, x + i + 4, self->stage_5[3]);
        split_5(x + i + 2, x + i + 6, self->stage_5[4]);
        split_3(x + i + 3, x + i + 7, self->stage_3);
    }

    for (size_t i = 0; i < OV_AMR_WB_FRAME; i += 16) {
        split_3(x + i, x + i + 8, self->stage_3 + 1);
        split_3(x + i + 4, x + i + 12, self->stage_3 + 2);
        split_3(x + i + 6, x + i + 14, self->stage_3 + 3);
    }

    for (size_t i = 0; i < OV_AMR_WB_FRAME; i += 32) {
        split_3(x + i, x + i + 16, self->stage_3 + 4);
        split_3(x + i + 8, x + i + 24, self->stage_3 + 5);
    }

    for (size_t b = 0; b < NUM_BANDS; ++b) {

        const size_t step = BANDS[b].step;
        const size_t quarter = OV_AMR_WB_FRAME / 4;

        float first = 0;
        float others = 0;

        for (size_t i = BANDS[b].first; i < OV_AMR_WB_FRAME; i += step) {
            *((i < quarter) ? &first : &others) += fabsf(x[i]);
        }

        levels[b] =
            fminf(LEVEL_MAX, (first + others + self->part[b]) * step / 8);
        self->part[b] = others;
    }
}

/******************************************************************************
 *                                   NOISE
 ******************************************************************************/

/* Does the signal stay as it is? */
static void update_stationary(ov_amr_wb_vad *self, float const *levels) {

    static const float LEVEL_MIN = 184;
    static const float RATIO_MAX = 1000.0f / 64;

    float ratio = 0;

    for (size_t b = 0; b < NUM_BANDS; ++b) {
        const float x = fmaxf(LEVEL_MIN, levels[b]);
        const float y = fmaxf(LEVEL_MIN, self->average[b]);
        ratio += fmaxf(x, y) / fminf(x, y);
    }

    const bool tone = NEWEST_5_TONES == (self->tones & NEWEST_5_TONES);
    const bool newest = 0 != (self->active & NEWEST);

    if (tone || (0 == (self->active & NEWEST_8)) || (ratio > RATIO_MAX)) {
        self->stationary = STATIONARY;
    } else if (newest && (self->stationary > 0)) {
        --self->stationary;
    }

    const float weight =
        (STATIONARY == self->stationary) ? 1 : (newest ? 0.1f : 0.5f);

    for (size_t b = 0; b < NUM_BANDS; ++b) {
        self->average[b] += weight * (levels[b] - self->average[b]);
    }
}

/*----------------------------------------------------------------------------*/

static void update_noise(ov_amr_wb_vad *self, float const *levels) {

    update_stationary(self, levels);

    /* Within speech it may fall only */
    float up = 0;
    float down = 0.05f;
    float add = 0;

    if (0 == (self->active & NEWEST_4)) {
        up = 0.05f;
        down = 0.064f;
        add = 2;
    } else if (0 == self->stationary) {
        up = 0.015f;
        down = 0.057f;
        add = 2;
    }

    for (size_t b = 0; b < NUM_BANDS; ++b) {

        const float difference = self->last[b] - self->noise[b];

        if (difference < 0) {
            self->noise[b] =
                fmaxf(NOISE_MIN, self->noise[b] + down * difference - 2);
        } else {
            self->noise[b] =
                fminf(NOISE_MAX, self->noise[b] + up * difference + add);
        }

        self->last[b] = levels[b];
    }
}

/******************************************************************************
 *                                  DECISION
 ******************************************************************************/

/* All but the lowest band */
static float mean_level(float const *levels) {

    float sum = 0;

    for (size_t b = 1; b < NUM_BANDS; ++b) {
        sum += levels[b];
    }

    return sum / 16;
}

/*----------------------------------------------------------------------------*/

static bool add_hangover(ov_amr_wb_vad *self, bool silent, int hangover,
                         unsigned burst) {

    if (silent) {
        self->burst = 0;
        self->hangover = 0;
        return false;
    }

    if (self->active & NEWEST) {

        if (++self->burst >= burst) {
            self->hangover = hangover;
        }

        return true;
    }

    self->burst = 0;

    if (self->hangover > 0) {
        --self->hangover;
        return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool decide(ov_amr_wb_vad *self, float const *levels, bool silent) {

    /* Ratios of signal and noise, squared */
    static const float HIGH = 6.0f;
    static const float LOW = 1.7f;
    static const float LEAST = 1.6f;

    /* logarithms to base 2: noise from 0 (HIGH) to 11.7 (LOW), speech from
     * 9 (0.75 less) to 13.6 (0.75 more) */
    static const float NOISE_SLOPE = (1.7f - 6.0f) / 11.68f;
    static const float SPEECH_FROM = 9.0f;
    static const float SPEECH_SLOPE = 1.5f / 4.585f;

    float ratio = 0;

    for (size_t b = 0; b < NUM_BANDS; ++b) {
        const float r = levels[b] / self->noise[b];
        ratio += r * r / NUM_BANDS;
    }

    const float noise = mean_level(self->noise);

    self->speech_level = fmaxf(self->speech_level, noise);

    const float speech = fmaxf(1, self->speech_level - noise);

    const float by_speech =
        SPEECH_SLOPE * (log2f(speech) - SPEECH_FROM) - 0.75f;

    float threshold = HIGH + NOISE_SLOPE * log2f(fmaxf(1, noise)) +
                      fminf(0.75f, fmaxf(-0.75f, by_speech));

    threshold = fmaxf(LEAST, threshold);

    self->active >>= 1;

    if (ratio > threshold) {
        self->active |= NEWEST;
    }

    update_noise(self, levels);

    /* The more noise, the longer */
    const float hangover = 12 - 10 * (threshold - LOW) / (4 - LOW);
    const float burst = 8 + 5 * (threshold - HIGH) / (HIGH - LOW);

    return add_hangover(self, silent, (int)floorf(fmaxf(2, hangover)),
                        (unsigned)floorf(fmaxf(0, burst)));
}

/*----------------------------------------------------------------------------*/

static void update_speech_level(ov_amr_wb_vad *self, float level) {

    /* At least FRAMES_ACTIVE ones out of FRAMES */
    static const int FRAMES = 80;
    static const int FRAMES_ACTIVE = 25;

    static const float LEVEL_MIN = 0.063f * SPEECH_INIT;
    static const float PEAK_MIN = 0.2f * SPEECH_INIT;
    static const float WEIGHT = 0.15f;

    if (self->speech_frames - self->speech_active > FRAMES - FRAMES_ACTIVE) {
        self->speech_frames = 0;
        self->speech_active = 0;
        self->speech_peak = 0;
    }

    ++self->speech_frames;

    const bool active = (self->active & NEWEST) || (level > self->speech_level);

    if ((!active) || (level <= LEVEL_MIN)) {
        return;
    }

    self->speech_peak = fmaxf(self->speech_peak, level);

    if (++self->speech_active < FRAMES_ACTIVE) {
        return;
    }

    const float peak = self->speech_peak / 2;

    if (peak > PEAK_MIN) {
        self->speech_level += WEIGHT * (peak - self->speech_level);
    }

    self->speech_frames = 0;
    self->speech_active = 0;
    self->speech_peak = 0;
}

/*----------------------------------------------------------------------------*/

bool ov_amr_wb_vad_detect(ov_amr_wb_vad *self, float const *signal) {

    static const float SILENT = 15000;
    static const float TONE_MIN = 343040;

    float levels[NUM_BANDS];

    const float power = ov_amr_wb_energy(signal, OV_AMR_WB_FRAME);
    const float power_2 = power + self->last_power;

    self->last_power = power;

    if (power_2 < TONE_MIN) {
        self->tones &= 0x1fff;
    }

    get_levels(self, signal, levels);

    const bool speech = decide(self, levels, power_2 < SILENT);

    update_speech_level(self, mean_level(levels));

    return speech;
}
