/***

Copyright   2017        German Aerospace Center DLR e.V.,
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

     \file               ov_codec_test_plugin.c

     A codec in a shared object - built for the tests of the codec factory
     only (see makefile), never installed.

     It provides the hooks `ov_codec_factory_install_codec_from_so` looks for.
     The codec just copies its input.

 **/

#include "../include/ov_codec.h"
#include <stdlib.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

static const char *plugin_type_id(const ov_codec *codec) {
    (void)codec;
    return "test_codec";
}

/*----------------------------------------------------------------------------*/

static ov_codec *plugin_free(ov_codec *codec) {
    free(codec);
    return 0;
}

/*----------------------------------------------------------------------------*/

static int32_t plugin_encode(ov_codec *codec, const uint8_t *input,
                             size_t length, uint8_t *output,
                             size_t max_out_length) {

    if ((0 == codec) || (0 == input) || (0 == output) ||
        (length > max_out_length) || (length > INT32_MAX)) {
        return -1;
    }

    memcpy(output, input, length);

    return (int32_t)length;
}

/*----------------------------------------------------------------------------*/

static int32_t plugin_decode(ov_codec *codec, uint64_t seq_number,
                             const uint8_t *input, size_t length,
                             uint8_t *output, size_t max_out_length) {

    (void)seq_number;

    return plugin_encode(codec, input, length, output, max_out_length);
}

/*----------------------------------------------------------------------------*/

static ov_value *plugin_get_parameters(const ov_codec *codec) {
    (void)codec;
    return 0;
}

/*****************************************************************************
                                  Plugin hooks
 ****************************************************************************/

#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("default")))
#endif
char const *openvocs_plugin_codec_id(void);
#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("default")))
#endif
ov_codec *openvocs_plugin_codec_create(uint32_t ssid,
                                       const ov_value *parameters);

char const *openvocs_plugin_codec_id(void) { return "test_codec"; }

/* Built without a version it is one of openvocs up to 4.7.0, which had none */
#if defined(OV_CODEC_TEST_PLUGIN_VERSION)

__attribute__((visibility("default"))) uint32_t
openvocs_plugin_codec_version(void);

uint32_t openvocs_plugin_codec_version(void) {

    return OV_CODEC_TEST_PLUGIN_VERSION;
}

#endif

/*----------------------------------------------------------------------------*/

ov_codec *openvocs_plugin_codec_create(uint32_t ssid,
                                       const ov_value *parameters) {

    (void)ssid;
    (void)parameters;

    ov_codec *codec = calloc(1, sizeof(ov_codec));

    if (0 == codec) {
        return 0;
    }

    codec->type_id = plugin_type_id;
    codec->free = plugin_free;
    codec->encode = plugin_encode;
    codec->decode = plugin_decode;
    codec->get_parameters = plugin_get_parameters;

    return codec;
}

/*----------------------------------------------------------------------------*/
