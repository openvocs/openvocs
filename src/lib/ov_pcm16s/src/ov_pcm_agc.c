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
*//**

        @file   ov_pcm_agc.c

        ------------------------------------------------------------------------
*/

#include "../include/ov_pcm_agc.h"
#include "ov_pcm_internal.h"
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

#define MIN_TARGET_DBFS (-60.0)
#define MIN_GATE_DBFS (-120.0)
#define MIN_GAIN_LIMIT_DB (-60.0)
#define MAX_GAIN_LIMIT_DB (60.0)
#define MAX_TIME_CONST_MS (60000.0)
#define MAX_SAMPLE_RATE_HZ (384000.0)

/*----------------------------------------------------------------------------*/

struct ov_pcm_agc_struct {

    ov_pcm_agc_config cfg;
    double sample_rate_hz;
    uint8_t channels;

    double current_gain_db;
    double current_gain_linear;
};

/*----------------------------------------------------------------------------*/

static double clamp_double(double v, double lo, double hi) {

    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

/*----------------------------------------------------------------------------*/

static bool normalize_config(ov_pcm_agc_config in, ov_pcm_agc_config *out) {

    if (0 == out) {
        return false;
    }

    ov_pcm_agc_config c = in;

    if (0.0 == c.target_level_dbfs) {
        c.target_level_dbfs = OV_PCM_AGC_DEFAULT_TARGET_DBFS;
    }
    if (!isfinite(c.target_level_dbfs) ||
        (c.target_level_dbfs < MIN_TARGET_DBFS) ||
        (c.target_level_dbfs >= 0.0)) {
        return false;
    }

    if ((0.0 == c.min_gain_db) && (0.0 == c.max_gain_db)) {
        c.min_gain_db = OV_PCM_AGC_DEFAULT_MIN_GAIN_DB;
        c.max_gain_db = OV_PCM_AGC_DEFAULT_MAX_GAIN_DB;
    }
    if (!isfinite(c.min_gain_db) || !isfinite(c.max_gain_db) ||
        (c.min_gain_db < MIN_GAIN_LIMIT_DB) ||
        (c.max_gain_db > MAX_GAIN_LIMIT_DB) ||
        (c.min_gain_db > c.max_gain_db)) {
        return false;
    }

    if (0.0 == c.noise_gate_dbfs) {
        c.noise_gate_dbfs = OV_PCM_AGC_DEFAULT_NOISE_GATE_DBFS;
    }
    if (!isfinite(c.noise_gate_dbfs) ||
        (c.noise_gate_dbfs < MIN_GATE_DBFS) || (c.noise_gate_dbfs >= 0.0)) {
        return false;
    }

    if (0.0 == c.attack_ms) {
        c.attack_ms = OV_PCM_AGC_DEFAULT_ATTACK_MS;
    }
    if (!isfinite(c.attack_ms) || (c.attack_ms <= 0.0) ||
        (c.attack_ms > MAX_TIME_CONST_MS)) {
        return false;
    }

    if (0.0 == c.release_ms) {
        c.release_ms = OV_PCM_AGC_DEFAULT_RELEASE_MS;
    }
    if (!isfinite(c.release_ms) || (c.release_ms <= 0.0) ||
        (c.release_ms > MAX_TIME_CONST_MS)) {
        return false;
    }

    *out = c;
    return true;
}

/*----------------------------------------------------------------------------*/

/**
 * Compute start and end linear gain for a frame given its mean-square power
 * and peak amplitude (in 16-bit full-scale units), and update AGC state.
 */
static void compute_frame_gain(ov_pcm_agc *self, size_t num_frames,
                               double sum_sq, double peak_abs,
                               size_t num_samples, double *gain_start,
                               double *gain_end) {

    const double g_start = self->current_gain_linear;
    double target_db = self->current_gain_db;

    if ((num_samples > 0) && (sum_sq > 0.0)) {
        const double rms_norm = sqrt(sum_sq / (double)num_samples) / FULL_SCALE;
        const double peak_norm = peak_abs / FULL_SCALE;

        if (rms_norm > 0.0) {
            const double rms_dbfs = 20.0 * log10(rms_norm);

            if (rms_dbfs >= self->cfg.noise_gate_dbfs) {
                double desired_db = self->cfg.target_level_dbfs - rms_dbfs;
                desired_db = clamp_double(desired_db, self->cfg.min_gain_db,
                                          self->cfg.max_gain_db);

                /* Peak guard: avoid excessive clipping while allowing gentle
                 * transient headroom when the soft-knee limiter is enabled. */
                if (peak_norm > 0.0) {
                    const double peak_ceiling =
                        self->cfg.soft_limiter ? 1.15 : 0.98;
                    const double max_peak_db =
                        20.0 * log10(peak_ceiling / peak_norm);
                    if (desired_db > max_peak_db) {
                        desired_db = clamp_double(max_peak_db,
                                                  self->cfg.min_gain_db,
                                                  self->cfg.max_gain_db);
                    }
                }

                const double dt_ms =
                    (1000.0 * (double)num_frames) / self->sample_rate_hz;
                const double tau_ms = (desired_db < self->current_gain_db)
                                          ? self->cfg.attack_ms
                                          : self->cfg.release_ms;
                const double alpha = 1.0 - exp(-dt_ms / tau_ms);

                target_db = self->current_gain_db +
                            alpha * (desired_db - self->current_gain_db);
                target_db = clamp_double(target_db, self->cfg.min_gain_db,
                                         self->cfg.max_gain_db);
            }
        }
    }

    const double g_end = pow(10.0, target_db / 20.0);

    self->current_gain_db = target_db;
    self->current_gain_linear = g_end;

    *gain_start = g_start;
    *gain_end = g_end;
}

/*----------------------------------------------------------------------------*/

/**
 * Measures the frame - 16 bit samples in `in16`, or 32 bit ones in `in32` -
 * updates the state and returns the gain of its first frame in `gain_start`
 * and the step from one frame to the next in `gain_step`.
 * Shared by all process functions: each of them had a copy of it.
 */
static bool frame_gain_ramp(ov_pcm_agc *self, size_t number_of_samples,
                            int16_t const *in16, int32_t const *in32,
                            double *gain_start, double *gain_step) {

    if ((0 == gain_start) || (0 == gain_step)) {
        return false;
    }

    /* No frame (fewer samples than channels) is no ramp: the step was the
     * difference divided by 0, whatever the callers checked before. The
     * state is left as it is. */

    *gain_start = 1.0;
    *gain_step = 0.0;

    if ((0 == self) || (0 == self->channels) || ((0 == in16) && (0 == in32)) ||
        (number_of_samples < self->channels)) {
        return false;
    }

    double sum_sq = 0.0;
    double peak_abs = 0.0;

    for (size_t i = 0; i < number_of_samples; ++i) {
        double v = (0 != in16) ? (double)in16[i] : (double)in32[i];
        sum_sq += v * v;
        double a = fabs(v);
        if (a > peak_abs) {
            peak_abs = a;
        }
    }

    const size_t num_frames = number_of_samples / self->channels;
    double g_start = 1.0;
    double g_end = 1.0;
    compute_frame_gain(self, num_frames, sum_sq, peak_abs, number_of_samples,
                       &g_start, &g_end);

    *gain_start = g_start;
    *gain_step = (g_end - g_start) / (double)num_frames;
    return true;
}

/*----------------------------------------------------------------------------*/

ov_pcm_agc_config ov_pcm_agc_config_default(void) {

    return (ov_pcm_agc_config){
        .enabled = true,
        .target_level_dbfs = OV_PCM_AGC_DEFAULT_TARGET_DBFS,
        .min_gain_db = OV_PCM_AGC_DEFAULT_MIN_GAIN_DB,
        .max_gain_db = OV_PCM_AGC_DEFAULT_MAX_GAIN_DB,
        .noise_gate_dbfs = OV_PCM_AGC_DEFAULT_NOISE_GATE_DBFS,
        .attack_ms = OV_PCM_AGC_DEFAULT_ATTACK_MS,
        .release_ms = OV_PCM_AGC_DEFAULT_RELEASE_MS,
        .soft_limiter = true,
    };
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_agc_config_valid(ov_pcm_agc_config cfg) {

    ov_pcm_agc_config norm = {0};
    return normalize_config(cfg, &norm);
}

/*----------------------------------------------------------------------------*/

ov_pcm_agc *ov_pcm_agc_create(ov_pcm_agc_config cfg, double sample_rate_hz,
                              uint8_t channels) {

    ov_pcm_agc_config norm = {0};
    if (!normalize_config(cfg, &norm)) {
        return 0;
    }

    if (!isfinite(sample_rate_hz) || (sample_rate_hz <= 0.0) ||
        (sample_rate_hz > MAX_SAMPLE_RATE_HZ)) {
        return 0;
    }

    if ((0 == channels) || (channels > OV_PCM_AGC_MAX_CHANNELS)) {
        return 0;
    }

    ov_pcm_agc *self = calloc(1, sizeof(ov_pcm_agc));
    if (0 == self) {
        return 0;
    }

    self->cfg = norm;
    self->sample_rate_hz = sample_rate_hz;
    self->channels = channels;
    ov_pcm_agc_reset(self);

    return self;
}

/*----------------------------------------------------------------------------*/

ov_pcm_agc *ov_pcm_agc_free(ov_pcm_agc *self) {

    free(self);
    return 0;
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_agc_reset(ov_pcm_agc *self) {

    if (0 == self) {
        return false;
    }

    self->current_gain_db =
        clamp_double(0.0, self->cfg.min_gain_db, self->cfg.max_gain_db);
    self->current_gain_linear = pow(10.0, self->current_gain_db / 20.0);

    return true;
}

/*----------------------------------------------------------------------------*/

double ov_pcm_agc_get_gain_db(const ov_pcm_agc *self) {

    if (0 == self) {
        return 0.0;
    }
    return self->current_gain_db;
}

/*----------------------------------------------------------------------------*/

double ov_pcm_agc_get_gain_linear(const ov_pcm_agc *self) {

    if (0 == self) {
        return 1.0;
    }
    return self->current_gain_linear;
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_agc_process_16_to_32(ov_pcm_agc *self, size_t number_of_samples,
                                 int16_t const *in, int32_t *out) {

    if (0 == self) {
        return false;
    }

    if (0 == number_of_samples) {
        return true;
    }

    if ((0 == in) || (0 == out) ||
        (0 != (number_of_samples % self->channels))) {
        return false;
    }

    if (!self->cfg.enabled) {
        for (size_t i = 0; i < number_of_samples; ++i) {
            out[i] = (int32_t)in[i];
        }
        return true;
    }

    const size_t num_frames = number_of_samples / self->channels;
    double g_start = 1.0;
    double step = 0.0;
    if (!frame_gain_ramp(self, number_of_samples, in, 0, &g_start, &step)) {
        return false;
    }
    const uint8_t ch = self->channels;

    for (size_t f = 0; f < num_frames; ++f) {
        const double g = g_start + (double)f * step;
        const size_t base = f * ch;
        for (uint8_t c = 0; c < ch; ++c) {
            out[base + c] = double_to_32_bit((double)in[base + c] * g);
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_agc_process_32(ov_pcm_agc *self, size_t number_of_samples,
                           int32_t *pcm32) {

    if (0 == self) {
        return false;
    }

    if (0 == number_of_samples) {
        return true;
    }

    if ((0 == pcm32) || (0 != (number_of_samples % self->channels))) {
        return false;
    }

    if (!self->cfg.enabled) {
        return true;
    }

    const size_t num_frames = number_of_samples / self->channels;
    double g_start = 1.0;
    double step = 0.0;
    if (!frame_gain_ramp(self, number_of_samples, 0, pcm32, &g_start, &step)) {
        return false;
    }
    const uint8_t ch = self->channels;

    for (size_t f = 0; f < num_frames; ++f) {
        const double g = g_start + (double)f * step;
        const size_t base = f * ch;
        for (uint8_t c = 0; c < ch; ++c) {
            const double scaled = (double)pcm32[base + c] * g;
            if (self->cfg.soft_limiter) {
                pcm32[base + c] = (int32_t)soft_limit_to_16_bit(scaled);
            } else {
                pcm32[base + c] = double_to_32_bit(scaled);
            }
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_pcm_agc_process_16(ov_pcm_agc *self, size_t number_of_samples,
                           int16_t const *in, int16_t *out) {

    if (0 == self) {
        return false;
    }

    if (0 == number_of_samples) {
        return true;
    }

    if ((0 == in) || (0 == out) ||
        (0 != (number_of_samples % self->channels))) {
        return false;
    }

    if (!self->cfg.enabled) {
        if (out != in) {
            memmove(out, in, number_of_samples * sizeof(int16_t));
        }
        return true;
    }

    const size_t num_frames = number_of_samples / self->channels;
    double g_start = 1.0;
    double step = 0.0;
    if (!frame_gain_ramp(self, number_of_samples, in, 0, &g_start, &step)) {
        return false;
    }
    const uint8_t ch = self->channels;

    for (size_t f = 0; f < num_frames; ++f) {
        const double g = g_start + (double)f * step;
        const size_t base = f * ch;
        for (uint8_t c = 0; c < ch; ++c) {
            double scaled = (double)in[base + c] * g;
            if (self->cfg.soft_limiter) {
                out[base + c] = soft_limit_to_16_bit(scaled);
            } else {
                out[base + c] = clip_to_16_bit(double_to_32_bit(scaled));
            }
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/
