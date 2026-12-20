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

     \file               ov_codec_pcm16_signed_tests.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-01-08

     \ingroup            empty

     \brief              empty

 **/

#include "ov_codec_pcm16_signed.c"
#include <ov_arch/ov_byteorder.h>
#include <ov_base/ov_constants.h>
#include <ov_test/ov_test.h>

/*---------------------------------------------------------------------------*/

const char *test_data = "testdata";

#if OV_BYTE_ORDER == OV_BIG_ENDIAN
const char *expected_data_be = "testdata";
const char *expected_data_le = "ettsadat";
#else
#if OV_BYTE_ORDER == OV_LITTLE_ENDIAN
/* We expect 2 subsequent bytes flipped ... */
const char *expected_data_be = "ettsadat";
const char *expected_data_le = "testdata";
#else
#error("Unknown byte order")
#endif
#endif

/*---------------------------------------------------------------------------*/

int test_ov_codec_pcm16_signed_id(void) {

    testrun(0 == strcmp("pcm16_signed", ov_codec_pcm16_signed_id()));
    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_codec_create(void) {

    ov_codec *codec = impl_codec_create(0, 0);

    testrun(0 != codec);

    struct ov_codec_pcm16_signed_struct *codec_pcm16_signed =
        (struct ov_codec_pcm16_signed_struct *)codec;

    testrun(impl_type_id == codec->type_id);
    testrun(impl_free == codec->free);
    testrun(impl_encode_be == codec->encode);
    testrun(impl_decode_be == codec->decode);
    testrun(impl_get_parameters == codec->get_parameters);
    testrun(0 == codec_pcm16_signed->last_seq_number);

    codec = codec->free(codec);

    char const *params_le =
        "{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_LITTLE_ENDIAN "\"}";

    ov_value *parameters =
        ov_value_json_parse(params_le, strlen(params_le), ov_value_config_default(), NULL);

    testrun(0 != parameters);

    codec = impl_codec_create(0, parameters);

    testrun(0 != codec);

    codec_pcm16_signed = (struct ov_codec_pcm16_signed_struct *)codec;

    testrun(impl_type_id == codec->type_id);
    testrun(impl_free == codec->free);
    testrun(impl_encode_le == codec->encode);
    testrun(impl_decode_le == codec->decode);
    testrun(impl_get_parameters == codec->get_parameters);
    testrun(0 == codec_pcm16_signed->last_seq_number);

    codec = codec->free(codec);

    parameters = ov_value_free(parameters);
    testrun(0 == parameters);

    char const *params_be =
        "{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_BIG_ENDIAN "\"}";

    parameters = ov_value_json_parse(params_be, strlen(params_be), ov_value_config_default(), NULL);

    testrun(0 != parameters);

    codec = impl_codec_create(0, parameters);

    testrun(0 != codec);

    codec_pcm16_signed = (struct ov_codec_pcm16_signed_struct *)codec;

    testrun(impl_type_id == codec->type_id);
    testrun(impl_free == codec->free);
    testrun(impl_encode_be == codec->encode);
    testrun(impl_decode_be == codec->decode);
    testrun(impl_get_parameters == codec->get_parameters);
    testrun(0 == codec_pcm16_signed->last_seq_number);

    codec = codec->free(codec);

    parameters = ov_value_free(parameters);
    testrun(0 == parameters);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_free(void) {

    testrun(0 == impl_free(0));

    ov_codec *codec = impl_codec_create(0, 0);
    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_encode_be(void) {

    testrun(0 > impl_encode_be(0, 0, 0, 0, 0));
    const size_t len = sizeof(test_data);

    char *out_buffer = calloc(1, sizeof(test_data));

    uint8_t *in = (uint8_t *)test_data;
    uint8_t *out = (uint8_t *)out_buffer;

    testrun(0 > impl_encode_be(0, in, len, out, len));

    ov_codec *codec = impl_codec_create(0, 0);

    testrun(0 > impl_encode_be(codec, in, len, out, 0));
    testrun(0 > impl_encode_be(codec, in, len, 0, len));
    testrun(0 > impl_encode_be(codec, in, 0, out, len));
    testrun(0 > impl_encode_be(codec, 0, len, out, len));
    testrun(0 > impl_encode_be(codec, in, len, out, len - 1));

    int32_t encoded_bytes = impl_encode_be(codec, in, len, out, len);
    testrun(0 < encoded_bytes);
    testrun(len == (uint32_t)encoded_bytes);

    testrun(0 == strncmp((char *)expected_data_be, (char *)out, len));

    free(out);

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_decode_be(void) {

    testrun(0 > impl_decode_be(0, 0, 0, 0, 0, 0));

    const size_t len = sizeof(test_data);

    char *out_buffer = calloc(1, sizeof(test_data));

    uint8_t *in = (uint8_t *)test_data;
    uint8_t *out = (uint8_t *)out_buffer;

    testrun(0 > impl_decode_be(0, 0, in, len, out, len));

    ov_codec *codec = impl_codec_create(0, 0);

    testrun(0 > impl_decode_be(codec, 0, in, len, out, 0));
    testrun(0 > impl_decode_be(codec, 0, in, len, 0, len));
    testrun(0 > impl_decode_be(codec, 0, in, 0, out, len));
    testrun(0 > impl_decode_be(codec, 0, 0, len, out, len));
    testrun(0 > impl_decode_be(codec, 0, in, len, out, len - 1));

    int32_t decoded_bytes = impl_decode_be(codec, 0, in, len, out, len);
    testrun(0 < decoded_bytes);
    testrun(len == (uint32_t)decoded_bytes);

    testrun(0 == strncmp((char *)expected_data_be, (char *)out, len));

    free(out);

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_encode_le(void) {

    testrun(0 > impl_encode_le(0, 0, 0, 0, 0));
    const size_t len = sizeof(test_data);

    char *out_buffer = calloc(1, sizeof(test_data));

    uint8_t *in = (uint8_t *)test_data;
    uint8_t *out = (uint8_t *)out_buffer;

    testrun(0 > impl_encode_le(0, in, len, out, len));

    ov_codec *codec = impl_codec_create(0, 0);

    testrun(0 > impl_encode_le(codec, in, len, out, 0));
    testrun(0 > impl_encode_le(codec, in, len, 0, len));
    testrun(0 > impl_encode_le(codec, in, 0, out, len));
    testrun(0 > impl_encode_le(codec, 0, len, out, len));
    testrun(0 > impl_encode_le(codec, in, len, out, len - 1));

    int32_t encoded_bytes = impl_encode_le(codec, in, len, out, len);
    testrun(0 < encoded_bytes);
    testrun(len == (uint32_t)encoded_bytes);

    testrun(0 == strncmp((char *)expected_data_le, (char *)out, len));

    free(out);

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_decode_le(void) {

    testrun(0 > impl_decode_le(0, 0, 0, 0, 0, 0));

    const size_t len = sizeof(test_data);

    char *out_buffer = calloc(1, sizeof(test_data));

    uint8_t *in = (uint8_t *)test_data;
    uint8_t *out = (uint8_t *)out_buffer;

    testrun(0 > impl_decode_le(0, 0, in, len, out, len));

    ov_codec *codec = impl_codec_create(0, 0);

    testrun(0 > impl_decode_le(codec, 0, in, len, out, 0));
    testrun(0 > impl_decode_le(codec, 0, in, len, 0, len));
    testrun(0 > impl_decode_le(codec, 0, in, 0, out, len));
    testrun(0 > impl_decode_le(codec, 0, 0, len, out, len));
    testrun(0 > impl_decode_le(codec, 0, in, len, out, len - 1));

    int32_t decoded_bytes = impl_decode_le(codec, 0, in, len, out, len);
    testrun(0 < decoded_bytes);
    testrun(len == (uint32_t)decoded_bytes);

    testrun(0 == strncmp((char *)expected_data_le, (char *)out, len));

    free(out);

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_get_parameters(void) {

    testrun(0 == impl_get_parameters(0));

    ov_codec *codec = impl_codec_create(0, 0);
    ov_value *json = impl_get_parameters(codec);

    testrun(0 != json);

    char const *endianness =
        ov_value_get_string(ov_value_pointer_get(json, "/" OV_KEY_ENDIANNESS));

    testrun(0 != endianness);

    testrun(0 == strcmp(OV_KEY_BIG_ENDIAN, endianness));

    json = ov_value_free(json);
    testrun(0 == json);

    codec = codec->free(codec);
    testrun(0 == codec);

    /*************************************************************************
                              Explicit big endian
     ************************************************************************/

    char const *params_be =
        "{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_BIG_ENDIAN "\"}";

    ov_value *parameters =
        ov_value_json_parse(params_be, strlen(params_be), ov_value_config_default(), NULL);

    testrun(0 != parameters);

    codec = impl_codec_create(0, parameters);

    json = impl_get_parameters(codec);
    testrun(0 != json);

    endianness = ov_value_get_string(ov_value_pointer_get(json, "/" OV_KEY_ENDIANNESS));
    testrun(0 != endianness);

    testrun(0 == strcmp(OV_KEY_BIG_ENDIAN, endianness));

    parameters = ov_value_free(parameters);
    testrun(0 == parameters);

    json = ov_value_free(json);
    testrun(0 == json);

    codec = codec->free(codec);
    testrun(0 == codec);

    /*************************************************************************
                                 Little endian
     ************************************************************************/

    char const *params_le =
        "{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_LITTLE_ENDIAN "\"}";

    parameters = ov_value_json_parse(params_le, strlen(params_le), ov_value_config_default(), NULL);

    testrun(0 != parameters);

    codec = impl_codec_create(0, parameters);

    json = impl_get_parameters(codec);
    testrun(0 != json);

    endianness = ov_value_get_string(ov_value_pointer_get(json, "/" OV_KEY_ENDIANNESS));
    testrun(0 != endianness);

    testrun(0 == strcmp(OV_KEY_LITTLE_ENDIAN, endianness));

    parameters = ov_value_free(parameters);
    testrun(0 == parameters);

    json = ov_value_free(json);
    testrun(0 == json);

    codec = codec->free(codec);
    testrun(0 == codec);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static int test_impl_get_samplerate_hertz(void) {

    uint32_t samplerate_hz = 16000;

    ov_value *json = ov_value_object();
    ov_codec_parameters_set_sample_rate_hertz(json, samplerate_hz);

    ov_codec *codec = impl_codec_create(0, json);
    testrun(0 != codec);

    json = ov_value_free(json);
    testrun(0 == json);

    /* PCM codec is sample rate unaware - thus default is assumed */
    testrun(OV_DEFAULT_SAMPLERATE == ov_codec_get_samplerate_hertz(codec));

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    json = ov_value_object();
    ov_codec_parameters_set_sample_rate_hertz(json, samplerate_hz);

    codec = impl_codec_create(0, json);
    testrun(0 != codec);

    json = ov_value_free(json);
    testrun(0 == json);

    /* PCM codec is sample rate unaware - thus default is assumed */
    testrun(OV_DEFAULT_SAMPLERATE == ov_codec_get_samplerate_hertz(codec));

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

int test_little_endian_spellings(void) {

    /* "little_endian" is the proper one, "litte_endian" was the only one
     * accepted for years */

    char const *spellings[] = {
        "{\"" OV_KEY_ENDIANNESS "\":\"little_endian\"}",
        "{\"" OV_KEY_ENDIANNESS "\":\"litte_endian\"}",
    };

    for (size_t i = 0; i < sizeof(spellings) / sizeof(spellings[0]); ++i) {

        ov_value *json =
            ov_value_json_parse(spellings[i], strlen(spellings[i]), ov_value_config_default(), NULL);
        testrun(0 != json);

        ov_codec *codec = impl_codec_create(1, json);
        testrun(0 != codec);
        testrun(impl_encode_le == codec->encode);
        testrun(impl_decode_le == codec->decode);

        codec = codec->free(codec);
        testrun(0 == codec);

        json = ov_value_free(json);
    }

    char const *unknown = "{\"" OV_KEY_ENDIANNESS "\":\"middle_endian\"}";

    ov_value *json = ov_value_json_parse(unknown, strlen(unknown), ov_value_config_default(), NULL);
    testrun(0 != json);
    testrun(0 == impl_codec_create(1, json));
    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_unaligned_buffers(void) {

    /* Callers hand over bytes - they might start at an odd address */

    const size_t len = strlen(test_data);

    uint8_t in[16] = {0};
    uint8_t out[16] = {0};

    testrun(len + 1 <= sizeof(in));

    memcpy(in + 1, test_data, len);

    ov_codec *codec = impl_codec_create(0, 0);
    testrun(0 != codec);

    testrun((int32_t)len == impl_encode_be(codec, in + 1, len, out + 1, len));
    testrun(0 == memcmp(expected_data_be, out + 1, len));
    testrun(0 == out[0]);

    memcpy(in + 1, expected_data_be, len);
    memset(out, 0, sizeof(out));

    testrun((int32_t)len ==
            impl_decode_be(codec, 0, in + 1, len, out + 1, len));
    testrun(0 == memcmp(test_data, out + 1, len));

    memcpy(in + 1, test_data, len);
    memset(out, 0, sizeof(out));

    testrun((int32_t)len == impl_encode_le(codec, in + 1, len, out + 1, len));
    testrun(0 == memcmp(expected_data_le, out + 1, len));

    memcpy(in + 1, expected_data_le, len);
    memset(out, 0, sizeof(out));

    testrun((int32_t)len ==
            impl_decode_le(codec, 1, in + 1, len, out + 1, len));
    testrun(0 == memcmp(test_data, out + 1, len));

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_in_place(void) {

    /* Output and input may be the same buffer, or overlap: memcpy with
     * overlapping buffers is undefined (an optimised copy reads bytes it
     * wrote already). */

    const size_t len = strlen(test_data);

    ov_codec *codec = impl_codec_create(0, 0);
    testrun(0 != codec);

    uint8_t buffer[32] = {0};
    testrun(len + 4 <= sizeof(buffer));

    // the same buffer, each byte order
    memcpy(buffer, test_data, len);
    testrun((int32_t)len == impl_encode_be(codec, buffer, len, buffer, len));
    testrun(0 == memcmp(expected_data_be, buffer, len));
    testrun((int32_t)len ==
            impl_decode_be(codec, 0, buffer, len, buffer, len));
    testrun(0 == memcmp(test_data, buffer, len));

    testrun((int32_t)len == impl_encode_le(codec, buffer, len, buffer, len));
    testrun(0 == memcmp(expected_data_le, buffer, len));
    testrun((int32_t)len ==
            impl_decode_le(codec, 1, buffer, len, buffer, len));
    testrun(0 == memcmp(test_data, buffer, len));

    // output one sample behind the input, and one before it
    memset(buffer, 0, sizeof(buffer));
    memcpy(buffer, test_data, len);
    testrun((int32_t)len ==
            impl_encode_be(codec, buffer, len, buffer + 2, len));
    testrun(0 == memcmp(expected_data_be, buffer + 2, len));

    memset(buffer, 0, sizeof(buffer));
    memcpy(buffer + 2, expected_data_be, len);
    testrun((int32_t)len ==
            impl_decode_be(codec, 0, buffer + 2, len, buffer, len));
    testrun(0 == memcmp(test_data, buffer, len));

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_argument_checks(void) {

    char const *params_str[] = {
        "{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_BIG_ENDIAN "\"}",
        "{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_LITTLE_ENDIAN "\"}",
    };

    for (size_t i = 0; i < 2; ++i) {

        ov_value *params =
            ov_value_json_parse(params_str[i], strlen(params_str[i]),
                                ov_value_config_default(), NULL);
        testrun(0 != params);

        ov_codec *codec = impl_codec_create(0, params);
        params = ov_value_free(params);
        testrun(0 != codec);

        struct ov_codec_pcm16_signed_struct *pcm =
            (struct ov_codec_pcm16_signed_struct *)codec;

        testrun(((0 == i) ? impl_encode_be : impl_encode_le) == codec->encode);
        testrun(((0 == i) ? impl_decode_be : impl_decode_le) == codec->decode);

        uint8_t in[] = {1, 2, 3, 4, 5, 6};
        uint8_t out[sizeof(in)] = {0};
        const uint8_t untouched[sizeof(in)] = {0};

        testrun(0 > codec->encode(0, in, sizeof(in), out, sizeof(out)));
        testrun(0 > codec->encode(codec, 0, sizeof(in), out, sizeof(out)));
        testrun(0 > codec->encode(codec, in, sizeof(in), 0, sizeof(out)));
        testrun(0 > codec->encode(codec, in, 0, out, sizeof(out)));
        // Nothing is truncated
        testrun(0 > codec->encode(codec, in, sizeof(in), out, sizeof(out) - 2));
        // Half a sample
        testrun(0 > codec->encode(codec, in, sizeof(in) - 1, out, sizeof(out)));
        testrun(0 == memcmp(out, untouched, sizeof(out)));

        testrun(0 > codec->decode(0, 23, in, sizeof(in), out, sizeof(out)));
        testrun(0 > codec->decode(codec, 23, 0, sizeof(in), out, sizeof(out)));
        testrun(0 > codec->decode(codec, 23, in, sizeof(in), 0, sizeof(out)));
        testrun(0 > codec->decode(codec, 23, in, 0, out, sizeof(out)));
        testrun(0 >
                codec->decode(codec, 23, in, sizeof(in), out, sizeof(out) - 2));
        testrun(0 >
                codec->decode(codec, 23, in, sizeof(in) - 1, out, sizeof(out)));
        testrun(0 == memcmp(out, untouched, sizeof(out)));

        // A frame which was not decoded is not remembered
        testrun(0 == pcm->last_seq_number);

        testrun((int32_t)sizeof(in) ==
                codec->decode(codec, 23, in, sizeof(in), out, sizeof(out)));
        testrun(23 == pcm->last_seq_number);

        // Decoding is the reverse of encoding
        uint8_t back[sizeof(in)] = {0};
        testrun((int32_t)sizeof(in) ==
                codec->encode(codec, out, sizeof(out), back, sizeof(back)));
        testrun(0 == memcmp(in, back, sizeof(in)));

        // Not one of our codecs: Hands off
        const uint32_t type = codec->type;
        codec->type = type + 1;

        memset(out, 0, sizeof(out));

        testrun(0 > codec->encode(codec, in, sizeof(in), out, sizeof(out)));
        testrun(0 > codec->decode(codec, 24, in, sizeof(in), out, sizeof(out)));
        testrun(0 == memcmp(out, untouched, sizeof(out)));
        testrun(23 == pcm->last_seq_number);
        testrun(0 == impl_get_parameters(codec));
        testrun(codec == impl_free(codec));

        codec->type = type;

        // A codec which encodes the one way and decodes the other has no
        // endianness to tell
        int32_t (*encode)(ov_codec *, const uint8_t *, size_t, uint8_t *,
                          size_t) = codec->encode;

        codec->encode = (0 == i) ? impl_encode_le : impl_encode_be;
        testrun(0 == impl_get_parameters(codec));
        codec->encode = encode;

        params = impl_get_parameters(codec);
        testrun(0 != params);
        char const *endianness = ov_value_get_string(
            ov_value_pointer_get(params, "/" OV_KEY_ENDIANNESS));
        testrun(0 != endianness);
        testrun(0 == strcmp(endianness, (0 == i) ? OV_KEY_BIG_ENDIAN
                                                 : OV_KEY_LITTLE_ENDIAN));
        params = ov_value_free(params);

        testrun(0 == impl_free(codec));
    }

    // Endianness given, but not understood: No codec - not a default one
    char const *invalid[] = {
        "{\"" OV_KEY_ENDIANNESS "\":12}",
        "{\"" OV_KEY_ENDIANNESS "\":true}",
        "{\"" OV_KEY_ENDIANNESS "\":\"middle_endian\"}",
        "{\"" OV_KEY_ENDIANNESS "\":\"\"}",
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {

        ov_value *params = ov_value_json_parse(
            invalid[i], strlen(invalid[i]), ov_value_config_default(), NULL);
        testrun(0 != params);
        testrun(0 == impl_codec_create(0, params));
        params = ov_value_free(params);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_codec_pcm16_signed", test_ov_codec_pcm16_signed_id,
            test_impl_codec_create, test_impl_free, test_impl_encode_be,
            test_impl_decode_be, test_impl_encode_le, test_impl_decode_le,
            test_impl_get_parameters, test_impl_get_samplerate_hertz,
            test_little_endian_spellings, test_unaligned_buffers,
            test_in_place, test_argument_checks);
