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
#include "fuzz.h"

#include <ov_mp3/ov_mp3_decoder.h>
#include <ov_mp3/ov_mp3_encoder.h>
#include <ov_mp3/ov_mp3_frame.h>

/* Pre-built valid 4-byte MP3 frame headers spanning MPEG 1 stereo (48/44.1 kHz),
 * MPEG 2 (24/16 kHz mono & joint stereo), and MPEG 2.5 (8 kHz mono/stereo). */
static const uint8_t HEADERS[][4] = {
    {0xff, 0xfb, 0x94, 0x64}, /* MPEG 1, 48 kHz, 128 kbps, joint stereo (MS+IS) */
    {0xff, 0xfb, 0x90, 0x44}, /* MPEG 1, 44.1 kHz, 128 kbps, joint stereo */
    {0xff, 0xfb, 0x54, 0xc4}, /* MPEG 1, 48 kHz, 64 kbps, mono */
    {0xff, 0xf3, 0x64, 0x74}, /* MPEG 2, 24 kHz, 48 kbps, joint stereo (MS+IS) */
    {0xff, 0xf3, 0x48, 0xc4}, /* MPEG 2, 16 kHz, 32 kbps, mono */
    {0xff, 0xe3, 0x48, 0x74}, /* MPEG 2.5, 8 kHz, 32 kbps, joint stereo */
    {0xff, 0xe3, 0x18, 0xc4}, /* MPEG 2.5, 8 kHz, 8 kbit/s, mono */
};

static const size_t NUM_HEADERS = sizeof(HEADERS) / sizeof(HEADERS[0]);

static ov_mp3_decoder *g_decoder = 0;

static void init_env(void) {

    if (0 != g_decoder)
        return;

    fuzz_setup();
    g_decoder = ov_mp3_decoder_create();
    FUZZ_CHECK(0 != g_decoder);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static int16_t pcm[OV_MP3_MAX_FRAME_SAMPLES * OV_MP3_MAX_CHANNELS];

    init_env();

    uint8_t *copy = fuzz_copy(data, size);

    /* 1. Direct frame header parse & non-clobber invariant on failure */
    ov_mp3_frame parsed = {.sample_rate_hertz = 0xdeadbeef, .octets = 0x1234};
    if (ov_mp3_frame_parse(copy, size, &parsed)) {
        FUZZ_CHECK(parsed.octets >= OV_MP3_HEADER_OCTETS);
        FUZZ_CHECK(parsed.octets <= size);
        FUZZ_CHECK((1 == parsed.channels) || (2 == parsed.channels));
        FUZZ_CHECK((576 == parsed.samples) || (1152 == parsed.samples));
    } else {
        FUZZ_CHECK(0xdeadbeef == parsed.sample_rate_hertz);
        FUZZ_CHECK(0x1234 == parsed.octets);
    }

    /* 2. Direct raw decode (tests arbitrary header bytes and multi-frame walk) */
    size_t pos = 0;
    size_t decoded_frames = 0;

    while ((pos < size) && (decoded_frames < 8)) {

        ov_mp3_frame hdr = {0};
        if (ov_mp3_frame_parse(copy + pos, size - pos, &hdr)) {
            size_t cap = hdr.samples * hdr.channels;
            size_t got = ov_mp3_decoder_decode(g_decoder, copy + pos,
                                               size - pos, pcm, cap);
            FUZZ_CHECK(got == hdr.samples);
            pos += hdr.octets;
            ++decoded_frames;
        } else {
            FUZZ_CHECK(0 == ov_mp3_decoder_decode(g_decoder, copy + pos,
                                                  size - pos, pcm,
                                                  sizeof(pcm) / sizeof(pcm[0])));
            break;
        }
    }

    /* 3. Guided multi-frame decode with valid headers across MPEG 1 / 2 / 2.5
     *    (including mid-stream rate/channel switches, bit reservoir, and
     *    mixed-block 8 kHz frames) + concealment. */
    if (size >= 8) {

        ov_mp3_decoder *fresh = ov_mp3_decoder_create();
        FUZZ_CHECK(0 != fresh);

        uint8_t frame_buf[OV_MP3_MAX_FRAME_OCTETS];
        size_t offset = 1;
        size_t mode_idx = data[0] % NUM_HEADERS;

        for (size_t f = 0; (f < 4) && (offset < size); ++f) {

            /* Allow mid-stream rate/channel switches driven by input bytes */
            if (0 != (data[0] & (1u << (f + 4)))) {
                mode_idx = (mode_idx + 1 + (copy[offset] % (NUM_HEADERS - 1))) %
                           NUM_HEADERS;
            }

            memset(frame_buf, 0, sizeof(frame_buf));
            memcpy(frame_buf, HEADERS[mode_idx], 4);

            ov_mp3_frame hdr = {0};
            FUZZ_CHECK(ov_mp3_frame_parse(frame_buf, sizeof(frame_buf), &hdr));

            size_t payload = hdr.octets - 4;
            size_t avail = size - offset;
            size_t take = (avail < payload) ? avail : payload;
            memcpy(frame_buf + 4, copy + offset, take);
            offset += take;

            size_t got = ov_mp3_decoder_decode(fresh, frame_buf, hdr.octets,
                                               pcm, hdr.samples * hdr.channels);
            FUZZ_CHECK(got == hdr.samples);

            /* Interleave concealment to exercise reservoir reset + fadeout */
            if (0 == ((data[0] + f) % 3)) {
                size_t c = ov_mp3_decoder_conceal(fresh, pcm,
                                                  hdr.samples * hdr.channels);
                FUZZ_CHECK(c == hdr.samples);
            }
        }

        ov_mp3_decoder_free(fresh);
    }

    /* 4. Direct encoder -> decoder roundtrip across rates (8 kHz, 44.1 kHz
     *    stereo, 48 kHz mono) to fuzz quantizer/LARGE_STEP/transform paths. */
    if (size >= 64) {

        static const ov_mp3_encoder_config configs[] = {
            {.sample_rate_hertz = 48000, .channels = 1, .bitrate_kbps = 64},
            {.sample_rate_hertz = 44100, .channels = 2, .bitrate_kbps = 128},
            {.sample_rate_hertz = 8000, .channels = 1, .bitrate_kbps = 24},
        };

        const ov_mp3_encoder_config cfg =
            configs[data[0] % (sizeof(configs) / sizeof(configs[0]))];

        ov_mp3_encoder *enc = ov_mp3_encoder_create(cfg);
        FUZZ_CHECK(0 != enc);

        const size_t samples_per_frame =
            ov_mp3_frame_samples(cfg.sample_rate_hertz);
        const size_t max_samples = samples_per_frame;
        size_t in_samples = (size - 1) / (sizeof(int16_t) * cfg.channels);
        if (in_samples > max_samples) {
            in_samples = max_samples;
        }

        int16_t in_pcm[OV_MP3_MAX_FRAME_SAMPLES * OV_MP3_MAX_CHANNELS] = {0};
        if (in_samples > 0) {
            memcpy(in_pcm, copy + 1,
                   in_samples * cfg.channels * sizeof(int16_t));
        }

        uint8_t out_mp3[2 * OV_MP3_MAX_FRAME_OCTETS] = {0};
        size_t octets = 0;

        /* Feed twice to flush at least one complete encoded frame */
        for (size_t k = 0; (k < 2) && (in_samples > 0); ++k) {
            FUZZ_CHECK(ov_mp3_encoder_encode(enc, in_pcm, in_samples, out_mp3,
                                             sizeof(out_mp3), &octets));
            if (octets > 0) {
                ov_mp3_frame hdr = {0};
                FUZZ_CHECK(ov_mp3_frame_parse(out_mp3, octets, &hdr));
                FUZZ_CHECK(hdr.samples ==
                           ov_mp3_decoder_decode(g_decoder, out_mp3, octets,
                                                 pcm,
                                                 hdr.samples * hdr.channels));
            }
        }

        ov_mp3_encoder_free(enc);
    }

    free(copy);
    return 0;
}
