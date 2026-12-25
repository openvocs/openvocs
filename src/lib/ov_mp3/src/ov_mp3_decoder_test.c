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

     \file               ov_mp3_decoder_test.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "ov_mp3_decoder.c"

#include "../include/ov_mp3_encoder.h"
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

#define MAX_FRAMES 20
#define SAMPLES OV_MP3_MAX_FRAME_SAMPLES

typedef uint8_t frames[MAX_FRAMES][OV_MP3_MAX_FRAME_OCTETS];

/* Frames of a sine at 48000 Hz, the right channel is silent
 * @return octets of each frame, 0 in case of an error */
static size_t encode_sine(frames out, uint8_t channels, uint16_t kbps) {

    const size_t octets = ov_mp3_frame_octets(48000, kbps);
    ov_mp3_encoder *encoder = ov_mp3_encoder_create(
        (ov_mp3_encoder_config){.sample_rate_hertz = 48000,
                                .channels = channels,
                                .bitrate_kbps = kbps});

    size_t num = 0;

    for (size_t i = 0; (0 != encoder) && (num < MAX_FRAMES) && (i < 100); ++i) {

        int16_t pcm[SAMPLES * 2] = {0};
        size_t written = 0;

        for (size_t k = 0; k < SAMPLES; ++k) {
            pcm[k * channels] =
                (int16_t)(8000 * sin(2 * OV_MP3_PI * 440 *
                                     (double)(i * SAMPLES + k) / 48000));
        }

        if (!ov_mp3_encoder_encode(encoder, pcm, SAMPLES, out[num],
                                   OV_MP3_MAX_FRAME_OCTETS, &written)) {
            break;
        }

        num += (0 < written) ? 1 : 0;
    }

    ov_mp3_encoder_free(encoder);
    return (MAX_FRAMES == num) ? octets : 0;
}

/*----------------------------------------------------------------------------*/

static double rms(int16_t const *pcm, size_t samples, size_t step) {

    double sum = 0;

    for (size_t i = 0; i < samples; ++i) {
        sum += (double)pcm[i * step] * pcm[i * step];
    }

    return sqrt(sum / (double)samples);
}

/*----------------------------------------------------------------------------*/

static int test_ov_mp3_decoder_decode(void) {

    static frames data;
    const size_t octets = encode_sine(data, 1, 64);
    testrun(192 == octets);

    ov_mp3_decoder *decoder = ov_mp3_decoder_create();
    testrun(decoder);
    int16_t pcm[2 * SAMPLES] = {0};

    testrun(0 == ov_mp3_decoder_decode(0, data[0], octets, pcm, SAMPLES));
    testrun(0 == ov_mp3_decoder_decode(decoder, 0, octets, pcm, SAMPLES));
    testrun(0 == ov_mp3_decoder_decode(decoder, data[0], 191, pcm, SAMPLES));
    testrun(0 == ov_mp3_decoder_decode(decoder, data[0], octets, 0, SAMPLES));
    testrun(0 ==
            ov_mp3_decoder_decode(decoder, data[0], octets, pcm, SAMPLES - 1));

    for (size_t i = 0; i < MAX_FRAMES; ++i) {
        testrun(SAMPLES ==
                ov_mp3_decoder_decode(decoder, data[i], octets, pcm, SAMPLES));
        testrun((i < 2) || (5000 < rms(pcm, SAMPLES, 1)));
        testrun((i < 2) || (6200 > rms(pcm, SAMPLES, 1)));
    }

    /* another format starts from silence */
    const size_t stereo = encode_sine(data, 2, 128);
    testrun(384 == stereo);
    testrun(0 == ov_mp3_decoder_decode(decoder, data[0], stereo, pcm, SAMPLES));

    for (size_t i = 0; i < MAX_FRAMES; ++i) {
        testrun(SAMPLES == ov_mp3_decoder_decode(decoder, data[i], stereo, pcm,
                                                 2 * SAMPLES));
        testrun((i < 2) || (5000 < rms(pcm, SAMPLES, 2)));
        testrun(200 > rms(pcm + 1, SAMPLES, 2));
    }

    testrun(0 == ov_mp3_decoder_free(decoder));
    testrun(0 == ov_mp3_decoder_free(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_mp3_decoder_conceal(void) {

    static frames data;
    const size_t octets = encode_sine(data, 1, 64);
    testrun(0 < octets);

    ov_mp3_decoder *decoder = ov_mp3_decoder_create();
    int16_t pcm[SAMPLES] = {0};

    testrun(0 == ov_mp3_decoder_conceal(0, pcm, SAMPLES));
    testrun(0 == ov_mp3_decoder_conceal(decoder, 0, SAMPLES));
    /* nothing yet */
    testrun(0 == ov_mp3_decoder_conceal(decoder, pcm, SAMPLES));

    for (size_t i = 0; i < 10; ++i) {
        testrun(SAMPLES ==
                ov_mp3_decoder_decode(decoder, data[i], octets, pcm, SAMPLES));
    }

    testrun(0 == ov_mp3_decoder_conceal(decoder, pcm, SAMPLES - 1));
    testrun(SAMPLES == ov_mp3_decoder_conceal(decoder, pcm, SAMPLES));
    testrun(1000 < rms(pcm, 400, 1));
    testrun(1 > rms(pcm + 1060, SAMPLES - 1060, 1));
    testrun(SAMPLES == ov_mp3_decoder_conceal(decoder, pcm, SAMPLES));
    testrun(1 > rms(pcm, SAMPLES, 1));

    ov_mp3_decoder_free(decoder);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Main data which start within the frame before */
static int test_reservoir(void) {

    static frames data;
    const size_t octets = encode_sine(data, 1, 64);
    testrun(192 == octets);

    const size_t header = OV_MP3_HEADER_OCTETS + 17;
    const size_t early = 100;

    /* 128 kbit/s, silent, and the first main data of the next one at its end */
    uint8_t before[384] = {0xff, 0xfb, 0x94, 0xc0};
    memcpy(before + sizeof(before) - early, data[5] + header, early);

    uint8_t after[192] = {0};
    memcpy(after, data[5], header);
    memcpy(after + header, data[5] + header + early, octets - header - early);
    after[4] = (uint8_t)(early >> 1);
    after[5] = (uint8_t)(after[5] | ((early & 1) << 7));

    ov_mp3_decoder *decoder = ov_mp3_decoder_create();
    ov_mp3_decoder *other = ov_mp3_decoder_create();
    int16_t pcm[SAMPLES] = {0};
    int16_t expected[SAMPLES] = {0};

    testrun(SAMPLES == ov_mp3_decoder_decode(decoder, before, sizeof(before),
                                             pcm, SAMPLES));
    testrun(1 > rms(pcm, SAMPLES, 1));
    testrun(SAMPLES ==
            ov_mp3_decoder_decode(decoder, after, sizeof(after), pcm, SAMPLES));
    testrun(SAMPLES ==
            ov_mp3_decoder_decode(other, data[5], octets, expected, SAMPLES));
    testrun(1000 < rms(pcm, SAMPLES, 1));
    testrun(0 == memcmp(pcm, expected, sizeof(pcm)));

    /* it got lost: silence instead of garbage */
    testrun(SAMPLES == ov_mp3_decoder_conceal(decoder, pcm, SAMPLES));
    testrun(SAMPLES ==
            ov_mp3_decoder_decode(decoder, after, sizeof(after), pcm, SAMPLES));
    testrun(1 > rms(pcm, SAMPLES, 1));

    ov_mp3_decoder_free(decoder);
    ov_mp3_decoder_free(other);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The right channel has nothing but the position 0: all of it is right */
static int test_intensity(void) {

    static frames data;
    const size_t octets = encode_sine(data, 2, 128);
    testrun(0 < octets);

    ov_mp3_decoder *decoder = ov_mp3_decoder_create();
    int16_t pcm[2 * SAMPLES] = {0};

    for (size_t i = 0; i < MAX_FRAMES; ++i) {

        testrun(0x40 == data[i][3]);
        data[i][3] = 0x50;

        testrun(SAMPLES == ov_mp3_decoder_decode(decoder, data[i], octets, pcm,
                                                 2 * SAMPLES));
        testrun(1 > rms(pcm, SAMPLES, 2));
        testrun((i < 2) || (5000 < rms(pcm + 1, SAMPLES, 2)));
    }

    ov_mp3_decoder_free(decoder);

    /* MPEG 1: the sum is 1. MPEG 2: one of both is not changed. */
    const granule_info info = {.scalefac_compress = 1};
    float gains[2] = {0};

    for (uint8_t position = 0; position < 7; ++position) {
        intensity_gains(&(frame_format){.version = OV_MP3_VERSION_1}, &info,
                        position, gains);
        testrun(1e-6f > fabsf(gains[0] + gains[1] - 1));
        testrun((3 != position) || (1e-6f > fabsf(gains[0] - 0.5f)));
    }

    intensity_gains(&(frame_format){.version = OV_MP3_VERSION_2}, &info, 1,
                    gains);
    testrun(1e-6f > fabsf(gains[0] - SQRT_1_2));
    testrun(1e-6f > fabsf(gains[1] - 1));
    intensity_gains(&(frame_format){.version = OV_MP3_VERSION_2}, &info, 4,
                    gains);
    testrun(1e-6f > fabsf(gains[0] - 1));
    testrun(1e-6f > fabsf(gains[1] - 0.5f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Anything behind a valid header, for each kind of frame: no error but noise,
 * and what comes after it is decoded as ever */
static int test_damaged(void) {

    static frames data;
    const size_t octets = encode_sine(data, 1, 64);
    testrun(0 < octets);

    ov_mp3_decoder *decoder = ov_mp3_decoder_create();
    ov_mp3_decoder *other = ov_mp3_decoder_create();
    uint32_t random = 1;

    int16_t pcm[2 * SAMPLES] = {0};
    int16_t expected[2 * SAMPLES] = {0};

    for (size_t i = 0; i < 20000; ++i) {

        uint8_t frame[OV_MP3_MAX_FRAME_OCTETS] = {0};

        for (size_t k = 0; k < sizeof(frame); ++k) {
            random = random * 1103515245u + 12345u;
            frame[k] = (uint8_t)(random >> 16);
        }

        frame[0] = 0xff;
        frame[1] = (uint8_t)((frame[1] & 0x19) | 0xe2);

        /* (some start with data they have themselves) */
        if (0 == i % 2) {
            frame[4] = 0;
            frame[5] &= 0x7f;
        }

        ov_mp3_frame header = {0};
        const bool valid = ov_mp3_frame_parse(frame, sizeof(frame), &header);

        testrun((valid ? header.samples : 0) ==
                ov_mp3_decoder_decode(decoder, frame, sizeof(frame), pcm,
                                      2 * SAMPLES));
    }

    for (size_t i = 0; i < MAX_FRAMES; ++i) {
        testrun(SAMPLES ==
                ov_mp3_decoder_decode(decoder, data[i], octets, pcm, SAMPLES));
        testrun(SAMPLES == ov_mp3_decoder_decode(other, data[i], octets,
                                                 expected, SAMPLES));
    }

    testrun(0 == memcmp(pcm, expected, SAMPLES * sizeof(int16_t)));

    ov_mp3_decoder_free(decoder);
    ov_mp3_decoder_free(other);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* MPEG 2.5 at 8000 Hz with mixed blocks splits region 0 at line 36 (3 long
 * bands of 12), whereas pure short blocks split at line 72 (9 * 8). */
static int test_mixed_block_8khz(void) {

    ov_mp3_decoder *decoder = ov_mp3_decoder_create();
    testrun(decoder);
    ov_mp3_decoder_free(decoder);

    const size_t rate_8k = ov_mp3_rate_find(8000);
    testrun(rate_8k < OV_MP3_NUM_RATES);

    ov_mp3_bands bands;
    ov_mp3_bands_get(&bands, rate_8k, true, true);
    testrun(3 == bands.num_long);
    testrun(36 == bands.start[bands.num_long]);

    uint8_t bits[64] = {0};
    int32_t values[OV_MP3_GRANULE] = {0};

    granule_info info = {
        .big_values = 40,
        .window_switching = true,
        .block = OV_MP3_BLOCK_SHORT,
        .mixed = true,
        .table_select = {0, 1, 0},
    };

    bit_reader reader = {.data = bits, .position = 0, .end = sizeof(bits) * 8};
    testrun(read_values(&reader, &info, rate_8k, &bands, reader.end, values));

    for (size_t i = 0; i < 36; ++i) {
        testrun(0 == values[i]);
    }
    for (size_t i = 36; i < 80; ++i) {
        testrun(1 == values[i]);
    }

    /* Pure short block at 8000 Hz still splits region 0 at 9 * 8 = 72 */
    ov_mp3_bands_get(&bands, rate_8k, true, false);
    info.mixed = false;
    reader = (bit_reader){.data = bits, .position = 0, .end = sizeof(bits) * 8};
    testrun(read_values(&reader, &info, rate_8k, &bands, reader.end, values));

    for (size_t i = 0; i < 72; ++i) {
        testrun(0 == values[i]);
    }
    for (size_t i = 72; i < 80; ++i) {
        testrun(1 == values[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The trees of the books fit and are prefix free; add_tree refuses a tree
 * beyond MAX_NODES or with a prefix, read_code a code missing in a tree */
static int test_trees(void) {

    ov_mp3_decoder *decoder = ov_mp3_decoder_create();
    testrun(decoder);
    testrun(g_trees_ok);
    testrun(0 < g_nodes_used);
    testrun(MAX_NODES >= g_nodes_used);

    // (the nodes behind the ones used, cleared again)
    int16_t saved[MAX_NODES][2];
    memcpy(saved, g_nodes, sizeof(saved));

    // a tree which is not complete: '0' only
    ov_mp3_code const half[] = {{.bits = 1, .code = 0}};
    int16_t used = g_nodes_used;
    int16_t tree = add_tree(half, 1, &used);
    testrun(tree == g_nodes_used);
    testrun(used == g_nodes_used + 1);

    size_t keep = g_trees[0];
    g_trees[0] = tree;

    uint8_t zeros[1] = {0x00};
    uint8_t ones[1] = {0xff};
    size_t code = 99;

    bit_reader reader = {.data = zeros, .end = 8};
    testrun(read_code(&reader, 0, &code));
    testrun(0 == code);

    reader = (bit_reader){.data = ones, .end = 8};
    testrun(!read_code(&reader, 0, &code));

    g_trees[0] = (int16_t)keep;
    memcpy(g_nodes, saved, sizeof(saved));

    // a prefix of another code, and the same code twice
    ov_mp3_code const prefix[] = {{.bits = 1, .code = 0},
                                  {.bits = 2, .code = 1}};
    used = g_nodes_used;
    testrun(-1 == add_tree(prefix, 2, &used));
    memcpy(g_nodes, saved, sizeof(saved));

    ov_mp3_code const twice[] = {{.bits = 2, .code = 1},
                                 {.bits = 2, .code = 1}};
    used = g_nodes_used;
    testrun(-1 == add_tree(twice, 2, &used));
    memcpy(g_nodes, saved, sizeof(saved));

    // beyond MAX_NODES: a code of 3 bits needs 3 nodes
    ov_mp3_code const deep[] = {{.bits = 3, .code = 5}};
    used = MAX_NODES - 2;
    testrun(-1 == add_tree(deep, 1, &used));
    testrun(MAX_NODES >= used);
    used = MAX_NODES;
    testrun(-1 == add_tree(deep, 1, &used));
    memcpy(g_nodes, saved, sizeof(saved));

    ov_mp3_decoder_free(decoder);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_mp3_decoder_decode);
    testrun_test(test_ov_mp3_decoder_conceal);
    testrun_test(test_reservoir);
    testrun_test(test_intensity);
    testrun_test(test_damaged);
    testrun_test(test_mixed_block_8khz);
    testrun_test(test_trees);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
