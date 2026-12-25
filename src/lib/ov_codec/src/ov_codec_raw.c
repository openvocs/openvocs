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

     \file               ov_codec_raw.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2017-12-07

     \ingroup            empty

     \brief              empty

 **/

#include "../include/ov_codec_raw.h"
#include "ov_codec_internal.h"
#include <ov_base/ov_utils.h>

/*---------------------------------------------------------------------------*/

/* Ensures same memory content on all archictectures */
static const uint8_t MAGIC_NUMBER_CHARS[] = {'r', 'a', 'w', 0};

/* The chars are not necessarily aligned like an uint32_t - copy them */
static uint32_t magic_number(void) {
    uint32_t magic = 0;
    memcpy(&magic, MAGIC_NUMBER_CHARS, sizeof(magic));
    return magic;
}

#define MAGIC_NUMBER magic_number()

/******************************************************************************
 * RAW CODEC struct
 ******************************************************************************/

struct ov_codec_raw_struct {

    ov_codec codec;

    uint64_t last_seq_number;
};

/******************************************************************************
 * PRIVATE FUNCTIONS - PROTOTYPES
 ******************************************************************************/

static ov_codec *impl_codec_create(uint32_t ssid,
                                   const ov_value *parameters);

static ov_codec *impl_free(ov_codec *self);

static int32_t impl_encode(ov_codec *self, const uint8_t *input, size_t length,
                           uint8_t *output, size_t max_out_length);

static int32_t impl_decode(ov_codec *self, uint64_t seq_number,
                           const uint8_t *input, size_t length, uint8_t *output,
                           size_t max_out_length);

static ov_value *impl_get_parameters(const ov_codec *self);

/******************************************************************************
 * PUBLIC FUNCTIONS
 ******************************************************************************/

const char *ov_codec_raw_id(void) { return (char *)MAGIC_NUMBER_CHARS; }

/*---------------------------------------------------------------------------*/

ov_codec_generator ov_codec_raw_install(ov_codec_factory *factory) {

    // (0: the default factory)
    return ov_codec_factory_install_codec(factory, ov_codec_raw_id(),
                                          impl_codec_create);
}

/******************************************************************************
 * PRIVATE FUNCTIONS
 ******************************************************************************/

static const char *impl_type_id(const ov_codec *codec) {
    UNUSED(codec);
    return ov_codec_raw_id();
}

static ov_codec *impl_codec_create(uint32_t ssid,
                                   const ov_value *parameters) {

    UNUSED(ssid);
    ov_codec_warn_sample_rate(ov_codec_raw_id(), parameters);

    struct ov_codec_raw_struct *raw =
        calloc(1, sizeof(struct ov_codec_raw_struct));

    if (0 == raw) {
        return 0;
    }

    ov_codec *codec = (ov_codec *)raw;

    *codec = (ov_codec){
        .type = MAGIC_NUMBER,
        .type_id = impl_type_id,
        .free = impl_free,
        .encode = impl_encode,
        .decode = impl_decode,
        .get_parameters = impl_get_parameters,
    };

    return codec;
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

static int32_t impl_encode(ov_codec *self, const uint8_t *input, size_t length,
                           uint8_t *output, size_t max_out_length) {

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

    if ((length > max_out_length) || (length > INT32_MAX)) {
        goto error;
    }

    /* Output and input may be the same buffer or overlap (in place) */
    memmove(output, input, length);

    return (int32_t)length;

error:

    return -1;
}

/*---------------------------------------------------------------------------*/

static int32_t impl_decode(ov_codec *self, uint64_t seq_number,
                           const uint8_t *input, size_t length, uint8_t *output,
                           size_t max_out_length) {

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

    struct ov_codec_raw_struct *c = (struct ov_codec_raw_struct *)self;

    int32_t written_bytes =
        impl_encode(self, input, length, output, max_out_length);

    if (0 < written_bytes) {

        c->last_seq_number = seq_number;
    }

    return written_bytes;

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

    /* This codec is not parametrized */
    return ov_value_object();

error:

    return 0;
}

/*----------------------------------------------------------------------------*/
