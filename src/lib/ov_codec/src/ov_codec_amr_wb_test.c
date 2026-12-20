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

     \file               ov_codec_amr_wb_test.c
     \date               2026-12-13

 **/

#include "ov_codec_amr_wb.c"

#include <ov_base/ov_constants.h>
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

#define OCTETS(pcm) ((uint8_t *)(pcm))

/* Samples start .. of a sine of 440 Hz */
static void sine(int16_t *pcm, size_t samples, size_t start, double rate) {

    for (size_t i = 0; i < samples; ++i) {
        pcm[i] = (int16_t)(8000.0 * sin(2.0 * 3.14159265358979 * 440.0 *
                                        (double)(start + i) / rate));
    }
}

static double rms(int16_t const *pcm, size_t samples) {

    double sum = 0;

    for (size_t i = 0; i < samples; ++i) {
        sum += (double)pcm[i] * (double)pcm[i];
    }

    return sqrt(sum / (double)samples);
}

static ov_codec *codec_create(char const *parameters) {

    ov_value *json = ov_value_json_decode(parameters);
    ov_codec *codec = impl_codec_create(1, json);
    ov_value_free(json);
    return codec;
}

/*----------------------------------------------------------------------------*/

static int test_parameters(void) {

    testrun(0 == strcmp("amr_wb", ov_codec_amr_wb_id()));
    // in the default factory, which has it already
    testrun(0 != ov_codec_amr_wb_install(0));

    ov_codec *codec = impl_codec_create(0, 0);
    testrun(codec);
    testrun(0 == as_amr_wb(codec)->encoder);
    testrun(0 != as_amr_wb(codec)->decoder);
    testrun(0 == strcmp("amr_wb", ov_codec_type_id(codec)));
    testrun(16000 == ov_codec_get_samplerate_hertz(codec));
    testrun(1 == ov_codec_get_channels(codec));
    testrun(0 > ov_codec_get_rtp_payload_type(codec));

    ov_value *json = ov_codec_get_parameters(codec);
    testrun(8 == ov_value_get_number(ov_value_object_get(json, "mode")));
    testrun(1 == ov_value_object_count(json));
    ov_value_free(json);
    testrun(0 == impl_free(codec));

    codec = codec_create("{\"mode\":2,\"octet_align\":true,\"dtx\":true}");
    testrun(codec);
    json = ov_codec_get_parameters(codec);
    testrun(2 == ov_value_get_number(ov_value_object_get(json, "mode")));
    testrun(ov_value_is_true(ov_value_object_get(json, "octet_align")));
    testrun(ov_value_is_true(ov_value_object_get(json, "dtx")));
    ov_value_free(json);
    testrun(0 == impl_free(codec));

    char const *invalid[] = {"{\"mode\":9}", "{\"mode\":-1}", "{\"mode\":1.5}",
                             "{\"mode\":\"2\"}", "{\"mode\":null}"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        testrun(0 == codec_create(invalid[i]));
    }

    // none, and one of another type
    ov_codec foreign = {.type = 17};
    uint8_t buffer[1000] = {0};
    testrun(0 == impl_free(0));
    testrun(&foreign == impl_free(&foreign));
    testrun(0 == impl_get_parameters(0));
    testrun(0 == impl_get_parameters(&foreign));
    testrun(-1 == impl_encode(0, buffer, 640, buffer, 1000));
    testrun(-1 == impl_encode(&foreign, buffer, 640, buffer, 1000));
    testrun(-1 == impl_decode(0, 1, buffer, 10, buffer, 1000));
    testrun(-1 == impl_decode(&foreign, 1, buffer, 10, buffer, 1000));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Written down bit by bit, independent of the implementation */
static int test_payload_format(void) {

    amr_frame frames[MAX_FRAMES] = {0};
    amr_frame read[MAX_FRAMES] = {0};
    uint8_t payload[MAX_PAYLOAD_OCTETS] = {0};

    // a SID (40 bits), and a frame without data
    frames[0].octets[0] = (9 << 3) | 4;
    memcpy(frames[0].octets + 1, "\x12\x34\x56\x78\x9a", 5);
    frames[1].octets[0] = (15 << 3) | 4;

    // 1111 0000 | 1 1001 1 00 | 0 1111 1 00 | data
    testrun(8 == pack(frames, 2, true, payload));
    testrun(0 == memcmp(payload, "\xf0\xcc\x7c\x12\x34\x56\x78\x9a", 8));
    testrun(2 == unpack(payload, 8, true, read));
    testrun(0 == memcmp(frames, read, sizeof(read)));

    // 1111 1 1001 1 0 1111 1 data: 1111 1100  1101 1111  data
    memset(payload, 0, sizeof(payload));
    testrun(7 == pack(frames, 2, false, payload));
    testrun(0 == memcmp(payload, "\xfc\xdf\x12\x34\x56\x78\x9a", 7));
    memset(read, 0, sizeof(read));
    testrun(2 == unpack(payload, 7, false, read));
    testrun(0 == memcmp(frames, read, sizeof(read)));

    // the data does not start at an octet: 1111 0 1001 1 data
    memset(payload, 0, sizeof(payload));
    testrun(7 == pack(frames, 1, false, payload));
    testrun(0 == memcmp(payload, "\xf4\xc4\x8d\x15\x9e\x26\x80", 7));

    // damaged SID (type 9, Q=0) is preserved as SID_BAD for decoder DTX
    memset(read, 0, sizeof(read));
    testrun(1 == unpack((uint8_t *)"\xf0\x48\x12\x34\x56\x78\x9a", 7, true,
                        read));
    testrun(OV_AMR_WB_TYPE_SID == frame_type(read));
    testrun(0 == (read[0].octets[0] & 0x04));

    // NO_DATA (type 15, Q=0) must be preserved as NO_DATA, never SPEECH_LOST
    // Octet-aligned: CMR=15 (0xf0), F=0 FT=15 Q=0 (0x78)
    memset(read, 0, sizeof(read));
    testrun(1 == unpack((uint8_t *)"\xf0\x78", 2, true, read));
    testrun(OV_AMR_WB_TYPE_NO_DATA == frame_type(read));
    testrun(0 == (read[0].octets[0] & 0x04));

    // Bandwidth-efficient: CMR=15 (1111) + F=0 + FT=15 (1111) + Q=0 -> 0xf7 0x80
    memset(read, 0, sizeof(read));
    testrun(1 == unpack((uint8_t *)"\xf7\x80", 2, false, read));
    testrun(OV_AMR_WB_TYPE_NO_DATA == frame_type(read));
    testrun(0 == (read[0].octets[0] & 0x04));

    // damaged speech frame (type 0, Q=0) becomes SPEECH_LOST
    uint8_t bad_speech[19] = {0xf0, 0x00};
    memset(read, 0, sizeof(read));
    testrun(1 == unpack(bad_speech, sizeof(bad_speech), true, read));
    testrun(TYPE_SPEECH_LOST == frame_type(read));

    // the sizes of the modes, RFC 4867
    const size_t aligned[] = {19, 25, 34, 38, 42, 48, 52, 60, 62};
    const size_t efficient[] = {18, 24, 33, 37, 41, 47, 51, 59, 61};

    for (int mode = 0; mode <= MAX_MODE; ++mode) {
        testrun(aligned[mode] == payload_octets(1, mode, true));
        testrun(efficient[mode] == payload_octets(1, mode, false));
    }

    testrun(MAX_PAYLOAD_OCTETS == payload_octets(MAX_FRAMES, 8, true));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_payload_invalid(void) {

    amr_frame frames[MAX_FRAMES] = {0};
    uint8_t payload[MAX_PAYLOAD_OCTETS + 1] = {0};

    testrun(0 == unpack(payload, 0, true, frames));
    testrun(0 == unpack(payload, sizeof(payload), true, frames));

    // no types
    testrun(0 == unpack((uint8_t *)"\xf0", 1, true, frames));
    testrun(0 == unpack((uint8_t *)"\xf0", 1, false, frames));

    // too short, too long
    testrun(0 == unpack((uint8_t *)"\xf0\x4c\x12\x34\x56\x78", 6, true, frames));
    testrun(0 == unpack((uint8_t *)"\xf0\x4c\x12\x34\x56\x78\x9a\x00", 8, true,
                        frames));

    // types for future use
    for (uint8_t type = 10; type < 14; ++type) {
        uint8_t reserved[] = {0xf0, (uint8_t)((type << 3) | 4)};
        testrun(0 == unpack(reserved, 2, true, frames));
    }

    // too many frames, and the last one of the list is missing
    memset(payload, 0xfc, sizeof(payload));
    testrun(0 == unpack(payload, MAX_FRAMES + 2, true, frames));
    testrun(0 == unpack(payload, 3, true, frames));
    payload[MAX_FRAMES] = 0x7c;
    testrun(MAX_FRAMES == unpack(payload, MAX_FRAMES + 1, true, frames));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_encode_decode(void) {

    // each mode in both formats: what was sent is heard
    for (int mode = 0; mode <= MAX_MODE; ++mode) {
        for (int aligned = 0; aligned < 2; ++aligned) {

            char parameters[100] = {0};
            snprintf(parameters, sizeof(parameters),
                     "{\"mode\":%i,\"octet_align\":%s}", mode,
                     aligned ? "true" : "false");

            ov_codec *codec = codec_create(parameters);
            testrun(codec);

            const size_t expected = payload_octets(1, mode, 0 != aligned);

            for (uint64_t seq = 0; seq < 10; ++seq) {

                int16_t in[FRAME_SAMPLES] = {0};
                int16_t out[FRAME_SAMPLES] = {0};
                uint8_t payload[100] = {0};

                sine(in, FRAME_SAMPLES, seq * FRAME_SAMPLES, 16000);

                testrun((int32_t)expected == impl_encode(codec, OCTETS(in),
                                                         sizeof(in), payload,
                                                         sizeof(payload)));
                testrun(sizeof(out) == impl_decode(codec, seq, payload,
                                                   expected, OCTETS(out),
                                                   sizeof(out)));

                // (8000 / sqrt(2) = 5657)
                const double level = rms(out, FRAME_SAMPLES);
                testrun((seq < 3) || ((4500 < level) && (6500 > level)));
            }

            testrun(0 == impl_free(codec));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_encode(void) {

    ov_codec *whole = codec_create("{\"mode\":2}");
    ov_codec *parts = codec_create("{\"mode\":2}");
    testrun(whole && parts);

    int16_t pcm[MAX_FRAMES * FRAME_SAMPLES + 1] = {0};
    sine(pcm, MAX_FRAMES * FRAME_SAMPLES, 0, 16000);

    uint8_t payload[MAX_PAYLOAD_OCTETS] = {0};
    uint8_t other[MAX_PAYLOAD_OCTETS] = {0};

    testrun(-1 == impl_encode(whole, 0, 640, payload, sizeof(payload)));
    testrun(-1 == impl_encode(whole, OCTETS(pcm), 640, 0, sizeof(payload)));
    testrun(-1 == impl_encode(whole, OCTETS(pcm), 0, payload, 100));
    testrun(-1 == impl_encode(whole, OCTETS(pcm), 639, payload, 100));
    testrun(-1 == impl_encode(whole, OCTETS(pcm), sizeof(pcm), payload,
                              sizeof(payload)));

    // no room: nothing is encoded, the next call is not affected
    testrun(-1 == impl_encode(whole, OCTETS(pcm), 640, payload, 32));

    // two frames at once are one payload
    const int32_t two = (int32_t)payload_octets(2, 2, false);
    testrun(two == impl_encode(whole, OCTETS(pcm), 1280, payload, (size_t)two));

    // 10 ms, 25 ms, 5 ms: frames as soon as they are complete
    testrun(0 == impl_encode(parts, OCTETS(pcm), 320, other, 100));
    testrun(33 == impl_encode(parts, OCTETS(pcm + 160), 800, other, 100));
    testrun(33 == impl_encode(parts, OCTETS(pcm + 560), 160, other + 33, 100));

    // ... which are the same ones
    amr_frame expected[MAX_FRAMES] = {0};
    amr_frame frames[MAX_FRAMES] = {0};
    testrun(2 == unpack(payload, (size_t)two, false, expected));
    testrun(1 == unpack(other, 33, false, frames));
    testrun(1 == unpack(other + 33, 33, false, frames + 1));
    testrun(0 == memcmp(expected, frames, sizeof(frames)));

    // the longest one
    testrun((int32_t)payload_octets(MAX_FRAMES, 2, false) ==
            impl_encode(whole, OCTETS(pcm), sizeof(pcm) - 2, payload,
                        sizeof(payload)));

    // not aligned, and in place
    uint8_t buffer[1 + 1280] = {0};
    memcpy(buffer + 1, pcm, 1280);
    testrun(0 == impl_free(whole));
    whole = codec_create("{\"mode\":2}");
    testrun(two == impl_encode(whole, buffer + 1, 1280, buffer + 1, 1280));
    memset(frames, 0, sizeof(frames));
    testrun(2 == unpack(buffer + 1, (size_t)two, false, frames));
    testrun(0 == memcmp(expected, frames, sizeof(frames)));

    // and decoded in place
    testrun(1280 == impl_decode(whole, 1, buffer + 1, (size_t)two, buffer + 1,
                                1280));

    testrun(0 == impl_free(whole));
    testrun(0 == impl_free(parts));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_dtx(void) {

    ov_codec *codec = codec_create("{\"dtx\":true}");
    testrun(codec);

    int16_t pcm[FRAME_SAMPLES] = {0};
    int16_t out[FRAME_SAMPLES] = {0};
    uint8_t payload[100] = {0};
    size_t speech = 0;
    size_t noise = 0;
    size_t nothing = 0;

    for (uint64_t i = 0; i < 100; ++i) {

        const int32_t octets = impl_encode(codec, OCTETS(pcm), sizeof(pcm),
                                           payload, sizeof(payload));
        testrun(0 <= octets);

        if (0 == octets) {
            ++nothing;
            continue;
        }

        (7 == octets) ? ++noise : ++speech;
        testrun(sizeof(out) == impl_decode(codec, i, payload, (size_t)octets,
                                           OCTETS(out), sizeof(out)));
    }

    testrun(speech < 15);
    testrun((5 < noise) && (20 > noise));
    testrun(60 < nothing);

    testrun(0 == impl_free(codec));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_lost(void) {

    ov_codec *codec = codec_create("{\"mode\":8}");
    ov_codec *asked = codec_create("{\"mode\":8}");
    testrun(codec && asked);
    ov_codec_amr_wb *amr = as_amr_wb(codec);

    int16_t pcm[FRAME_SAMPLES] = {0};
    int16_t out[FRAME_SAMPLES] = {0};
    int16_t same[FRAME_SAMPLES] = {0};
    uint8_t payload[20][100] = {0};

    for (size_t i = 0; i < 20; ++i) {
        sine(pcm, FRAME_SAMPLES, i * FRAME_SAMPLES, 16000);
        testrun(61 == impl_encode(codec, OCTETS(pcm), sizeof(pcm), payload[i],
                                  100));
    }

    for (size_t i = 0; i < 10; ++i) {
        testrun(640 == impl_decode(codec, 65530 + i, payload[i], 61,
                                   OCTETS(out), 640) ||
                (65530 + i > UINT16_MAX));
        testrun(640 == impl_decode(asked, 65530 + i, payload[i], 61,
                                   OCTETS(same), 640));
    }

    // invalid ones do not change anything
    testrun(-1 == impl_decode(codec, 10, payload[10], 60, OCTETS(out), 640));
    testrun(-1 == impl_decode(codec, 10, payload[10], 61, OCTETS(out), 639));
    testrun(-1 == impl_decode(codec, 10, payload[10], 61, 0, 640));
    testrun(-1 == impl_decode(codec, 10, 0, 61, OCTETS(out), 640));
    testrun(-1 == impl_decode(codec, 10, payload[10], 0, OCTETS(out), 640));
    testrun(0 == memcmp(out, same, sizeof(out)));
    testrun(65539 == amr->last_seq_number);

    // asked for the lost one, or not: the next frame is the same
    testrun(640 == impl_decode(asked, 65540, 0, 0, OCTETS(same), 640));
    testrun(500 < rms(same, FRAME_SAMPLES));
    testrun(640 ==
            impl_decode(asked, 65541, payload[11], 61, OCTETS(same), 640));
    testrun(640 ==
            impl_decode(codec, 65541, payload[11], 61, OCTETS(out), 640));
    testrun(0 == memcmp(out, same, sizeof(out)));

    // an old one is no gap
    testrun(640 ==
            impl_decode(codec, 65539, payload[9], 61, OCTETS(out), 640));
    testrun(65541 == amr->last_seq_number);

    // a lost payload was as long as the one before
    amr->last_num_frames = 3;
    testrun(-1 == impl_decode(codec, 65542, 0, 0, OCTETS(out), 640));
    int16_t three[3 * FRAME_SAMPLES] = {0};
    testrun(1920 == impl_decode(codec, 65542, 0, 0, OCTETS(three), 1920));

    testrun(0 == impl_free(codec));
    testrun(0 == impl_free(asked));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* As it is used: 48 kHz, 20 ms at once */
static int test_via_factory(void) {

    ov_codec_factory *factory = ov_codec_factory_create_standard();
    testrun(factory);

    ov_value *json = ov_value_json_decode("{\"codec\":\"amr_wb\",\"mode\":5}");
    ov_codec *codec = ov_codec_factory_get_codec_from_value(factory, json, 1);
    testrun(codec);

    ov_value *value = ov_codec_to_value(codec);
    testrun(0 == strcmp("amr_wb", ov_value_get_string(
                                      ov_value_object_get(value, "codec"))));
    testrun(5 == ov_value_get_number(ov_value_object_get(value, "mode")));
    ov_value_free(value);
    ov_value_free(json);

    int16_t in[960] = {0};
    int16_t out[960] = {0};
    uint8_t payload[200] = {0};

    for (uint64_t seq = 0; seq < 50; ++seq) {

        sine(in, 960, seq * 960, 48000);

        const int32_t octets = ov_codec_encode(codec, OCTETS(in), sizeof(in),
                                               payload, sizeof(payload));

        testrun((int32_t)payload_octets(1, 5, false) == octets);
        testrun(sizeof(out) == ov_codec_decode(codec, seq, payload,
                                               (size_t)octets, OCTETS(out),
                                               sizeof(out)));

        const double level = rms(out, 960);
        testrun((seq < 4) || ((4500 < level) && (6500 > level)));
    }

    testrun(0 == ov_codec_free(codec));
    testrun(0 == ov_codec_factory_free(factory));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_parameters);
    testrun_test(test_payload_format);
    testrun_test(test_payload_invalid);
    testrun_test(test_encode_decode);
    testrun_test(test_encode);
    testrun_test(test_dtx);
    testrun_test(test_lost);
    testrun_test(test_via_factory);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
