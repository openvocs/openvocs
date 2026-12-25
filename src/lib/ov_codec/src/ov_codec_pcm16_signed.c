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

     \file               ov_codec_pcm16_signed.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-01-08

     \ingroup            empty

     \brief              empty

 **/

#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_utils.h>

#include "../include/ov_codec_pcm16_signed.h"
#include "ov_codec_internal.h"
#include <ov_base/ov_utils.h>

/*---------------------------------------------------------------------------*/

/* Ensures same memory content on all archictectures */
static const uint8_t MAGIC_NUMBER_CHARS[] = {'p', '2', 's', 0};

/* The chars are not necessarily aligned like an uint32_t - copy them */
static uint32_t magic_number(void) {
    uint32_t magic = 0;
    memcpy(&magic, MAGIC_NUMBER_CHARS, sizeof(magic));
    return magic;
}

#define MAGIC_NUMBER magic_number()

/* OV_KEY_LITTLE_ENDIAN used to be misspelled - configurations out there
 * still use the old spelling */
#define LEGACY_KEY_LITTLE_ENDIAN "litte_endian"

/******************************************************************************
 * PCM16 Signed CODEC struct
 ******************************************************************************/

struct ov_codec_pcm16_signed_struct {

    ov_codec codec;

    uint64_t last_seq_number;
};

/******************************************************************************
 * PRIVATE FUNCTIONS - PROTOTYPES
 ******************************************************************************/

static ov_codec *impl_codec_create(uint32_t ssid,
                                   const ov_value *parameters);

static ov_codec *impl_free(ov_codec *self);

static int32_t impl_encode_be(ov_codec *self, const uint8_t *input,
                              size_t length, uint8_t *output,
                              size_t max_out_length);

static int32_t impl_decode_be(ov_codec *self, uint64_t seq_number,
                              const uint8_t *input, size_t length,
                              uint8_t *output, size_t max_out_length);

static int32_t impl_encode_le(ov_codec *self, const uint8_t *input,
                              size_t length, uint8_t *output,
                              size_t max_out_length);

static int32_t impl_decode_le(ov_codec *self, uint64_t seq_number,
                              const uint8_t *input, size_t length,
                              uint8_t *output, size_t max_out_length);

static ov_value *impl_get_parameters(const ov_codec *self);

/******************************************************************************
 * PUBLIC FUNCTIONS
 ******************************************************************************/

const char *ov_codec_pcm16_signed_id(void) { return "pcm16_signed"; }

/*---------------------------------------------------------------------------*/

ov_codec_generator ov_codec_pcm16_signed_install(ov_codec_factory *factory) {

    // (0: the default factory)
    return ov_codec_factory_install_codec(factory, ov_codec_pcm16_signed_id(),
                                          impl_codec_create);
}

/******************************************************************************
 * PRIVATE FUNCTIONS
 ******************************************************************************/

static bool host_is_big_endian(void) {

    const uint16_t probe = 1;
    uint8_t first_byte = 0;

    memcpy(&first_byte, &probe, sizeof(first_byte));

    return 0 == first_byte;
}

/*----------------------------------------------------------------------------*/

/**
 * Converts `num_samples` 16 bit samples between the byte order of the host
 * and big / little endian - which is the same operation in both directions.
 * Works on bytes: The buffer need not be aligned for samples.
 */
static void convert_byte_order(uint8_t *samples, size_t num_samples,
                               bool big_endian) {

    if (host_is_big_endian() == big_endian) {
        return;
    }

    for (size_t i = 0; i < num_samples; ++i) {

        uint8_t tmp = samples[2 * i];
        samples[2 * i] = samples[2 * i + 1];
        samples[2 * i + 1] = tmp;
    }
}

/*----------------------------------------------------------------------------*/

static const char *impl_type_id(const ov_codec *codec) {
    UNUSED(codec);
    return ov_codec_pcm16_signed_id();
}

static ov_codec *impl_codec_create(uint32_t ssid,
                                   const ov_value *parameters) {

    UNUSED(ssid);
    ov_codec_warn_sample_rate(ov_codec_pcm16_signed_id(), parameters);

    char const *endianness = OV_KEY_BIG_ENDIAN;

    if (0 != parameters) {

        const ov_value *end_val =
            ov_value_pointer_get(parameters, "/" OV_KEY_ENDIANNESS);
        if (0 != end_val) {
            endianness = ov_value_get_string(end_val);
            if (0 == endianness)
                return 0;
        }
    }

    struct ov_codec_pcm16_signed_struct *pcm =
        calloc(1, sizeof(struct ov_codec_pcm16_signed_struct));

    if (0 == pcm) {
        return 0;
    }

    ov_codec *codec = (ov_codec *)pcm;

    codec->type = MAGIC_NUMBER;

    codec->type_id = impl_type_id;

    codec->free = impl_free;
    codec->get_parameters = impl_get_parameters;

    if ((0 == endianness) || (0 == strcmp(OV_KEY_BIG_ENDIAN, endianness))) {
        codec->encode = impl_encode_be;
        codec->decode = impl_decode_be;
        return codec;
    }

    if ((0 == strcmp(OV_KEY_LITTLE_ENDIAN, endianness)) ||
        (0 == strcmp(LEGACY_KEY_LITTLE_ENDIAN, endianness))) {
        codec->encode = impl_encode_le;
        codec->decode = impl_decode_le;
        return codec;
    }

    /* Error */

    free(codec);

    return 0;
}

/*---------------------------------------------------------------------------*/

static ov_codec *impl_free(ov_codec *self) {

    if (0 == self)
        return 0;

    if (MAGIC_NUMBER != self->type) {
        return self;
    }

    self->type = 0;
    free(self);

    return 0;
}

/*---------------------------------------------------------------------------*/

/* Encoding and decoding are the same: a copy in the byte order asked for.
 * A decode keeps the sequence number (seq_number 0 for an encode). */
static int32_t convert(ov_codec *self, bool decode, uint64_t seq_number,
                       const uint8_t *input, size_t length, uint8_t *output,
                       size_t max_out_length, bool big_endian) {

    if ((0 == self) || (0 == input) || (0 == output) || (0 == length)) {
        return -1;
    }

    if (MAGIC_NUMBER != self->type) {
        return -1;
    }

    if ((length > max_out_length) || (length > INT32_MAX)) {
        return -1;
    }

    // whole samples only
    if (0 != (length % 2)) {
        return -1;
    }

    if (decode) {
        ((struct ov_codec_pcm16_signed_struct *)self)->last_seq_number =
            seq_number;
    }

    // output and input may be the same buffer, or overlap
    memmove(output, input, length);
    convert_byte_order(output, length / 2, big_endian);

    return (int32_t)length;
}

/*---------------------------------------------------------------------------*/

static int32_t impl_encode_be(ov_codec *self, const uint8_t *input,
                              size_t length, uint8_t *output,
                              size_t max_out_length) {

    return convert(self, false, 0, input, length, output, max_out_length,
                   true);
}

/*---------------------------------------------------------------------------*/

static int32_t impl_decode_be(ov_codec *self, uint64_t seq_number,
                              const uint8_t *input, size_t length,
                              uint8_t *output, size_t max_out_length) {

    return convert(self, true, seq_number, input, length, output,
                   max_out_length, true);
}

/*---------------------------------------------------------------------------*/

static int32_t impl_encode_le(ov_codec *self, const uint8_t *input,
                              size_t length, uint8_t *output,
                              size_t max_out_length) {

    return convert(self, false, 0, input, length, output, max_out_length,
                   false);
}

/*---------------------------------------------------------------------------*/

static int32_t impl_decode_le(ov_codec *self, uint64_t seq_number,
                              const uint8_t *input, size_t length,
                              uint8_t *output, size_t max_out_length) {

    return convert(self, true, seq_number, input, length, output,
                   max_out_length, false);
}

/*---------------------------------------------------------------------------*/

static ov_value *impl_get_parameters(const ov_codec *self) {

    if (0 == self)
        goto error;
    if (MAGIC_NUMBER != self->type) {
        goto error;
    }

    const char *endianness = 0;

    if ((impl_decode_le == self->decode) && (impl_encode_le == self->encode)) {

        endianness = "{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_LITTLE_ENDIAN "\"}";
    }

    if ((impl_decode_be == self->decode) && (impl_encode_be == self->encode)) {

        endianness = "{\"" OV_KEY_ENDIANNESS "\":\"" OV_KEY_BIG_ENDIAN "\"}";
    }

    if (0 == endianness) {
        goto error;
    }

    return ov_value_json_parse(endianness, strlen(endianness), ov_value_config_default(), NULL);

error:

    return 0;
}

/*---------------------------------------------------------------------------*/
