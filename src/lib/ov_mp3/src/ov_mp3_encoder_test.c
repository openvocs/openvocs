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

     \file               ov_mp3_encoder_test.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "ov_mp3_encoder.c"

#include "../include/ov_mp3_decoder.h"
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

#define DELAY 1057
#define MAX_SAMPLES 24000

/* A sine which changes its pitch, with attacks. Right is something else. */
static void create_signal(int16_t *pcm, size_t samples, size_t channels,
                          double rate) {

    for (size_t i = 0; i < samples; ++i) {

        const double t = (double)i / rate;
        const double fade = exp(-12 * fmod(t, 0.17));

        pcm[i * channels] =
            (int16_t)(9000 * fade *
                      sin(2 * OV_MP3_PI * 500 * (t + 0.3 * t * t)));

        if (1 < channels) {
            pcm[i * channels + 1] =
                (int16_t)(5000 * sin(2 * OV_MP3_PI * 310 * t));
        }
    }
}

/*----------------------------------------------------------------------------*/

/* Distance of the error of a channel in dB */
static double distance(int16_t const *in, int16_t const *out, size_t samples,
                       size_t channels) {

    double signal = 0;
    double error = 0;

    for (size_t i = 0; i + DELAY < samples; ++i) {
        const double difference =
            in[i * channels] - out[(i + DELAY) * channels];
        signal += (double)in[i * channels] * in[i * channels];
        error += difference * difference;
    }

    return 10 * log10(signal / (error + 1));
}

/*----------------------------------------------------------------------------*/

static int test_ov_mp3_encoder_create(void) {

    ov_mp3_encoder_config config = {
        .sample_rate_hertz = 48000, .channels = 1, .bitrate_kbps = 64};

    testrun(ov_mp3_encoder_config_valid(config));
    ov_mp3_encoder *encoder = ov_mp3_encoder_create(config);
    testrun(encoder);
    testrun(0 == ov_mp3_encoder_free(encoder));
    testrun(0 == ov_mp3_encoder_free(0));

    config.channels = 0;
    testrun(0 == ov_mp3_encoder_create(config));
    config.channels = 3;
    testrun(0 == ov_mp3_encoder_create(config));
    config.channels = 2;
    config.bitrate_kbps = 65;
    testrun(0 == ov_mp3_encoder_create(config));
    config.bitrate_kbps = 80;
    config.sample_rate_hertz = 12000;
    testrun(0 == ov_mp3_encoder_create(config));
    config.sample_rate_hertz = 12001;
    testrun(0 == ov_mp3_encoder_create(config));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Each configuration: the number of frames is right, and what is heard is what
 * was encoded */
static int test_all_configs(void) {

    static int16_t in[MAX_SAMPLES * 2];
    static int16_t out[MAX_SAMPLES * 2];
    static uint8_t encoded[100000];

    for (size_t r = 0; r < OV_MP3_NUM_RATES; ++r) {
        for (uint8_t channels = 1; channels < 3; ++channels) {

            const uint32_t hertz = OV_MP3_RATES[r].hertz;
            const size_t per_frame = ov_mp3_frame_samples(hertz);
            create_signal(in, MAX_SAMPLES, channels, hertz);

            for (uint16_t kbps = 8; kbps <= 320; kbps = (uint16_t)(kbps + 8)) {

                const ov_mp3_encoder_config config = {.sample_rate_hertz =
                                                          hertz,
                                                      .channels = channels,
                                                      .bitrate_kbps = kbps};

                if (!ov_mp3_encoder_config_valid(config)) {
                    continue;
                }

                ov_mp3_encoder *encoder = ov_mp3_encoder_create(config);
                ov_mp3_decoder *decoder = ov_mp3_decoder_create();
                testrun(encoder && decoder);

                size_t octets = 0;
                testrun(ov_mp3_encoder_encode(encoder, in, MAX_SAMPLES, encoded,
                                              sizeof(encoded), &octets));

                const size_t frames =
                    (MAX_SAMPLES - OV_MP3_GRANULE) / per_frame;
                const double exact = (double)frames * (double)per_frame / 8 *
                                     kbps * 1000 / hertz;
                testrun(1 >= fabs((double)octets - exact));

                size_t at = 0;
                size_t samples = 0;

                while (at < octets) {

                    ov_mp3_frame frame = {0};
                    testrun(
                        ov_mp3_frame_parse(encoded + at, octets - at, &frame));
                    testrun(kbps == frame.bitrate_kbps);
                    testrun(per_frame ==
                            ov_mp3_decoder_decode(
                                decoder, encoded + at, octets - at,
                                out + samples * channels,
                                (MAX_SAMPLES - samples) * channels));
                    at += frame.octets;
                    samples += per_frame;
                }

                testrun(frames * per_frame == samples);

                const double bits_per_sample =
                    kbps * 1000.0 / ((double)hertz * channels);
                const double wanted = (kbps >= 96 * channels)   ? 30
                                      : (bits_per_sample > 1.3) ? 12
                                      : (bits_per_sample > 0.6) ? 5
                                                                : -1;

                for (size_t c = 0; c < channels; ++c) {
                    testrun(wanted <
                            distance(in + c, out + c, samples, channels));
                }

                ov_mp3_encoder_free(encoder);
                ov_mp3_decoder_free(decoder);
            }
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_mp3_encoder_encode(void) {

    const ov_mp3_encoder_config config = {
        .sample_rate_hertz = 44100, .channels = 2, .bitrate_kbps = 128};

    static int16_t in[MAX_SAMPLES * 2];
    static uint8_t whole[10000];
    static uint8_t parts[10000];
    create_signal(in, MAX_SAMPLES, 2, 44100);

    ov_mp3_encoder *encoder = ov_mp3_encoder_create(config);
    size_t octets = 0;

    testrun(!ov_mp3_encoder_encode(0, in, 1, whole, 10000, &octets));
    testrun(!ov_mp3_encoder_encode(encoder, 0, 1, whole, 10000, &octets));
    testrun(!ov_mp3_encoder_encode(encoder, in, 1, 0, 10000, &octets));
    testrun(!ov_mp3_encoder_encode(encoder, in, 1, whole, 10000, 0));

    /* 20 frames: no room for the last one, and nothing has changed then */
    testrun(!ov_mp3_encoder_encode(encoder, in, MAX_SAMPLES, whole,
                                   20 * 418 - 1, &octets));
    testrun(ov_mp3_encoder_encode(encoder, in, MAX_SAMPLES, whole, 20 * 418,
                                  &octets));
    testrun(20 * 417 < octets);
    ov_mp3_encoder_free(encoder);

    /* The same in parts of any size */
    encoder = ov_mp3_encoder_create(config);
    size_t used = 0;
    size_t part = 1;

    for (size_t i = 0; i < MAX_SAMPLES; i += part) {

        size_t written = 1;
        part = (7 * part + 13) % 1500;
        part = (part < MAX_SAMPLES - i) ? part : MAX_SAMPLES - i;

        testrun(ov_mp3_encoder_encode(encoder, in + 2 * i, part, parts + used,
                                      sizeof(parts) - used, &written));
        used += written;
    }

    testrun(used == octets);
    testrun(0 == memcmp(whole, parts, used));
    ov_mp3_encoder_free(encoder);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_next_block(void) {

    const ov_mp3_block wide = OV_MP3_BLOCK_LONG;
    const ov_mp3_block start = OV_MP3_BLOCK_START;
    const ov_mp3_block narrow = OV_MP3_BLOCK_SHORT;
    const ov_mp3_block stop = OV_MP3_BLOCK_STOP;

    testrun(wide == next_block(wide, false, false));
    testrun(start == next_block(wide, false, true));
    testrun(narrow == next_block(start, true, false));
    testrun(narrow == next_block(narrow, true, true));
    testrun(narrow == next_block(narrow, false, true));
    testrun(stop == next_block(narrow, false, false));
    testrun(start == next_block(stop, false, true));
    testrun(wide == next_block(stop, false, false));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What both channels have in common is encoded once */
static int test_mid_side(void) {

    static int16_t in[MAX_SAMPLES * 2];
    static uint8_t encoded[20000];
    create_signal(in, MAX_SAMPLES, 1, 48000);

    for (size_t i = MAX_SAMPLES; i-- > 0;) {
        in[2 * i + 1] = in[i];
        in[2 * i] = in[i];
    }

    ov_mp3_encoder *encoder = ov_mp3_encoder_create((ov_mp3_encoder_config){
        .sample_rate_hertz = 48000, .channels = 2, .bitrate_kbps = 128});

    size_t octets = 0;
    testrun(ov_mp3_encoder_encode(encoder, in, MAX_SAMPLES, encoded,
                                  sizeof(encoded), &octets));

    size_t mid_side = 0;

    for (size_t i = 0; i < octets; i += 384) {
        mid_side += (0x60 == encoded[i + 3]) ? 1 : 0;
    }

    testrun(15 < mid_side);
    ov_mp3_encoder_free(encoder);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool same_part(ov_mp3_quantized const *x, ov_mp3_quantized const *y) {

    return (x->global_gain == y->global_gain) && (x->bits == y->bits) &&
           (x->noise == y->noise) &&
           (0 == memcmp(x->values, y->values, sizeof(x->values))) &&
           (0 == memcmp(x->scalefactors, y->scalefactors,
                        sizeof(x->scalefactors)));
}

/*----------------------------------------------------------------------------*/

/* Whether the parts of the encoder are the ones of parts */
static bool same_parts(ov_mp3_encoder const *self,
                       ov_mp3_quantized (*parts)[OV_MP3_MAX_CHANNELS]) {

    for (size_t g = 0; g < self->granules; ++g) {
        for (size_t c = 0; c < self->config.channels; ++c) {
            if (!same_part(&self->best[g][c], &parts[g][c])) {
                return false;
            }
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Of the search with and the one without weak bands, quantize_frame takes the
 * parts with less noise, the ones without weak bands if both have the same */
static int test_quantize_frame(void) {

    static int16_t in[MAX_SAMPLES * 2];
    static uint8_t encoded[4000];
    static ov_mp3_quantized plain[OV_MP3_MAX_GRANULES][OV_MP3_MAX_CHANNELS];
    static ov_mp3_quantized weak[OV_MP3_MAX_GRANULES][OV_MP3_MAX_CHANNELS];

    struct {
        uint32_t hertz;
        uint8_t channels;
        uint16_t kbps;
    } const configs[] = {{48000, 2, 128}, {48000, 1, 64}, {16000, 1, 32}};

    size_t plain_taken = 0;
    size_t weak_taken = 0;

    for (size_t k = 0; k < sizeof(configs) / sizeof(configs[0]); ++k) {

        const size_t channels = configs[k].channels;
        create_signal(in, MAX_SAMPLES, channels, configs[k].hertz);

        ov_mp3_encoder *self = ov_mp3_encoder_create((ov_mp3_encoder_config){
            .sample_rate_hertz = configs[k].hertz,
            .channels = configs[k].channels,
            .bitrate_kbps = configs[k].kbps});
        testrun(self);

        const size_t frame = OV_MP3_GRANULE * self->granules;
        const size_t available =
            8 * (self->frame_octets - OV_MP3_HEADER_OCTETS -
                 ov_mp3_side_info_octets(self->version, self->config.channels));

        for (size_t i = 0; i + frame <= MAX_SAMPLES; i += frame) {

            size_t octets = 0;
            testrun(ov_mp3_encoder_encode(self, in + i * channels, frame,
                                          encoded, sizeof(encoded), &octets));

            if (0 == octets) {
                continue;
            }

            /* The granules of the frame just written are still there */
            const float noise_plain = search_frame(self, available, false);
            memcpy(plain, self->best, sizeof(plain));
            const float noise_weak = search_frame(self, available, true);
            memcpy(weak, self->best, sizeof(weak));

            quantize_frame(self, available);

            if (noise_plain <= noise_weak) {
                testrun(same_parts(self, plain));
                plain_taken += (noise_plain < noise_weak) ? 1 : 0;
            } else {
                testrun(same_parts(self, weak));
                ++weak_taken;
            }
        }

        ov_mp3_encoder_free(self);
    }

    /* Both are taken somewhere: the choice is pinned in both directions */
    testrun(0 < plain_taken);
    testrun(0 < weak_taken);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_mp3_encoder_create);
    testrun_test(test_all_configs);
    testrun_test(test_ov_mp3_encoder_encode);
    testrun_test(test_next_block);
    testrun_test(test_mid_side);
    testrun_test(test_quantize_frame);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
