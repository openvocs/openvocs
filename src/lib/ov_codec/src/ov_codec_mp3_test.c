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

     \file               ov_codec_mp3_test.c
     \date               2026-12-14

 **/
#include "ov_codec_mp3.c"

#include <ov_arch/ov_arch_math.h>
#include <ov_base/ov_config_keys.h>
#include <ov_test/testrun.h>

#include <math.h>
#include <pthread.h>

/*----------------------------------------------------------------------------*/

#define OCTETS(pcm) ((uint8_t *)(pcm))

#define MAX_FRAME_SAMPLES OV_MP3_MAX_FRAME_SAMPLES
#define MAX_CHANNELS OV_MP3_MAX_CHANNELS

#define MAX_VALUES (MAX_FRAMES * MAX_FRAME_SAMPLES * MAX_CHANNELS)

/* Samples start .. of a sine of 440 Hz, the right channel is silent */
static void sine(int16_t *pcm, size_t samples, size_t channels, size_t start,
                 double rate) {

    memset(pcm, 0, samples * channels * sizeof(int16_t));

    for (size_t i = 0; i < samples; ++i) {
        pcm[i * channels] =
            (int16_t)(8000.0 * sin(2.0 * 3.14159265358979 * 440.0 *
                                   (double)(start + i) / rate));
    }
}

static double rms(int16_t const *pcm, size_t samples, size_t channels) {

    double sum = 0;

    for (size_t i = 0; i < samples; ++i) {
        sum += (double)pcm[i * channels] * (double)pcm[i * channels];
    }

    return sqrt(sum / (double)samples);
}

static ov_codec *codec_create(char const *parameters) {

    ov_value *json = ov_value_json_decode(parameters);
    ov_codec *codec = impl_codec_create(1, json);
    ov_value_free(json);
    return codec;
}

static double number(ov_value const *json, char const *key) {
    return ov_value_get_number(ov_value_object_get(json, key));
}

/* num payloads of one frame of the default codec each, 192 octets */
static bool encode_sine(uint8_t payload[][192], size_t num) {

    ov_codec *codec = codec_create("{}");
    int16_t pcm[MAX_FRAME_SAMPLES] = {0};
    size_t frames = 0;

    for (size_t i = 0; (0 != codec) && (i < num + 5) && (frames < num); ++i) {

        uint8_t octets[193] = {0};
        sine(pcm, MAX_FRAME_SAMPLES, 1, i * MAX_FRAME_SAMPLES, 48000);

        if (192 == impl_encode(codec, OCTETS(pcm), sizeof(pcm), octets, 193)) {
            memcpy(payload[frames++], octets, 192);
        }
    }

    return (0 != codec) && (0 == impl_free(codec)) && (num == frames);
}

/*----------------------------------------------------------------------------*/

static int test_parameters(void) {

    testrun(0 == strcmp("mp3", ov_codec_mp3_id()));
    // in the default factory, which has it already
    testrun(0 != ov_codec_mp3_install(0));

    ov_codec *codec = impl_codec_create(0, 0);
    testrun(codec);
    testrun(0 == as_mp3(codec)->encoder);
    testrun(0 == as_mp3(codec)->pcm);
    testrun(0 != as_mp3(codec)->decoder);
    testrun(0 == strcmp("mp3", ov_codec_type_id(codec)));
    testrun(48000 == ov_codec_get_samplerate_hertz(codec));
    testrun(1 == ov_codec_get_channels(codec));
    testrun(0 > ov_codec_get_rtp_payload_type(codec));

    ov_value *json = ov_codec_get_parameters(codec);
    testrun(64 == number(json, "bitrate_kbps"));
    testrun(48000 == number(json, OV_KEY_SAMPLE_RATE_HERTZ));
    testrun(1 == number(json, OV_KEY_CHANNELS));
    testrun(3 == ov_value_object_count(json));
    ov_value_free(json);
    testrun(0 == impl_free(codec));

    codec = codec_create(
        "{\"sample_rate_hz\":22050,\"channels\":2,\"bitrate_kbps\":144}");
    testrun(codec);
    testrun(22050 == ov_codec_get_samplerate_hertz(codec));
    testrun(2 == ov_codec_get_channels(codec));
    json = ov_codec_get_parameters(codec);
    testrun(144 == number(json, "bitrate_kbps"));
    testrun(22050 == number(json, OV_KEY_SAMPLE_RATE_HERTZ));
    testrun(2 == number(json, OV_KEY_CHANNELS));
    ov_value_free(json);
    testrun(0 == impl_free(codec));

    char const *invalid[] = {
        "{\"sample_rate_hz\":96000}",
        "{\"sample_rate_hz\":8001}",
        "{\"channels\":0}",
        "{\"channels\":3}",
        "{\"bitrate_kbps\":0}",
        "{\"bitrate_kbps\":-64}",
        "{\"bitrate_kbps\":63}",
        "{\"bitrate_kbps\":64.5}",
        "{\"bitrate_kbps\":\"64\"}",
        "{\"bitrate_kbps\":null}",
        // not at this sample rate
        "{\"bitrate_kbps\":8}",
        "{\"bitrate_kbps\":320,\"sample_rate_hz\":16000}",
        "{\"bitrate_kbps\":80,\"sample_rate_hz\":8000}",
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        testrun(0 == codec_create(invalid[i]));
    }

    // none, and one of another type
    ov_codec foreign = {.type = 17};
    uint8_t buffer[4000] = {0};
    testrun(0 == impl_free(0));
    testrun(&foreign == impl_free(&foreign));
    testrun(0 == impl_get_parameters(0));
    testrun(0 == impl_get_parameters(&foreign));
    testrun(0 == impl_get_samplerate_hertz(&foreign));
    testrun(0 == impl_get_channels(&foreign));
    testrun(-1 == impl_encode(0, buffer, 640, buffer, 4000));
    testrun(-1 == impl_encode(&foreign, buffer, 640, buffer, 4000));
    testrun(-1 == impl_decode(0, 1, buffer, 10, buffer, 4000));
    testrun(-1 == impl_decode(&foreign, 1, buffer, 10, buffer, 4000));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_frames(void) {

    ov_codec *codec = codec_create("{}");
    testrun(codec);
    ov_codec_mp3 *mp3 = as_mp3(codec);

    // MPEG 1, layer III, no CRC | 64 kbit/s, 48000 Hz | mono
    uint8_t data[13 * 192] = {0xff, 0xfb, 0x54, 0xc4};

    testrun(192 == parse_frame(mp3, data, 192));
    testrun(192 == parse_frame(mp3, data, 193));
    testrun(0 == parse_frame(mp3, data, 191));
    testrun(0 == parse_frame(mp3, data, 3));

    // with CRC, with padding
    data[1] = 0xfa;
    testrun(192 == parse_frame(mp3, data, 200));
    data[2] = 0x56;
    testrun(193 == parse_frame(mp3, data, 200));

    const uint8_t invalid[][4] = {
        {0xfe, 0xfb, 0x54, 0xc4}, {0xff, 0xdb, 0x54, 0xc4}, // sync
        {0xff, 0xf3, 0x54, 0xc4}, {0xff, 0xeb, 0x54, 0xc4}, // version
        {0xff, 0xfd, 0x54, 0xc4}, {0xff, 0xf9, 0x54, 0xc4}, // layer
        {0xff, 0xfb, 0x04, 0xc4}, {0xff, 0xfb, 0xf4, 0xc4}, // bit rate
        {0xff, 0xfb, 0x50, 0xc4}, {0xff, 0xfb, 0x5c, 0xc4}, // sample rate
        {0xff, 0xfb, 0x54, 0x04}, {0xff, 0xfb, 0x54, 0x44}, // channels
        {'I', 'D', '3', 4}};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        memcpy(data, invalid[i], 4);
        testrun(0 == parse_frame(mp3, data, sizeof(data)));
    }

    for (size_t i = 0; i < 13; ++i) {
        memcpy(data + i * 192, "\xff\xfb\x54\xc4", 4);
    }

    testrun(0 == count_frames(mp3, data, 0));
    testrun(1 == count_frames(mp3, data, 192));
    testrun(0 == count_frames(mp3, data, 193));
    testrun(0 == count_frames(mp3, data, 2 * 192 - 1));
    testrun(12 == count_frames(mp3, data, 12 * 192));
    testrun(0 == count_frames(mp3, data, 13 * 192));

    testrun(0 == impl_free(codec));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Each sample rate and both numbers of channels, with 20 ms as openvocs uses
 * them: what was sent is heard, and nothing is missing */
static int test_encode_decode(void) {

    const uint32_t rates[] = {8000,  11025, 12000, 16000, 22050,
                              24000, 32000, 44100, 48000};
    const size_t num_rates = sizeof(rates) / sizeof(rates[0]);

    for (size_t r = 0; r < num_rates; ++r) {
        for (size_t channels = 1; channels < 3; ++channels) {

            const uint32_t rate = rates[r];
            char parameters[100] = {0};
            snprintf(parameters, sizeof(parameters),
                     "{\"sample_rate_hz\":%u,\"channels\":%zu}", rate,
                     channels);

            ov_codec *codec = codec_create(parameters);
            testrun(codec);

            static int16_t in[960 * 2];
            static int16_t out[MAX_VALUES];
            uint8_t payload[2000] = {0};

            const size_t samples = rate / 50;
            const size_t frame = ov_mp3_frame_samples(rate);
            size_t received = 0;
            uint64_t seq = 0;

            for (size_t i = 0; i < 100; ++i) {

                sine(in, samples, channels, i * samples, rate);

                const int32_t octets = impl_encode(
                    codec, OCTETS(in), samples * channels * sizeof(int16_t),
                    payload, sizeof(payload));

                testrun(0 <= octets);

                if (0 == octets) {
                    continue;
                }

                // (there is never more than a frame within 20 ms)
                testrun((int32_t)(frame * channels * sizeof(int16_t)) ==
                        impl_decode(codec, seq++, payload, (size_t)octets,
                                    OCTETS(out), sizeof(out)));
                received += frame;

                // (8000 / sqrt(2) = 5657)
                const double level = rms(out, frame, channels);
                testrun((seq < 4) || ((5000 < level) && (6200 > level)));
                testrun((1 == channels) || (200 > rms(out + 1, frame, 2)));
            }

            // the encoder has the rest
            testrun(received <= 100 * samples);
            testrun(received + 3 * frame > 100 * samples);

            testrun(0 == impl_free(codec));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_encode(void) {

    ov_codec *whole = codec_create("{}");
    ov_codec *parts = codec_create("{}");
    testrun(whole && parts);

    static int16_t pcm[MAX_ENCODE_FRAMES * MAX_FRAME_SAMPLES + 1];
    sine(pcm, MAX_ENCODE_FRAMES * MAX_FRAME_SAMPLES, 1, 0, 48000);
    const size_t length = sizeof(pcm) - sizeof(int16_t);

    static uint8_t payload[4000];
    static uint8_t other[4000];

    testrun(-1 == impl_encode(whole, 0, 640, payload, 4000));
    testrun(-1 == impl_encode(whole, OCTETS(pcm), 640, 0, 4000));
    testrun(-1 == impl_encode(whole, OCTETS(pcm), 0, payload, 4000));
    testrun(-1 == impl_encode(whole, OCTETS(pcm), 639, payload, 4000));
    testrun(-1 == impl_encode(whole, OCTETS(pcm), sizeof(pcm), payload, 4000));

    // no room: nothing is encoded, the next call is not affected
    testrun(-1 == impl_encode(whole, OCTETS(pcm), length, payload,
                              MAX_ENCODE_FRAMES * 193 - 1));

    const int32_t octets = impl_encode(whole, OCTETS(pcm), length, payload,
                                       MAX_ENCODE_FRAMES * 193);
    testrun(9 * 192 <= octets);
    testrun(octets / 192 ==
            (int32_t)count_frames(as_mp3(whole), payload, (size_t)octets));

    // in parts, not aligned and in place: the same frames
    size_t used = 0;
    uint8_t buffer[1 + 960] = {0};

    for (size_t i = 0; i < length;) {

        const size_t part = OV_MIN((size_t)960, length - i);
        memcpy(buffer + 1, OCTETS(pcm) + i, part);
        i += part;

        const int32_t result =
            impl_encode(parts, buffer + 1, part, buffer + 1, 960);
        testrun(0 <= result);
        memcpy(other + used, buffer + 1, (size_t)result);
        used += (size_t)result;
    }

    testrun((size_t)octets == used);
    testrun(0 == memcmp(payload, other, used));

    // decoded at once, in place and one by one: the same PCM
    static uint8_t decoded[1 + MAX_VALUES * sizeof(int16_t)];
    memcpy(decoded + 1, payload, used);
    const int32_t bytes = impl_decode(whole, 1, decoded + 1, used, decoded + 1,
                                      sizeof(decoded) - 1);
    testrun((int32_t)(used / 192 * MAX_FRAME_SAMPLES * 2) == bytes);

    for (size_t i = 0; i < used / 192; ++i) {

        int16_t out[MAX_FRAME_SAMPLES] = {0};
        testrun(sizeof(out) == impl_decode(parts, i, payload + i * 192, 192,
                                           OCTETS(out), sizeof(out)));
        testrun(0 == memcmp(out, decoded + 1 + i * sizeof(out), sizeof(out)));
    }

    testrun(0 == impl_free(whole));
    testrun(0 == impl_free(parts));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_lost(void) {

    uint8_t payload[20][192] = {0};
    testrun(encode_sine(payload, 20));

    ov_codec *codec = codec_create("{}");
    ov_codec *asked = codec_create("{}");
    testrun(codec && asked);
    ov_codec_mp3 *mp3 = as_mp3(codec);

    int16_t out[MAX_FRAME_SAMPLES] = {0};
    int16_t same[MAX_FRAME_SAMPLES] = {0};
    const size_t size = sizeof(out);

    for (size_t i = 0; i < 10; ++i) {
        testrun((int32_t)size ==
                impl_decode(codec, i, payload[i], 192, OCTETS(out), size));
        testrun((int32_t)size ==
                impl_decode(asked, i, payload[i], 192, OCTETS(same), size));
    }

    // invalid ones do not change anything
    testrun(-1 == impl_decode(codec, 10, payload[10], 191, OCTETS(out), size));
    testrun(-1 ==
            impl_decode(codec, 10, payload[10], 192, OCTETS(out), size - 1));
    testrun(-1 == impl_decode(codec, 10, payload[10], 192, 0, size));
    testrun(-1 == impl_decode(codec, 10, 0, 192, OCTETS(out), size));
    testrun(-1 == impl_decode(codec, 10, payload[10], 0, OCTETS(out), size));
    testrun(0 == memcmp(out, same, size));
    testrun(9 == mp3->last_seq_number);

    // asked for the lost one, or not: the next frame is the same
    testrun((int32_t)size == impl_decode(asked, 10, 0, 0, OCTETS(same), size));
    // ... faded out to silence
    testrun(1000 < rms(same, 400, 1));
    testrun(10 > rms(same + 1100, 52, 1));
    testrun((int32_t)size ==
            impl_decode(asked, 11, payload[11], 192, OCTETS(same), size));
    testrun((int32_t)size ==
            impl_decode(codec, 11, payload[11], 192, OCTETS(out), size));
    testrun(0 == memcmp(out, same, size));

    // the one after that is complete
    testrun((int32_t)size ==
            impl_decode(codec, 12, payload[12], 192, OCTETS(out), size));
    testrun(5000 < rms(out, MAX_FRAME_SAMPLES, 1));

    // an old one is no gap
    testrun((int32_t)size ==
            impl_decode(codec, 9, payload[9], 192, OCTETS(out), size));
    testrun(12 == mp3->last_seq_number);

    // a lost payload was as long as the one before
    mp3->last_num_frames = 3;
    testrun(-1 == impl_decode(codec, 13, 0, 0, OCTETS(out), size));
    int16_t three[3 * MAX_FRAME_SAMPLES] = {0};
    testrun((int32_t)sizeof(three) ==
            impl_decode(codec, 13, 0, 0, OCTETS(three), sizeof(three)));

    testrun(0 == impl_free(codec));
    testrun(0 == impl_free(asked));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Whatever is within the frames: the decoder keeps in step */
static int test_damaged(void) {

    uint8_t payload[20][192] = {0};
    testrun(encode_sine(payload, 20));

    ov_codec *codec = codec_create("{}");
    testrun(codec);

    int16_t out[MAX_FRAME_SAMPLES] = {0};
    uint64_t seq = 0;
    uint32_t random = 1;

    for (size_t i = 0; i < 40; ++i) {

        uint8_t damaged[192] = {0};
        memcpy(damaged, payload[i % 20], 192);

        for (size_t k = 4; k < 192; ++k) {
            random = random * 1103515245u + 12345u;
            damaged[k] = (uint8_t)(random >> 16);
        }

        testrun(sizeof(out) == impl_decode(codec, seq++, damaged, 192,
                                           OCTETS(out), sizeof(out)));
    }

    for (size_t i = 0; i < 20; ++i) {
        testrun(sizeof(out) == impl_decode(codec, seq++, payload[i], 192,
                                           OCTETS(out), sizeof(out)));
    }

    testrun(5000 < rms(out, MAX_FRAME_SAMPLES, 1));
    testrun(6200 > rms(out, MAX_FRAME_SAMPLES, 1));

    // the same PCM as the one of a decoder which never saw them
    ov_codec *other = codec_create("{}");
    int16_t expected[MAX_FRAME_SAMPLES] = {0};

    for (size_t i = 0; i < 20; ++i) {
        testrun(sizeof(expected) == impl_decode(other, i, payload[i], 192,
                                                OCTETS(expected),
                                                sizeof(expected)));
    }

    for (size_t i = 0; i < MAX_FRAME_SAMPLES; ++i) {
        testrun(2 > abs(expected[i] - out[i]));
    }

    testrun(0 == impl_free(codec));
    testrun(0 == impl_free(other));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void *decode_thread(void *arg) {

    uint8_t (*payload)[192] = arg;
    static const int16_t none[MAX_FRAME_SAMPLES] = {0};
    int16_t *last = calloc(MAX_FRAME_SAMPLES, sizeof(int16_t));

    for (size_t round = 0; (0 != last) && (round < 10); ++round) {

        ov_codec *codec = codec_create("{}");

        for (size_t i = 0; i < 20; ++i) {
            if (MAX_FRAME_SAMPLES * 2 != impl_decode(codec, i, payload[i], 192,
                                                     OCTETS(last),
                                                     MAX_FRAME_SAMPLES * 2)) {
                memcpy(last, none, sizeof(none));
            }
        }

        impl_free(codec);
    }

    return last;
}

/* Different codecs in parallel do not affect each other */
static int test_threads(void) {

    uint8_t payload[20][192] = {0};
    testrun(encode_sine(payload, 20));

    int16_t *expected = decode_thread(payload);
    testrun(expected);
    testrun(5000 < rms(expected, MAX_FRAME_SAMPLES, 1));

    pthread_t threads[4];

    for (size_t i = 0; i < 4; ++i) {
        testrun(0 == pthread_create(&threads[i], 0, decode_thread, payload));
    }

    for (size_t i = 0; i < 4; ++i) {
        void *result = 0;
        testrun(0 == pthread_join(threads[i], &result));
        testrun(result);
        testrun(0 == memcmp(expected, result, MAX_FRAME_SAMPLES * 2));
        free(result);
    }

    free(expected);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* As it is used: 48 kHz, 20 ms at once, resampled */
static int test_via_factory(void) {

    ov_codec_factory *factory = ov_codec_factory_create_standard();
    testrun(factory);

    ov_value *json = ov_value_json_decode(
        "{\"codec\":\"mp3\",\"sample_rate_hz\":24000,\"bitrate_kbps\":48}");
    ov_codec *codec = ov_codec_factory_get_codec_from_value(factory, json, 1);
    testrun(codec);
    ov_value_free(json);

    ov_value *value = ov_codec_to_value(codec);
    testrun(0 == strcmp("mp3", ov_value_get_string(
                                   ov_value_object_get(value, "codec"))));
    testrun(48 == number(value, "bitrate_kbps"));
    ov_value_free(value);

    int16_t in[960] = {0};
    int16_t out[2 * MAX_FRAME_SAMPLES] = {0};
    uint8_t payload[200] = {0};
    uint64_t seq = 0;

    for (size_t i = 0; i < 100; ++i) {

        sine(in, 960, 1, i * 960, 48000);

        const int32_t octets = ov_codec_encode(codec, OCTETS(in), sizeof(in),
                                               payload, sizeof(payload));
        testrun((0 == octets) || (144 == octets));

        if (0 == octets) {
            continue;
        }

        const int32_t bytes = ov_codec_decode(
            codec, seq++, payload, (size_t)octets, OCTETS(out), sizeof(out));
        testrun(0 < bytes);

        const double level = rms(out, (size_t)bytes / 2, 1);
        testrun((seq < 5) || ((4800 < level) && (6400 > level)));
    }

    testrun(80 < seq);

    testrun(0 == ov_codec_free(codec));
    testrun(0 == ov_codec_factory_free(factory));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_parameters);
    testrun_test(test_frames);
    testrun_test(test_encode_decode);
    testrun_test(test_encode);
    testrun_test(test_lost);
    testrun_test(test_damaged);
    testrun_test(test_threads);
    testrun_test(test_via_factory);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
