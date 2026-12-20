/***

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

     \file               ov_codec_fuzz_test.c

     Fuzzes all codecs the standard factory provides:

     Whatever is handed to a codec - garbage, damaged or truncated frames,
     PCM of odd length, buffers which are too small or start at an odd
     address, sequence numbers which jump - the codec must either reject it
     or return something which fits the output buffer. It must never write
     beyond that buffer.

     The input is pseudo random, but the same in each run: A failure can be
     reproduced. The buffers are allocated with exactly the size announced,
     hence a build with -fsanitize=address finds reads and writes beyond
     them; without, a guard behind the output buffer finds the writes.

     Environment:

     OV_FUZZ_ITERATIONS   Number of iterations of each test (default 20000)
     OV_FUZZ_SEED         Seed of the random numbers (default 1)

 **/

#include "../include/ov_codec_factory.h"
#include "../include/ov_codec_amr_wb.h"
#include "../include/ov_codec_g711.h"
#include "../include/ov_codec_mp3.h"
#include "../include/ov_codec_opus.h"
#include "../include/ov_codec_pcm16_signed.h"
#include "../include/ov_codec_raw.h"

#include <math.h>
#include <ov_arch/ov_arch_math.h>
#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value.h>
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

#define DEFAULT_ITERATIONS 20000
#define DEFAULT_SEED 1

/* One frame of 20ms at the internal sample rate of 48k */
#define FRAME_SAMPLES 960
#define FRAME_BYTES (FRAME_SAMPLES * sizeof(int16_t))

/* Encoded frames: The PCM codecs do not compress */
#define MAX_FRAME_BYTES (2 * FRAME_BYTES)

#define NUM_VALID_FRAMES 8

#define GUARD_BYTES 16
#define GUARD_VALUE 0xa5

/*****************************************************************************
                                Random numbers
 ****************************************************************************/

static uint64_t g_random_state = DEFAULT_SEED;

/* xorshift - not random(): the sequence must not depend on the libc */
static uint64_t rnd(void) {

    g_random_state ^= g_random_state << 13;
    g_random_state ^= g_random_state >> 7;
    g_random_state ^= g_random_state << 17;

    return g_random_state;
}

/*----------------------------------------------------------------------------*/

static void fill_random(uint8_t *data, size_t length) {

    for (size_t i = 0; i < length; ++i) {
        data[i] = (uint8_t)rnd();
    }
}

/*----------------------------------------------------------------------------*/

static uint64_t number_from_env(char const *name, uint64_t default_value) {

    char const *value = getenv(name);

    if (0 == value) {
        return default_value;
    }

    char *end = 0;
    unsigned long long number = strtoull(value, &end, 10);

    if ((end == value) || (0 == number)) {
        return default_value;
    }

    return number;
}

/*----------------------------------------------------------------------------*/

static size_t prepare_fuzzing(void) {

    g_random_state = number_from_env("OV_FUZZ_SEED", DEFAULT_SEED);

    return (size_t)number_from_env("OV_FUZZ_ITERATIONS", DEFAULT_ITERATIONS);
}

/*****************************************************************************
                                    Buffers
 ****************************************************************************/

typedef struct {

    uint8_t *allocated;

    /* Might start at an odd address */
    uint8_t *data;
    size_t length;

} fuzz_buffer;

/*----------------------------------------------------------------------------*/

/**
 * Buffer of exactly `length` bytes, followed by a guard.
 */
static fuzz_buffer buffer_create(size_t length, bool odd_address) {

    size_t offset = odd_address ? 1 : 0;

    fuzz_buffer buffer = {
        .allocated = malloc(offset + length + GUARD_BYTES),
        .length = length,
    };

    if (0 != buffer.allocated) {
        buffer.data = buffer.allocated + offset;
        memset(buffer.data + length, GUARD_VALUE, GUARD_BYTES);
    }

    return buffer;
}

/*----------------------------------------------------------------------------*/

static bool buffer_guard_intact(fuzz_buffer buffer) {

    for (size_t i = 0; i < GUARD_BYTES; ++i) {

        if (GUARD_VALUE != buffer.data[buffer.length + i]) {
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void buffer_free(fuzz_buffer buffer) { free(buffer.allocated); }

/*----------------------------------------------------------------------------*/

/**
 * Buffer for input: Without guard, as sanitizers find reads beyond its end
 * only then
 */
static fuzz_buffer input_create(size_t length) {

    size_t offset = rnd() & 1;

    /* Exactly `length` bytes behind `data` */
    fuzz_buffer buffer = {
        .allocated = malloc(OV_MAX(offset + length, (size_t)1)),
        .length = length,
    };

    if (0 != buffer.allocated) {
        buffer.data = buffer.allocated + offset;
    }

    return buffer;
}

/*****************************************************************************
                                    Codecs
 ****************************************************************************/

typedef struct {

    char const *name;
    char const *parameters;

} codec_config;

static codec_config const g_configs[] = {

    {"opus", "{}"},
    {"opus", "{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":8000}"},
    {"opus",
     "{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":16000,\"" OV_CODEC_OPUS_KEY_INBAND_FEC
     "\":true,\"" OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT "\":30}"},
    {"G.711", "{\"law\":\"alaw\"}"},
    {"G.711", "{\"law\":\"ulaw\"}"},
    {"amr_wb", "{}"},
    {"amr_wb", "{\"mode\":0,\"octet_align\":true,\"dtx\":true}"},
    {"mp3", "{}"},
    {"mp3", "{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":16000,\"" OV_KEY_CHANNELS
            "\":2,\"" OV_CODEC_MP3_KEY_BITRATE_KBPS "\":24}"},
    {"pcm16_signed", "{}"},
    {"pcm16_signed",
     "{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_LITTLE_ENDIAN "\"}"},
    {"raw", "{}"},
};

#define NUM_CONFIGS (sizeof(g_configs) / sizeof(g_configs[0]))

typedef struct {

    ov_codec *codec;

    /* Frames the codec encoded itself - to be damaged */
    uint8_t valid[NUM_VALID_FRAMES][MAX_FRAME_BYTES];
    size_t valid_length[NUM_VALID_FRAMES];

    uint64_t seq_number;

} fuzzed_codec;

static fuzzed_codec g_codecs[NUM_CONFIGS];

static ov_codec_factory *g_factory = 0;

/*----------------------------------------------------------------------------*/

static void codecs_free(void) {

    for (size_t i = 0; i < NUM_CONFIGS; ++i) {
        g_codecs[i].codec = ov_codec_free(g_codecs[i].codec);
    }

    g_factory = ov_codec_factory_free(g_factory);
}

/*----------------------------------------------------------------------------*/

/* The frames of some codecs are longer than ours (mp3): there is nothing to
 * send until they got enough PCM */
static int32_t encode_frame(ov_codec *codec, uint8_t const *pcm, size_t length,
                            uint8_t *output, size_t capacity) {

    int32_t encoded = 0;

    for (size_t i = 0; (0 == encoded) && (i < 10); ++i) {
        encoded = ov_codec_encode(codec, pcm, length, output, capacity);
    }

    return encoded;
}

/*----------------------------------------------------------------------------*/

static bool codecs_create(void) {

    memset(g_codecs, 0, sizeof(g_codecs));

    g_factory = ov_codec_factory_create_standard();

    if (0 == g_factory) {
        return false;
    }

    for (size_t i = 0; i < NUM_CONFIGS; ++i) {

        ov_value *parameters = ov_value_json_parse(
            g_configs[i].parameters, strlen(g_configs[i].parameters), ov_value_config_default(), NULL);

        g_codecs[i].codec = ov_codec_factory_get_codec(
            g_factory, g_configs[i].name, 1, parameters);

        parameters = ov_value_free(parameters);

        if (0 == g_codecs[i].codec) {
            codecs_free();
            return false;
        }

        for (size_t f = 0; f < NUM_VALID_FRAMES; ++f) {

            int16_t pcm[FRAME_SAMPLES];

            for (size_t s = 0; s < FRAME_SAMPLES; ++s) {
                pcm[s] = (int16_t)(9000.0 * sin(2.0 * M_PI *
                                                (300.0 + 100.0 * (double)f) *
                                                (double)s / 48000.0));
            }

            int32_t length =
                encode_frame(g_codecs[i].codec, (uint8_t *)pcm, sizeof(pcm),
                             g_codecs[i].valid[f], MAX_FRAME_BYTES);

            if (0 >= length) {
                codecs_free();
                return false;
            }

            g_codecs[i].valid_length[f] = (size_t)length;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/**
 * The codec as the factory hands it out resamples to its own sample rate.
 * Called directly, the bare codec is fuzzed.
 */
static int32_t decode(ov_codec *codec, bool bare, uint64_t seq_number,
                      uint8_t const *input, size_t length, fuzz_buffer out) {

    if (bare) {
        return codec->decode(codec, seq_number, input, length, out.data,
                             out.length);
    }

    return ov_codec_decode(codec, seq_number, input, length, out.data,
                           out.length);
}

/*----------------------------------------------------------------------------*/

static int32_t encode(ov_codec *codec, bool bare, uint8_t const *input,
                      size_t length, fuzz_buffer out) {

    if (bare) {
        return codec->encode(codec, input, length, out.data, out.length);
    }

    return ov_codec_encode(codec, input, length, out.data, out.length);
}

/*----------------------------------------------------------------------------*/

static size_t random_capacity(void) {

    switch (rnd() % 8) {

    case 0:
        return 0;

    case 1:
        return rnd() % 64;

    case 2:
        return FRAME_BYTES;

    case 3:
        /* Odd */
        return FRAME_BYTES + 1;

    case 4:
        return rnd() % 20000;

    default:
        /* 120ms - the longest frame opus knows */
        return 6 * FRAME_BYTES;
    };
}

/*----------------------------------------------------------------------------*/

static uint64_t next_seq_number(uint64_t seq_number) {

    switch (rnd() % 10) {

    case 0:
        /* Lost frames */
        return seq_number + 2 + (rnd() % 8);

    case 1:
        /* Duplicate, late frame */
        return seq_number - (rnd() % 3);

    case 2:
        /* Around the wrap of RTP sequence numbers */
        return UINT16_MAX - 3 + (rnd() % 8);

    case 3:
        return rnd();

    default:
        return seq_number + 1;
    };
}

/*****************************************************************************
                                     Tests
 ****************************************************************************/

/**
 * Fills `in` with what is decoded in this iteration
 * @return false if a concealed frame should be requested instead
 */
static bool decoder_input(fuzzed_codec const *fuzzed, fuzz_buffer *in) {

    size_t frame = rnd() % NUM_VALID_FRAMES;
    size_t length = fuzzed->valid_length[frame];

    switch (rnd() % 10) {

    case 0:
    case 1:
    case 2:

        /* Garbage */
        *in = input_create(rnd() % MAX_FRAME_BYTES);
        fill_random(in->data, in->length);
        return true;

    case 3:
    case 4:
    case 5:

        /* A valid frame with some bits flipped */
        *in = input_create(length);
        memcpy(in->data, fuzzed->valid[frame], length);

        for (size_t flips = 1 + (rnd() % 4); 0 < flips; --flips) {
            in->data[rnd() % length] ^= (uint8_t)(1 << (rnd() % 8));
        }

        return true;

    case 6:

        /* A truncated frame */
        length = rnd() % (length + 1);
        *in = input_create(length);
        memcpy(in->data, fuzzed->valid[frame], length);
        return true;

    case 7:

        /* A valid frame whose first bytes - the header - are garbage */
        *in = input_create(length);
        memcpy(in->data, fuzzed->valid[frame], length);
        fill_random(in->data, OV_MIN(length, (size_t)(1 + rnd() % 4)));
        return true;

    case 8:

        /* No frame: Lost */
        *in = (fuzz_buffer){0};
        return false;

    default:

        /* A valid frame */
        *in = input_create(length);
        memcpy(in->data, fuzzed->valid[frame], length);
        return true;
    };
}

/*----------------------------------------------------------------------------*/

static int test_fuzz_decode(void) {

    const size_t iterations = prepare_fuzzing();

    testrun(codecs_create());

    size_t decoded = 0;

    for (size_t i = 0; i < iterations; ++i) {

        fuzzed_codec *fuzzed = &g_codecs[rnd() % NUM_CONFIGS];

        fuzz_buffer in = {0};
        bool has_input = decoder_input(fuzzed, &in);

        testrun((!has_input) || (0 != in.allocated));

        fuzz_buffer out = buffer_create(random_capacity(), rnd() & 1);
        testrun(0 != out.allocated);

        fuzzed->seq_number = next_seq_number(fuzzed->seq_number);

        int32_t result = decode(fuzzed->codec, 0 == (rnd() % 4),
                                fuzzed->seq_number, in.data, in.length, out);

        testrun(buffer_guard_intact(out));
        testrun((0 > result) || ((size_t)result <= out.length));

        if (0 < result) {

            ++decoded;

            /* Tells memory checkers if the codec claims to have written
             * something it did not write */
            volatile uint8_t sum = 0;

            for (int32_t b = 0; b < result; ++b) {
                sum ^= out.data[b];
            }
        }

        buffer_free(in);
        buffer_free(out);
    }

    /* The codecs survived all of that and still work */

    for (size_t i = 0; i < NUM_CONFIGS; ++i) {

        fuzz_buffer out = buffer_create(6 * FRAME_BYTES, false);
        testrun(0 != out.allocated);

        testrun(0 < decode(g_codecs[i].codec, false, 1, g_codecs[i].valid[0],
                           g_codecs[i].valid_length[0], out));

        testrun(buffer_guard_intact(out));

        buffer_free(out);
    }

    testrun_log("Decoded %zu of %zu inputs", decoded, iterations);

    /* If nothing got through, we did not test anything */
    testrun(0 < decoded);

    codecs_free();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_fuzz_encode(void) {

    const size_t iterations = prepare_fuzzing();

    testrun(codecs_create());

    size_t encoded = 0;

    for (size_t i = 0; i < iterations; ++i) {

        fuzzed_codec *fuzzed = &g_codecs[rnd() % NUM_CONFIGS];

        size_t length = FRAME_BYTES;

        switch (rnd() % 8) {

        case 0:
            /* Any length - odd ones, no valid frame lengths of opus */
            length = rnd() % (4 * FRAME_BYTES);
            break;

        case 1:
            length = rnd() % 8;
            break;

        case 2:
            /* The valid frame lengths of opus: 2.5 .. 120 ms */
            length = (FRAME_BYTES / 8) << (rnd() % 5);
            break;

        default:
            break;
        };

        fuzz_buffer in = input_create(length);
        testrun(0 != in.allocated);

        switch (rnd() % 4) {

        case 0:
            /* Silence */
            memset(in.data, 0, length);
            break;

        case 1:
            /* Full scale only */
            for (size_t b = 0; b + 1 < length; b += 2) {
                int16_t sample = (rnd() & 1) ? INT16_MAX : INT16_MIN;
                memcpy(in.data + b, &sample, sizeof(sample));
            }
            break;

        default:
            fill_random(in.data, length);
        };

        size_t capacity = MAX_FRAME_BYTES;

        switch (rnd() % 4) {

        case 0:
            capacity = rnd() % 300;
            break;

        case 1:
            capacity = rnd() % (4 * FRAME_BYTES);
            break;

        default:
            break;
        };

        fuzz_buffer out = buffer_create(capacity, rnd() & 1);
        testrun(0 != out.allocated);

        int32_t result =
            encode(fuzzed->codec, 0 == (rnd() % 4), in.data, in.length, out);

        testrun(buffer_guard_intact(out));
        testrun((0 > result) || ((size_t)result <= out.length));

        if (0 < result) {

            ++encoded;

            /* What a codec encoded, it must not choke on */
            fuzz_buffer pcm = buffer_create(random_capacity(), rnd() & 1);
            testrun(0 != pcm.allocated);

            int32_t pcm_length =
                decode(fuzzed->codec, 0 == (rnd() % 4), ++fuzzed->seq_number,
                       out.data, (size_t)result, pcm);

            testrun(buffer_guard_intact(pcm));
            testrun((0 > pcm_length) || ((size_t)pcm_length <= pcm.length));

            buffer_free(pcm);
        }

        buffer_free(in);
        buffer_free(out);
    }

    /* The codecs survived all of that and still work */

    for (size_t i = 0; i < NUM_CONFIGS; ++i) {

        static int16_t pcm[FRAME_SAMPLES];

        fuzz_buffer out = buffer_create(MAX_FRAME_BYTES, false);
        testrun(0 != out.allocated);

        testrun(0 < encode_frame(g_codecs[i].codec, (uint8_t *)pcm,
                                 sizeof(pcm), out.data, out.length));

        testrun(buffer_guard_intact(out));

        buffer_free(out);
    }

    testrun_log("Encoded %zu of %zu inputs", encoded, iterations);

    testrun(0 < encoded);

    codecs_free();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char const *random_parameter_value(char *buffer, size_t capacity) {

    static char const *values[] = {
        "true",
        "false",
        "null",
        "0",
        "-1",
        "1",
        "8000",
        "12000",
        "16000",
        "24000",
        "44100",
        "48000",
        "96000",
        "4294967295",
        "4294967296",
        "1e300",
        "-48000",
        "0.5",
        "\"\"",
        "\"alaw\"",
        "\"ulaw\"",
        "\"ALAW\"",
        "\"" OV_KEY_BIG_ENDIAN "\"",
        "\"" OV_KEY_LITTLE_ENDIAN "\"",
        "\"litte_endian\"",
        "\"48000\"",
        "[]",
        "[8000]",
        "{}",
        "{\"law\":\"alaw\"}",
    };

    const size_t num_values = sizeof(values) / sizeof(values[0]);

    size_t choice = rnd() % (num_values + 2);

    if (choice < num_values) {
        return values[choice];
    }

    if (choice == num_values) {
        snprintf(buffer, capacity, "%" PRIu64, rnd() % 200000);
    } else {
        snprintf(buffer, capacity, "\"%" PRIx64 "\"", rnd());
    }

    return buffer;
}

/*----------------------------------------------------------------------------*/

static int test_fuzz_parameters(void) {

    /* Whatever the parameters: Either there is no codec, or one which can
     * be used and tells its parameters */

    const size_t iterations = prepare_fuzzing() / 10;

    static char const *names[] = {"opus", "G.711", "amr_wb", "mp3",
                                  "pcm16_signed", "raw"};

    static char const *keys[] = {
        OV_KEY_SAMPLE_RATE_HERTZ,
        OV_CODEC_OPUS_KEY_INBAND_FEC,
        OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT,
        OV_CODEC_AMR_WB_KEY_MODE,
        OV_CODEC_AMR_WB_KEY_OCTET_ALIGN,
        OV_CODEC_AMR_WB_KEY_DTX,
        OV_CODEC_MP3_KEY_BITRATE_KBPS,
        OV_KEY_CHANNELS,
        "law",
        OV_KEY_ENDIANNESS,
        OV_KEY_CODEC,
        "unknown",
    };

    const size_t num_keys = sizeof(keys) / sizeof(keys[0]);

    ov_codec_factory *factory = ov_codec_factory_create_standard();
    testrun(0 != factory);

    size_t created = 0;

    for (size_t i = 0; i < iterations; ++i) {

        char json_string[1024] = {0};
        size_t used = 0;

        used += (size_t)snprintf(json_string, sizeof(json_string), "{");

        size_t num_parameters = rnd() % 4;

        for (size_t p = 0; p < num_parameters; ++p) {

            char value[64] = {0};

            used += (size_t)snprintf(
                json_string + used, sizeof(json_string) - used, "%s\"%s\":%s",
                (0 == p) ? "" : ",", keys[rnd() % num_keys],
                random_parameter_value(value, sizeof(value)));

            testrun(used < sizeof(json_string));
        }

        used += (size_t)snprintf(json_string + used, sizeof(json_string) - used,
                                 "}");

        testrun(used < sizeof(json_string));

        /* Sometimes there are no parameters at all */
        ov_value *parameters =
            (0 == (rnd() % 20))
                ? 0
                : ov_value_json_parse(json_string, strlen(json_string), ov_value_config_default(), NULL);

        ov_codec *codec = ov_codec_factory_get_codec(
            factory, names[rnd() % (sizeof(names) / sizeof(names[0]))],
            (uint32_t)rnd(), parameters);

        parameters = ov_value_free(parameters);

        if (0 == codec) {
            continue;
        }

        ++created;

        ov_value *json = ov_codec_to_value(codec);
        testrun(0 != json);
        json = ov_value_free(json);

        static int16_t pcm[FRAME_SAMPLES];

        fuzz_buffer encoded = buffer_create(MAX_FRAME_BYTES, false);
        fuzz_buffer decoded = buffer_create(6 * FRAME_BYTES, false);

        testrun(0 != encoded.allocated);
        testrun(0 != decoded.allocated);

        int32_t length = encode_frame(codec, (uint8_t *)pcm, sizeof(pcm),
                                      encoded.data, encoded.length);

        testrun(buffer_guard_intact(encoded));
        testrun(0 < length);
        testrun((size_t)length <= encoded.length);

        length = ov_codec_decode(codec, 1, encoded.data, (size_t)length,
                                 decoded.data, decoded.length);

        testrun(buffer_guard_intact(decoded));
        testrun(0 < length);
        testrun((size_t)length <= decoded.length);

        buffer_free(encoded);
        buffer_free(decoded);

        codec = ov_codec_free(codec);
        testrun(0 == codec);
    }

    testrun_log("Created %zu codecs from %zu sets of parameters", created,
                iterations);

    testrun(0 < created);

    factory = ov_codec_factory_free(factory);
    testrun(0 == factory);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_codec_fuzz", test_fuzz_decode, test_fuzz_encode,
            test_fuzz_parameters);

/*----------------------------------------------------------------------------*/
