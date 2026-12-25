/***

Copyright   2017        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)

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

     \file               ov_codec_tests.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2017-12-06

     \ingroup            empty

     \brief              empty

 **/

#include "ov_codec.c"

#include "../include/ov_codec_factory.h"
#include "../include/ov_codec_g711.h"
#include "../include/ov_codec_opus.h"
#include "../include/ov_codec_pcm16_signed.h"
#include "../include/ov_codec_raw.h"
#include <math.h>
#include <ov_arch/ov_arch_math.h>
#include <ov_base/ov_utils.h>
#include <ov_test/ov_test.h>

/*****************************************************************************
                                   Test codec
 ****************************************************************************/

#define TEST_CODEC_TYPE_ID "test_codec"

static const char *test_codec_type_id(const ov_codec *codec) { UNUSED(codec); return TEST_CODEC_TYPE_ID; }

/*----------------------------------------------------------------------------*/

static ov_codec *test_codec_free(ov_codec *codec) {

    if (0 != codec) {

        free(codec);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static int32_t test_codec_encode(ov_codec *codec, const uint8_t *input,
                                 size_t length, uint8_t *output,
                                 size_t max_out_length) {

    if ((0 == codec) || (0 == input) || (0 == output)) {
        goto error;
    }

    size_t bytes_encoded = 0;

    for (size_t i = 0; i < OV_MIN(length, max_out_length); ++i) {

        output[i] = 1 + input[i];

        ++bytes_encoded;
    }

    return bytes_encoded;

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

static int32_t test_codec_decode(ov_codec *codec, uint64_t seq_number,
                                 const uint8_t *input, size_t length,
                                 uint8_t *output, size_t max_out_length) {

    UNUSED(seq_number);

    if ((0 == codec) || (0 == input) || (0 == output)) {
        goto error;
    }

    size_t bytes_decoded = 0;

    for (size_t i = 0; i < OV_MIN(length, max_out_length); ++i) {

        output[i] = input[i] - 1;
        ++bytes_decoded;
    }

    return bytes_decoded;

error:

    return -1;
}

/*----------------------------------------------------------------------------*/

static ov_value const *TEST_PARAMETERS =
    (ov_value *)(&TEST_PARAMETERS);

static ov_value *test_codec_get_parameters(const ov_codec *codec) {

    if (0 == codec)
        return 0;

    return (ov_value *)TEST_PARAMETERS;
}

/*----------------------------------------------------------------------------*/

static const uint32_t TEST_SAMPLERATE = 123;

static uint32_t test_codec_get_samplerate_hertz(const ov_codec *codec) {

    UNUSED(codec);

    return TEST_SAMPLERATE;
}

/*----------------------------------------------------------------------------*/

static uint32_t get_samplerate_hertz_16k(ov_codec const *codec) {

    UNUSED(codec);

    return 16000;
}

/*----------------------------------------------------------------------------*/

static ov_codec *get_test_codec(void) {

    ov_codec *codec = calloc(1, sizeof(ov_codec));

    OV_ASSERT(0 != codec);

    *codec = (ov_codec){

        .type_id = test_codec_type_id,
        .free = test_codec_free,
        .encode = test_codec_encode,
        .decode = test_codec_decode,
        .get_parameters = test_codec_get_parameters,
        .get_samplerate_hertz = test_codec_get_samplerate_hertz,

    };

    return codec;
}

/*----------------------------------------------------------------------------
 *  HELPERS
 *----------------------------------------------------------------------------*/

ov_value *create_test_json(const ov_codec *codec) {

    UNUSED(codec);

    ov_value *json = ov_value_object();

    ov_value_object_set(json, "test", ov_value_string("test"));

    return json;
}

/*----------------------------------------------------------------------------*/

static const char *codec_id(const ov_codec *codec) { UNUSED(codec); return "R'Lyeh"; }

static ov_codec *test_codec_free_refused(ov_codec *codec) { return codec; }

/*----------------------------------------------------------------------------
 * TESTS
 *----------------------------------------------------------------------------*/

static int test_ov_codec_free(void) {

    testrun(0 == ov_codec_free(0));

    ov_codec *codec = get_test_codec();

    codec = ov_codec_free(codec);

    testrun(0 == codec);

    /* A codec whose free refuses is still there and is used further:
     * it keeps its resampling, it would take PCM of the wrong sample
     * rate otherwise */

    codec = get_test_codec();
    codec->free = test_codec_free_refused;
    codec->resampling = resampling_create(16000, 1);
    testrun(0 != codec->resampling);

    testrun(codec == ov_codec_free(codec));
    testrun(0 != codec->resampling);

    /* ... and the resampling is gone with the codec */

    codec->free = test_codec_free;
    codec = ov_codec_free(codec);
    testrun(0 == codec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_codec_type_id(void) {

    testrun(0 == strcmp(CODEC_NONE_STRING, ov_codec_type_id(0)));

    ov_codec *codec = get_test_codec();
    testrun(0 != codec);

    testrun(0 == strcmp(TEST_CODEC_TYPE_ID, ov_codec_type_id(codec)));

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_codec_encode(void) {

    testrun(0 > ov_codec_encode(0, 0, 0, 0, 0));

    uint8_t input[] = {1, 2, 3, 4, 5};
    uint8_t output[12 * 4] = {0};

    size_t input_len = sizeof(input);
    size_t output_len = sizeof(output);

    ov_codec *c = get_test_codec();

    testrun(0 > ov_codec_encode(c, 0, 0, 0, 0));
    testrun(0 > ov_codec_encode(0, input, 0, 0, 0));
    testrun(0 > ov_codec_encode(c, input, 0, 0, 0));
    testrun(0 > ov_codec_encode(0, 0, input_len, 0, 0));
    testrun(0 > ov_codec_encode(c, 0, input_len, 0, 0));
    testrun(0 > ov_codec_encode(0, input, input_len, 0, 0));
    testrun(0 > ov_codec_encode(c, input, input_len, 0, 0));
    testrun(0 > ov_codec_encode(0, 0, 0, output, 0));
    testrun(0 > ov_codec_encode(c, 0, 0, output, 0));
    testrun(0 > ov_codec_encode(0, input, 0, output, 0));
    testrun(0 == ov_codec_encode(c, input, 0, output, 0));
    testrun(0 > ov_codec_encode(0, input, input_len, output, 0));
    testrun(0 == ov_codec_encode(c, input, input_len, output, 0));
    testrun(0 > ov_codec_encode(0, 0, 0, 0, output_len));
    testrun(0 > ov_codec_encode(c, 0, 0, 0, output_len));
    testrun(0 > ov_codec_encode(0, input, 0, 0, output_len));
    testrun(0 > ov_codec_encode(c, input, 0, 0, output_len));
    testrun(0 > ov_codec_encode(0, 0, input_len, 0, output_len));
    testrun(0 > ov_codec_encode(c, 0, input_len, 0, output_len));
    testrun(0 > ov_codec_encode(0, input, input_len, 0, output_len));
    testrun(0 > ov_codec_encode(c, input, input_len, 0, output_len));
    testrun(0 > ov_codec_encode(0, 0, 0, output, output_len));
    testrun(0 > ov_codec_encode(c, 0, 0, output, output_len));
    testrun(0 > ov_codec_encode(0, input, 0, output, output_len));
    testrun(0 == ov_codec_encode(c, input, 0, output, output_len));
    testrun(0 > ov_codec_encode(0, 0, 0, output, output_len));
    testrun(0 > ov_codec_encode(c, 0, 0, output, output_len));
    testrun(0 > ov_codec_encode(0, 0, input_len, output, output_len));
    testrun(0 > ov_codec_encode(c, 0, input_len, output, output_len));
    testrun(0 > ov_codec_encode(0, input, input_len, output, output_len));
    testrun(sizeof(input) ==
            ov_codec_encode(c, input, input_len, output, output_len));

    for (size_t i = 0; i < sizeof(input); ++i) {
        testrun(1 + input[i] == output[i]);
    }

    memset(output, 0, sizeof(output));

    testrun(2 == ov_codec_encode(c, input, input_len, output, 2));

    testrun(1 + input[0] == output[0]);
    testrun(1 + input[1] == output[1]);

    for (size_t i = 2; i < sizeof(input); ++i) {
        testrun(0 == output[i]);
    }

    memset(output, 0, sizeof(output));

    testrun(2 == ov_codec_encode(c, input, 2, output, output_len));

    testrun(1 + input[0] == output[0]);
    testrun(1 + input[1] == output[1]);

    for (size_t i = 2; i < sizeof(input); ++i) {
        testrun(0 == output[i]);
    }

    // Test resampling
    // Test using 16kHz - that is, when decoding.
    // input is 12 samples.
    // Decoded to 48k, thus the length increase to 4 * 12 = 48 samples

    const int16_t test_input[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const int16_t test_input_len = sizeof(test_input) / sizeof(test_input[0]);

    c->get_samplerate_hertz = get_samplerate_hertz_16k;
    testrun(ov_codec_enable_resampling(c));

    // 12 samples, from 48k to 16k => 12/3 = 4 samples aka 4 * 2 bytes
    testrun((2 * test_input_len) / 3 ==
            ov_codec_encode(c, (uint8_t *)test_input, sizeof(test_input),
                            output, sizeof(output)));

    c = ov_codec_free(c);
    testrun(0 == c);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_codec_decode(void) {

    testrun(0 > ov_codec_decode(0, 0, 0, 0, 0, 0));

    uint8_t input[] = {1, 2, 3, 4, 5};

    // Let's give us some buffer for the output
    uint8_t resample_output[sizeof(input) * 10] = {0};

    size_t input_len = sizeof(input);
    size_t output_len = sizeof(resample_output);

    ov_codec *c = get_test_codec();

    testrun(0 > ov_codec_decode(c, 0, 0, 0, 0, 0));
    testrun(0 > ov_codec_decode(0, 0, input, 0, 0, 0));
    testrun(0 > ov_codec_decode(c, 0, input, 0, 0, 0));
    testrun(0 > ov_codec_decode(0, 0, 0, input_len, 0, 0));
    testrun(0 > ov_codec_decode(c, 0, 0, input_len, 0, 0));
    testrun(0 > ov_codec_decode(0, 0, input, input_len, 0, 0));
    testrun(0 > ov_codec_decode(c, 0, input, input_len, 0, 0));
    testrun(0 > ov_codec_decode(0, 0, 0, 0, resample_output, 0));
    testrun(0 > ov_codec_decode(c, 0, 0, 0, resample_output, 0));
    testrun(0 > ov_codec_decode(0, 0, input, 0, resample_output, 0));
    testrun(0 == ov_codec_decode(c, 0, input, 0, resample_output, 0));
    testrun(0 > ov_codec_decode(0, 0, input, input_len, resample_output, 0));
    testrun(0 == ov_codec_decode(c, 0, input, input_len, resample_output, 0));
    testrun(0 > ov_codec_decode(0, 0, 0, 0, 0, output_len));
    testrun(0 > ov_codec_decode(c, 0, 0, 0, 0, output_len));
    testrun(0 > ov_codec_decode(0, 0, input, 0, 0, output_len));
    testrun(0 > ov_codec_decode(c, 0, input, 0, 0, output_len));
    testrun(0 > ov_codec_decode(0, 0, 0, input_len, 0, output_len));
    testrun(0 > ov_codec_decode(c, 0, 0, input_len, 0, output_len));
    testrun(0 > ov_codec_decode(0, 0, input, input_len, 0, output_len));
    testrun(0 > ov_codec_decode(c, 0, input, input_len, 0, output_len));
    testrun(0 > ov_codec_decode(0, 0, 0, 0, resample_output, output_len));
    testrun(0 > ov_codec_decode(c, 0, 0, 0, resample_output, output_len));
    testrun(0 > ov_codec_decode(0, 0, input, 0, resample_output, output_len));
    testrun(0 == ov_codec_decode(c, 0, input, 0, resample_output, output_len));
    testrun(0 > ov_codec_decode(0, 0, 0, 0, resample_output, output_len));
    testrun(0 > ov_codec_decode(c, 0, 0, 0, resample_output, output_len));
    testrun(0 >
            ov_codec_decode(0, 0, 0, input_len, resample_output, output_len));
    testrun(0 >
            ov_codec_decode(c, 0, 0, input_len, resample_output, output_len));
    testrun(0 > ov_codec_decode(0, 0, input, input_len, resample_output,
                                output_len));

    testrun(sizeof(input) == ov_codec_decode(c, 0, input, input_len,
                                             resample_output, output_len));

    for (size_t i = 0; i < sizeof(input); ++i) {

        testrun(input[i] - 1 == resample_output[i]);
    }

    memset(resample_output, 0, sizeof(resample_output));

    testrun(2 == ov_codec_decode(c, 0, input, input_len, resample_output, 2));

    testrun(input[0] - 1 == resample_output[0]);
    testrun(input[1] - 1 == resample_output[1]);

    for (size_t i = 2; i < sizeof(input); ++i) {
        testrun(0 == resample_output[i]);
    }

    memset(resample_output, 0, sizeof(resample_output));

    testrun(2 == ov_codec_decode(c, 0, input, 2, resample_output, output_len));

    testrun(input[0] - 1 == resample_output[0]);
    testrun(input[1] - 1 == resample_output[1]);

    for (size_t i = 2; i < sizeof(input); ++i) {

        testrun(0 == resample_output[i]);
    }
    //
    // Test resampling
    // Test using 16kHz - that is, when decoding.
    // input is 12 samples.
    // Decoded to 48k, thus the length increase to 4 * 12 = 48 samples

    const int8_t test_input[] = {1, 2, 3, 4};
    const int16_t test_input_len = (int16_t)sizeof(test_input);

    c->get_samplerate_hertz = get_samplerate_hertz_16k;
    testrun(ov_codec_enable_resampling(c));

    // 4 samples, from 16k to 48k => 4*3 = 12 samples aka 12 * 2 bytes
    int32_t result =
        ov_codec_decode(c, 0, (uint8_t *)test_input, sizeof(test_input),
                        resample_output, sizeof(resample_output));

    testrun((test_input_len * 3) == result);

    // any length: at most what a codec decodes to
    testrun(c->resampling);
    const size_t most = decode_capacity(c->resampling, 16000, SIZE_MAX);
    testrun(0 < most);
    testrun(OV_CODEC_MAX_DECODED_OCTETS >= most);
    testrun(most == decode_capacity(c->resampling, UINT32_MAX, SIZE_MAX));
    testrun(sizeof(resample_output) >=
            decode_capacity(c->resampling, 16000, sizeof(resample_output)));

    c = ov_codec_free(c);
    testrun(0 == c);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_codec_get_parameters(void) {

    testrun(0 == ov_codec_get_parameters(0));

    ov_codec *c = get_test_codec();

    testrun(0 != c);

    testrun(TEST_PARAMETERS == ov_codec_get_parameters(c));

    c = ov_codec_free(c);

    testrun(0 == c);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_codec_get_samplerate_hertz(void) {

    testrun(0 == ov_codec_get_samplerate_hertz(0));

    ov_codec *c = get_test_codec();

    testrun(TEST_SAMPLERATE == ov_codec_get_samplerate_hertz(c));

    c->get_samplerate_hertz = 0;

    testrun(OV_DEFAULT_SAMPLERATE == ov_codec_get_samplerate_hertz(c));

    c = ov_codec_free(c);

    testrun(0 == c);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_codec_to_value(void) {

    testrun(0 == ov_codec_to_value(0));

    ov_codec *codec = calloc(1, sizeof(ov_codec));
    codec->get_parameters = create_test_json;
    codec->type_id = codec_id;

    ov_value *json = ov_codec_to_value(codec);

    testrun(0 != json);

    char const *type =
        ov_value_get_string(ov_value_object_get(json, OV_KEY_CODEC));
    testrun(0 != type);
    testrun(0 == strncmp(type, "R'Lyeh", 7));
    type = 0;

    char const *param = ov_value_get_string(ov_value_object_get(json, "test"));

    testrun(0 != param);
    testrun(0 == strncmp(param, "test", 7));
    param = 0;

    json = ov_value_free(json);

    free(codec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_codec_parameters_get_sample_rate_hertz(void) {

    testrun(OV_DEFAULT_SAMPLERATE ==
            ov_codec_parameters_get_sample_rate_hertz(0));

    ov_value *json = ov_value_object();

    testrun(OV_DEFAULT_SAMPLERATE ==
            ov_codec_parameters_get_sample_rate_hertz(json));

    ov_value_object_set(json, OV_KEY_SAMPLE_RATE_HERTZ, ov_value_number(41233));

    testrun(41233 == ov_codec_parameters_get_sample_rate_hertz(json));

    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_codec_parameters_set_sample_rate_hertz(void) {

    testrun(!ov_codec_parameters_set_sample_rate_hertz(0, 411));

    ov_value *json = ov_value_object();
    testrun(0 != json);

    testrun(ov_codec_parameters_set_sample_rate_hertz(json, 411));
    testrun(411 == ov_codec_parameters_get_sample_rate_hertz(json));

    testrun(ov_codec_parameters_set_sample_rate_hertz(json, 412));
    testrun(412 == ov_codec_parameters_get_sample_rate_hertz(json));

    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_codec_enable_resampling(void) {

    testrun(!ov_codec_enable_resampling(0));

    // Remainder is tested in test_ov_codec_encode / decode

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_codec_get_rtp_payload_type(void) {

    // No codec is not 'payload type 0' - that one is PCMU
    testrun(0 > ov_codec_get_rtp_payload_type(0));

    ov_codec *c = get_test_codec();

    // The test codec does not define a payload type
    testrun(0 > ov_codec_get_rtp_payload_type(c));

    c = ov_codec_free(c);
    testrun(0 == c);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint32_t get_samplerate_hertz_8k(ov_codec const *codec) {

    UNUSED(codec);
    return 8000;
}

/*----------------------------------------------------------------------------*/

static uint32_t get_samplerate_hertz_0(ov_codec const *codec) {

    UNUSED(codec);
    return 0;
}

/*----------------------------------------------------------------------------*/

static int test_resampling_limits(void) {

    ov_codec *c = get_test_codec();

    c->get_samplerate_hertz = get_samplerate_hertz_8k;
    testrun(ov_codec_enable_resampling(c));
    testrun(0 != c->resampling);

    // Frames far longer than OV_MAX_FRAME_LENGTH_SAMPLES must not harm

    const size_t one_second_bytes = 48000 * sizeof(int16_t);

    uint8_t *in = calloc(1, one_second_bytes);
    uint8_t *out = calloc(1, one_second_bytes);

    testrun(0 != in);
    testrun(0 != out);

    // 1s at 48k -> 1s at 8k
    testrun((int32_t)(8000 * sizeof(int16_t)) ==
            ov_codec_encode(c, in, one_second_bytes, out, one_second_bytes));

    // 1200 samples at 8k -> 7200 samples at 48k
    const size_t in_bytes = 1200 * sizeof(int16_t);
    const size_t out_bytes = 7200 * sizeof(int16_t);

    testrun((int32_t)out_bytes ==
            ov_codec_decode(c, 0, in, in_bytes, out, out_bytes));

    // If the resampled PCM does not fit, we want an error - neither the
    // length before resampling nor a truncated frame
    testrun(0 > ov_codec_decode(c, 0, in, in_bytes, out, out_bytes - 2));

    // A single sample at 48k does not yield a sample at 8k every time -
    // but 6 of them yield exactly one
    int32_t encoded = 0;

    for (size_t i = 0; i < 6; ++i) {
        int32_t result = ov_codec_encode(c, in, sizeof(int16_t), out, 100);
        testrun(0 <= result);
        encoded += result;
    }

    testrun((int32_t)sizeof(int16_t) == encoded);

    // No way to resample to a rate of 0 - must not pretend success
    c->get_samplerate_hertz = get_samplerate_hertz_0;
    testrun(!ov_codec_enable_resampling(c));
    testrun(0 == c->resampling);

    // Back to our internal rate: No resampling
    c->get_samplerate_hertz = 0;
    testrun(ov_codec_enable_resampling(c));
    testrun(0 == c->resampling);

    free(in);
    free(out);

    c = ov_codec_free(c);
    testrun(0 == c);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_sample_rate_out_of_range(void) {

    // 2^32 + 8000 - must not wrap to 8000
    char const *too_large = "{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":4294975296}";

    ov_value *json =
        ov_value_json_parse(too_large, strlen(too_large), ov_value_config_default(), NULL);
    testrun(0 != json);

    testrun(OV_DEFAULT_SAMPLERATE ==
            ov_codec_parameters_get_sample_rate_hertz(json));

    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_resampling_input(void) {

    ov_codec *c = get_test_codec();

    c->get_samplerate_hertz = get_samplerate_hertz_8k;
    testrun(ov_codec_enable_resampling(c));

    static int16_t pcm[960];
    static uint8_t shifted[sizeof(pcm) + 1];
    uint8_t out[400] = {0};
    uint8_t out_shifted[400] = {0};

    for (size_t i = 0; i < 960; ++i) {
        pcm[i] = (int16_t)(i * 30);
    }

    memcpy(shifted + 1, pcm, sizeof(pcm));

    // PCM consists of 16 bit samples: Half a sample is an error, not
    // something to drop silently
    testrun(0 > ov_codec_encode(c, (uint8_t *)pcm, sizeof(pcm) - 1, out,
                                sizeof(out)));

    // Callers hand over bytes - they might start at an odd address.
    // Same PCM, same result. (A second codec: Resampling keeps the past)
    ov_codec *c2 = get_test_codec();
    c2->get_samplerate_hertz = get_samplerate_hertz_8k;
    testrun(ov_codec_enable_resampling(c2));

    testrun(320 ==
            ov_codec_encode(c, (uint8_t *)pcm, sizeof(pcm), out, sizeof(out)));

    testrun(320 == ov_codec_encode(c2, shifted + 1, sizeof(pcm), out_shifted,
                                   sizeof(out_shifted)));

    testrun(0 == memcmp(out, out_shifted, 320));

    // Decoding: The output buffer is the one which is resampled
    static uint8_t decoded[sizeof(pcm) + 1];

    testrun((int32_t)sizeof(pcm) ==
            ov_codec_decode(c, 0, out, 320, decoded + 1, sizeof(pcm)));
    testrun(0 == decoded[0]);

    c = ov_codec_free(c);
    c2 = ov_codec_free(c2);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint8_t get_channels_2(ov_codec const *codec) {

    UNUSED(codec);
    return 2;
}

/*----------------------------------------------------------------------------*/

static int8_t rtp_payload_type_96(ov_codec const *codec) {

    UNUSED(codec);
    return 96;
}

/*----------------------------------------------------------------------------*/

static const char *type_id_none(const ov_codec *codec) {

    UNUSED(codec);
    return 0;
}

/*----------------------------------------------------------------------------*/

static ov_value *get_parameters_none(const ov_codec *codec) {

    UNUSED(codec);
    return 0;
}

/*----------------------------------------------------------------------------*/

/* Claims to have decoded 4 bytes - whatever it was given */
static int32_t decode_claims_4_bytes(ov_codec *codec, uint64_t seq_number,
                                     const uint8_t *input, size_t length,
                                     uint8_t *output, size_t max_out_length) {

    UNUSED(codec);
    UNUSED(seq_number);
    UNUSED(input);
    UNUSED(length);
    UNUSED(output);
    UNUSED(max_out_length);

    return 4;
}

/*----------------------------------------------------------------------------*/

static int test_resampling_create(void) {

    testrun(0 == resampling_create(0, 1));
    testrun(0 == resampling_create(16000, 0));
    testrun(0 == resampling_create(16000, OV_CODEC_MAX_RESAMPLE_CHANNELS + 1));

    struct resampling *mono = resampling_create(16000, 1);
    testrun(0 != mono);
    testrun(1 == mono->channels);
    testrun(0 != mono->data);
    testrun(OV_MAX_FRAME_LENGTH_SAMPLES == mono->data_capacity_samples);
    testrun(0 != mono->resampler_decode[0]);
    testrun(0 != mono->resampler_encode[0]);
    testrun(0 == mono->resampler_decode[1]);
    testrun(0 == mono->resampler_encode[1]);
    testrun(0 == resampling_free(mono));

    struct resampling *stereo = resampling_create(16000, 2);
    testrun(0 != stereo);
    testrun(2 == stereo->channels);
    testrun(2 * (size_t)OV_MAX_FRAME_LENGTH_SAMPLES ==
            stereo->data_capacity_samples);
    testrun(0 != stereo->resampler_decode[0]);
    testrun(0 != stereo->resampler_encode[0]);
    testrun(0 != stereo->resampler_decode[1]);
    testrun(0 != stereo->resampler_encode[1]);
    testrun(0 == resampling_free(stereo));

    testrun(0 == resampling_free(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ensure_capacity(void) {

    int16_t *buffer = 0;
    size_t capacity = 0;

    testrun(ensure_capacity(&buffer, &capacity, 10));
    testrun(0 != buffer);
    testrun(10 == capacity);

    int16_t *old = buffer;

    // Large enough already: Nothing changes
    testrun(ensure_capacity(&buffer, &capacity, 5));
    testrun(old == buffer);
    testrun(10 == capacity);

    // Absurd requests are refused, the buffer stays as it is
    testrun(!ensure_capacity(&buffer, &capacity, MAX_RESAMPLED_SAMPLES + 1));
    testrun(old == buffer);
    testrun(10 == capacity);

    testrun(ensure_capacity(&buffer, &capacity, 20));
    testrun(0 != buffer);
    testrun(20 == capacity);

    free(buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_resample_arguments(void) {

    struct resampling *res = resampling_create(16000, 1);
    testrun(0 != res);

    int16_t pcm[12] = {0};
    uint8_t *out = 0;
    size_t out_len = 17;

    testrun(!resample(0, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm), SIZE_MAX,
                      &out, &out_len));
    testrun(!resample(res, RESAMPLE_ENCODE, 0, sizeof(pcm), SIZE_MAX, &out,
                      &out_len));
    testrun(!resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm),
                      SIZE_MAX, 0, &out_len));
    testrun(!resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm),
                      SIZE_MAX, &out, 0));

    // Nothing was touched
    testrun(0 == out);
    testrun(17 == out_len);

    // Broken resampling state is refused
    res->channels = 0;
    testrun(!resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm),
                      SIZE_MAX, &out, &out_len));
    res->channels = OV_CODEC_MAX_RESAMPLE_CHANNELS + 1;
    testrun(!resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm),
                      SIZE_MAX, &out, &out_len));
    res->channels = 1;

    ov_pcm_16_resampler *resampler = res->resampler_encode[0];
    res->resampler_encode[0] = 0;
    testrun(!resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm),
                      SIZE_MAX, &out, &out_len));
    // The other direction is not affected
    testrun(resample(res, RESAMPLE_DECODE, (uint8_t *)pcm, sizeof(pcm),
                     SIZE_MAX, &out, &out_len));
    testrun(3 * sizeof(pcm) == out_len);
    res->resampler_encode[0] = resampler;

    int16_t *data = res->data;
    res->data = 0;
    out = 0;
    out_len = 17;
    testrun(!resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm),
                      SIZE_MAX, &out, &out_len));
    testrun(0 == out);
    testrun(17 == out_len);
    res->data = data;

    // No input: Fine, no output
    testrun(resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, 0, SIZE_MAX, &out,
                     &out_len));
    testrun((uint8_t *)res->data == out);
    testrun(0 == out_len);

    // 12 samples at 48k are 4 at 16k
    testrun(resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm),
                     SIZE_MAX, &out, &out_len));
    testrun((uint8_t *)res->data == out);
    testrun(4 * sizeof(int16_t) == out_len);

    // ... which do not fit into 3 samples
    testrun(!resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm),
                      3 * sizeof(int16_t), &out, &out_len));
    testrun(0 == out_len);

    testrun(0 == resampling_free(res));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define STEREO_FRAMES 480

static int test_resampling_stereo(void) {

    ov_codec *stereo = get_test_codec();
    stereo->get_samplerate_hertz = get_samplerate_hertz_16k;
    stereo->get_channels = get_channels_2;

    testrun(2 == ov_codec_get_channels(stereo));
    testrun(ov_codec_enable_resampling(stereo));
    testrun(0 != stereo->resampling);
    testrun(2 == stereo->resampling->channels);

    ov_codec *left = get_test_codec();
    left->get_samplerate_hertz = get_samplerate_hertz_16k;
    testrun(1 == ov_codec_get_channels(left));
    testrun(ov_codec_enable_resampling(left));
    testrun(1 == left->resampling->channels);

    ov_codec *right = get_test_codec();
    right->get_samplerate_hertz = get_samplerate_hertz_16k;
    testrun(ov_codec_enable_resampling(right));

    static int16_t pcm_left[STEREO_FRAMES];
    static int16_t pcm_right[STEREO_FRAMES];
    static int16_t pcm_stereo[2 * STEREO_FRAMES];

    for (size_t i = 0; i < STEREO_FRAMES; ++i) {
        pcm_left[i] = (int16_t)(i * 50);
        pcm_right[i] = (int16_t)(-7000 + (int)((i % 40) * 300));
        pcm_stereo[2 * i] = pcm_left[i];
        pcm_stereo[2 * i + 1] = pcm_right[i];
    }

    const size_t frames_16k = STEREO_FRAMES / 3;

    static uint8_t out_stereo[sizeof(pcm_stereo)];
    static uint8_t out_left[sizeof(pcm_left)];
    static uint8_t out_right[sizeof(pcm_right)];

    // Half a frame (one sample of two) is an error
    testrun(0 > ov_codec_encode(stereo, (uint8_t *)pcm_stereo,
                                sizeof(pcm_stereo) - sizeof(int16_t),
                                out_stereo, sizeof(out_stereo)));

    // 480 frames at 48k -> 160 frames at 16k, 4 bytes each
    testrun((int32_t)(frames_16k * 4) ==
            ov_codec_encode(stereo, (uint8_t *)pcm_stereo, sizeof(pcm_stereo),
                            out_stereo, sizeof(out_stereo)));
    testrun((int32_t)(frames_16k * 2) ==
            ov_codec_encode(left, (uint8_t *)pcm_left, sizeof(pcm_left),
                            out_left, sizeof(out_left)));
    testrun((int32_t)(frames_16k * 2) ==
            ov_codec_encode(right, (uint8_t *)pcm_right, sizeof(pcm_right),
                            out_right, sizeof(out_right)));

    // Each channel is resampled on its own - exactly as a mono stream
    // would have been
    bool left_is_silent = true;
    bool channels_differ = false;

    for (size_t f = 0; f < frames_16k; ++f) {
        testrun(0 == memcmp(out_stereo + 4 * f, out_left + 2 * f, 2));
        testrun(0 == memcmp(out_stereo + 4 * f + 2, out_right + 2 * f, 2));

        if ((1 != out_left[2 * f]) || (1 != out_left[2 * f + 1])) {
            left_is_silent = false;
        }
        if (0 != memcmp(out_left + 2 * f, out_right + 2 * f, 2)) {
            channels_differ = true;
        }
    }

    // ... and there is a signal in there at all
    testrun(!left_is_silent);
    testrun(channels_differ);

    // Decoding: 40 frames at 16k -> 120 frames at 48k
    static uint8_t encoded[40 * 4];
    static uint8_t encoded_left[40 * 2];
    static uint8_t encoded_right[40 * 2];

    for (size_t f = 0; f < 40; ++f) {
        // the test codec decodes by subtracting 1 from each byte
        int16_t l = (int16_t)(f * 100);
        int16_t r = (int16_t)(3000 - (int)f * 120);
        memcpy(encoded_left + 2 * f, &l, 2);
        memcpy(encoded_right + 2 * f, &r, 2);
        memcpy(encoded + 4 * f, &l, 2);
        memcpy(encoded + 4 * f + 2, &r, 2);
    }

    static uint8_t dec_stereo[120 * 4];
    static uint8_t dec_left[120 * 2];
    static uint8_t dec_right[120 * 2];

    // If the resampled frames do not fit, we want an error
    testrun(0 > ov_codec_decode(stereo, 0, encoded, sizeof(encoded), dec_stereo,
                                sizeof(dec_stereo) - 4));

    // Nothing was consumed by the failed attempt: Same result as the mono
    // codecs, which see their input only once
    testrun((int32_t)sizeof(dec_stereo) ==
            ov_codec_decode(stereo, 0, encoded, sizeof(encoded), dec_stereo,
                            sizeof(dec_stereo)));
    testrun((int32_t)sizeof(dec_left) ==
            ov_codec_decode(left, 0, encoded_left, sizeof(encoded_left),
                            dec_left, sizeof(dec_left)));
    testrun((int32_t)sizeof(dec_right) ==
            ov_codec_decode(right, 0, encoded_right, sizeof(encoded_right),
                            dec_right, sizeof(dec_right)));

    for (size_t f = 0; f < 120; ++f) {
        testrun(0 == memcmp(dec_stereo + 4 * f, dec_left + 2 * f, 2));
        testrun(0 == memcmp(dec_stereo + 4 * f + 2, dec_right + 2 * f, 2));
    }

    // Unaligned stereo input yields the same as aligned input
    ov_codec *stereo_2 = get_test_codec();
    stereo_2->get_samplerate_hertz = get_samplerate_hertz_16k;
    stereo_2->get_channels = get_channels_2;
    testrun(ov_codec_enable_resampling(stereo_2));

    ov_codec *stereo_3 = get_test_codec();
    stereo_3->get_samplerate_hertz = get_samplerate_hertz_16k;
    stereo_3->get_channels = get_channels_2;
    testrun(ov_codec_enable_resampling(stereo_3));

    static uint8_t shifted[sizeof(pcm_stereo) + 1];
    static uint8_t out_shifted[sizeof(pcm_stereo)];
    memcpy(shifted + 1, pcm_stereo, sizeof(pcm_stereo));

    testrun((int32_t)(frames_16k * 4) ==
            ov_codec_encode(stereo_2, (uint8_t *)pcm_stereo, sizeof(pcm_stereo),
                            out_stereo, sizeof(out_stereo)));
    testrun((int32_t)(frames_16k * 4) ==
            ov_codec_encode(stereo_3, shifted + 1, sizeof(pcm_stereo),
                            out_shifted, sizeof(out_shifted)));
    testrun(0 == memcmp(out_stereo, out_shifted, frames_16k * 4));

    stereo = ov_codec_free(stereo);
    stereo_2 = ov_codec_free(stereo_2);
    stereo_3 = ov_codec_free(stereo_3);
    left = ov_codec_free(left);
    right = ov_codec_free(right);

    testrun(0 == stereo);
    testrun(0 == left);
    testrun(0 == right);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_resampling_stereo_broken_state(void) {

    static int16_t pcm[2 * STEREO_FRAMES];
    uint8_t *out = 0;
    size_t out_len = 17;

    struct resampling *res = resampling_create(16000, 2);
    testrun(0 != res);

    // Resampler of the second channel missing: Refused before anything
    // is resampled
    ov_pcm_16_resampler *second = res->resampler_encode[1];
    res->resampler_encode[1] = 0;

    testrun(!resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm),
                      SIZE_MAX, &out, &out_len));
    testrun(0 == out_len);
    testrun(0 == res->ch_in);

    // The channels must yield the same number of frames.
    // 48k -> 8k yields 80 frames where the first channel yields 160
    res->resampler_encode[1] = ov_pcm_16_resampler_create(48000, 8000);
    testrun(0 != res->resampler_encode[1]);

    out_len = 17;
    testrun(!resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm),
                      SIZE_MAX, &out, &out_len));
    testrun(0 == out_len);

    res->resampler_encode[1] =
        ov_pcm_16_resampler_free(res->resampler_encode[1]);
    res->resampler_encode[1] = second;

    testrun(0 == resampling_free(res));

    // A channel which wants to yield more than there is room for:
    // 48k -> 24k yields 240 frames where the first channel yields 160
    res = resampling_create(16000, 2);
    testrun(0 != res);

    second = res->resampler_encode[1];
    res->resampler_encode[1] = ov_pcm_16_resampler_create(48000, 24000);
    testrun(0 != res->resampler_encode[1]);

    out_len = 17;
    testrun(!resample(res, RESAMPLE_ENCODE, (uint8_t *)pcm, sizeof(pcm),
                      SIZE_MAX, &out, &out_len));
    testrun(0 == out_len);
    testrun(160 == res->ch_out_capacity_samples);

    res->resampler_encode[1] =
        ov_pcm_16_resampler_free(res->resampler_encode[1]);
    res->resampler_encode[1] = second;

    testrun(0 == resampling_free(res));

    // More than MAX_RESAMPLED_SAMPLES in total are refused: 8k -> 48k,
    // half of the limit per channel plus some frames
    res = resampling_create(8000, 2);
    testrun(0 != res);

    const size_t frames_in = (MAX_RESAMPLED_SAMPLES / 2) / 6 + 1;
    const size_t bytes_in = frames_in * 2 * sizeof(int16_t);

    uint8_t *large = calloc(1, bytes_in);
    testrun(0 != large);

    out_len = 17;
    testrun(!resample(res, RESAMPLE_DECODE, large, bytes_in, SIZE_MAX, &out,
                      &out_len));
    testrun(0 == out_len);
    // Neither was anything allocated for the output
    testrun(0 == res->ch_out);
    testrun(2 * (size_t)OV_MAX_FRAME_LENGTH_SAMPLES ==
            res->data_capacity_samples);

    free(large);

    testrun(0 == resampling_free(res));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_resampled_codec_arguments(void) {

    ov_codec *c = get_test_codec();
    c->get_samplerate_hertz = get_samplerate_hertz_16k;
    testrun(ov_codec_enable_resampling(c));
    testrun(0 != c->resampling);

    int16_t pcm[12] = {0};
    uint8_t out[100] = {0};

    // No input
    testrun(0 > ov_codec_encode(c, 0, sizeof(pcm), out, sizeof(out)));
    testrun(0 > ov_codec_encode(c, 0, 0, out, sizeof(out)));

    // Codec decoded nothing: Nothing to resample, no error
    testrun(0 == ov_codec_decode(c, 0, (uint8_t *)pcm, 0, out, sizeof(out)));

    // Codec failed
    testrun(0 > ov_codec_decode(c, 0, 0, sizeof(pcm), out, sizeof(out)));

    // Codecs which claim to have decoded something they cannot have decoded
    c->decode = decode_claims_4_bytes;

    testrun(0 > ov_codec_decode(c, 0, (uint8_t *)pcm, 4, 0, sizeof(out)));
    testrun(0 > ov_codec_decode(c, 0, (uint8_t *)pcm, 4, out, 3));

    // 2 samples at 16k -> 6 samples at 48k
    testrun(12 == ov_codec_decode(c, 0, (uint8_t *)pcm, 4, out, sizeof(out)));

    // Without resampling, the result of the codec is handed through
    c->get_samplerate_hertz = 0;
    testrun(ov_codec_enable_resampling(c));
    testrun(0 == c->resampling);
    testrun(4 == ov_codec_decode(c, 0, (uint8_t *)pcm, 4, out, sizeof(out)));

    c = ov_codec_free(c);
    testrun(0 == c);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_codec_get_channels(void) {

    testrun(0 == ov_codec_get_channels(0));

    ov_codec *c = get_test_codec();

    // Codecs which do not tell are mono
    testrun(1 == ov_codec_get_channels(c));

    c->get_channels = get_channels_2;
    testrun(2 == ov_codec_get_channels(c));

    c->rtp_payload_type = rtp_payload_type_96;
    testrun(96 == ov_codec_get_rtp_payload_type(c));

    c = ov_codec_free(c);
    testrun(0 == c);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_codec_to_value_errors(void) {

    ov_codec *codec = calloc(1, sizeof(ov_codec));
    testrun(0 != codec);

    // Neither parameters nor type
    testrun(0 == ov_codec_to_value(codec));
    testrun(0 == ov_codec_get_parameters(codec));
    testrun(0 == strcmp(CODEC_NONE_STRING, ov_codec_type_id(codec)));

    codec->get_parameters = create_test_json;
    testrun(0 == ov_codec_to_value(codec));

    codec->get_parameters = 0;
    codec->type_id = codec_id;
    testrun(0 == ov_codec_to_value(codec));

    // Codec does not yield parameters
    codec->get_parameters = get_parameters_none;
    testrun(0 == ov_codec_to_value(codec));

    // Codec does not yield a type
    codec->get_parameters = create_test_json;
    codec->type_id = type_id_none;
    testrun(0 == ov_codec_to_value(codec));

    codec->type_id = codec_id;
    ov_value *json = ov_codec_to_value(codec);
    testrun(0 != json);
    testrun(2 == ov_value_object_count(json));
    json = ov_value_free(json);

    free(codec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *json_from_string(char const *str) {

    return ov_value_json_parse(str, strlen(str), ov_value_config_default(),
                               NULL);
}

/*----------------------------------------------------------------------------*/

static int test_sample_rate_limits(void) {

    struct {
        char const *json;
        uint32_t expected;
    } cases[] = {
        {"{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":0}", OV_DEFAULT_SAMPLERATE},
        {"{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":0.5}", OV_DEFAULT_SAMPLERATE},
        {"{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":8000.5}", OV_DEFAULT_SAMPLERATE},
        {"{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":\"8000\"}", OV_DEFAULT_SAMPLERATE},
        {"{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":true}", OV_DEFAULT_SAMPLERATE},
        {"{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":-8000}", OV_DEFAULT_SAMPLERATE},
        {"{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":1}", 1},
        {"{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":8000}", 8000},
        {"{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":4294967295}", UINT32_MAX},
        {"{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":4294967296}",
         OV_DEFAULT_SAMPLERATE},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {

        ov_value *json = json_from_string(cases[i].json);
        testrun(0 != json);

        testrun(cases[i].expected ==
                ov_codec_parameters_get_sample_rate_hertz(json));

        json = ov_value_free(json);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_codec_parameters_channels(void) {

    // Nothing said: mono
    testrun(1 == ov_codec_parameters_get_channels(0));

    ov_value *json = ov_value_object();
    testrun(1 == ov_codec_parameters_get_channels(json));

    testrun(!ov_codec_parameters_set_channels(0, 2));
    testrun(!ov_codec_parameters_set_channels(json, 0));
    testrun(0 == ov_value_object_count(json));

    testrun(ov_codec_parameters_set_channels(json, 2));
    testrun(2 == ov_codec_parameters_get_channels(json));

    // Replaces, does not add
    testrun(ov_codec_parameters_set_channels(json, UINT8_MAX));
    testrun(UINT8_MAX == ov_codec_parameters_get_channels(json));
    testrun(1 == ov_value_object_count(json));

    json = ov_value_free(json);

    // Something said, but nonsense: 0 - no valid number of channels
    char const *invalid[] = {
        "{\"" OV_KEY_CHANNELS "\":\"2\"}", "{\"" OV_KEY_CHANNELS "\":0}",
        "{\"" OV_KEY_CHANNELS "\":-1}",    "{\"" OV_KEY_CHANNELS "\":256}",
        "{\"" OV_KEY_CHANNELS "\":1.5}",   "{\"" OV_KEY_CHANNELS "\":0.5}",
        "{\"" OV_KEY_CHANNELS "\":true}",
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {

        json = json_from_string(invalid[i]);
        testrun(0 != json);
        testrun(0 == ov_codec_parameters_get_channels(json));
        json = ov_value_free(json);
    }

    json = json_from_string("{\"" OV_KEY_CHANNELS "\":2.0}");
    testrun(0 != json);
    testrun(2 == ov_codec_parameters_get_channels(json));
    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Where the output is put in relation to the input */
typedef enum {
    APART = 0, // no overlap
    IN_PLACE,  // output == input
    BEFORE,    // output starts in front of the input, overlaps it
    BEHIND,    // output starts within the input, behind its start
    PLACEMENTS
} placement;

#define OVERLAP_AREA 32768
#define OVERLAP_INPUT 12000
#define OVERLAP_SHIFT 2
#define OVERLAP_CAPACITY 8000
#define OVERLAP_FRAME_BYTES (960 * sizeof(int16_t))

static uint8_t *overlap_output(uint8_t *area, placement where) {

    switch (where) {
    case APART:
        return area + OVERLAP_INPUT + OVERLAP_CAPACITY + 16;
    case IN_PLACE:
        return area + OVERLAP_INPUT;
    case BEFORE:
        return area + OVERLAP_INPUT - OVERLAP_SHIFT;
    case BEHIND:
        return area + OVERLAP_INPUT + OVERLAP_SHIFT;
    default:
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

static ov_codec *overlap_codec(ov_codec_factory *factory, const char *id,
                               uint32_t sample_rate_hertz) {

    ov_value *params = 0;

    if (0 != sample_rate_hertz) {
        params = ov_value_object();
        if (!ov_codec_parameters_set_sample_rate_hertz(params,
                                                       sample_rate_hertz)) {
            return ov_value_free(params);
        }
    }

    ov_codec *codec = ov_codec_factory_get_codec(factory, id, 1, params);
    params = ov_value_free(params);
    return codec;
}

/*----------------------------------------------------------------------------*/

static int test_overlap_rules(void) {

    /* The rules of ov_codec.h for input and output which overlap, for each
     * codec through ov_codec_encode / ov_codec_decode: with resampling the
     * codec encodes from the resampled copy (any overlap is fine), and
     * decodes into the output before it is resampled (the rules of its
     * decode apply). true: allowed, false: refused. */

    struct {
        const char *(*id)(void);
        uint32_t sample_rate_hertz; // 0: default of the codec
        bool resampled;
        bool encode[PLACEMENTS];
        bool decode[PLACEMENTS];
    } table[] = {

        {ov_codec_raw_id, 0, false, {1, 1, 1, 1}, {1, 1, 1, 1}},
        {ov_codec_pcm16_signed_id, 0, false, {1, 1, 1, 1}, {1, 1, 1, 1}},
        // 8000 Hz always
        {ov_codec_g711_id, 0, true, {1, 1, 1, 1}, {1, 0, 0, 0}},
        {ov_codec_opus_id, 48000, false, {1, 0, 0, 0}, {1, 0, 0, 0}},
        {ov_codec_opus_id, 16000, true, {1, 1, 1, 1}, {1, 0, 0, 0}},
    };

    ov_codec_factory *factory = ov_codec_factory_create_standard();
    testrun(0 != factory);

    static uint8_t area[OVERLAP_AREA];
    static uint8_t pcm[OVERLAP_FRAME_BYTES];
    static uint8_t encoded[OVERLAP_CAPACITY];

    for (size_t i = 0; i < OVERLAP_FRAME_BYTES / sizeof(int16_t); ++i) {
        int16_t sample = (int16_t)(8000.0 * sin(2.0 * M_PI * 440.0 * (double)i /
                                                48000.0));
        memcpy(pcm + i * sizeof(sample), &sample, sizeof(sample));
    }

    for (size_t t = 0; t < sizeof(table) / sizeof(table[0]); ++t) {

        const char *id = table[t].id();

        // what is decoded below
        ov_codec *codec =
            overlap_codec(factory, id, table[t].sample_rate_hertz);
        testrun(0 != codec);
        testrun(table[t].resampled == (0 != codec->resampling));

        int32_t encoded_length = ov_codec_encode(codec, pcm, sizeof(pcm),
                                                 encoded, sizeof(encoded));
        testrun(0 < encoded_length);
        codec = ov_codec_free(codec);
        testrun(0 == codec);

        for (placement where = APART; where < PLACEMENTS; ++where) {

            uint8_t *input = area + OVERLAP_INPUT;
            uint8_t *output = overlap_output(area, where);

            // a codec of its own for each: no state of an earlier one
            codec = overlap_codec(factory, id, table[t].sample_rate_hertz);
            testrun(0 != codec);

            memset(area, 0, sizeof(area));
            memcpy(input, pcm, sizeof(pcm));

            int32_t result = ov_codec_encode(codec, input, sizeof(pcm), output,
                                             OVERLAP_CAPACITY);

            if (table[t].encode[where]) {
                testrun(0 < result);
            } else {
                testrun(0 > result);
            }

            codec = ov_codec_free(codec);
            testrun(0 == codec);

            codec = overlap_codec(factory, id, table[t].sample_rate_hertz);
            testrun(0 != codec);

            memset(area, 0, sizeof(area));
            memcpy(input, encoded, (size_t)encoded_length);

            result = ov_codec_decode(codec, 1, input, (size_t)encoded_length,
                                     output, OVERLAP_CAPACITY);

            if (table[t].decode[where]) {
                testrun(0 < result);
            } else {
                testrun(0 > result);
            }

            codec = ov_codec_free(codec);
            testrun(0 == codec);
        }
    }

    factory = ov_codec_factory_free(factory);
    testrun(0 == factory);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static const char *plugin_opus_id(const ov_codec *codec) {
    UNUSED(codec);
    return "opus";
}

static int test_plugin_under_builtin_id(void) {

    /* A plugin installed under the id of a built-in codec ("opus") with
     * another rate must not be checked by the size check of the built-in
     * codec (which refuses anything not built-in, so every encode would
     * fail) nor get the reduced decode capacity of the built-in codec */

    ov_codec *c = get_test_codec();
    c->type = 0x12345678;
    c->type_id = plugin_opus_id;
    c->get_samplerate_hertz = get_samplerate_hertz_16k;

    testrun(0 == strcmp("opus", ov_codec_type_id(c)));
    testrun(ov_codec_enable_resampling(c));
    testrun(0 != c->resampling);
    testrun(0 == c->resampling->encode_size_ok);
    testrun(!c->resampling->decode_refuses_beyond);

    // 20 ms at 48 kHz -> 320 samples at 16 kHz
    static int16_t pcm[960] = {0};
    static uint8_t out[2000] = {0};

    testrun(640 == ov_codec_encode(c, (uint8_t *)pcm, sizeof(pcm), out,
                                   sizeof(out)));

    c = ov_codec_free(c);
    testrun(0 == c);

    // The real opus at 16 kHz keeps its own size check
    ov_codec_factory *factory = ov_codec_factory_create_standard();
    testrun(0 != factory);

    c = overlap_codec(factory, ov_codec_opus_id(), 16000);
    testrun(0 != c);
    testrun(0 != c->resampling);
    testrun(ov_codec_opus_encode_size_ok == c->resampling->encode_size_ok);
    testrun(c->resampling->decode_refuses_beyond);
    testrun(ov_codec_opus_is_builtin(c));
    testrun(!ov_codec_g711_is_builtin(c));
    testrun(!ov_codec_amr_wb_is_builtin(c));
    testrun(!ov_codec_mp3_is_builtin(c));
    testrun(!ov_codec_opus_is_builtin(0));

    c = ov_codec_free(c);
    testrun(0 == c);

    factory = ov_codec_factory_free(factory);
    testrun(0 == factory);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_codec", test_ov_codec_free, test_ov_codec_type_id,
            test_ov_codec_encode, test_ov_codec_decode,
            test_ov_codec_get_parameters, test_ov_codec_get_samplerate_hertz,
            test_ov_codec_to_value,
            test_ov_codec_parameters_get_sample_rate_hertz,
            test_ov_codec_parameters_set_sample_rate_hertz,
            test_ov_codec_enable_resampling, test_ov_codec_get_rtp_payload_type,
            test_resampling_limits, test_sample_rate_out_of_range,
            test_resampling_input, test_resampling_create,
            test_ensure_capacity, test_resample_arguments,
            test_resampling_stereo, test_resampling_stereo_broken_state,
            test_resampled_codec_arguments, test_ov_codec_get_channels,
            test_ov_codec_to_value_errors, test_sample_rate_limits,
            test_ov_codec_parameters_channels, test_overlap_rules,
            test_plugin_under_builtin_id);

/*----------------------------------------------------------------------------*/
