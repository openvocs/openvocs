/***

Copyright   2018        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)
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

    This file is part of the openvocs project. http://openvocs.org

***/ /**

     \file               ov_codec_opus_tests.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-02-28

     \ingroup            empty

     \brief              empty

 **/

#include "ov_codec_opus.c"

#include <math.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_utils.h>

#include "../include/ov_codec_factory.h"
#include <ov_test/ov_test.h>

#include <ov_base/ov_buffer.h>

/******************************************************************************
 *                         MANUAL encoding / decoding
 ******************************************************************************/

static ov_buffer *generate_pcm_sin(double freq_hz, double samplerate_hz,
                                   uint64_t frame_length_usecs) {

    /* Code taken from ov_pcm_gen.c - could not use their functions directly
     * because ov_pcm16s depends on ov_codec, thus would create cyclic
     * dependencies ...
     */
    const size_t num_samples =
        frame_length_usecs * samplerate_hz / (1000 * 1000);

    const size_t length = num_samples * sizeof(int16_t);

    OV_ASSERT(0 != length);

    ov_buffer *buffer = ov_buffer_create(length);

    OV_ASSERT(0 != buffer);
    OV_ASSERT(0 != buffer->start);
    OV_ASSERT(length <= buffer->capacity);

    buffer->length = length;

    int16_t *output = (int16_t *)buffer->start;

    double phase = 0;
    double amplitude = 0;

    const double PHASE_SHIFT_PER_SAMPLE = 2.0 * M_PI / samplerate_hz;

    for (size_t i = 0; i < num_samples; i++) {

        phase += PHASE_SHIFT_PER_SAMPLE * freq_hz;

        amplitude = sin(phase) * INT16_MAX;

        if (2.0 * M_PI < phase) {

            phase = asin(sin(phase));
            amplitude = sin(phase) * INT16_MAX;
        }

        *output = (int16_t)amplitude;
        output++;
    }

    return buffer;
}

/*----------------------------------------------------------------------------*/

static int16_t *interleave(size_t num_samples, int16_t const *in_1,
                           int16_t const *in_2, int16_t *out) {

    OV_ASSERT(0 != num_samples);
    OV_ASSERT(0 != num_samples);
    OV_ASSERT(0 != in_1);
    OV_ASSERT(0 != in_2);
    OV_ASSERT(0 != out);

    for (size_t i = 0; num_samples > i; ++i) {

        out[2 * i] = in_1[i];
        out[2 * i + 1] = in_2[i];
    }

    return out;
}

/*----------------------------------------------------------------------------*/

static ov_buffer *encode(ov_buffer const *in, int samplerate_hz, int channels) {

    const size_t samples_per_frame = in->length / (sizeof(int16_t) * channels);
    const size_t out_max_len = 8 * 1024;

    int error = OPUS_OK;

    OpusEncoder *encoder = opus_encoder_create(samplerate_hz, channels,
                                               OPUS_APPLICATION_VOIP, &error);

    if (OPUS_OK != error) {
        testrun_log_failure("Opus encoder: Error %i (OK = %i)\n", error,
                            OPUS_OK);
        return 0;
    }

    OV_ASSERT(0 != encoder);

    ov_buffer *out = ov_buffer_create(out_max_len);

    int retval = opus_encode(encoder, (int16_t *)in->start, samples_per_frame,
                             (unsigned char *)out->start, out->capacity);

    opus_encoder_destroy(encoder);

    out->length = (size_t)retval;

    if (0 > retval) {

        testrun_log_failure("Opus encode error: %i\n", retval);
        out = ov_buffer_free(out);
    }

    encoder = 0;

    return out;
}
/*---------------------------------------------------------------------------*/

const char *test_data = "testdata";

/*---------------------------------------------------------------------------*/

static int test_ov_codec_opus_id(void) {

    testrun(0 == strcmp("opus", ov_codec_opus_id()));
    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static int test_impl_codec_create(void) {

    ov_codec *codec = impl_codec_create(0, 0);

    ov_codec_opus *codec_opus = (ov_codec_opus *)codec;

    testrun(0 != codec);

    testrun(impl_type_id == codec->type_id);
    testrun(impl_free == codec->free);
    testrun(impl_encode == codec->encode);
    testrun(impl_decode == codec->decode);
    testrun(impl_get_parameters == codec->get_parameters);
    testrun(0 == codec_opus->last_seq_number);

    /* Check that codec was set to default values */
    ov_value *params = codec->get_parameters(codec);
    testrun(0 != params);

    uint32_t sample_rate_hertz =
        ov_codec_parameters_get_sample_rate_hertz(params);

    ov_value *null_params = ov_value_object();

    testrun(ov_codec_parameters_get_sample_rate_hertz(null_params) ==
            sample_rate_hertz);

    null_params = ov_value_free(null_params);
    params = ov_value_free(params);
    codec = codec->free(codec);
    testrun(0 == codec);

    params = ov_value_object();
    ov_codec_parameters_set_sample_rate_hertz(params, 24000);

    codec = impl_codec_create(0, params);
    params = ov_value_free(params);
    testrun(0 == params);

    /* Check that codec was set to default values */
    params = codec->get_parameters(codec);
    testrun(0 != params);

    sample_rate_hertz = ov_codec_parameters_get_sample_rate_hertz(params);

    testrun(24000 == sample_rate_hertz);

    params = ov_value_free(params);
    testrun(0 == params);

    codec = codec->free(codec);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static int test_impl_free(void) {

    testrun(0 == impl_free(0));

    ov_codec *codec = impl_codec_create(0, 0);
    codec = impl_free(codec);
    testrun(0 == codec);

    ov_value *json = ov_value_object();
    ov_codec_parameters_set_sample_rate_hertz(json, 41233);

    codec = impl_codec_create(0, json);
    json = ov_value_free(json);
    codec = impl_free(codec);
    testrun(0 == codec);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

/* at 48k, Opus allows for 120, 240, 480, 960 samples, 2 bytes each */
#define INPUT_BUFFER_SIZE_BYTES (240 * 2)
#define BUFFER_SIZE_BYTES 1024

static int test_impl_encode(void) {

    testrun(0 > impl_decode(0, 0, 0, 0, 0, 0));

    const int32_t input_length = INPUT_BUFFER_SIZE_BYTES;
    uint8_t input[INPUT_BUFFER_SIZE_BYTES];

    uint8_t output[BUFFER_SIZE_BYTES] = {};

    for (size_t i = 0; i < sizeof(input); ++i) {

        input[i] = i;
    }

    ov_value *json = ov_value_object();
    ov_codec_parameters_set_sample_rate_hertz(json, 48000);

    ov_codec *codec = impl_codec_create(0, json);

    json = ov_value_free(json);

    int32_t bytes_written =
        impl_encode(codec, input, input_length, output, BUFFER_SIZE_BYTES);

    testrun(bytes_written > 0);
    testrun(bytes_written <= input_length);

    bool output_nonzero = false;

    for (size_t i = 0; i < (uint32_t)bytes_written; ++i) {

        if (0 != output[i]) {

            output_nonzero = true;
            break;
        }
    }

    testrun(output_nonzero);

    codec = codec->free(codec);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static int test_impl_decode(void) {

    const int samplerate_hz = 48000;

    testrun(0 > impl_decode(0, 0, 0, 0, 0, 0));

    const int32_t input_length = INPUT_BUFFER_SIZE_BYTES;
    uint8_t input[INPUT_BUFFER_SIZE_BYTES];

    uint8_t output[BUFFER_SIZE_BYTES] = {};
    uint8_t decoded[BUFFER_SIZE_BYTES] = {};

    for (size_t i = 0; i < sizeof(input); ++i) {

        input[i] = i;
    }

    ov_value *json = ov_value_object();
    ov_codec_parameters_set_sample_rate_hertz(json, samplerate_hz);

    ov_codec *codec = impl_codec_create(0, json);

    json = ov_value_free(json);

    int32_t enc_bytes_written =
        impl_encode(codec, input, input_length, output, BUFFER_SIZE_BYTES);

    testrun(enc_bytes_written > 0);
    testrun(enc_bytes_written <= input_length);

    int32_t dec_bytes_written =
        impl_decode(codec, 1 + ((ov_codec_opus *)codec)->last_seq_number,
                    output, enc_bytes_written, decoded, BUFFER_SIZE_BYTES);

    testrun(input_length == dec_bytes_written);

    /**************************************************************************
     *                Now check decoding from mono / stereo stream
     **************************************************************************/

    ov_buffer *channel_1 = generate_pcm_sin(150, samplerate_hz, 60000);
    ov_buffer *channel_2 = generate_pcm_sin(500, samplerate_hz, 60000);

    const size_t samples_in_channel_1 = channel_1->length / 2;

    /*-----------------------------------------------------------------------*/
    /* Check mono input */

    testrun_log("Mono input to mono decoder:\n");

    ov_buffer *channel_1_encoded = encode(channel_1, samplerate_hz, 1);

    testrun(0 != channel_1_encoded);
    testrun(0 != channel_1_encoded->length);
    testrun(channel_1->length >= channel_1_encoded->length);

    const size_t samples_in_frame = opus_packet_get_samples_per_frame(
        channel_1_encoded->start, samplerate_hz);

    const size_t samples_in_packet =
        opus_decoder_get_nb_samples(((ov_codec_opus *)codec)->decoder,
                                    channel_1_encoded->start, samplerate_hz);

    ov_buffer *decoded_result = ov_buffer_create(2 * channel_1->length);
    testrun(0 != decoded_result);
    testrun(2 * channel_1->length <= decoded_result->capacity);

    /* Check some parameters of encoded signal */

    testrun(1 == opus_packet_get_nb_channels(channel_1_encoded->start));
    testrun(samples_in_channel_1 == samples_in_packet);

    testrun_log("Opus packet contains %i channels, %zu samples per "
                "frame&channel, %zu samples in packet\n",
                opus_packet_get_nb_channels(channel_1_encoded->start),
                samples_in_frame, samples_in_packet);

    /* And decode */

    memset(decoded_result->start, 0, decoded_result->capacity);

    decoded_result->length =
        impl_decode(codec, 1 + ((ov_codec_opus *)codec)->last_seq_number,
                    channel_1_encoded->start, channel_1_encoded->length,
                    decoded_result->start, decoded_result->capacity);

    testrun_log("Decoded %zu samples, expected %zu samples\n",
                decoded_result->length / 2, samples_in_packet);
    testrun_log("Decoded to %zu bytes, expected %zu bytes\n",
                decoded_result->length, channel_1->length);

    testrun(decoded_result->length == channel_1->length);

    memset(decoded_result->start, 0, decoded_result->capacity);

    channel_1_encoded = ov_buffer_free(channel_1_encoded);
    testrun(0 == channel_1_encoded);

    /*-----------------------------------------------------------------------*/
    /* Check stereo input */

    testrun_log("Stereo input to mono decoder:\n");

    ov_buffer *interleaved = ov_buffer_create(2 * channel_1->length);
    testrun(0 != interleaved);
    testrun(2 * channel_1->length <= interleaved->capacity);

    testrun((int16_t *)interleaved->start ==
            interleave(samples_in_channel_1, (int16_t *)channel_1->start,
                       (int16_t *)channel_2->start,
                       (int16_t *)interleaved->start));

    interleaved->length = 2 * samples_in_channel_1 * sizeof(int16_t);

    ov_buffer *interleaved_encoded = encode(interleaved, samplerate_hz, 2);

    testrun(0 != interleaved_encoded);
    testrun(0 != interleaved_encoded->length);
    testrun(interleaved->length >= interleaved_encoded->length);

    const size_t samples_in_frame_stereo = opus_packet_get_samples_per_frame(
        interleaved_encoded->start, samplerate_hz);

    const size_t samples_in_packet_stereo =
        opus_decoder_get_nb_samples(((ov_codec_opus *)codec)->decoder,
                                    interleaved_encoded->start, samplerate_hz);

    /* Check some parameters of encoded signal */

    testrun(2 == opus_packet_get_nb_channels(interleaved_encoded->start));

    testrun_log("Opus packet contains %i channels, %zu samples per "
                "frame&channel, %zu samples in packet\n",
                opus_packet_get_nb_channels(interleaved_encoded->start),
                samples_in_frame_stereo, samples_in_packet_stereo);

    /* And decode */

    memset(decoded_result->start, 0, decoded_result->capacity);

    decoded_result->length =
        impl_decode(codec, 1 + ((ov_codec_opus *)codec)->last_seq_number,
                    interleaved_encoded->start, interleaved_encoded->length,
                    decoded_result->start, decoded_result->capacity);

    testrun_log("Decoded %zu samples, expected %zu samples\n",
                decoded_result->length / 2, samples_in_packet);
    testrun_log("Decoded to %zu bytes, expected %zu bytes\n",
                decoded_result->length, channel_1->length);

    testrun(decoded_result->length == channel_1->length);

    memset(decoded_result->start, 0, decoded_result->capacity);

    interleaved = ov_buffer_free(interleaved);
    interleaved_encoded = ov_buffer_free(interleaved_encoded);

    testrun(0 == interleaved);
    testrun(0 == interleaved_encoded);

    /**************************************************************************
     *                                  Clean up
     **************************************************************************/

    channel_1 = ov_buffer_free(channel_1);
    channel_2 = ov_buffer_free(channel_2);

    decoded_result = ov_buffer_free(decoded_result);

    codec = codec->free(codec);

    testrun(0 == channel_1);
    testrun(0 == channel_2);

    testrun(0 == decoded_result);

    testrun(0 == codec);

    return testrun_log_success();
}

#undef INPUT_BUFFER_SIZE_BYTES
#undef BUFFER_SIZE_BYTES

/*---------------------------------------------------------------------------*/

static int test_impl_get_parameters(void) {

    testrun(0 == impl_get_parameters(0));

    ov_codec *codec = impl_codec_create(0, 0);
    ov_value *json = impl_get_parameters(codec);

    testrun(0 != json);

    uint32_t sample_rate_hertz = ov_codec_parameters_get_sample_rate_hertz(0);

    testrun(sample_rate_hertz ==
            ov_codec_parameters_get_sample_rate_hertz(json));

    json = ov_value_free(json);
    codec->free(codec);

    json = ov_value_object();
    testrun(ov_codec_parameters_set_sample_rate_hertz(json, 24000));

    codec = impl_codec_create(0, json);

    json = ov_value_free(json);

    json = codec->get_parameters(codec);

    testrun(24000 == ov_codec_parameters_get_sample_rate_hertz(json));

    json = ov_value_free(json);
    codec->free(codec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_impl_get_samplesrate_hertz(void) {

    uint32_t samplerate_hz = 16000;

    ov_value *json = ov_value_object();
    ov_codec_parameters_set_sample_rate_hertz(json, samplerate_hz);

    ov_codec *codec = impl_codec_create(0, json);
    testrun(0 != codec);

    json = ov_value_free(json);
    testrun(0 == json);

    testrun(samplerate_hz == impl_get_samplerate_hertz(codec));

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    json = ov_value_object();
    ov_codec_parameters_set_sample_rate_hertz(json, samplerate_hz);

    codec = impl_codec_create(0, json);
    testrun(0 != codec);

    json = ov_value_free(json);
    testrun(0 == json);

    testrun(samplerate_hz == impl_get_samplerate_hertz(codec));

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_lost_frames(void) {

    ov_codec_opus codec = {0};

    // Nothing seen yet - nothing lost
    testrun(0 == lost_frames(&codec, 17));

    codec.seq_number_seen = true;
    codec.last_seq_number = 10;

    testrun(0 == lost_frames(&codec, 11));
    testrun(1 == lost_frames(&codec, 12));
    testrun(4 == lost_frames(&codec, 15));

    // Duplicates and frames which arrive too late
    testrun(0 == lost_frames(&codec, 10));
    testrun(0 == lost_frames(&codec, 9));
    testrun(0 == lost_frames(&codec, 0));

    // RTP sequence numbers wrap around at 16 bit
    codec.last_seq_number = 65535;
    testrun(0 == lost_frames(&codec, 0));
    testrun(2 == lost_frames(&codec, 2));
    testrun(0 == lost_frames(&codec, 65534));

    // 64 bit counters do not
    codec.last_seq_number = 70000;
    testrun(0 == lost_frames(&codec, 70001));
    testrun(1 == lost_frames(&codec, 70002));
    testrun(0 == lost_frames(&codec, 69999));

    /* Which is kept as the last one: a few behind is overtaken, far behind is
     * a sender which started again - nothing was concealed for 32768 frames */
    testrun(ov_codec_is_newer(true, 10, 11));
    testrun(ov_codec_is_newer(true, 65535, 0));
    testrun(!ov_codec_is_newer(true, 10, 9));
    testrun(!ov_codec_is_newer(true, 10, 65535));
    testrun(!ov_codec_is_newer(true, 2000, 1000));
    testrun(ov_codec_is_newer(true, 2000, 999));
    testrun(ov_codec_is_newer(true, 10, 10 + 0x8000));
    testrun(ov_codec_is_newer(true, 10, 40000));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_packet_loss(void) {

    char const *config =
        "{\"" OV_CODEC_OPUS_KEY_INBAND_FEC
        "\":true,\"" OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT "\":20}";

    ov_value *json = ov_value_json_parse(config, strlen(config), ov_value_config_default(), NULL);
    testrun(0 != json);

    ov_codec *codec = impl_codec_create(0, json);
    testrun(0 != codec);

    json = ov_value_free(json);

    // The parameters tell about the FEC
    json = impl_get_parameters(codec);
    testrun(0 != json);
    testrun(
        ov_value_is_true(ov_value_pointer_get(json, "/" OV_CODEC_OPUS_KEY_INBAND_FEC)));
    testrun(20 == ov_value_get_number(ov_value_pointer_get(
                      json, "/" OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT)));
    json = ov_value_free(json);

    // Invalid loss
    char const *invalid =
        "{\"" OV_CODEC_OPUS_KEY_INBAND_FEC
        "\":true,\"" OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT "\":101}";

    json = ov_value_json_parse(invalid, strlen(invalid), ov_value_config_default(), NULL);
    testrun(0 != json);
    testrun(0 == impl_codec_create(0, json));
    json = ov_value_free(json);

#define FRAME_SAMPLES 960
#define NUM_FRAMES 12

    static uint8_t encoded[NUM_FRAMES][1500];
    int32_t encoded_len[NUM_FRAMES] = {0};

    size_t sample = 0;

    for (size_t f = 0; f < NUM_FRAMES; ++f) {

        int16_t pcm[FRAME_SAMPLES];

        for (size_t i = 0; i < FRAME_SAMPLES; ++i, ++sample) {
            pcm[i] = (int16_t)(8000.0 * sin(2.0 * M_PI * 440.0 *
                                            (double)sample / 48000.0));
        }

        encoded_len[f] = impl_encode(codec, (uint8_t *)pcm, sizeof(pcm),
                                     encoded[f], sizeof(encoded[f]));

        testrun(0 < encoded_len[f]);
    }

    int16_t decoded[2 * FRAME_SAMPLES] = {0};
    const int32_t frame_bytes = FRAME_SAMPLES * sizeof(int16_t);

    // In sequence
    for (size_t f = 0; f < 4; ++f) {
        testrun(frame_bytes ==
                impl_decode(codec, f, encoded[f], (size_t)encoded_len[f],
                            (uint8_t *)decoded, sizeof(decoded)));
    }

    // Frame 4 got lost: We still get exactly the frame we hand over
    testrun(frame_bytes == impl_decode(codec, 5, encoded[5],
                                       (size_t)encoded_len[5],
                                       (uint8_t *)decoded, sizeof(decoded)));

    // Frame 6 got lost, frame 7 is there: it has some of frame 6
    memset(decoded, 0, sizeof(decoded));
    uint8_t *const out = (uint8_t *)decoded;
    const size_t next = (size_t)encoded_len[7];

    testrun(0 > ov_codec_opus_decode_lost(0, 6, encoded[7], next, out,
                                          sizeof(decoded)));
    testrun(0 > ov_codec_opus_decode_lost(codec, 6, 0, next, out,
                                          sizeof(decoded)));
    testrun(0 > ov_codec_opus_decode_lost(codec, 6, encoded[7], 0, out,
                                          sizeof(decoded)));
    testrun(0 > ov_codec_opus_decode_lost(codec, 6, encoded[7], next, 0,
                                          sizeof(decoded)));
    testrun(0 > ov_codec_opus_decode_lost(codec, 6, encoded[7], next, out,
                                          (size_t)frame_bytes - 1));
    testrun(frame_bytes == ov_codec_opus_decode_lost(codec, 6, encoded[7],
                                                     next, out,
                                                     sizeof(decoded)));

    double energy = 0;
    for (size_t i = 0; i < FRAME_SAMPLES; ++i)
        energy += (double)decoded[i] * decoded[i];

    // about as loud as the tone
    const double level = sqrt(energy / FRAME_SAMPLES);
    testrun((2000 < level) && (9000 > level));

    testrun(frame_bytes ==
            impl_decode(codec, 7, encoded[7], next, out, sizeof(decoded)));

    // More frames lost than we conceal
    testrun(frame_bytes == impl_decode(codec, 11, encoded[11],
                                       (size_t)encoded_len[11],
                                       (uint8_t *)decoded, sizeof(decoded)));

    // Ask for a concealed frame: No input at all
    memset(decoded, 0, sizeof(decoded));

    testrun(frame_bytes ==
            impl_decode(codec, 12, 0, 0, (uint8_t *)decoded, sizeof(decoded)));

    bool concealed_nonzero = false;

    for (size_t i = 0; i < FRAME_SAMPLES; ++i) {
        concealed_nonzero = concealed_nonzero || (0 != decoded[i]);
    }

    // The tone goes on
    testrun(concealed_nonzero);

    // Too small for a concealed frame
    testrun(0 > impl_decode(codec, 13, 0, 0, (uint8_t *)decoded, 10));

    // Input without length and the other way round remain errors
    testrun(0 > impl_decode(codec, 13, encoded[0], 0, (uint8_t *)decoded,
                            sizeof(decoded)));
    testrun(0 >
            impl_decode(codec, 13, 0, 10, (uint8_t *)decoded, sizeof(decoded)));

    codec = codec->free(codec);
    testrun(0 == codec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_unaligned_buffers(void) {

    ov_codec *codec = impl_codec_create(0, 0);
    testrun(0 != codec);

    // Same PCM at an even and an odd address
    static int16_t pcm[FRAME_SAMPLES];
    static uint8_t shifted[sizeof(pcm) + 1];

    for (size_t i = 0; i < FRAME_SAMPLES; ++i) {
        pcm[i] = (int16_t)(8000.0 * sin(2.0 * M_PI * 440.0 * i / 48000.0));
    }

    memcpy(shifted + 1, pcm, sizeof(pcm));

    uint8_t encoded[1500];

    int32_t encoded_len =
        impl_encode(codec, shifted + 1, sizeof(pcm), encoded, sizeof(encoded));

    testrun(0 < encoded_len);

    static uint8_t decoded[sizeof(pcm) + 1];

    testrun((int32_t)sizeof(pcm) == impl_decode(codec, 0, encoded,
                                                (size_t)encoded_len,
                                                decoded + 1, sizeof(pcm)));

    // The guard byte in front is untouched
    testrun(0 == decoded[0]);

    codec = codec->free(codec);
    testrun(0 == codec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_stereo_channels(void) {

    /* Reject invalid channel configurations */
    ov_value *bad = ov_value_object();
    testrun(ov_value_object_set(bad, OV_KEY_CHANNELS, ov_value_number(0)));
    testrun(0 == impl_codec_create(0, bad));
    bad = ov_value_free(bad);

    bad = ov_value_object();
    testrun(ov_value_object_set(bad, OV_KEY_CHANNELS, ov_value_number(3)));
    testrun(0 == impl_codec_create(0, bad));
    bad = ov_value_free(bad);

    bad = ov_value_object();
    testrun(ov_value_object_set(bad, OV_KEY_CHANNELS, ov_value_number(1.5)));
    testrun(0 == impl_codec_create(0, bad));
    bad = ov_value_free(bad);

    bad = ov_value_object();
    testrun(ov_value_object_set(bad, OV_KEY_CHANNELS, ov_value_string("2")));
    testrun(0 == impl_codec_create(0, bad));
    bad = ov_value_free(bad);

    /* Explicit mono (default) */
    ov_codec *mono = impl_codec_create(0, 0);
    testrun(0 != mono);
    testrun(1 == ov_codec_get_channels(mono));
    mono = mono->free(mono);
    testrun(0 == mono);

    /* Explicit stereo (channels = 2) */
    ov_value *params = ov_value_object();
    testrun(ov_codec_parameters_set_channels(params, 2));
    ov_codec *stereo = impl_codec_create(0, params);
    testrun(0 != stereo);
    testrun(2 == ov_codec_get_channels(stereo));
    params = ov_value_free(params);

    /* Parameters round-trip preserves channels == 2 */
    ov_value *got_params = stereo->get_parameters(stereo);
    testrun(0 != got_params);
    testrun(2 == ov_codec_parameters_get_channels(got_params));
    got_params = ov_value_free(got_params);

    /* Odd / non-multiple-of-4 byte length rejected for stereo */
    uint8_t enc[1500] = {0};
    int16_t stereo_pcm[FRAME_SAMPLES * 2] = {0};
    testrun(0 > impl_encode(stereo, (const uint8_t *)stereo_pcm,
                            sizeof(stereo_pcm) - 2, enc, sizeof(enc)));

    /* Encode stereo with signal on Left channel only (Right = 0) across several
     * frames so Opus encoder converges, then verify L/R separation */
    int16_t decoded[FRAME_SAMPLES * 2] = {0};
    for (uint64_t seq = 0; seq < 5; ++seq) {
        for (size_t i = 0; i < FRAME_SAMPLES; ++i) {
            double t = (double)(seq * FRAME_SAMPLES + i) / 48000.0;
            stereo_pcm[2 * i] = (int16_t)(12000.0 * sin(2.0 * M_PI * 440.0 * t));
            stereo_pcm[2 * i + 1] = 0;
        }
        int32_t elen = impl_encode(stereo, (const uint8_t *)stereo_pcm,
                                   sizeof(stereo_pcm), enc, sizeof(enc));
        testrun(0 < elen);
        int32_t dlen = impl_decode(stereo, seq, enc, (size_t)elen,
                                   (uint8_t *)decoded, sizeof(decoded));
        testrun((int32_t)sizeof(decoded) == dlen);
    }

    double energy_l = 0.0;
    double energy_r = 0.0;
    for (size_t i = 0; i < FRAME_SAMPLES; ++i) {
        energy_l += (double)decoded[2 * i] * (double)decoded[2 * i];
        energy_r += (double)decoded[2 * i + 1] * (double)decoded[2 * i + 1];
    }
    testrun(energy_l > 1e8);
    testrun(energy_l > 50.0 * energy_r);

    /* Stereo PLC (concealment) returns full interleaved stereo frame */
    testrun((int32_t)sizeof(decoded) ==
            impl_decode(stereo, 5, 0, 0, (uint8_t *)decoded, sizeof(decoded)));

    /* Unaligned stereo encode + decode */
    uint8_t shifted_in[sizeof(stereo_pcm) + 1] = {0};
    uint8_t shifted_out[sizeof(decoded) + 1] = {0};
    memcpy(shifted_in + 1, stereo_pcm, sizeof(stereo_pcm));
    int32_t elen = impl_encode(stereo, shifted_in + 1, sizeof(stereo_pcm), enc,
                               sizeof(enc));
    testrun(0 < elen);
    testrun((int32_t)sizeof(decoded) ==
            impl_decode(stereo, 6, enc, (size_t)elen, shifted_out + 1,
                        sizeof(decoded)));
    testrun(0 == shifted_out[0]);

    stereo = stereo->free(stereo);
    testrun(0 == stereo);

    /* Stereo with resampling (16 kHz stereo via codec factory -> 48 kHz PCM) */
    ov_codec_factory *factory = ov_codec_factory_create();
    testrun(0 != factory);
    testrun(0 == ov_codec_opus_install(factory));

    ov_value *rparams = ov_value_object();
    testrun(ov_codec_parameters_set_sample_rate_hertz(rparams, 16000));
    testrun(ov_codec_parameters_set_channels(rparams, 2));
    ov_codec *resampled =
        ov_codec_factory_get_codec(factory, ov_codec_opus_id(), 42, rparams);
    rparams = ov_value_free(rparams);
    testrun(0 != resampled);
    testrun(2 == ov_codec_get_channels(resampled));
    testrun(16000 == ov_codec_get_samplerate_hertz(resampled));

    int32_t r_elen = ov_codec_encode(resampled, (const uint8_t *)stereo_pcm,
                                     sizeof(stereo_pcm), enc, sizeof(enc));
    testrun(0 <= r_elen);
    r_elen = ov_codec_encode(resampled, (const uint8_t *)stereo_pcm,
                             sizeof(stereo_pcm), enc, sizeof(enc));
    testrun(0 < r_elen);
    int32_t r_dlen = ov_codec_decode(resampled, 1, enc, (size_t)r_elen,
                                     (uint8_t *)decoded, sizeof(decoded));
    testrun(0 < r_dlen);
    testrun(0 == (r_dlen % 4));

    resampled = ov_codec_free(resampled);
    testrun(0 == resampled);
    factory = ov_codec_factory_free(factory);
    testrun(0 == factory);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define ARG_TEST_BUFFER_BYTES 1024

static ov_codec *codec_from_json(char const *str) {

    ov_value *params =
        ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);

    OV_ASSERT(0 != params);

    ov_codec *codec = impl_codec_create(0, params);
    params = ov_value_free(params);

    return codec;
}

/*----------------------------------------------------------------------------*/

static int test_create_parameters(void) {

    /* Rates opus does not know, channels we do not support, loss rates
     * which are none: No codec - not one with defaults */
    char const *invalid[] = {
        "{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":44100}",
        "{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":96000}",
        "{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":8001}",
        "{\"" OV_KEY_CHANNELS "\":3}",
        "{\"" OV_KEY_CHANNELS "\":0}",
        "{\"" OV_KEY_CHANNELS "\":\"stereo\"}",
        "{\"" OV_CODEC_OPUS_KEY_INBAND_FEC
        "\":true,\"" OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT "\":101}",
        "{\"" OV_CODEC_OPUS_KEY_INBAND_FEC
        "\":true,\"" OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT "\":-1}",
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        testrun(0 == codec_from_json(invalid[i]));
    }

    /* All the rates of opus */
    const uint32_t rates[] = {8000, 12000, 16000, 24000, 48000};

    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i) {

        char json[100] = {0};
        snprintf(json, sizeof(json), "{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":%u}",
                 (unsigned)rates[i]);

        ov_codec *codec = codec_from_json(json);
        testrun(0 != codec);

        ov_codec_opus *opus = (ov_codec_opus *)codec;

        testrun(rates[i] == impl_get_samplerate_hertz(codec));
        testrun(1 == impl_get_channels(codec));
        /* 20ms assumed, room for 120ms */
        testrun((int)(rates[i] / 50) == opus->last_frame_samples);
        testrun((size_t)rates[i] * 120 / 1000 == opus->scratch_samples);
        testrun(!opus->inband_fec);

        testrun(0 == impl_free(codec));
    }

    /* Mono: Channels are not mentioned. No FEC: Not mentioned either */
    ov_codec *codec = codec_from_json("{\"" OV_CODEC_OPUS_KEY_INBAND_FEC
                                      "\":false,\""
                                      OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT
                                      "\":101}");
    testrun(0 != codec);

    ov_value *params = impl_get_parameters(codec);
    testrun(0 != params);
    testrun(1 == ov_value_object_count(params));
    testrun(48000 == ov_codec_parameters_get_sample_rate_hertz(params));
    testrun(0 == ov_value_object_get(params, OV_KEY_CHANNELS));
    testrun(0 == ov_value_object_get(params, OV_CODEC_OPUS_KEY_INBAND_FEC));
    params = ov_value_free(params);
    testrun(0 == impl_free(codec));

    /* Stereo */
    codec = codec_from_json("{\"" OV_KEY_CHANNELS "\":2}");
    testrun(0 != codec);
    testrun(2 == impl_get_channels(codec));

    params = impl_get_parameters(codec);
    testrun(0 != params);
    testrun(2 == ov_value_object_count(params));
    testrun(2 == ov_codec_parameters_get_channels(params));
    params = ov_value_free(params);
    testrun(0 == impl_free(codec));

    /* FEC with the default loss rate - also if the rate is no number */
    char const *fec_default[] = {
        "{\"" OV_CODEC_OPUS_KEY_INBAND_FEC "\":true}",
        "{\"" OV_CODEC_OPUS_KEY_INBAND_FEC
        "\":true,\"" OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT "\":\"many\"}",
    };

    for (size_t i = 0; i < 2; ++i) {

        codec = codec_from_json(fec_default[i]);
        testrun(0 != codec);

        ov_codec_opus *opus = (ov_codec_opus *)codec;
        testrun(opus->inband_fec);
        testrun(DEFAULT_PACKET_LOSS_PERCENT == opus->packet_loss_percent);

        // the encoder is created with the first encode, with the parameters
        testrun(0 == opus->encoder);
        testrun(ensure_encoder(opus));

        opus_int32 value = -1;
        testrun(OPUS_OK ==
                opus_encoder_ctl(opus->encoder, OPUS_GET_INBAND_FEC(&value)));
        testrun(1 == value);
        testrun(OPUS_OK == opus_encoder_ctl(opus->encoder,
                                            OPUS_GET_PACKET_LOSS_PERC(&value)));
        testrun(DEFAULT_PACKET_LOSS_PERCENT == value);

        testrun(0 == impl_free(codec));
    }

    /* FEC with the limits of the loss rate */
    const int losses[] = {0, 25, 100};

    for (size_t i = 0; i < sizeof(losses) / sizeof(losses[0]); ++i) {

        char json[200] = {0};
        snprintf(json, sizeof(json),
                 "{\"" OV_CODEC_OPUS_KEY_INBAND_FEC
                 "\":true,\"" OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT "\":%i}",
                 losses[i]);

        codec = codec_from_json(json);
        testrun(0 != codec);
        testrun(ensure_encoder((ov_codec_opus *)codec));

        opus_int32 value = -1;
        testrun(OPUS_OK ==
                opus_encoder_ctl(((ov_codec_opus *)codec)->encoder,
                                 OPUS_GET_PACKET_LOSS_PERC(&value)));
        testrun(losses[i] == value);

        params = impl_get_parameters(codec);
        testrun(0 != params);
        testrun(3 == ov_value_object_count(params));
        testrun(ov_value_is_true(
            ov_value_object_get(params, OV_CODEC_OPUS_KEY_INBAND_FEC)));
        testrun(losses[i] ==
                ov_value_get_number(ov_value_object_get(
                    params, OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT)));
        params = ov_value_free(params);

        testrun(0 == impl_free(codec));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_foreign_codec(void) {

    /* Not one of our codecs: Hands off */

    ov_codec *codec = impl_codec_create(0, 0);
    testrun(0 != codec);

    static int16_t pcm[960];
    uint8_t encoded[ARG_TEST_BUFFER_BYTES] = {0};
    const uint8_t untouched[ARG_TEST_BUFFER_BYTES] = {0};
    static int16_t decoded[960];

    int32_t encoded_bytes = impl_encode(codec, (uint8_t *)pcm, sizeof(pcm),
                                        encoded, sizeof(encoded));
    testrun(0 < encoded_bytes);

    const uint32_t type = codec->type;
    codec->type = type + 1;

    uint8_t out[ARG_TEST_BUFFER_BYTES] = {0};

    testrun(0 > impl_encode(codec, (uint8_t *)pcm, sizeof(pcm), out,
                            sizeof(out)));
    testrun(0 == memcmp(out, untouched, sizeof(out)));
    testrun(0 > impl_decode(codec, 1, encoded, (size_t)encoded_bytes,
                            (uint8_t *)decoded, sizeof(decoded)));
    testrun(0 > impl_decode(codec, 1, 0, 0, (uint8_t *)decoded,
                            sizeof(decoded)));
    testrun(!((ov_codec_opus *)codec)->seq_number_seen);
    testrun(0 == impl_get_parameters(codec));
    testrun(0 == impl_get_samplerate_hertz(codec));
    testrun(0 == impl_get_channels(codec));
    testrun(codec == impl_free(codec));

    codec->type = type;

    testrun(0 == impl_get_samplerate_hertz(0));
    testrun(0 == impl_get_channels(0));
    testrun(48000 == impl_get_samplerate_hertz(codec));
    testrun(1 == impl_get_channels(codec));

    testrun((int32_t)sizeof(decoded) ==
            impl_decode(codec, 1, encoded, (size_t)encoded_bytes,
                        (uint8_t *)decoded, sizeof(decoded)));

    testrun(0 == impl_free(codec));

    /* A codec which lost its decoder is freed still */
    codec = impl_codec_create(0, 0);
    testrun(0 != codec);

    ov_codec_opus *opus = (ov_codec_opus *)codec;

    opus_decoder_destroy(opus->decoder);
    opus->decoder = 0;

    /* ... but does not decode */
    testrun(0 > impl_decode(codec, 1, encoded, (size_t)encoded_bytes,
                            (uint8_t *)decoded, sizeof(decoded)));

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_encode_arguments(void) {

    ov_codec *codec = impl_codec_create(0, 0);
    testrun(0 != codec);

    ov_codec_opus *opus = (ov_codec_opus *)codec;

    /* 120ms at 48k and a bit more; the input lies in front of the output,
     * so an output capacity of SIZE_MAX (opus is told at most 6 * 1276
     * octets) never overlaps it, whatever the linker makes of the layout */
    static struct {
        int16_t pcm[5762];
        uint8_t out[4000];
    } args;
    int16_t *pcm = args.pcm;
    uint8_t *out = args.out;
    static const uint8_t untouched[4000];

    testrun(0 > impl_encode(0, (uint8_t *)pcm, 1920, out, sizeof(args.out)));
    testrun(0 > impl_encode(codec, 0, 1920, out, sizeof(args.out)));
    testrun(0 > impl_encode(codec, (uint8_t *)pcm, 1920, 0, sizeof(args.out)));
    testrun(0 > impl_encode(codec, (uint8_t *)pcm, 0, out, sizeof(args.out)));

    /* Half a sample */
    testrun(0 > impl_encode(codec, (uint8_t *)pcm, 1919, out, sizeof(args.out)));

    /* More samples than fit an int - refused before anything is read */
    testrun(0 > impl_encode(codec, (uint8_t *)pcm,
                            2 * ((size_t)INT_MAX + 1), out, sizeof(args.out)));

    /* No frame length opus knows: 100 samples at 48k */
    testrun(0 > impl_encode(codec, (uint8_t *)pcm, 200, out, sizeof(args.out)));

    /* A codec without channels */
    opus->channels = 0;
    testrun(0 > impl_encode(codec, (uint8_t *)pcm, 1920, out, sizeof(args.out)));
    opus->channels = 1;

    /* Unaligned input is copied to the scratch buffer - more than fits in
     * there is no valid frame anyhow */
    testrun(5760 == opus->scratch_samples);
    testrun(0 > impl_encode(codec, ((uint8_t *)pcm) + 1, 5761 * 2, out,
                            sizeof(args.out)));

    /* Whatever opus makes of a tiny output buffer: Nothing is written
     * beyond it */
    testrun(1 >= impl_encode(codec, (uint8_t *)pcm, 1920, out, 1));

    testrun(0 == memcmp(out + 1, untouched, sizeof(args.out) - 1));

    /* Output lengths beyond 32 bit are no problem: Opus is told less */
    int32_t encoded = impl_encode(codec, (uint8_t *)pcm, 1920, out, SIZE_MAX);
    testrun(0 < encoded);
    testrun((int32_t)sizeof(args.out) > encoded);

    /* What we encoded is a frame of 960 samples */
    testrun(960 == opus_packet_get_nb_samples(out, encoded, 48000));

    testrun(0 == impl_free(codec));

    /* Stereo: A frame is 2 samples */
    codec = codec_from_json("{\"" OV_KEY_CHANNELS "\":2}");
    testrun(0 != codec);

    testrun(0 > impl_encode(codec, (uint8_t *)pcm, 960 * 4 - 2, out,
                            sizeof(args.out)));

    encoded = impl_encode(codec, (uint8_t *)pcm, 960 * 4, out, sizeof(args.out));
    testrun(0 < encoded);
    testrun(960 == opus_packet_get_nb_samples(out, encoded, 48000));
    testrun(2 == opus_packet_get_nb_channels(out));

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_decode_arguments(void) {

    ov_codec *codec = impl_codec_create(0, 0);
    testrun(0 != codec);

    ov_codec_opus *opus = (ov_codec_opus *)codec;

    static int16_t pcm[960];
    uint8_t encoded[ARG_TEST_BUFFER_BYTES] = {0};
    static int16_t decoded[960];
    static const int16_t untouched[960];

    for (size_t i = 0; i < 960; ++i) {
        pcm[i] = (int16_t)(8000.0 * sin(2.0 * M_PI * 440.0 * (double)i / 48000.0));
    }

    int32_t encoded_bytes = impl_encode(codec, (uint8_t *)pcm, sizeof(pcm),
                                        encoded, sizeof(encoded));
    testrun(0 < encoded_bytes);

    const size_t len = (size_t)encoded_bytes;
    uint8_t *out = (uint8_t *)decoded;

    testrun(0 > impl_decode(0, 1, encoded, len, out, sizeof(decoded)));
    testrun(0 > impl_decode(codec, 1, encoded, len, 0, sizeof(decoded)));

    /* Input without length or the other way round */
    testrun(0 > impl_decode(codec, 1, encoded, 0, out, sizeof(decoded)));
    testrun(0 > impl_decode(codec, 1, 0, len, out, sizeof(decoded)));

    /* Longer than opus is able to take - refused before anything is read */
    testrun(0 > impl_decode(codec, 1, encoded, (size_t)INT32_MAX + 1, out,
                            sizeof(decoded)));

    /* No room for a single sample */
    testrun(0 > impl_decode(codec, 1, encoded, len, out, 1));

    /* More room than opus is able to take */
    testrun(0 > impl_decode(codec, 1, encoded, len, out, SIZE_MAX));

    /* A codec without channels */
    opus->channels = 0;
    testrun(0 > impl_decode(codec, 1, encoded, len, out, sizeof(decoded)));
    opus->channels = 1;

    /* The frame does not fit */
    testrun(0 > impl_decode(codec, 1, encoded, len, out, sizeof(decoded) - 2));

    /* Garbage is no opus frame */
    uint8_t garbage[] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    testrun(0 > impl_decode(codec, 1, garbage, sizeof(garbage), out,
                            sizeof(decoded)));

    /* Concealing 20ms requires room for 20ms */
    testrun(960 == opus->last_frame_samples);
    testrun(0 > impl_decode(codec, 1, 0, 0, out, sizeof(decoded) - 2));

    /* None of the failures counts as a frame */
    testrun(!opus->seq_number_seen);
    testrun(0 == opus->last_seq_number);
    testrun(0 == memcmp(decoded, untouched, sizeof(decoded)));

    /* Shorter frames: 10ms */
    uint8_t encoded_10ms[ARG_TEST_BUFFER_BYTES] = {0};
    int32_t encoded_10ms_bytes =
        impl_encode(codec, (uint8_t *)pcm, sizeof(pcm) / 2, encoded_10ms,
                    sizeof(encoded_10ms));
    testrun(0 < encoded_10ms_bytes);

    testrun(480 * 2 == impl_decode(codec, 7, encoded_10ms,
                                   (size_t)encoded_10ms_bytes, out,
                                   sizeof(decoded)));
    testrun(opus->seq_number_seen);
    testrun(7 == opus->last_seq_number);
    testrun(480 == opus->last_frame_samples);

    /* A lost frame is assumed to be as long as the one before - 10ms fit
     * where 20ms did not */
    testrun(480 * 2 == impl_decode(codec, 8, 0, 0, out, 480 * 2));
    testrun(8 == opus->last_seq_number);

    /* Longer frame again - the length to conceal follows */
    testrun((int32_t)sizeof(decoded) ==
            impl_decode(codec, 9, encoded, len, out, sizeof(decoded)));
    testrun(960 == opus->last_frame_samples);
    testrun(9 == opus->last_seq_number);

    /* A frame which is late is decoded, but we do not go back in time */
    testrun(480 * 2 == impl_decode(codec, 5, encoded_10ms,
                                   (size_t)encoded_10ms_bytes, out,
                                   sizeof(decoded)));
    testrun(9 == opus->last_seq_number);

    /* Beyond the sequence numbers of RTP there is no wrap around */
    testrun(480 * 2 == impl_decode(codec, 70000, encoded_10ms,
                                   (size_t)encoded_10ms_bytes, out,
                                   sizeof(decoded)));
    testrun(70000 == opus->last_seq_number);

    testrun(480 * 2 == impl_decode(codec, 69999, encoded_10ms,
                                   (size_t)encoded_10ms_bytes, out,
                                   sizeof(decoded)));
    testrun(70000 == opus->last_seq_number);

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static opus_int32 last_packet_duration(ov_codec_opus *opus) {

    opus_int32 duration = -1;

    if (OPUS_OK != opus_decoder_ctl(opus->decoder,
                                    OPUS_GET_LAST_PACKET_DURATION(&duration))) {
        return -1;
    }

    return duration;
}

/*----------------------------------------------------------------------------*/

static int test_walk_through_gap(void) {

    static int16_t pcm[960];
    uint8_t encoded[ARG_TEST_BUFFER_BYTES] = {0};

    ov_codec *encoder = impl_codec_create(0, 0);
    testrun(0 != encoder);

    int32_t encoded_bytes = impl_encode(encoder, (uint8_t *)pcm, sizeof(pcm),
                                        encoded, sizeof(encoded));
    testrun(0 < encoded_bytes);

    testrun(0 == impl_free(encoder));

    const size_t len = (size_t)encoded_bytes;

    ov_codec *codec = impl_codec_create(0, 0);
    testrun(0 != codec);

    ov_codec_opus *opus = (ov_codec_opus *)codec;

    /* The decoder has not decoded anything yet */
    testrun(0 == last_packet_duration(opus));

    /* Nothing lost: Decoder is left alone */
    walk_through_gap(opus, 0, encoded, len);
    testrun(0 == last_packet_duration(opus));

    /* Too many lost: Decoder is left alone */
    walk_through_gap(opus, MAX_CONCEALED_FRAMES + 1, encoded, len);
    testrun(0 == last_packet_duration(opus));

    /* Frame lengths which are none or do not fit our scratch buffer */
    opus->last_frame_samples = 0;
    walk_through_gap(opus, 1, encoded, len);
    testrun(0 == last_packet_duration(opus));

    opus->last_frame_samples = -960;
    walk_through_gap(opus, 1, encoded, len);
    testrun(0 == last_packet_duration(opus));

    opus->last_frame_samples = (int)opus->scratch_samples + 1;
    walk_through_gap(opus, 1, encoded, len);
    testrun(0 == last_packet_duration(opus));

    /* A frame length opus cannot conceal: Given up at the first frame, the
     * redundancy of our frame is not looked at */
    opus->last_frame_samples = 7;
    walk_through_gap(opus, 3, encoded, len);
    testrun(0 == last_packet_duration(opus));

    /* Now for real: 10ms frames lost */
    opus->last_frame_samples = 480;
    walk_through_gap(opus, MAX_CONCEALED_FRAMES, encoded, len);
    testrun(480 == last_packet_duration(opus));

    opus->last_frame_samples = 960;
    walk_through_gap(opus, 1, encoded, len);
    testrun(960 == last_packet_duration(opus));

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A frame after a gap which does not fit the output is refused before the
 * decoder is walked through the gap: the next call walks it as if the failed
 * one never happened */
static int test_gap_with_small_output(void) {

    int16_t pcm[960] = {0};
    for (size_t i = 0; i < 960; ++i) {
        pcm[i] = (int16_t)(8000 * sin(2 * M_PI * 400 * (double)i / 48000.0));
    }

    uint8_t encoded[6][ARG_TEST_BUFFER_BYTES] = {0};
    int32_t lengths[6] = {0};

    ov_codec *encoder = impl_codec_create(0, 0);
    testrun(0 != encoder);

    for (size_t i = 1; i < 6; ++i) {
        lengths[i] = impl_encode(encoder, (uint8_t *)pcm, sizeof(pcm),
                                 encoded[i], sizeof(encoded[i]));
        testrun(0 < lengths[i]);
    }

    testrun(0 == impl_free(encoder));

    ov_codec *codec = impl_codec_create(0, 0);
    ov_codec *reference = impl_codec_create(0, 0);
    testrun((0 != codec) && (0 != reference));

    static int16_t out[960] = {0};
    static int16_t expected[960] = {0};

    testrun(sizeof(out) == impl_decode(codec, 1, encoded[1], lengths[1],
                                       (uint8_t *)out, sizeof(out)));
    testrun(sizeof(out) == impl_decode(reference, 1, encoded[1], lengths[1],
                                       (uint8_t *)out, sizeof(out)));

    // 2 to 4 lost, 5 does not fit
    testrun(0 > impl_decode(codec, 5, encoded[5], lengths[5], (uint8_t *)out,
                            sizeof(out) / 2));
    testrun(1 == ((ov_codec_opus *)codec)->last_seq_number);

    testrun(sizeof(out) == impl_decode(codec, 5, encoded[5], lengths[5],
                                       (uint8_t *)out, sizeof(out)));
    testrun(sizeof(out) == impl_decode(reference, 5, encoded[5], lengths[5],
                                       (uint8_t *)expected,
                                       sizeof(expected)));

    testrun(0 == memcmp(out, expected, sizeof(out)));

    // a packet opus cannot tell the length of is refused as well
    uint8_t invalid[] = {0x03, 0x00};
    testrun(0 > impl_decode(codec, 9, invalid, sizeof(invalid),
                            (uint8_t *)out, sizeof(out)));
    testrun(5 == ((ov_codec_opus *)codec)->last_seq_number);

    testrun(0 == impl_free(codec));
    testrun(0 == impl_free(reference));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_in_place(void) {

    /* libopus does not allow input and output to overlap: refused */

    ov_codec *codec = impl_codec_create(0, 0);
    testrun(0 != codec);

    static uint8_t buffer[4 * FRAME_SAMPLES * sizeof(int16_t)];
    static uint8_t encoded[4000];
    const size_t frame_bytes = FRAME_SAMPLES * sizeof(int16_t);

    for (size_t i = 0; i < FRAME_SAMPLES; ++i) {
        int16_t sample =
            (int16_t)(8000.0 * sin(2.0 * M_PI * 440.0 * i / 48000.0));
        memcpy(buffer + i * sizeof(sample), &sample, sizeof(sample));
    }

    // encode: in place, and to an output within the input
    testrun(0 > impl_encode(codec, buffer, frame_bytes, buffer, 4000));
    testrun(0 > impl_encode(codec, buffer, frame_bytes, buffer + 2, 4000));
    testrun(0 > impl_encode(codec, buffer + 2, frame_bytes, buffer, 4000));

    /* An output in front of the input with a capacity beyond the input: only
     * what libopus may write (6 * 1276 octets) counts */
    static uint8_t wide[6 * 1276 + 4 * FRAME_SAMPLES * sizeof(int16_t)];
    memcpy(wide + 6 * 1276, buffer, frame_bytes);
    testrun(0 < impl_encode(codec, wide + 6 * 1276, frame_bytes, wide,
                            SIZE_MAX));
    memcpy(wide + 6 * 1276 - 1, buffer, frame_bytes);
    testrun(0 > impl_encode(codec, wide + 6 * 1276 - 1, frame_bytes, wide,
                            SIZE_MAX));

    // right behind the input: fine
    int32_t length = impl_encode(codec, buffer, frame_bytes,
                                 buffer + frame_bytes, 4000);
    testrun(0 < length);
    memcpy(encoded, buffer + frame_bytes, (size_t)length);

    // decode: in place, and an output which covers the input
    memcpy(buffer, encoded, (size_t)length);
    testrun(0 > impl_decode(codec, 1, buffer, (size_t)length, buffer,
                            frame_bytes));
    memcpy(buffer + frame_bytes, encoded, (size_t)length);
    testrun(0 > impl_decode(codec, 1, buffer + frame_bytes, (size_t)length,
                            buffer, frame_bytes + 1));

    // right before the input: fine
    testrun((int32_t)frame_bytes == impl_decode(codec, 1, buffer + frame_bytes,
                                                (size_t)length, buffer,
                                                frame_bytes));

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Mixer and VAD only decode: no encoder for them (about 30 KB each) */
static int test_encoder_on_demand(void) {

    ov_codec *codec = codec_from_json(
        "{\"" OV_CODEC_OPUS_KEY_INBAND_FEC
        "\":true,\"" OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT "\":33}");
    testrun(0 != codec);

    ov_codec_opus *opus = (ov_codec_opus *)codec;
    testrun(0 == opus->encoder);

    static int16_t pcm[960];
    static int16_t decoded[960];
    uint8_t encoded[ARG_TEST_BUFFER_BYTES] = {0};

    // decoding needs no encoder
    ov_codec *other = impl_codec_create(0, 0);
    testrun(0 != other);
    int32_t bytes = impl_encode(other, (uint8_t *)pcm, sizeof(pcm), encoded,
                                sizeof(encoded));
    testrun(0 < bytes);
    testrun(0 != ((ov_codec_opus *)other)->encoder);
    testrun(0 == impl_free(other));

    testrun((int32_t)sizeof(decoded) ==
            impl_decode(codec, 1, encoded, (size_t)bytes, (uint8_t *)decoded,
                        sizeof(decoded)));
    testrun(0 == opus->encoder);

    // the first encode creates it, with the parameters of the codec
    testrun(0 < impl_encode(codec, (uint8_t *)pcm, sizeof(pcm), encoded,
                            sizeof(encoded)));
    testrun(0 != opus->encoder);

    opus_int32 value = -1;
    testrun(OPUS_OK ==
            opus_encoder_ctl(opus->encoder, OPUS_GET_INBAND_FEC(&value)));
    testrun(1 == value);
    testrun(OPUS_OK ==
            opus_encoder_ctl(opus->encoder, OPUS_GET_PACKET_LOSS_PERC(&value)));
    testrun(33 == value);

    OpusEncoder *encoder = opus->encoder;
    testrun(0 < impl_encode(codec, (uint8_t *)pcm, sizeof(pcm), encoded,
                            sizeof(encoded)));
    testrun(encoder == opus->encoder);

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_codec_opus", test_ov_codec_opus_id, test_impl_codec_create,
            test_impl_free, test_impl_encode, test_impl_decode,
            test_impl_get_parameters, test_impl_get_samplesrate_hertz,
            test_lost_frames, test_packet_loss, test_unaligned_buffers,
            test_stereo_channels, test_create_parameters, test_foreign_codec,
            test_encode_arguments, test_decode_arguments,
            test_walk_through_gap, test_gap_with_small_output, test_in_place,
            test_encoder_on_demand);

/*----------------------------------------------------------------------------*/
