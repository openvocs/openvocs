/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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
*//**
        @file           ov_format_codec.h

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

        A format that does nothing more than encode / decode anything  written
        to / read from it with a specific codec and forward it to its lower
        layer format

        Use as:

        ov_format_codec_install(0);

        ov_format *lower_layer = ...;
        ov_codec *my_codec = ov_codec_factory_get_codec(...);

        ov_format *coding_fmt =
            ov_format_as(lower_layer, "codec", my_codec, 0);

        if (0 == coding_fmt) {
            // both are still ours
            my_codec = ov_codec_free(my_codec);
            lower_layer = ov_format_close(lower_layer);
        }

        ov_format_payload_write_chunk(coding_fmt, chunk);

        ...

        coding_fmt = ov_format_close(coding_fmt); // frees my_codec as well

        OWNERSHIP: The format takes the codec passed as options: it frees it
        when it is closed. Only if the format is created: if ov_format_as
        fails, the codec still is the caller's.

        READ: Each read decodes one chunk of the lower layer. The decoded
        chunk is valid until the next read only.

        WRITE: Returns the octets of the input written (all of the chunk), or
        -1 if the encoded chunk could not be written entirely. Samples the
        codec holds back until its frame is complete are lost at the close:
        write whole frames, or fill up the last one with silence.

        ------------------------------------------------------------------------
*/
#ifndef OV_FORMAT_CODEC_H
#define OV_FORMAT_CODEC_H
/*----------------------------------------------------------------------------*/

#include "ov_format_registry.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** Format type identifier string for the codec format. */
#define OV_FORMAT_CODEC_TYPE_STRING "codec"

/** Register the codec format handler in the given registry (or global if NULL). */
bool ov_format_codec_install(ov_format_registry *registry);

/*----------------------------------------------------------------------------*/
#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
