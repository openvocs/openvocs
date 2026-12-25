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

     \file               ov_codec_g711.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-06-05

     \ingroup            empty

     \brief              empty

 **/

#include "../include/ov_codec_g711.h"
#include "ov_codec_internal.h"
#include <ov_value/ov_value.h>
#include <ov_base/ov_utils.h>

/*---------------------------------------------------------------------------*/

/* Ensures same memory content on all archictectures */
static const uint8_t MAGIC_NUMBER_CHARS[] = {'7', '1', '1', 0};

/* The chars are not necessarily aligned like an uint32_t - copy them */
static uint32_t magic_number(void) {
    uint32_t magic = 0;
    memcpy(&magic, MAGIC_NUMBER_CHARS, sizeof(magic));
    return magic;
}

#define MAGIC_NUMBER magic_number()

#define CONFIG_KEY_G711_LAW "law"
#define CONFIG_KEY_G711_ALAW "alaw"
#define CONFIG_KEY_G711_ULAW "ulaw"

/******************************************************************************
 * PCM16 Signed CODEC struct
 ******************************************************************************/

struct codec_g711_struct {

    ov_codec codec;

    uint64_t last_seq_number;
    uint8_t (*compress)(int16_t sample);
    int16_t (*expand)(uint8_t sample);
};

typedef struct codec_g711_struct codec_g711;

/*---------------------------------------------------------------------------*/

typedef enum { ULAW, ALAW, INVALID } Law;

/******************************************************************************
 *                             PRIVATE PROTOTYPES
 ******************************************************************************/

static ov_codec *impl_codec_create(uint32_t ssid,
                                   const ov_value *parameters);

static ov_codec *impl_free(ov_codec *self);

static int32_t impl_encode(ov_codec *self, const uint8_t *input, size_t length,
                           uint8_t *output, size_t max_out_length);

static int32_t impl_decode(ov_codec *self, uint64_t seq_number,
                           const uint8_t *input, size_t length, uint8_t *output,
                           size_t max_out_length);

static ov_value *impl_get_parameters(const ov_codec *);

static uint32_t impl_get_samplerate_hertz(const ov_codec *);

static Law law_from_parameters(const ov_value *parameters);

static int16_t alaw_expand(const uint8_t x);
static uint8_t alaw_compress(const int16_t x);
static uint8_t alaw_get_exponent(const uint16_t x);

static int16_t ulaw_expand(uint8_t x);
static uint8_t ulaw_compress(int16_t x);

/******************************************************************************
 *                              PUBLIC FUNCTIONS
 ******************************************************************************/

const char *ov_codec_g711_id(void) { return "G.711"; }

/*---------------------------------------------------------------------------*/

ov_codec_generator ov_codec_g711_install(ov_codec_factory *factory) {

    // (0: the default factory)
    return ov_codec_factory_install_codec(factory, ov_codec_g711_id(),
                                          impl_codec_create);
}

/******************************************************************************
 *                             PRIVATE FUNCTIONS
 ******************************************************************************/

static int8_t impl_rtp_payload_type_alaw(ov_codec const *codec) {
    UNUSED(codec);
    return 8;
}

/*----------------------------------------------------------------------------*/

static int8_t impl_rtp_payload_type_ulaw(ov_codec const *codec) {
    UNUSED(codec);
    return 0;
}

/*----------------------------------------------------------------------------*/

static const char *impl_type_id(const ov_codec *codec) {
    UNUSED(codec);
    return ov_codec_g711_id();
}

static ov_codec *impl_codec_create(uint32_t ssid,
                                   const ov_value *parameters) {

    UNUSED(ssid);

    struct codec_g711_struct *g711 = 0;

    Law law = law_from_parameters(parameters);

    if (INVALID == law)
        goto error;

    g711 = calloc(1, sizeof(struct codec_g711_struct));

    if (0 == g711)
        goto error;

    ov_codec *public = &g711->codec;

    *public = (ov_codec){

        .type = MAGIC_NUMBER,
        .type_id = impl_type_id,
        .free = impl_free,
        .encode = impl_encode,
        .decode = impl_decode,
        .get_parameters = impl_get_parameters,
        .get_samplerate_hertz = impl_get_samplerate_hertz,
    };

    switch (law) {

    case ULAW:
        g711->expand = ulaw_expand;
        g711->compress = ulaw_compress;
        g711->codec.rtp_payload_type = impl_rtp_payload_type_ulaw;
        break;

    case ALAW:
        g711->expand = alaw_expand;
        g711->compress = alaw_compress;
        g711->codec.rtp_payload_type = impl_rtp_payload_type_alaw;
        break;

    default:

        goto error;
    };

    return (ov_codec *)g711;

error:

    if (0 != g711)
        impl_free((ov_codec *)g711);

    return 0;
}

/*---------------------------------------------------------------------------*/

static ov_codec *impl_free(ov_codec *self) {

    if (0 == self)
        return 0;

    if (MAGIC_NUMBER != self->type)
        goto error;

    self->type = 0;
    free(self);

    return 0;

error:

    return self;
}

/*---------------------------------------------------------------------------*/

static int32_t impl_encode(ov_codec *self, const uint8_t *input, size_t length,
                           uint8_t *output, size_t max_out_length) {

    if (0 == self)
        goto error;
    if (0 == input)
        goto error;
    if (0 == output)
        goto error;

    if ((0 == length) || (2 * (unsigned)INT_MAX < length)) {
        goto error;
    }

    if (MAGIC_NUMBER != self->type) {
        goto error;
    }

    unsigned num_samples = (unsigned)(length / 2);

    if (num_samples * 2 != length) {
        goto error;
    }

    codec_g711 *g711 = (codec_g711 *)self;

    if (0 == g711->compress) {
        goto error;
    }

    size_t samples_to_write = num_samples;
    if (samples_to_write > max_out_length) {
        goto error;
    }

    /* Byte i is written after bytes 2i and 2i + 1 of the input were read:
     * in place, or to an output before the input, is fine. An output
     * behind the start of the input, within it, overwrites samples which
     * are not read yet. */

    if (((uintptr_t)output > (uintptr_t)input) &&
        ov_codec_ranges_overlap(input, length, output, samples_to_write)) {
        goto error;
    }

    for (size_t i = 0; i < samples_to_write; ++i) {

        /* The buffer of the caller is not necessarily aligned for samples */
        int16_t sample = 0;
        memcpy(&sample, input + i * sizeof(sample), sizeof(sample));

        output[i] = g711->compress(sample);
    }

    return (int32_t)samples_to_write;

error:

    return -1;
}

/*---------------------------------------------------------------------------*/

static int32_t impl_decode(ov_codec *self, uint64_t seq_number,
                           const uint8_t *input, size_t length, uint8_t *output,
                           size_t max_out_length) {

    UNUSED(seq_number);

    if (0 == self)
        goto error;
    if (0 == input)
        goto error;
    if (0 == output)
        goto error;

    if (0 == length)
        goto error;

    if (MAGIC_NUMBER != self->type) {
        goto error;
    }

    codec_g711 *g711 = (codec_g711 *)self;

    if (0 == g711->expand) {
        goto error;
    }

    if ((max_out_length == 0) || (length > (size_t)(INT32_MAX / 2)) ||
        (max_out_length < length * 2)) {
        goto error;
    }

    size_t samples_to_decode = length;

    /* Two bytes are written for each one read: in place the bytes of the
     * input are overwritten before they are read, any overlap is
     * refused */

    if (ov_codec_ranges_overlap(input, length, output, 2 * samples_to_decode)) {
        goto error;
    }

    for (size_t i = 0; i < samples_to_decode; ++i) {

        /* The buffer of the caller is not necessarily aligned for samples */
        int16_t sample = g711->expand(input[i]);
        memcpy(output + i * sizeof(sample), &sample, sizeof(sample));
    }

    return (int32_t)(samples_to_decode * 2);

error:

    return -1;
}

/*---------------------------------------------------------------------------*/

static ov_value *impl_get_parameters(const ov_codec *self) {

    if (0 == self)
        goto error;
    if (MAGIC_NUMBER != self->type) {
        goto error;
    }

    codec_g711 *g711 = (codec_g711 *)self;

    const char *law = 0;

    if (alaw_expand == g711->expand) {
        law = CONFIG_KEY_G711_ALAW;
    }

    if (ulaw_expand == g711->expand) {
        law = CONFIG_KEY_G711_ULAW;
    }

    if (0 == law) {
        goto error;
    }

    ov_value *json = ov_value_object();
    ov_value *law_json = ov_value_string(law);

    if ((0 == json) || (0 == law_json) ||
        (!ov_value_object_set(json, CONFIG_KEY_G711_LAW, law_json))) {

        law_json = ov_value_free(law_json);
        json = ov_value_free(json);
    }

    return json;

error:

    return 0;
}

/*---------------------------------------------------------------------------*/

static uint32_t impl_get_samplerate_hertz(const ov_codec *self) {

    UNUSED(self);

    /* The standard defines G.711 to operate at 8000 Hz */
    return 8000;
}

/*----------------------------------------------------------------------------*/

static Law law_from_parameters(const ov_value *parameters) {

    if (0 == parameters)
        return ULAW;

    const ov_value *law_val =
        ov_value_pointer_get(parameters, "/" CONFIG_KEY_G711_LAW);
    if (0 == law_val)
        return ULAW;

    char const *law_string = ov_value_get_string(law_val);
    if (0 == law_string)
        return INVALID;

    Law law = INVALID;

    if (0 == strcmp(law_string, CONFIG_KEY_G711_ULAW))
        law = ULAW;
    else if (0 == strcmp(law_string, CONFIG_KEY_G711_ALAW))
        law = ALAW;

    law_string = 0;

    return law;
}

/*---------------------------------------------------------------------------*/

bool ov_codec_g711_is_builtin(ov_codec const *codec) {

    return (0 != codec) && (MAGIC_NUMBER == codec->type);
}

/*---------------------------------------------------------------------------*/

bool ov_codec_g711_encode_size_ok(ov_codec const *codec, size_t length,
                                  size_t max_out_length) {

    if ((0 == codec) || (MAGIC_NUMBER != codec->type)) return false;

    // One octet for each sample, as impl_encode checks it
    return (0 < length) && (length <= 2 * (size_t)INT_MAX) &&
           (0 == length % 2) && (length / 2 <= max_out_length);
}

/******************************************************************************
 *                                CODING STUFF
 ******************************************************************************/

/*
 * G.711 is defined on 13 bit (A-law) and 14 bit (u-law) samples.
 * Our PCM is 16 bit: Its lower bits are dropped before compressing, and
 * expanded samples are scaled back to 16 bit.
 */
#define ALAW_SHIFT 3
#define ALAW_MAX 4032

#define ULAW_SHIFT 2
#define ULAW_CLIP 8158
#define ULAW_MAX 8031

#define HIGH_ORDER_BIT ((uint8_t)0x80)

#define EVEN_BITS ((uint8_t)0x01 | 0x04 | 0x10 | 0x40)

#define MANTISSA_MASK ((uint8_t)0x0f)
#define EXPONENT_MASK ((uint8_t)0x70)

/*---------------------------------------------------------------------------*
 *                           Byte-order independent
 *---------------------------------------------------------------------------*/

#define ODD_BITS ((uint8_t)~EVEN_BITS & 0x7F)

/*---------------------------------------------------------------------------*/

#define INVERT_EVEN_BITS(x) ((x) ^ EVEN_BITS)
#define REMOVE_HIGH_ORDER_BIT(x) ((x) & ~HIGH_ORDER_BIT)

#define A_LAW_SIGN(x)                                                          \
    (((x & HIGH_ORDER_BIT) == HIGH_ORDER_BIT) ? (int8_t)1 : (int8_t) - 1)

/*----------------------------------------------------------------------------*
 *                                   A-Law
 *----------------------------------------------------------------------------*/

static int16_t alaw_expand(uint8_t x) {

    int8_t s = A_LAW_SIGN(x);

    uint8_t intermediate = INVERT_EVEN_BITS(x);

    uint16_t mantissa = intermediate & MANTISSA_MASK;
    uint16_t exponent = (uint16_t)((intermediate & EXPONENT_MASK) >> 4);

    if (0 < exponent) {
        mantissa += 0x10;
    } else {
        exponent = 1;
    }

    uint16_t result_abs = (uint16_t)((uint32_t)mantissa << exponent);

    result_abs += (uint16_t)(1U << (exponent - 1U));

    OV_ASSERT(result_abs <= ALAW_MAX);

    /* 13 bit -> 16 bit */
    int16_t res = (int16_t)(result_abs << ALAW_SHIFT);

    return s * res;
}

/*---------------------------------------------------------------------------*/

static uint8_t alaw_compress(int16_t x) {

    int s = 1;
    int32_t magnitude = x;

    if (0 > magnitude) {
        magnitude = -magnitude;
        s = -1;
    }

    /* 16 bit -> 13 bit */
    magnitude = magnitude >> ALAW_SHIFT;

    if (magnitude > ALAW_MAX)
        return (0 < s) ? INVERT_EVEN_BITS(0xff) : INVERT_EVEN_BITS(0x7f);

    uint16_t abs = (uint16_t)magnitude;

    OV_ASSERT(0x1000 > abs);

    uint8_t exp = alaw_get_exponent(abs);
    uint8_t shift = exp;

    if (0 == exp)
        shift = 1;

    OV_ASSERT(1 << 4 > exp);
    OV_ASSERT(8 > shift);

    abs = abs >> shift;
    abs &= 0x0f;

    uint8_t compressed = (uint8_t)abs;
    compressed |= exp << 4;

    if (0 < s)
        compressed |= HIGH_ORDER_BIT;

    return INVERT_EVEN_BITS(compressed);
}

/*---------------------------------------------------------------------------*/

static uint8_t alaw_get_exponent(uint16_t x) {

    OV_ASSERT(0x1000 > x);
    x &= 0x7fff; /* Ensure MSB is 0 */

    x = x >> 5;

    uint8_t exp = 0;

    while (0 < x) {
        ++exp;
        x = x >> 1;
    };

    return exp;
}

/*----------------------------------------------------------------------------*
  u-Law
 *----------------------------------------------------------------------------*/

#define U_LAW_SIGN(x)                                                          \
    (((x & HIGH_ORDER_BIT) == HIGH_ORDER_BIT) ? (int8_t) - 1 : (int8_t)1)

/*---------------------------------------------------------------------------*/

static int16_t ulaw_expand(uint8_t x) {

    x ^= 0xff;

    int8_t s = U_LAW_SIGN(x);

    uint16_t exponent = x & EXPONENT_MASK;
    exponent = exponent >> 4;

    uint16_t mantissa = x & MANTISSA_MASK;
    mantissa = (uint16_t)(mantissa << 1);
    mantissa |= 0x21;

    mantissa = (uint16_t)(mantissa << exponent);

    int16_t result = (int16_t)mantissa;
    result -= 0x21;

    OV_ASSERT(result <= ULAW_MAX);

    /* 14 bit -> 16 bit */
    result = (int16_t)(result << ULAW_SHIFT);

    return s * result;
}

/*---------------------------------------------------------------------------*/

static uint8_t ulaw_compress(int16_t x) {

    int8_t s = 1;
    int32_t magnitude = x;

    if (0 > magnitude) {
        s = -1;
        magnitude = -magnitude;
    }

    /* 16 bit -> 14 bit */
    magnitude = magnitude >> ULAW_SHIFT;

    if (ULAW_CLIP < magnitude)
        return (0 < s) ? 0x80 : 0x00;

    uint16_t u = (uint16_t)magnitude;

    /* 8159 == '1111111011111' == 0x1fdf */
    OV_ASSERT(8159 == 0x1fdf);
    OV_ASSERT(8159 > u);

    u += 0x21;

    /* This ensures that the value of u is actually at most 14 bits wide: */
    OV_ASSERT(0x1fdf + 0x21 == 0x2000); /* ---> */
    OV_ASSERT(0x2000 > u);              /* (1) */

    OV_ASSERT(0x40 << 7 == 0x2000); /* from (1) and this ----> */
    OV_ASSERT(0x40 << 7 > u);

    uint8_t exp = 0;

    while (0x40 <= u) {
        ++exp;
        u = u >> 1;
    }

    OV_ASSERT(0x40 >= u);

    /*     limit u satisfied     max of u      upper limit of exp */
    OV_ASSERT(0x2000 == (0x40 << 7));
    OV_ASSERT(7 >= exp);

    /* We got something like '001a bcdx' which encodes to '0000 abcd' */
    u = u >> 1;
    u &= 0x0f;

    /* We got '0000 abcd', We need to add the exponent bits: '0EXP abcd' */
    uint8_t result = (uint8_t)(u | (exp << 4));

    /* Set the SIGN bit if negative */
    if (0 > s)
        result |= HIGH_ORDER_BIT;

    /* And invert */
    return result ^ 0xff;
}

/*---------------------------------------------------------------------------*/
