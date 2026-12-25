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
        @file           fuzz_pcm_gen.c
        @brief          ASan+UBSan fuzzer for ov_pcm_gen (sinusoids, white noise,
                        file replay, codec decoding and resampling).

        ------------------------------------------------------------------------
*/

#include <ov_base/ov_buffer.h>
#include <ov_codec/ov_codec_g711.h>
#include <ov_codec/ov_codec_pcm16_signed.h>
#include <ov_log/ov_log.h>
#include <ov_pcm_gen/ov_pcm_gen.h>
#include <ov_value/ov_value.h>

#include <fcntl.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_tmp_path[128] = {0};

static void cleanup_tmp_file(void) {
    if (g_tmp_path[0])
        unlink(g_tmp_path);
}

static bool write_tmp_payload(const uint8_t *buf, size_t len) {
    if (!g_tmp_path[0]) {
        snprintf(g_tmp_path, sizeof(g_tmp_path), "/tmp/ov_fuzz_pcm_gen_%ld.bin",
                 (long)getpid());
        atexit(cleanup_tmp_file);
    }

    int fd = open(g_tmp_path, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;

    size_t done = 0;
    while (done < len) {
        ssize_t w = write(fd, buf + done, len - done);
        if (w <= 0) {
            close(fd);
            return false;
        }
        done += (size_t)w;
    }

    close(fd);
    return true;
}

static uint32_t read_u32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* The frame of `gen` is as long as ov_pcm_gen.h promises: round(frame
 * length * rate) samples of 16 bit. Anything else is a defect: abort, the
 * fuzzer reports it. */
static void check_frame(ov_pcm_gen *gen, ov_pcm_gen_config cfg) {

    const double expected_samples =
        round((double)cfg.frame_length_usecs * cfg.sample_rate_hertz /
              1000000.0);

    ov_buffer *b = ov_pcm_gen_generate_frame(gen);

    if ((0 == b) || (0 == b->start) || (1 > expected_samples) ||
        (1920000.0 < expected_samples) ||
        ((size_t)expected_samples * sizeof(int16_t) != b->length)) {
        fprintf(stderr, "frame of %zu octets, %f samples expected\n",
                b ? b->length : 0, expected_samples);
        abort();
    }

    ov_buffer_free(b);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static bool muted = false;
    if (!muted) {
        ov_log_mute();
        muted = true;
    }

    if (!data || size < 16)
        return 0;

    /* Usual rates and frame lengths, or any - up to beyond the limit of
     * 1920000 samples a frame, and down to frames of no sample at all */
    static const double rates[] = {8000.0, 16000.0, 24000.0, 48000.0};
    double rate = rates[data[0] & 3];
    if (data[0] & 8) {
        rate = (double)(read_u32(data + 12) % 250000) +
               (double)data[3] / 256.0;
    }

    uint64_t frame_usec = (uint64_t)((data[1] % 40) + 1) * 1000ULL;
    if (data[0] & 16) {
        frame_usec = read_u32(data + 4) % 12000000;
    }

    ov_pcm_gen_config cfg = {
        .sample_rate_hertz = rate,
        .frame_length_usecs = frame_usec,
    };

    /* 1. Sinusoid generator with arbitrary/edge-case double parameters */
    double freq = 440.0;
    double wobble_period = 0.0;
    if (size >= 24) {
        memcpy(&freq, data + 2, sizeof(double));
        memcpy(&wobble_period, data + 10, sizeof(double));
    }

    /* The displacement of the wobble: small, or any double (with flag 32,
     * of the octets the payload of 3. starts with as well) */
    double disp = (double)(data[1] % 200);
    if ((data[0] & 32) && (size >= 24)) {
        memcpy(&disp, data + 16, sizeof(double));
    }

    ov_pcm_gen_sinusoids sin_cfg = {
        .frequency_hertz = freq,
        .wobble.period_secs = wobble_period,
        .wobble.frequency_disp_hertz = disp,
    };

    ov_pcm_gen *gen = ov_pcm_gen_create(OV_SINUSOIDS, cfg, &sin_cfg);
    if (gen) {
        for (int i = 0; i < 3; i++) {
            check_frame(gen, cfg);
        }
        ov_pcm_gen_free(gen);
    }

    /* 2. White-noise generator with fuzzed amplitude */
    uint16_t amp = (uint16_t)(((uint16_t)data[2] << 8) | data[3]);
    ov_pcm_gen_white_noise wn_cfg = {.max_amplitude = amp};
    gen = ov_pcm_gen_create(OV_WHITE_NOISE, cfg, &wn_cfg);
    if (gen) {
        check_frame(gen, cfg);
        ov_pcm_gen_free(gen);
    }

    /* 3. File-replay generator: raw PCM16 big-endian & G.711 codec + resample */
    const uint8_t *payload = data + 16;
    size_t plen = size - 16;
    if (plen > 2048)
        plen = 2048;

    if (write_tmp_payload(payload, plen)) {
        ov_pcm_gen_from_file fcfg = {
            .file_name = g_tmp_path,
            .codec_config = NULL,
        };
        gen = ov_pcm_gen_create(OV_FROM_FILE, cfg, &fcfg);
        if (gen) {
            for (int i = 0; i < 3; i++) {
                check_frame(gen, cfg);
            }
            ov_pcm_gen_free(gen);
        }

        char codec_json[128] = {0};
        snprintf(codec_json, sizeof(codec_json), "{\"codec\":\"%s\"}",
                 (data[0] & 4) ? ov_codec_g711_id()
                               : ov_codec_pcm16_signed_id());
        ov_value *ccfg = ov_value_json_decode(codec_json);
        if (ccfg) {
            fcfg.codec_config = ccfg;
            gen = ov_pcm_gen_create(OV_FROM_FILE, cfg, &fcfg);
            if (gen) {
                check_frame(gen, cfg);
                ov_pcm_gen_free(gen);
            }
            ov_value_free(ccfg);
        }
    }

    return 0;
}
