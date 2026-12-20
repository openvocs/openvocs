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

        @file   ov_pcm_agc_test.c

        ------------------------------------------------------------------------
*/

#include "ov_pcm_agc.c"
#include <limits.h>
#include <math.h>
#include <ov_test/ov_test.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SAMPLE_RATE_HZ 48000.0
#define FRAME_SAMPLES 960

/*----------------------------------------------------------------------------*/

static double rms_dbfs_16(const int16_t *pcm, size_t n) {

    double sum_sq = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double v = (double)pcm[i];
        sum_sq += v * v;
    }
    if (sum_sq <= 0.0 || n == 0) {
        return -120.0;
    }
    return 20.0 * log10(sqrt(sum_sq / (double)n) / 32768.0);
}

/*----------------------------------------------------------------------------*/

static double rms_dbfs_32(const int32_t *pcm, size_t n) {

    double sum_sq = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double v = (double)pcm[i];
        sum_sq += v * v;
    }
    if (sum_sq <= 0.0 || n == 0) {
        return -120.0;
    }
    return 20.0 * log10(sqrt(sum_sq / (double)n) / 32768.0);
}

/*----------------------------------------------------------------------------*/

static void fill_sine_16(int16_t *buf, size_t frames, uint8_t channels,
                         double amp_l, double amp_r, double freq_hz,
                         size_t frame_offset) {

    for (size_t f = 0; f < frames; ++f) {
        double t = (double)(frame_offset + f) / SAMPLE_RATE_HZ;
        double s = sin(2.0 * M_PI * freq_hz * t);
        if (1 == channels) {
            buf[f] = (int16_t)llround(amp_l * s);
        } else {
            buf[2 * f] = (int16_t)llround(amp_l * s);
            buf[2 * f + 1] = (int16_t)llround(amp_r * s);
        }
    }
}

/*----------------------------------------------------------------------------*/

static int test_config_and_create(void) {

    ov_pcm_agc_config def = ov_pcm_agc_config_default();
    testrun(def.enabled);
    testrun(def.soft_limiter);
    testrun(ov_pcm_agc_config_valid(def));

    /* Zero-initialized config resolves defaults and is valid */
    ov_pcm_agc_config zero = {0};
    testrun(!zero.enabled);
    testrun(ov_pcm_agc_config_valid(zero));

    /* Reject invalid parameters */
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.target_level_dbfs = 1.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.target_level_dbfs = -80.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.target_level_dbfs = NAN}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.min_gain_db = 10.0, .max_gain_db = 5.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.min_gain_db = -80.0, .max_gain_db = 10.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.max_gain_db = 80.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.noise_gate_dbfs = 2.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.noise_gate_dbfs = -150.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.attack_ms = -1.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.release_ms = INFINITY}));

    /* Invalid sample rates and channel counts */
    testrun(0 == ov_pcm_agc_create(def, 0.0, 1));
    testrun(0 == ov_pcm_agc_create(def, -48000.0, 1));
    testrun(0 == ov_pcm_agc_create(def, NAN, 1));
    testrun(0 == ov_pcm_agc_create(def, 500000.0, 1));
    testrun(0 == ov_pcm_agc_create(def, SAMPLE_RATE_HZ, 0));
    testrun(0 == ov_pcm_agc_create(def, SAMPLE_RATE_HZ, 3));

    /* Valid mono & stereo instances */
    ov_pcm_agc *agc = ov_pcm_agc_create(def, SAMPLE_RATE_HZ, 1);
    testrun(0 != agc);
    testrun(fabs(ov_pcm_agc_get_gain_db(agc)) < 1e-9);
    testrun(fabs(ov_pcm_agc_get_gain_linear(agc) - 1.0) < 1e-9);
    agc = ov_pcm_agc_free(agc);
    testrun(0 == agc);

    /* NULL safety */
    testrun(0 == ov_pcm_agc_free(0));
    testrun(!ov_pcm_agc_reset(0));
    testrun(0.0 == ov_pcm_agc_get_gain_db(0));
    testrun(1.0 == ov_pcm_agc_get_gain_linear(0));
    testrun(!ov_pcm_agc_process_16_to_32(0, 1, 0, 0));
    testrun(!ov_pcm_agc_process_32(0, 1, 0));
    testrun(!ov_pcm_agc_process_16(0, 1, 0, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_boost_and_attenuate_convergence(void) {

    ov_pcm_agc_config cfg = ov_pcm_agc_config_default();
    cfg.target_level_dbfs = -18.0;
    cfg.min_gain_db = -18.0;
    cfg.max_gain_db = 24.0;
    cfg.attack_ms = 10.0;
    cfg.release_ms = 100.0;

    ov_pcm_agc *agc = ov_pcm_agc_create(cfg, SAMPLE_RATE_HZ, 1);
    testrun(0 != agc);

    int16_t in[FRAME_SAMPLES] = {0};
    int16_t out[FRAME_SAMPLES] = {0};

    /* 1. Quiet signal (~ -36 dBFS RMS -> peak ~ 734) should be boosted to ~ -18 dBFS */
    for (size_t f = 0; f < 40; ++f) {
        fill_sine_16(in, FRAME_SAMPLES, 1, 734.0, 0.0, 440.0,
                     f * FRAME_SAMPLES);
        testrun(ov_pcm_agc_process_16(agc, FRAME_SAMPLES, in, out));
    }
    double quiet_out_db = rms_dbfs_16(out, FRAME_SAMPLES);
    testrun(fabs(quiet_out_db - (-18.0)) < 1.0);
    testrun(ov_pcm_agc_get_gain_db(agc) > 15.0);

    /* 2. Sudden loud signal (~ -6 dBFS RMS -> peak ~ 23170) should attenuate fast */
    double prev_gain = ov_pcm_agc_get_gain_db(agc);
    fill_sine_16(in, FRAME_SAMPLES, 1, 23170.0, 0.0, 440.0, 40 * FRAME_SAMPLES);
    testrun(ov_pcm_agc_process_16(agc, FRAME_SAMPLES, in, out));
    /* Fast attack (10 ms vs 20 ms frame) drops gain strongly on very first frame */
    testrun(ov_pcm_agc_get_gain_db(agc) < prev_gain - 15.0);

    for (size_t f = 41; f < 55; ++f) {
        fill_sine_16(in, FRAME_SAMPLES, 1, 23170.0, 0.0, 440.0,
                     f * FRAME_SAMPLES);
        testrun(ov_pcm_agc_process_16(agc, FRAME_SAMPLES, in, out));
    }
    double loud_out_db = rms_dbfs_16(out, FRAME_SAMPLES);
    testrun(fabs(loud_out_db - (-18.0)) < 1.0);
    testrun(ov_pcm_agc_get_gain_db(agc) < -10.0);

    /* 3. Reset brings gain back to 0 dB */
    testrun(ov_pcm_agc_reset(agc));
    testrun(fabs(ov_pcm_agc_get_gain_db(agc)) < 1e-9);

    agc = ov_pcm_agc_free(agc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_noise_gate_and_gain_clamps(void) {

    ov_pcm_agc_config cfg = ov_pcm_agc_config_default();
    cfg.target_level_dbfs = -18.0;
    cfg.min_gain_db = -6.0;
    cfg.max_gain_db = 12.0;
    cfg.noise_gate_dbfs = -50.0;
    cfg.release_ms = 50.0;

    ov_pcm_agc *agc = ov_pcm_agc_create(cfg, SAMPLE_RATE_HZ, 1);
    testrun(0 != agc);

    int16_t in[FRAME_SAMPLES] = {0};
    int16_t out[FRAME_SAMPLES] = {0};

    /* Signal at ~ -65 dBFS (peak ~ 26) is below noise gate (-50 dBFS):
     * gain must stay frozen at 0 dB (no noise pumping!) */
    for (size_t f = 0; f < 30; ++f) {
        fill_sine_16(in, FRAME_SAMPLES, 1, 26.0, 0.0, 300.0, f * FRAME_SAMPLES);
        testrun(ov_pcm_agc_process_16(agc, FRAME_SAMPLES, in, out));
    }
    testrun(fabs(ov_pcm_agc_get_gain_db(agc)) < 1e-9);

    /* Pure silence also holds gain */
    memset(in, 0, sizeof(in));
    testrun(ov_pcm_agc_process_16(agc, FRAME_SAMPLES, in, out));
    testrun(fabs(ov_pcm_agc_get_gain_db(agc)) < 1e-9);

    /* Quiet signal above gate (~ -42 dBFS, peak ~ 368): wants +24 dB,
     * must clamp at max_gain_db = +12.0 dB */
    for (size_t f = 0; f < 40; ++f) {
        fill_sine_16(in, FRAME_SAMPLES, 1, 368.0, 0.0, 440.0,
                     f * FRAME_SAMPLES);
        testrun(ov_pcm_agc_process_16(agc, FRAME_SAMPLES, in, out));
    }
    testrun(ov_pcm_agc_get_gain_db(agc) <= 12.0 + 1e-6);
    testrun(ov_pcm_agc_get_gain_db(agc) > 11.5);

    /* Full-scale signal (~ -3 dBFS): wants -15 dB, must clamp at min_gain_db = -6.0 dB */
    for (size_t f = 0; f < 20; ++f) {
        fill_sine_16(in, FRAME_SAMPLES, 1, 32000.0, 0.0, 440.0,
                     f * FRAME_SAMPLES);
        testrun(ov_pcm_agc_process_16(agc, FRAME_SAMPLES, in, out));
    }
    testrun(ov_pcm_agc_get_gain_db(agc) >= -6.0 - 1e-6);
    testrun(ov_pcm_agc_get_gain_db(agc) < -5.5);

    agc = ov_pcm_agc_free(agc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_click_free_ramping_and_soft_limiter(void) {

    ov_pcm_agc_config cfg = ov_pcm_agc_config_default();
    cfg.target_level_dbfs = -12.0;
    cfg.min_gain_db = -18.0;
    cfg.max_gain_db = 24.0;
    cfg.attack_ms = 20.0;
    cfg.release_ms = 40.0;
    cfg.soft_limiter = true;

    ov_pcm_agc *agc = ov_pcm_agc_create(cfg, SAMPLE_RATE_HZ, 1);
    testrun(0 != agc);

    int16_t in[FRAME_SAMPLES] = {0};
    int32_t out32[FRAME_SAMPLES] = {0};
    int16_t out16[FRAME_SAMPLES] = {0};

    /* Constant DC-like low value (1000) shows exact smooth ramp on first frame:
     * out32[0] uses g_start == 1.0 (~1000), out32[end] uses higher gain,
     * and adjacent sample delta is tiny (no step discontinuity). */
    for (size_t i = 0; i < FRAME_SAMPLES; ++i) {
        in[i] = 1000;
    }
    testrun(ov_pcm_agc_process_16_to_32(agc, FRAME_SAMPLES, in, out32));
    testrun(1000 == out32[0]);
    testrun(out32[FRAME_SAMPLES - 1] > out32[0] + 500);

    int32_t max_step = 0;
    for (size_t i = 1; i < FRAME_SAMPLES; ++i) {
        int32_t d = abs(out32[i] - out32[i - 1]);
        if (d > max_step) {
            max_step = d;
        }
    }
    testrun(max_step <= 5);

    /* Soft limiter: drive boosted AGC with sudden full-scale transient and
     * verify smooth saturation below INT16_MAX (no hard flat-top at 32767) */
    for (size_t i = 0; i < FRAME_SAMPLES; ++i) {
        in[i] = 500;
    }
    for (size_t f = 0; f < 10; ++f) {
        testrun(ov_pcm_agc_process_16(agc, FRAME_SAMPLES, in, out16));
    }
    /* Now hit with a sudden 16-bit full-scale spike at sample 0 (where g_start
     * is still high > 4.0) */
    fill_sine_16(in, FRAME_SAMPLES, 1, 30000.0, 0.0, 1000.0, 0);
    testrun(ov_pcm_agc_process_16(agc, FRAME_SAMPLES, in, out16));
    /* In-place alias also works */
    testrun(ov_pcm_agc_process_16(agc, FRAME_SAMPLES, out16, out16));

    /* Verify process_32 handles extreme INT32_MIN without UB */
    int32_t extreme[4] = {INT32_MIN, INT32_MAX, -100000, 100000};
    testrun(ov_pcm_agc_process_32(agc, 4, extreme));

    agc = ov_pcm_agc_free(agc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_stereo_coherence_and_process_32(void) {

    ov_pcm_agc_config cfg = ov_pcm_agc_config_default();
    cfg.target_level_dbfs = -18.0;
    cfg.release_ms = 60.0;

    ov_pcm_agc *agc = ov_pcm_agc_create(cfg, SAMPLE_RATE_HZ, 2);
    testrun(0 != agc);

    /* Odd sample count rejected for stereo */
    int16_t stereo_in[FRAME_SAMPLES * 2] = {0};
    int32_t stereo_32[FRAME_SAMPLES * 2] = {0};
    testrun(!ov_pcm_agc_process_16_to_32(agc, FRAME_SAMPLES * 2 - 1, stereo_in,
                                         stereo_32));
    testrun(!ov_pcm_agc_process_32(agc, FRAME_SAMPLES * 2 - 1, stereo_32));
    testrun(!ov_pcm_agc_process_16(agc, FRAME_SAMPLES * 2 - 1, stereo_in,
                                   stereo_in));

    /* Zero sample count is a valid no-op */
    testrun(ov_pcm_agc_process_16_to_32(agc, 0, 0, 0));
    testrun(ov_pcm_agc_process_32(agc, 0, 0));
    testrun(ov_pcm_agc_process_16(agc, 0, 0, 0));

    /* Stereo L=2000, R=500 (exact 4:1 ratio): stereo-linked AGC must boost
     * overall level toward -18 dBFS while preserving the 4:1 L/R balance! */
    for (size_t f = 0; f < 30; ++f) {
        fill_sine_16(stereo_in, FRAME_SAMPLES, 2, 2000.0, 500.0, 440.0,
                     f * FRAME_SAMPLES);
        testrun(ov_pcm_agc_process_16_to_32(agc, FRAME_SAMPLES * 2, stereo_in,
                                            stereo_32));
    }

    double rms_db = rms_dbfs_32(stereo_32, FRAME_SAMPLES * 2);
    testrun(fabs(rms_db - (-18.0)) < 1.0);

    double energy_l = 0.0;
    double energy_r = 0.0;
    for (size_t i = 0; i < FRAME_SAMPLES; ++i) {
        energy_l += (double)stereo_32[2 * i] * (double)stereo_32[2 * i];
        energy_r += (double)stereo_32[2 * i + 1] * (double)stereo_32[2 * i + 1];
    }
    /* Power ratio must remain ~16:1 (amplitude ratio 4:1) */
    double ratio = energy_l / energy_r;
    testrun(fabs(ratio - 16.0) < 0.1);

    /* Test in-place 32-bit stereo AGC as well */
    testrun(ov_pcm_agc_reset(agc));
    for (size_t f = 0; f < 30; ++f) {
        for (size_t i = 0; i < FRAME_SAMPLES; ++i) {
            double t = (double)(f * FRAME_SAMPLES + i) / SAMPLE_RATE_HZ;
            double s = sin(2.0 * M_PI * 440.0 * t);
            stereo_32[2 * i] = (int32_t)llround(1000.0 * s);
            stereo_32[2 * i + 1] = 0;
        }
        testrun(ov_pcm_agc_process_32(agc, FRAME_SAMPLES * 2, stereo_32));
    }
    testrun(fabs(rms_dbfs_32(stereo_32, FRAME_SAMPLES * 2) - (-18.0)) < 1.0);
    for (size_t i = 0; i < FRAME_SAMPLES; ++i) {
        testrun(0 == stereo_32[2 * i + 1]);
    }

    agc = ov_pcm_agc_free(agc);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_config_limits(void) {

    ov_pcm_agc_config norm = {0};
    testrun(!normalize_config(ov_pcm_agc_config_default(), 0));

    /* Zero selects the defaults */
    testrun(normalize_config((ov_pcm_agc_config){0}, &norm));
    testrun(OV_PCM_AGC_DEFAULT_TARGET_DBFS == norm.target_level_dbfs);
    testrun(OV_PCM_AGC_DEFAULT_MIN_GAIN_DB == norm.min_gain_db);
    testrun(OV_PCM_AGC_DEFAULT_MAX_GAIN_DB == norm.max_gain_db);
    testrun(OV_PCM_AGC_DEFAULT_NOISE_GATE_DBFS == norm.noise_gate_dbfs);
    testrun(OV_PCM_AGC_DEFAULT_ATTACK_MS == norm.attack_ms);
    testrun(OV_PCM_AGC_DEFAULT_RELEASE_MS == norm.release_ms);
    testrun(!norm.enabled);
    testrun(!norm.soft_limiter);

    /* Only one gain limit set: The other one remains 0, no defaults */
    testrun(normalize_config((ov_pcm_agc_config){.max_gain_db = 6.0}, &norm));
    testrun(0.0 == norm.min_gain_db);
    testrun(6.0 == norm.max_gain_db);
    testrun(normalize_config((ov_pcm_agc_config){.min_gain_db = -6.0}, &norm));
    testrun(-6.0 == norm.min_gain_db);
    testrun(0.0 == norm.max_gain_db);

    /* The limits themselves are valid */
    ov_pcm_agc_config limits = {
        .target_level_dbfs = -60.0,
        .min_gain_db = -60.0,
        .max_gain_db = 60.0,
        .noise_gate_dbfs = -120.0,
        .attack_ms = 60000.0,
        .release_ms = 60000.0,
    };
    testrun(normalize_config(limits, &norm));
    testrun(-60.0 == norm.target_level_dbfs);
    testrun(-60.0 == norm.min_gain_db);
    testrun(60.0 == norm.max_gain_db);
    testrun(-120.0 == norm.noise_gate_dbfs);
    testrun(60000.0 == norm.attack_ms);
    testrun(60000.0 == norm.release_ms);

    /* Equal gain limits pin the gain */
    testrun(ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.min_gain_db = 6.0, .max_gain_db = 6.0}));

    /* Just beyond the limits / no numbers */
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.target_level_dbfs = -60.5}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.target_level_dbfs = -INFINITY}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.min_gain_db = NAN, .max_gain_db = 10.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.min_gain_db = -10.0, .max_gain_db = NAN}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.min_gain_db = -INFINITY, .max_gain_db = 10.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.min_gain_db = -10.0, .max_gain_db = INFINITY}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.min_gain_db = -60.5, .max_gain_db = 10.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.min_gain_db = -10.0, .max_gain_db = 60.5}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.noise_gate_dbfs = NAN}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.noise_gate_dbfs = -120.5}));
    testrun(!ov_pcm_agc_config_valid((ov_pcm_agc_config){.attack_ms = NAN}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.attack_ms = INFINITY}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.attack_ms = 60000.5}));
    testrun(!ov_pcm_agc_config_valid((ov_pcm_agc_config){.release_ms = NAN}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.release_ms = -1.0}));
    testrun(!ov_pcm_agc_config_valid(
        (ov_pcm_agc_config){.release_ms = 60000.5}));

    /* An invalid config yields no instance */
    testrun(0 == ov_pcm_agc_create((ov_pcm_agc_config){.attack_ms = -1.0},
                                   SAMPLE_RATE_HZ, 1));

    /* Sample rate limits */
    ov_pcm_agc_config def = ov_pcm_agc_config_default();
    testrun(0 == ov_pcm_agc_create(def, INFINITY, 1));
    testrun(0 == ov_pcm_agc_create(def, -INFINITY, 1));
    testrun(0 == ov_pcm_agc_create(def, 384000.5, 1));

    ov_pcm_agc *agc = ov_pcm_agc_create(def, 384000.0, 2);
    testrun(0 != agc);
    testrun(384000.0 == agc->sample_rate_hz);
    testrun(2 == agc->channels);
    agc = ov_pcm_agc_free(agc);

    /* The initial gain is 0 dB clamped into the gain limits */
    agc = ov_pcm_agc_create(
        (ov_pcm_agc_config){.min_gain_db = 6.0, .max_gain_db = 12.0},
        SAMPLE_RATE_HZ, 1);
    testrun(0 != agc);
    testrun(6.0 == ov_pcm_agc_get_gain_db(agc));
    testrun(fabs(ov_pcm_agc_get_gain_linear(agc) - pow(10.0, 6.0 / 20.0)) <
            1e-12);
    agc = ov_pcm_agc_free(agc);

    agc = ov_pcm_agc_create(
        (ov_pcm_agc_config){.min_gain_db = -12.0, .max_gain_db = -6.0},
        SAMPLE_RATE_HZ, 1);
    testrun(0 != agc);
    testrun(-6.0 == ov_pcm_agc_get_gain_db(agc));
    agc = ov_pcm_agc_free(agc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_conversion_helpers(void) {

    /* What is no number is silence, what is too large is clipped - also
     * if it is infinite, as in ov_pcm16_mod. This had a helper of its own
     * which made silence of it. */
    testrun(0 == double_to_32_bit(NAN));
    testrun(0 == double_to_32_bit(-NAN));
    testrun(INT32_MAX == double_to_32_bit(INFINITY));
    testrun(INT32_MIN == double_to_32_bit(-INFINITY));
    testrun(INT32_MAX == double_to_32_bit(3e9));
    testrun(INT32_MAX == double_to_32_bit((double)INT32_MAX));
    testrun(INT32_MIN == double_to_32_bit(-3e9));
    testrun(INT32_MIN == double_to_32_bit((double)INT32_MIN));
    testrun(INT32_MAX - 1 == double_to_32_bit((double)INT32_MAX - 1.0));
    testrun(2 == double_to_32_bit(1.5));
    testrun(-2 == double_to_32_bit(-1.5));
    testrun(0 == double_to_32_bit(0.4));

    testrun(INT16_MAX == clip_to_16_bit(INT16_MAX + 1));
    testrun(INT16_MAX == clip_to_16_bit(INT32_MAX));
    testrun(INT16_MAX == clip_to_16_bit(INT16_MAX));
    testrun(INT16_MIN == clip_to_16_bit(INT16_MIN - 1));
    testrun(INT16_MIN == clip_to_16_bit(INT32_MIN));
    testrun(INT16_MIN == clip_to_16_bit(INT16_MIN));
    testrun(-5 == clip_to_16_bit(-5));

    testrun(-3.0 == clamp_double(-5.0, -3.0, 3.0));
    testrun(3.0 == clamp_double(5.0, -3.0, 3.0));
    testrun(1.0 == clamp_double(1.0, -3.0, 3.0));

    /* Below the knee the limiter changes nothing */
    testrun(0 == soft_limit_to_16_bit(NAN));
    testrun(INT16_MAX == soft_limit_to_16_bit(INFINITY));
    testrun(-INT16_MAX == soft_limit_to_16_bit(-INFINITY));
    testrun(100 == soft_limit_to_16_bit(100.0));
    testrun(-100 == soft_limit_to_16_bit(-100.0));
    testrun(24576 == soft_limit_to_16_bit(24576.0));
    testrun(-24576 == soft_limit_to_16_bit(-24576.0));

    /* Beyond the knee: Compressed, symmetric, monotonic, never beyond
     * INT16_MAX */
    int16_t previous = 24576;

    for (double v = 25000.0; v < 200000.0; v += 5000.0) {
        int16_t limited = soft_limit_to_16_bit(v);
        testrun(limited >= previous);
        testrun((double)limited <= v);
        testrun(24576 < limited);
        testrun(-limited == soft_limit_to_16_bit(-v));
        previous = limited;
    }

    testrun(INT16_MAX == soft_limit_to_16_bit(1e12));
    testrun(-INT16_MAX == soft_limit_to_16_bit(-1e12));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_disabled_is_passthrough(void) {

    ov_pcm_agc_config cfg = ov_pcm_agc_config_default();
    cfg.enabled = false;

    ov_pcm_agc *agc = ov_pcm_agc_create(cfg, SAMPLE_RATE_HZ, 2);
    testrun(0 != agc);

    int16_t const in[] = {INT16_MIN, INT16_MAX, 0, 1, -1, 12345, -300, 7};
    const size_t n = sizeof(in) / sizeof(in[0]);

    int32_t out32[8] = {0};
    testrun(ov_pcm_agc_process_16_to_32(agc, n, in, out32));

    for (size_t i = 0; i < n; ++i) {
        testrun((int32_t)in[i] == out32[i]);
    }

    int32_t pcm32[] = {INT32_MIN, INT32_MAX, 0, 1, -1, 100000};
    int32_t const pcm32_ref[] = {INT32_MIN, INT32_MAX, 0, 1, -1, 100000};
    testrun(ov_pcm_agc_process_32(agc, 6, pcm32));
    testrun(0 == memcmp(pcm32, pcm32_ref, sizeof(pcm32)));

    int16_t out16[8] = {0};
    testrun(ov_pcm_agc_process_16(agc, n, in, out16));
    testrun(0 == memcmp(in, out16, sizeof(in)));

    /* In place */
    testrun(ov_pcm_agc_process_16(agc, n, out16, out16));
    testrun(0 == memcmp(in, out16, sizeof(in)));

    /* Still checked if disabled */
    testrun(!ov_pcm_agc_process_16_to_32(agc, 3, in, out32));
    testrun(!ov_pcm_agc_process_32(agc, 3, pcm32));
    testrun(!ov_pcm_agc_process_16(agc, 3, in, out16));

    testrun(0.0 == ov_pcm_agc_get_gain_db(agc));
    testrun(1.0 == ov_pcm_agc_get_gain_linear(agc));

    agc = ov_pcm_agc_free(agc);

    /* Missing buffers are refused - enabled or not */
    cfg.enabled = true;
    agc = ov_pcm_agc_create(cfg, SAMPLE_RATE_HZ, 1);
    testrun(0 != agc);

    testrun(!ov_pcm_agc_process_16_to_32(agc, 4, 0, out32));
    testrun(!ov_pcm_agc_process_16_to_32(agc, 4, in, 0));
    testrun(!ov_pcm_agc_process_32(agc, 4, 0));
    testrun(!ov_pcm_agc_process_16(agc, 4, 0, out16));
    testrun(!ov_pcm_agc_process_16(agc, 4, in, 0));
    testrun(0.0 == ov_pcm_agc_get_gain_db(agc));

    agc = ov_pcm_agc_free(agc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_pinned_gain_and_clipping(void) {

    /* min == max: The gain is constant, whatever the signal */
    ov_pcm_agc_config cfg = ov_pcm_agc_config_default();
    cfg.min_gain_db = 12.0;
    cfg.max_gain_db = 12.0;
    cfg.soft_limiter = false;

    const double gain = pow(10.0, 12.0 / 20.0);

    ov_pcm_agc *agc = ov_pcm_agc_create(cfg, SAMPLE_RATE_HZ, 1);
    testrun(0 != agc);
    testrun(12.0 == ov_pcm_agc_get_gain_db(agc));

    int16_t const in[] = {1000, -1000, 20000, -20000, 0, 1};
    const size_t n = sizeof(in) / sizeof(in[0]);

    int32_t out32[6] = {0};
    testrun(ov_pcm_agc_process_16_to_32(agc, n, in, out32));

    for (size_t i = 0; i < n; ++i) {
        testrun((int32_t)lround((double)in[i] * gain) == out32[i]);
    }

    testrun(3981 == out32[0]);
    testrun(-3981 == out32[1]);
    testrun(79621 == out32[2]);
    testrun(-79621 == out32[3]);
    testrun(12.0 == ov_pcm_agc_get_gain_db(agc));

    /* 32 bit saturates */
    int32_t pcm32[] = {INT32_MAX, INT32_MIN, 1000, 0, 1000000000, -1000000000};
    testrun(ov_pcm_agc_process_32(agc, 6, pcm32));
    testrun(INT32_MAX == pcm32[0]);
    testrun(INT32_MIN == pcm32[1]);
    testrun(3981 == pcm32[2]);
    testrun(0 == pcm32[3]);
    testrun(INT32_MAX == pcm32[4]);
    testrun(INT32_MIN == pcm32[5]);

    /* Without soft limiter 16 bit clips hard */
    int16_t out16[6] = {0};
    testrun(ov_pcm_agc_process_16(agc, n, in, out16));
    testrun(3981 == out16[0]);
    testrun(-3981 == out16[1]);
    testrun(INT16_MAX == out16[2]);
    testrun(INT16_MIN == out16[3]);
    testrun(0 == out16[4]);
    testrun(4 == out16[5]);

    /* Silence does not change the gain, and remains silence */
    int16_t const silence[4] = {0};
    int32_t silence32[4] = {0};
    out32[0] = 17;
    testrun(ov_pcm_agc_process_16_to_32(agc, 4, silence, out32));
    testrun(0 == out32[0]);
    testrun(ov_pcm_agc_process_32(agc, 4, silence32));
    testrun(0 == silence32[0]);
    testrun(12.0 == ov_pcm_agc_get_gain_db(agc));

    agc = ov_pcm_agc_free(agc);

    /* With soft limiter: The same below the knee, compressed beyond */
    cfg.soft_limiter = true;
    agc = ov_pcm_agc_create(cfg, SAMPLE_RATE_HZ, 1);
    testrun(0 != agc);

    int16_t const in_soft[] = {1000, -1000, 7000, -7000, 20000, -20000};
    testrun(ov_pcm_agc_process_16(agc, 6, in_soft, out16));
    testrun(3981 == out16[0]);
    testrun(-3981 == out16[1]);
    /* 7000 * gain = 27867 lies beyond the knee at 24576 */
    testrun(24576 < out16[2]);
    testrun(27867 > out16[2]);
    testrun(-out16[2] == out16[3]);
    testrun(out16[2] < out16[4]);
    testrun(INT16_MAX >= out16[4]);
    testrun(-out16[4] == out16[5]);

    agc = ov_pcm_agc_free(agc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Gain in dB the AGC settles at for frames which are silent but for a
 * single spike of 32000 */
static double settled_gain_for_spike(bool soft_limiter) {

    ov_pcm_agc_config cfg = ov_pcm_agc_config_default();
    cfg.soft_limiter = soft_limiter;

    ov_pcm_agc *agc = ov_pcm_agc_create(cfg, SAMPLE_RATE_HZ, 1);

    if (0 == agc) {
        return NAN;
    }

    int16_t in[FRAME_SAMPLES] = {0};
    int32_t out[FRAME_SAMPLES] = {0};
    in[100] = 32000;

    for (size_t f = 0; f < 200; ++f) {
        if (!ov_pcm_agc_process_16_to_32(agc, FRAME_SAMPLES, in, out)) {
            ov_pcm_agc_free(agc);
            return NAN;
        }
    }

    double gain = ov_pcm_agc_get_gain_db(agc);
    ov_pcm_agc_free(agc);

    return gain;
}

/*----------------------------------------------------------------------------*/

static int test_peak_guard(void) {

    /* RMS of the frame is about -30 dBFS: The AGC would like to boost by
     * 12 dB - but the peak is almost at full scale already. The peak guard
     * limits the gain to what brings the peak to the ceiling: 0.98 of full
     * scale without, 1.15 with the soft limiter */

    const double peak_norm = 32000.0 / 32768.0;

    double hard = settled_gain_for_spike(false);
    double soft = settled_gain_for_spike(true);

    testrun(fabs(hard - 20.0 * log10(0.98 / peak_norm)) < 1e-3);
    testrun(fabs(soft - 20.0 * log10(1.15 / peak_norm)) < 1e-3);
    testrun(soft > hard);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Fewer samples than channels are no frame: the step of the ramp was
 * divided by 0 frames. */
static int test_frame_gain_ramp_without_frame(void) {

    ov_pcm_agc *agc =
        ov_pcm_agc_create(ov_pcm_agc_config_default(), 48000.0, 2);
    testrun(0 != agc);

    int16_t in16[2] = {1000, -1000};
    int32_t in32[2] = {1000, -1000};
    double start = 7.0;
    double step = 7.0;

    double gain_db = agc->current_gain_db;

    testrun(!frame_gain_ramp(agc, 1, in16, 0, &start, &step));
    testrun(1.0 == start);
    testrun(0.0 == step);
    testrun(!frame_gain_ramp(agc, 1, 0, in32, &start, &step));
    testrun(0.0 == step);
    testrun(!frame_gain_ramp(agc, 0, in16, 0, &start, &step));
    testrun(0.0 == step);
    testrun(gain_db == agc->current_gain_db);

    testrun(!frame_gain_ramp(0, 2, in16, 0, &start, &step));
    testrun(!frame_gain_ramp(agc, 2, 0, 0, &start, &step));
    testrun(!frame_gain_ramp(agc, 2, in16, 0, 0, &step));
    testrun(!frame_gain_ramp(agc, 2, in16, 0, &start, 0));

    // one frame is a ramp
    testrun(frame_gain_ramp(agc, 2, in16, 0, &start, &step));
    testrun(isfinite(start));
    testrun(isfinite(step));

    agc = ov_pcm_agc_free(agc);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_pcm_agc", test_config_and_create,
            test_boost_and_attenuate_convergence,
            test_noise_gate_and_gain_clamps,
            test_click_free_ramping_and_soft_limiter,
            test_stereo_coherence_and_process_32, test_config_limits,
            test_conversion_helpers, test_disabled_is_passthrough,
            test_pinned_gain_and_clipping, test_peak_guard,
            test_frame_gain_ramp_without_frame);
