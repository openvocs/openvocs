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

        @file   ov_pcm_agc.h
        @brief  Configurable Automatic Gain Control (AGC) with click-free gain
                ramping, noise gate, stereo-linked envelope tracking, and
                optional soft-knee limiting.

        ------------------------------------------------------------------------
*/
#ifndef OV_PCM_AGC_H
#define OV_PCM_AGC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Default target RMS level in dBFS relative to 16-bit full scale. */
#define OV_PCM_AGC_DEFAULT_TARGET_DBFS (-18.0)

/** Default minimum gain in dB (maximum attenuation). */
#define OV_PCM_AGC_DEFAULT_MIN_GAIN_DB (-12.0)

/** Default maximum gain in dB (maximum boost). */
#define OV_PCM_AGC_DEFAULT_MAX_GAIN_DB (24.0)

/** Default noise gate threshold in dBFS below which gain is held constant. */
#define OV_PCM_AGC_DEFAULT_NOISE_GATE_DBFS (-55.0)

/** Default attack time constant in milliseconds (gain reduction). */
#define OV_PCM_AGC_DEFAULT_ATTACK_MS (10.0)

/** Default release time constant in milliseconds (gain recovery/boost). */
#define OV_PCM_AGC_DEFAULT_RELEASE_MS (250.0)

/** Maximum supported channel count for interleaved PCM AGC. */
#define OV_PCM_AGC_MAX_CHANNELS 2

/*----------------------------------------------------------------------------*/

struct ov_pcm_agc_struct;
/** Opaque stateful Automatic Gain Control (AGC) processor. */
typedef struct ov_pcm_agc_struct ov_pcm_agc;

/*----------------------------------------------------------------------------*/

/**
 * Configuration for Automatic Gain Control (AGC).
 *
 * A zero-initialized struct has `enabled == false` (disabled by default).
 * Any numeric parameter left at `0.0` resolves to its documented default
 * (for `min_gain_db` / `max_gain_db`, defaults apply when both are `0.0`).
 */
typedef struct {

    /** Master enable switch (false when zero-initialized). */
    bool enabled;

    /**
     * Target RMS level in dBFS relative to 16-bit full scale, in [-60.0, 0.0).
     * 0.0 selects OV_PCM_AGC_DEFAULT_TARGET_DBFS (-18.0 dBFS).
     */
    double target_level_dbfs;

    /**
     * Minimum gain in dB in [-60.0, 60.0] (must be <= max_gain_db).
     * When both min_gain_db == 0.0 and max_gain_db == 0.0, defaults
     * (-12.0 dB / +24.0 dB) are used.
     */
    double min_gain_db;

    /**
     * Maximum gain in dB in [-60.0, 60.0] (must be >= min_gain_db).
     * When both min_gain_db == 0.0 and max_gain_db == 0.0, defaults
     * (-12.0 dB / +24.0 dB) are used.
     */
    double max_gain_db;

    /**
     * Noise gate threshold in dBFS in [-120.0, 0.0). Frames whose RMS lies
     * below this threshold hold the current gain instead of boosting noise.
     * 0.0 selects OV_PCM_AGC_DEFAULT_NOISE_GATE_DBFS (-55.0 dBFS).
     */
    double noise_gate_dbfs;

    /**
     * Attack time constant in milliseconds in (0.0, 60000.0] used when
     * reducing gain on louder signals.
     * 0.0 selects OV_PCM_AGC_DEFAULT_ATTACK_MS (10.0 ms).
     */
    double attack_ms;

    /**
     * Release time constant in milliseconds in (0.0, 60000.0] used when
     * increasing gain on quieter signals.
     * 0.0 selects OV_PCM_AGC_DEFAULT_RELEASE_MS (250.0 ms).
     */
    double release_ms;

    /**
     * Enable soft-knee peak limiting (matching ov_pcm_32_compress_to_16):
     * of ov_pcm_agc_process_16 instead of hard clipping, and of
     * ov_pcm_agc_process_32, whose samples fit 16 bit then.
     * ov_pcm_agc_process_16_to_32 never limits.
     */
    bool soft_limiter;

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_pcm_agc_config;

/*----------------------------------------------------------------------------*/

/**
 * Return a ready-to-use AGC configuration with `enabled = true`,
 * `soft_limiter = true`, and all OV_PCM_AGC_DEFAULT_* parameters populated.
 */
ov_pcm_agc_config ov_pcm_agc_config_default(void);

/**
 * Validate numeric parameter ranges of @p cfg (0.0 fields resolve to defaults).
 * @return true if all parameters are finite and within supported ranges.
 */
bool ov_pcm_agc_config_valid(ov_pcm_agc_config cfg);

/**
 * Create a new stateful AGC processor for @p sample_rate_hz (in (0, 384000])
 * and @p channels (1 = mono, 2 = interleaved stereo).
 *
 * @return Newly allocated AGC instance, or NULL on invalid parameters / OOM.
 */
ov_pcm_agc *ov_pcm_agc_create(ov_pcm_agc_config cfg, double sample_rate_hz,
                              uint8_t channels);

/**
 * Free an AGC processor instance (NULL is safe).
 * @return Always NULL.
 */
ov_pcm_agc *ov_pcm_agc_free(ov_pcm_agc *self);

/**
 * Reset the internal gain state of @p self back to 0 dB (clamped to
 * [min_gain_db, max_gain_db]).
 */
bool ov_pcm_agc_reset(ov_pcm_agc *self);

/**
 * Return the current applied gain in dB (0.0 if @p self is NULL).
 */
double ov_pcm_agc_get_gain_db(const ov_pcm_agc *self);

/**
 * Return the current applied linear gain factor (1.0 if @p self is NULL).
 */
double ov_pcm_agc_get_gain_linear(const ov_pcm_agc *self);

/**
 * Process a frame of 16-bit signed PCM samples into 32-bit signed PCM with
 * click-free per-frame gain ramping (stereo-linked when channels == 2).
 *
 * @param self              AGC processor instance.
 * @param number_of_samples Total samples across all channels (must be a
 *                          multiple of the configured channel count).
 * @param in                Input 16-bit PCM samples.
 * @param out               Output 32-bit PCM samples.
 * @return true on success, false on invalid arguments.
 */
bool ov_pcm_agc_process_16_to_32(ov_pcm_agc *self, size_t number_of_samples,
                                 int16_t const *in, int32_t *out);

/**
 * Process a frame of 32-bit signed PCM samples in-place with click-free gain
 * ramping (stereo-linked when channels == 2). Full scale (0 dBFS) is referenced
 * to 16-bit PCM (32768.0), matching ov_pcm16_mod. With `cfg.soft_limiter` the
 * samples are limited to 16 bit, without it they are clipped at 32 bit only.
 *
 * @param self              AGC processor instance.
 * @param number_of_samples Total samples across all channels (must be a
 *                          multiple of the configured channel count).
 * @param pcm32             In-place 32-bit PCM sample buffer.
 * @return true on success, false on invalid arguments.
 */
bool ov_pcm_agc_process_32(ov_pcm_agc *self, size_t number_of_samples,
                           int32_t *pcm32);

/**
 * Process a frame of 16-bit signed PCM samples into 16-bit signed PCM (supports
 * in-place `in == out`), applying click-free gain ramping and either soft-knee
 * limiting (when `cfg.soft_limiter` is true) or hard clipping.
 *
 * @param self              AGC processor instance.
 * @param number_of_samples Total samples across all channels (must be a
 *                          multiple of the configured channel count).
 * @param in                Input 16-bit PCM samples.
 * @param out               Output 16-bit PCM samples (may alias @p in).
 * @return true on success, false on invalid arguments.
 */
bool ov_pcm_agc_process_16(ov_pcm_agc *self, size_t number_of_samples,
                           int16_t const *in, int16_t *out);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* OV_PCM_AGC_H */
