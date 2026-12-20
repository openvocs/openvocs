/***

Copyright   2018        German Aerospace Center DLR e.V.,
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

     \file               ov_codec_g711_tests.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-06-05

     \ingroup            empty

     \brief              empty

 **/

#include "ov_codec_g711.c"
#include <ov_test/testrun.h>

/******************************************************************************
 *                                   a-law
 ******************************************************************************/
/* a-Law Reference values taken from ITU Recommendation ITU-T G.711 */

/* The recommendation gives the linear values with 13 bit (a-law) and 14 bit
 * (u-law). Our PCM is 16 bit - the codec scales by these factors. */
#define ALAW_TO_16BIT 8
#define ULAW_TO_16BIT 4

/* even bits not yet inverted ... */
uint8_t alaw_encoded[] = {
    0xff, 0xf0, 0xe0, 0xd0, 0xc0, 0xb0, 0xa0, 0x80, /* positive values */
    0x00, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x7f  /* negative values */
};

int16_t alaw_decoded[] = {4032, 2112, 1056, 528,  264,  132,   66,    1,
                          -1,   -66,  -132, -264, -528, -1056, -2112, -4032};

/* alaw_decoded as the 16 bit PCM the codec deals with - see init_tests() */
int16_t alaw_pcm16[sizeof(alaw_decoded) / sizeof(alaw_decoded[0])];

/* a-Law Reference signal taken from ITU Recommendation ITU-T G.711, Table
 * 5/G.711 */
/* Fully G.711 A-Law encoded */
uint8_t alaw_reference_encoded[] = {0x34, 0x21, 0x21, 0x34,
                                    0xb4, 0xa1, 0xa1, 0xb4};

int16_t alaw_reference_decoded[] = {-1120, -2624, -2624, -1120,
                                    1120,  2624,  2624,  1120};

/******************************************************************************
 *                                   u-law
 ******************************************************************************/

/* 0x7f is the second code of 0 (the "negative zero", sign bit set after the
 * inversion): it is not in the tables below, they hold one code for each
 * value. It is checked on its own in test_ulaw_expand / test_ulaw_compress. */

uint8_t ulaw_encoded[] = {
    0x80, 0x8f, 0x9f, 0xaf, 0xbf,
    0xcf, 0xdf, 0xef, 0xfe, 0xff, /* positive values */
    0x7e, 0x6f, 0x5f, 0x4f, 0x3f,
    0x2f, 0x1f, 0x0f, 0x01, 0x00 /* negative values */
};

int16_t ulaw_decoded[] = {8031, 4191,  2079,  1023,  495,   231,  99,
                          33,   2,     0,     -2,    -33,   -99,  -231,
                          -495, -1023, -2079, -4191, -7775, -8031};

/* u-Law Reference signal taken from ITU Recommendation ITU-T G.711, Table
 * 6/G.711 */
/* Fully G.711 A-Law encoded */
uint8_t ulaw_reference_encoded[] = {0x34, 0x21, 0x21, 0x34,
                                    0xb4, 0xa1, 0xa1, 0xb4};

int16_t ulaw_reference_decoded[] = {-847, -1919, -1919, -847,
                                    847,  1919,  1919,  847};

/*---------------------------------------------------------------------------*/

int test_ov_codec_g711_id(void) {

    testrun(0 == strncmp("G.711", ov_codec_g711_id(), 5));
    return testrun_log_success();
}

/******************************************************************************
 *                                   TESTS
 ******************************************************************************/

int test_impl_codec_create(void) {

    ov_codec *codec = impl_codec_create(0, 0);

    struct codec_g711_struct *codec_g711 = (struct codec_g711_struct *)codec;

    testrun(0 != codec);

    testrun(impl_type_id == codec->type_id);
    testrun(impl_free == codec->free);
    testrun(impl_encode == codec->encode);
    testrun(impl_decode == codec->decode);
    testrun(impl_get_parameters == codec->get_parameters);
    testrun(0 == codec_g711->last_seq_number);

    /* We gave no parameters - thus using u-Law */
    testrun(ulaw_expand == codec_g711->expand);
    testrun(ulaw_compress == codec_g711->compress);

    codec = codec->free(codec);

    ov_value *parameters = ov_value_json_decode("{\"" CONFIG_KEY_G711_LAW "\":"
                                               "\"Toblero"
                                               "ne\"}");

    testrun(0 == impl_codec_create(0, parameters));

    parameters = ov_value_free(parameters);
    testrun(0 == parameters);

    parameters = ov_value_json_decode("{\"" CONFIG_KEY_G711_LAW
                                "\":\"" CONFIG_KEY_G711_ULAW "\""
                                "}");

    codec = impl_codec_create(0, parameters);
    codec_g711 = (struct codec_g711_struct *)codec;
    parameters = ov_value_free(parameters);

    testrun(0 != codec);
    testrun(impl_type_id == codec->type_id);
    testrun(impl_free == codec->free);
    testrun(impl_encode == codec->encode);
    testrun(impl_decode == codec->decode);
    // testrun(impl_get_parameters == codec->impl_get_parameters);
    testrun(0 == codec_g711->last_seq_number);

    testrun(ulaw_expand == codec_g711->expand);
    testrun(ulaw_compress == codec_g711->compress);

    codec = codec->free(codec);

    parameters = ov_value_json_decode("{\"" CONFIG_KEY_G711_LAW
                                "\":\"" CONFIG_KEY_G711_ALAW "\""
                                "}");

    codec = impl_codec_create(0, parameters);
    codec_g711 = (struct codec_g711_struct *)codec;
    parameters = ov_value_free(parameters);

    testrun(0 != codec);
    testrun(impl_type_id == codec->type_id);
    testrun(impl_free == codec->free);
    testrun(impl_encode == codec->encode);
    testrun(impl_decode == codec->decode);
    // testrun(impl_get_parameters == codec->impl_get_parameters);
    testrun(0 == codec_g711->last_seq_number);

    testrun(alaw_expand == codec_g711->expand);
    testrun(alaw_compress == codec_g711->compress);

    codec = codec->free(codec);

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

int test_impl_encode(void) {

    const size_t NUM_SAMPLES = sizeof(alaw_encoded);

    testrun(0 > impl_encode(0, 0, 0, 0, 0));

    uint8_t *out = calloc(NUM_SAMPLES, sizeof(int8_t));

    size_t len_out = NUM_SAMPLES;
    size_t len_in = NUM_SAMPLES * sizeof(int16_t);

    uint8_t *in = (uint8_t *)alaw_pcm16;

    testrun(0 > impl_encode(0, in, len_in, out, len_out));

    /* use a-law */

    const char *json_string =
        "{\"" CONFIG_KEY_G711_LAW "\":\"" CONFIG_KEY_G711_ALAW "\"}";
    ov_value *parameters = ov_value_json_decode(json_string);
    testrun(0 != parameters);

    ov_codec *codec = impl_codec_create(0, parameters);

    parameters = ov_value_free(parameters);
    testrun(0 == parameters);

    testrun(alaw_compress == ((codec_g711 *)codec)->compress);

    testrun(0 > impl_encode(codec, in, len_in, out, 0));
    testrun(0 > impl_encode(codec, in, len_in, 0, len_out));
    testrun(0 > impl_encode(codec, in, 0, out, len_out));
    testrun(0 > impl_encode(codec, 0, len_in, out, len_out));
    testrun(0 > impl_encode(codec, in, len_in, out, len_out - 2));

    int32_t encoded_bytes = impl_encode(codec, in, len_in, out, len_out);
    testrun(NUM_SAMPLES == (size_t)encoded_bytes);

    testrun(0 == memcmp(alaw_encoded, out, len_out));

    len_in -= 2;

    encoded_bytes = impl_encode(codec, in, len_in, out, len_out);
    testrun(NUM_SAMPLES - 1 == (size_t)encoded_bytes);

    testrun(0 == memcmp(alaw_encoded, out, NUM_SAMPLES - 1));

    free(out);

    testrun(0 == impl_free(codec));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_decode(void) {

    const size_t NUM_SAMPLES = sizeof(alaw_encoded);

    testrun(0 > impl_decode(0, 0, 0, 0, 0, 0));

    uint8_t *out = calloc(NUM_SAMPLES, sizeof(int16_t));

    size_t len_out = NUM_SAMPLES * sizeof(int16_t);
    size_t len_in = NUM_SAMPLES;

    uint8_t *in = (uint8_t *)alaw_encoded;

    testrun(0 > impl_decode(0, 0, in, len_in, out, len_out));

    /* use a-law */

    const char *json_string =
        "{\"" CONFIG_KEY_G711_LAW "\":\"" CONFIG_KEY_G711_ALAW "\"}";

    ov_value *parameters = ov_value_json_decode(json_string);

    ov_codec *codec = impl_codec_create(0, parameters);
    parameters = ov_value_free(parameters);

    testrun(alaw_expand == ((codec_g711 *)codec)->expand);

    testrun(0 > impl_decode(codec, 0, in, len_in, out, 0));
    testrun(0 > impl_decode(codec, 0, in, len_in, 0, len_out));
    testrun(0 > impl_decode(codec, 0, in, 0, out, len_out));
    testrun(0 > impl_decode(codec, 0, 0, len_in, out, len_out));
    testrun(0 > impl_decode(codec, 0, in, len_in, out, len_out - 2));

    int32_t decoded_bytes = impl_decode(codec, 0, in, len_in, out, len_out);
    testrun(NUM_SAMPLES * sizeof(int16_t) == (size_t)decoded_bytes);

    testrun(0 == memcmp(alaw_pcm16, out, len_out));

    len_in -= 2;

    decoded_bytes = impl_decode(codec, 0, in, len_in, out, len_out);
    testrun((NUM_SAMPLES - 2) * sizeof(int16_t) == (size_t)decoded_bytes);

    testrun(0 == memcmp(alaw_pcm16, out, decoded_bytes));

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

    testrun(1 == ov_value_object_count(json));

    char const *law =
        ov_value_get_string(ov_value_pointer_get(json, "/" CONFIG_KEY_G711_LAW));

    testrun(0 == strcmp(CONFIG_KEY_G711_ULAW, law));
    law = 0;

    json = ov_value_free(json);
    codec->free(codec);

    char const *json_string =
        "{\"" CONFIG_KEY_G711_LAW "\":\"" CONFIG_KEY_G711_ALAW "\"}";
    json = ov_value_json_decode(json_string);

    codec = impl_codec_create(0, json);
    json = ov_value_free(json);

    json = impl_get_parameters(codec);

    testrun(0 != json);

    testrun(1 == ov_value_object_count(json));

    law = ov_value_get_string(ov_value_object_get(json, CONFIG_KEY_G711_LAW));

    testrun(0 == strcmp(CONFIG_KEY_G711_ALAW, law));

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

    /* G.711 is ONLY specified for 8kHz */
    testrun(8000 == impl_get_samplerate_hertz(codec));

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    json = ov_value_object();
    ov_codec_parameters_set_sample_rate_hertz(json, samplerate_hz);

    codec = impl_codec_create(0, json);
    testrun(0 != codec);

    json = ov_value_free(json);
    testrun(0 == json);

    testrun(8000 == impl_get_samplerate_hertz(codec));

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_alaw_expand(void) {

    for (size_t i = 0; i < sizeof(alaw_encoded) / sizeof(alaw_encoded[0]);
         ++i) {

        testrun((ALAW_TO_16BIT * alaw_decoded[i]) ==
                alaw_expand(alaw_encoded[i]));
    }

    const size_t num_samples =
        sizeof(alaw_reference_encoded) / sizeof(alaw_reference_encoded[0]);

    for (size_t i = 0; i < num_samples; ++i) {

        testrun((ALAW_TO_16BIT * alaw_reference_decoded[i]) ==
                alaw_expand(alaw_reference_encoded[i]));
    }

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_alaw_compress(void) {

    const size_t num_samples = sizeof(alaw_decoded) / sizeof(alaw_decoded[0]);

    for (size_t i = 0; i < num_samples; ++i) {

        testrun(alaw_encoded[i] ==
                alaw_compress((ALAW_TO_16BIT * alaw_decoded[i])));
    }

    const size_t num_samples_ref =
        sizeof(alaw_reference_encoded) / sizeof(alaw_reference_encoded[0]);

    for (size_t i = 0; i < num_samples_ref; ++i) {

        testrun(alaw_reference_encoded[i] ==
                alaw_compress((ALAW_TO_16BIT * alaw_reference_decoded[i])));
    }

    /* Have all possible values run through compressor */
    const int16_t upper_limit_decoded = (ALAW_TO_16BIT * alaw_decoded[0]);
    const int16_t lower_limit_decoded =
        (ALAW_TO_16BIT * alaw_decoded[num_samples - 1]);

    const int16_t upper_limit_encoded = alaw_encoded[0];
    const int16_t lower_limit_encoded = alaw_encoded[num_samples - 1];

    for (int16_t i = INT16_MIN; i < INT16_MAX; ++i) {

        uint8_t e = alaw_compress(i);

        /* Check whether cut appears if out of bounds */

        if (upper_limit_decoded <= i)
            testrun(upper_limit_encoded == e);
        if (lower_limit_decoded >= i)
            testrun(lower_limit_encoded == e);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ulaw_expand(void) {

    for (size_t i = 0; i < sizeof(ulaw_encoded) / sizeof(ulaw_encoded[0]);
         ++i) {

        testrun((ULAW_TO_16BIT * ulaw_decoded[i]) ==
                ulaw_expand(ulaw_encoded[i]));
    }

    const size_t num_samples =
        sizeof(ulaw_reference_encoded) / sizeof(ulaw_reference_encoded[0]);

    for (size_t i = 0; i < num_samples; ++i) {

        testrun((ULAW_TO_16BIT * ulaw_reference_decoded[i]) ==
                ulaw_expand(ulaw_reference_encoded[i]));
    }

    /* Both codes of 0: 0xff (positive) and 0x7f (negative), and their
     * neighbours, the smallest steps away from 0 */
    testrun(0 == ulaw_expand(0xff));
    testrun(0 == ulaw_expand(0x7f));
    testrun((ULAW_TO_16BIT * 2) == ulaw_expand(0xfe));
    testrun((ULAW_TO_16BIT * -2) == ulaw_expand(0x7e));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ulaw_compress(void) {

    const size_t num_samples = sizeof(ulaw_decoded) / sizeof(ulaw_decoded[0]);

    for (size_t i = 0; i < num_samples; ++i) {

        testrun(ulaw_encoded[i] ==
                ulaw_compress((ULAW_TO_16BIT * ulaw_decoded[i])));
    }

    const size_t num_samples_ref =
        sizeof(ulaw_reference_encoded) / sizeof(ulaw_reference_encoded[0]);

    for (size_t i = 0; i < num_samples_ref; ++i) {

        testrun(ulaw_reference_encoded[i] ==
                ulaw_compress((ULAW_TO_16BIT * ulaw_reference_decoded[i])));
    }

    /* 0 is positive: 0xff. 0x7f is what is negative, but too small for
     * the first step below 0 */
    testrun(0xff == ulaw_compress(0));
    testrun(0xff == ulaw_compress(1));
    testrun(0x7f == ulaw_compress(-1));
    testrun(0 == ulaw_expand(ulaw_compress(-1)));

    /* Have all possible values run through compressor */
    const int16_t upper_limit_decoded = (ULAW_TO_16BIT * ulaw_decoded[0]);
    const int16_t lower_limit_decoded =
        (ULAW_TO_16BIT * ulaw_decoded[num_samples - 1]);

    const int16_t upper_limit_encoded = ulaw_encoded[0];
    const int16_t lower_limit_encoded = ulaw_encoded[num_samples - 1];

    for (int16_t i = INT16_MIN; i < INT16_MAX; ++i) {

        uint8_t e = ulaw_compress(i);

        /* Check whether cut appears if out of bounds */

        if (upper_limit_decoded <= i)
            testrun(upper_limit_encoded == e);
        if (lower_limit_decoded >= i)
            testrun(lower_limit_encoded == e);
    }

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

void init_tests(void) {

    for (size_t i = 0; i < sizeof(alaw_encoded) / sizeof(alaw_encoded[0]);
         ++i) {

        alaw_encoded[i] = INVERT_EVEN_BITS(alaw_encoded[i]);
    }

    for (size_t i = 0; i < sizeof(alaw_decoded) / sizeof(alaw_decoded[0]);
         ++i) {

        alaw_pcm16[i] = (int16_t)(ALAW_TO_16BIT * alaw_decoded[i]);
    }
}

static int32_t abs_32(int32_t x) { return (x < 0) ? -x : x; }

/*----------------------------------------------------------------------------*/

int test_16bit_levels(void) {

    /* The codec operates on 16 bit PCM: The loudest code words must expand to
     * (almost) full scale, and a 16 bit sample must survive the codec with
     * nothing but the quantization error. */

    testrun(32256 == alaw_expand(INVERT_EVEN_BITS(0xff)));
    testrun(-32256 == alaw_expand(INVERT_EVEN_BITS(0x7f)));

    testrun(32124 == ulaw_expand(0x80));
    testrun(-32124 == ulaw_expand(0x00));

    for (int32_t i = INT16_MIN; i <= INT16_MAX; ++i) {

        int32_t tolerance = abs_32(i) / 16 + 32;

        int32_t alaw = alaw_expand(alaw_compress((int16_t)i));
        testrun(abs_32(alaw - i) <= tolerance);

        int32_t ulaw = ulaw_expand(ulaw_compress((int16_t)i));
        testrun(abs_32(ulaw - i) <= tolerance);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_unaligned_buffers(void) {

    /* Callers hand over bytes - they might start at an odd address */

    char const *laws[] = {"{\"law\":\"alaw\"}", "{\"law\":\"ulaw\"}"};

    for (size_t l = 0; l < sizeof(laws) / sizeof(laws[0]); ++l) {

        ov_value *json = ov_value_json_decode(laws[l]);
        testrun(0 != json);

        ov_codec *codec = impl_codec_create(0, json);
        testrun(0 != codec);
        json = ov_value_free(json);

        int16_t pcm[64];
        uint8_t shifted[sizeof(pcm) + 1] = {0};

        for (size_t i = 0; i < 64; ++i) {
            pcm[i] = (int16_t)(i * 1000 - 32000);
        }

        memcpy(shifted + 1, pcm, sizeof(pcm));

        uint8_t encoded[64] = {0};
        uint8_t encoded_shifted[64] = {0};

        testrun(64 == impl_encode(codec, (uint8_t *)pcm, sizeof(pcm), encoded,
                                  sizeof(encoded)));
        testrun(64 == impl_encode(codec, shifted + 1, sizeof(pcm),
                                  encoded_shifted, sizeof(encoded_shifted)));

        testrun(0 == memcmp(encoded, encoded_shifted, sizeof(encoded)));

        int16_t decoded[64] = {0};
        uint8_t decoded_shifted[sizeof(decoded) + 1] = {0};

        testrun((int32_t)sizeof(decoded) ==
                impl_decode(codec, 0, encoded, sizeof(encoded),
                            (uint8_t *)decoded, sizeof(decoded)));

        testrun((int32_t)sizeof(decoded) ==
                impl_decode(codec, 0, encoded, sizeof(encoded),
                            decoded_shifted + 1, sizeof(decoded)));

        testrun(0 == memcmp(decoded, decoded_shifted + 1, sizeof(decoded)));
        testrun(0 == decoded_shifted[0]);

        testrun(0 == impl_free(codec));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_argument_checks(void) {

    char const *params_str[] = {
        "{\"" CONFIG_KEY_G711_LAW "\":\"" CONFIG_KEY_G711_ULAW "\"}",
        "{\"" CONFIG_KEY_G711_LAW "\":\"" CONFIG_KEY_G711_ALAW "\"}",
    };

    for (size_t i = 0; i < 2; ++i) {

        ov_value *params = ov_value_json_decode(params_str[i]);
        testrun(0 != params);

        ov_codec *codec = impl_codec_create(0, params);
        params = ov_value_free(params);
        testrun(0 != codec);

        codec_g711 *g711 = (codec_g711 *)codec;

        // PCMU is RTP payload type 0, PCMA is 8
        testrun(((0 == i) ? 0 : 8) == ov_codec_get_rtp_payload_type(codec));
        testrun(8000 == ov_codec_get_samplerate_hertz(codec));

        int16_t pcm[] = {0, 1000, -1000, 20000};
        uint8_t encoded[4] = {0};
        const uint8_t untouched[8] = {0};
        uint8_t decoded[8] = {0};

        testrun(0 > impl_encode(0, (uint8_t *)pcm, sizeof(pcm), encoded, 4));
        testrun(0 > impl_encode(codec, 0, sizeof(pcm), encoded, 4));
        testrun(0 > impl_encode(codec, (uint8_t *)pcm, sizeof(pcm), 0, 4));
        testrun(0 > impl_encode(codec, (uint8_t *)pcm, 0, encoded, 4));
        // Half a sample
        testrun(0 > impl_encode(codec, (uint8_t *)pcm, sizeof(pcm) - 1, encoded,
                                4));
        // One byte per sample - nothing is truncated
        testrun(0 > impl_encode(codec, (uint8_t *)pcm, sizeof(pcm), encoded, 3));
        // More samples than fit an int - refused before anything is read
        testrun(0 > impl_encode(codec, (uint8_t *)pcm,
                                2 * (size_t)INT_MAX + 2, encoded, 4));
        testrun(0 == memcmp(encoded, untouched, sizeof(encoded)));

        testrun(4 == impl_encode(codec, (uint8_t *)pcm, sizeof(pcm), encoded, 4));

        testrun(0 > impl_decode(0, 0, encoded, 4, decoded, sizeof(decoded)));
        testrun(0 > impl_decode(codec, 0, 0, 4, decoded, sizeof(decoded)));
        testrun(0 > impl_decode(codec, 0, encoded, 4, 0, sizeof(decoded)));
        testrun(0 > impl_decode(codec, 0, encoded, 0, decoded, sizeof(decoded)));
        testrun(0 > impl_decode(codec, 0, encoded, 4, decoded, 0));
        // Two bytes per sample - nothing is truncated
        testrun(0 >
                impl_decode(codec, 0, encoded, 4, decoded, sizeof(decoded) - 1));
        // More PCM than fits the return value - refused before anything is
        // read
        testrun(0 > impl_decode(codec, 0, encoded, (size_t)(INT32_MAX / 2) + 1,
                                decoded, SIZE_MAX));
        testrun(0 == memcmp(decoded, untouched, sizeof(decoded)));

        testrun(8 ==
                impl_decode(codec, 0, encoded, 4, decoded, sizeof(decoded)));

        // Silence stays (almost) silence, loud stays loud, signs are kept
        int16_t back[4] = {0};
        memcpy(back, decoded, sizeof(back));
        testrun(abs_32(back[0]) < 16);
        testrun(abs_32(back[1] - 1000) < 64);
        testrun(abs_32(back[2] + 1000) < 64);
        testrun(abs_32(back[3] - 20000) < 1024);

        // Not one of our codecs: Hands off
        const uint32_t type = codec->type;
        codec->type = type + 1;

        memset(encoded, 0, sizeof(encoded));
        memset(decoded, 0, sizeof(decoded));

        testrun(0 > impl_encode(codec, (uint8_t *)pcm, sizeof(pcm), encoded, 4));
        testrun(0 > impl_decode(codec, 0, encoded, 4, decoded, sizeof(decoded)));
        testrun(0 == memcmp(encoded, untouched, sizeof(encoded)));
        testrun(0 == memcmp(decoded, untouched, sizeof(decoded)));
        testrun(0 == impl_get_parameters(codec));
        testrun(codec == impl_free(codec));

        codec->type = type;

        // Without its companding functions, the codec fails instead of
        // crashing
        uint8_t (*compress)(int16_t) = g711->compress;
        int16_t (*expand)(uint8_t) = g711->expand;

        g711->compress = 0;
        testrun(0 > impl_encode(codec, (uint8_t *)pcm, sizeof(pcm), encoded, 4));
        g711->compress = compress;

        g711->expand = 0;
        encoded[0] = 0x55;
        testrun(0 > impl_decode(codec, 0, encoded, 4, decoded, sizeof(decoded)));
        testrun(0 == memcmp(decoded, untouched, sizeof(decoded)));
        // ... and has no law to tell
        testrun(0 == impl_get_parameters(codec));
        g711->expand = expand;

        params = impl_get_parameters(codec);
        testrun(0 != params);
        char const *law = ov_value_get_string(
            ov_value_object_get(params, CONFIG_KEY_G711_LAW));
        testrun(0 != law);
        testrun(0 == strcmp(law, (0 == i) ? CONFIG_KEY_G711_ULAW
                                          : CONFIG_KEY_G711_ALAW));
        params = ov_value_free(params);

        testrun(0 == impl_free(codec));
    }

    // A law given, but not understood: No codec - not a default one
    char const *invalid[] = {
        "{\"" CONFIG_KEY_G711_LAW "\":8}",
        "{\"" CONFIG_KEY_G711_LAW "\":true}",
        "{\"" CONFIG_KEY_G711_LAW "\":\"murphys\"}",
        "{\"" CONFIG_KEY_G711_LAW "\":\"\"}",
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {

        ov_value *params = ov_value_json_decode(invalid[i]);
        testrun(0 != params);
        testrun(0 == impl_codec_create(0, params));
        params = ov_value_free(params);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_in_place(void) {

    /* Encoding writes one byte for each two it read: in place (or to an
     * output before the input) each byte is written after it was read.
     * An output behind the input within it overwrites samples not read
     * yet: refused. Decoding writes two bytes for each one it read, the
     * first ones of the input are overwritten before they are read: any
     * overlap is refused (it returned garbage). */

    char const *params_str[] = {
        "{\"" CONFIG_KEY_G711_LAW "\":\"" CONFIG_KEY_G711_ULAW "\"}",
        "{\"" CONFIG_KEY_G711_LAW "\":\"" CONFIG_KEY_G711_ALAW "\"}",
    };

    for (size_t c = 0; c < 2; ++c) {

        ov_value *params = ov_value_json_decode(params_str[c]);
        testrun(0 != params);

        ov_codec *codec = impl_codec_create(0, params);
        params = ov_value_free(params);
        testrun(0 != codec);

        int16_t pcm[8] = {0, 100, -100, 1000, -1000, 8000, -8000, 30000};
        uint8_t expected[8] = {0};
        uint8_t buffer[2 * sizeof(pcm) + 4] = {0};

        testrun(8 == impl_encode(codec, (uint8_t *)pcm, sizeof(pcm), expected,
                                 sizeof(expected)));

        // encode in place
        memcpy(buffer, pcm, sizeof(pcm));
        testrun(8 == impl_encode(codec, buffer, sizeof(pcm), buffer,
                                 sizeof(buffer)));
        testrun(0 == memcmp(buffer, expected, sizeof(expected)));

        // encode to an output before the input
        memcpy(buffer + 2, pcm, sizeof(pcm));
        testrun(8 == impl_encode(codec, buffer + 2, sizeof(pcm), buffer,
                                 sizeof(buffer)));
        testrun(0 == memcmp(buffer, expected, sizeof(expected)));

        // encode to an output behind the input, within it: refused
        memcpy(buffer, pcm, sizeof(pcm));
        testrun(-1 == impl_encode(codec, buffer, sizeof(pcm), buffer + 2,
                                  sizeof(buffer) - 2));
        testrun(-1 == impl_encode(codec, buffer, sizeof(pcm),
                                  buffer + sizeof(pcm) - 1, 8));
        // ... right behind it: fine
        testrun(8 == impl_encode(codec, buffer, sizeof(pcm),
                                 buffer + sizeof(pcm), 8));
        testrun(0 == memcmp(buffer + sizeof(pcm), expected, sizeof(expected)));

        // decode: no overlap at all
        int16_t decoded[8] = {0};
        testrun(16 == impl_decode(codec, 0, expected, sizeof(expected),
                                  (uint8_t *)decoded, sizeof(decoded)));

        memcpy(buffer, expected, sizeof(expected));
        testrun(-1 == impl_decode(codec, 0, buffer, sizeof(expected), buffer,
                                  sizeof(buffer)));
        memcpy(buffer + 2, expected, sizeof(expected));
        testrun(-1 == impl_decode(codec, 0, buffer + 2, sizeof(expected),
                                  buffer, sizeof(buffer)));
        memcpy(buffer, expected, sizeof(expected));
        testrun(-1 == impl_decode(codec, 0, buffer, sizeof(expected),
                                  buffer + sizeof(expected) - 1, 16));

        // the output right behind the input, and right before it
        memcpy(buffer, expected, sizeof(expected));
        testrun(16 == impl_decode(codec, 0, buffer, sizeof(expected),
                                  buffer + sizeof(expected), 16));
        testrun(0 == memcmp(buffer + sizeof(expected), decoded, 16));

        memcpy(buffer + 16, expected, sizeof(expected));
        testrun(16 == impl_decode(codec, 0, buffer + 16, sizeof(expected),
                                  buffer, 16));
        testrun(0 == memcmp(buffer, decoded, 16));

        testrun(0 == impl_free(codec));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    init_tests();

    testrun_test(test_ov_codec_g711_id);
    testrun_test(test_impl_codec_create);
    testrun_test(test_impl_free);
    testrun_test(test_impl_encode);
    testrun_test(test_impl_decode);
    testrun_test(test_impl_get_parameters);
    testrun_test(test_impl_get_samplerate_hertz);
    testrun_test(test_alaw_expand);
    testrun_test(test_alaw_compress);
    testrun_test(test_ulaw_expand);
    testrun_test(test_ulaw_compress);
    testrun_test(test_16bit_levels);
    testrun_test(test_unaligned_buffers);
    testrun_test(test_argument_checks);
    testrun_test(test_in_place);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
