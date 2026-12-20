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
        @file           fuzz_pcm16s.c
        @brief          ASan+UBSan fuzzer for ov_pcm16s DSP & polyphase resampler.

        ------------------------------------------------------------------------
*/

#include <ov_log/ov_log.h>
#include <ov_pcm16s/ov_pcm16_mod.h>
#include <ov_pcm16s/ov_pcm_agc.h>
#include <ov_pcm16s/ov_pcm_resampler.h>

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static bool muted = false;
    if (!muted) {
        ov_log_mute();
        muted = true;
    }

    if (!data || size < 12)
        return 0;

    static const double rates[] = {8000.0,  11025.0, 16000.0, 22050.0,
                                   24000.0, 44100.0, 48000.0, 48001.3};
    double in_rate = rates[data[0] % 8];
    double out_rate = rates[data[1] % 8];

    double scale = 1.0;
    memcpy(&scale, data + 2, sizeof(double));

    const uint8_t *payload = data + 10;
    size_t n = (size - 10) / sizeof(int16_t);
    if (0 == n)
        return 0;
    if (n > 256)
        n = 256;

    int16_t in[256] = {0};
    int16_t out[512] = {0};
    int32_t acc[256] = {0};
    memcpy(in, payload, n * sizeof(int16_t));

    ov_vad_parameters vad = {0};
    int16_t max_amp = 0;

    (void)ov_pcm_16_get_audio_params(n, in, &vad, &max_amp);
    (void)ov_pcm_16_scale_to_32_bare(n, in, acc, scale);
    (void)ov_pcm_16_fade_to_32(n, in, acc, scale, scale * 0.5);
    (void)ov_pcm_16_scale_to_32(n, in, acc, scale, &vad, &max_amp);
    (void)ov_pcm_32_scale(n, acc, scale);
    (void)ov_pcm_32_normalize_to(n, acc, 16384);
    (void)ov_pcm_32_add(n, acc, acc);
    (void)ov_pcm_32_subtract(n, acc, acc);
    (void)ov_pcm_32_get_vad_parameters(n, acc, &vad);
    (void)ov_pcm_vad_detected(16000.0, vad,
                              (ov_vad_config){.zero_crossings_rate_threshold_hertz = 500.0,
                                              .powerlevel_density_threshold_db = -30.0});
    (void)ov_pcm_32_clip_to_16(n, acc, out);
    (void)ov_pcm_32_compress_to_16(n, acc, out);

    ov_pcm_16_resampler *r = ov_pcm_16_resampler_create(in_rate, out_rate);
    if (r) {
        size_t half = n / 2;
        if (half > 0) {
            (void)ov_pcm_16_resample(r, in, half, out, 512);
            (void)ov_pcm_16_resample(r, in + half, n - half, out, 512);
        } else {
            (void)ov_pcm_16_resample(r, in, n, out, 512);
        }
        (void)ov_pcm_16_resample_uncached(r, in, n, out, 512);
        ov_pcm_16_resampler_free(r);
    }

    /* Fuzz AGC config validation + mono/stereo processing */
    ov_pcm_agc_config raw_agc_cfg = {
        .enabled = true,
        .target_level_dbfs = scale,
        .min_gain_db = -((double)(data[0] % 40)),
        .max_gain_db = (double)(data[1] % 40),
        .noise_gate_dbfs = -((double)(data[0] % 90) + 1.0),
        .attack_ms = (double)(data[1] % 50),
        .release_ms = (double)(data[0] % 200),
        .soft_limiter = (0 != (data[0] & 1)),
    };
    ov_pcm_agc *agc_raw = ov_pcm_agc_create(raw_agc_cfg, in_rate, (data[1] & 1) ? 2 : 1);
    if (agc_raw) {
        (void)ov_pcm_agc_process_16_to_32(agc_raw, n, in, acc);
        (void)ov_pcm_agc_process_32(agc_raw, n, acc);
        (void)ov_pcm_agc_process_16(agc_raw, n, in, out);
        ov_pcm_agc_free(agc_raw);
    }

    uint8_t agc_ch = (data[1] & 1) ? 2 : 1;
    size_t agc_n = n - (n % agc_ch);
    ov_pcm_agc_config def_agc = ov_pcm_agc_config_default();
    def_agc.soft_limiter = (0 != (data[0] & 1));
    ov_pcm_agc *agc = ov_pcm_agc_create(def_agc, in_rate, agc_ch);
    if (agc && (agc_n > 0)) {
        (void)ov_pcm_agc_process_16_to_32(agc, agc_n, in, acc);
        (void)ov_pcm_agc_process_32(agc, agc_n, acc);
        (void)ov_pcm_agc_process_16(agc, agc_n, in, out);
        (void)ov_pcm_agc_process_16(agc, agc_n, out, out);
    }
    ov_pcm_agc_free(agc);

    return 0;
}
