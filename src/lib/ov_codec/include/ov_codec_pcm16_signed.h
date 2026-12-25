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

     \file               ov_codec_pcm16_signed.h
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2017-12-07

     Implements a PCM 16 bit singed integer codec.
     Default is BIG ENDIAN, but might be switched by parameters:

     {"endianness" : "little_endian" }

     `sample_rate_hz` is not looked at (a warning is logged): never resampled.


 **/

#ifndef ov_codec_pcm16_signed_h
#define ov_codec_pcm16_signed_h
#include "ov_codec_factory.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/******************************************************************************
 *  FUNCTIONS
 ******************************************************************************/

/** Return the codec identifier string for the 16-bit signed PCM codec. */
const char *ov_codec_pcm16_signed_id(void);

/**
 * Install the 16-bit signed PCM codec generator into @p factory (or the global
 * factory if NULL) and return any previously installed generator under that ID.
 */
ov_codec_generator ov_codec_pcm16_signed_install(ov_codec_factory *factory);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_codec_pcm16_signed_h */
