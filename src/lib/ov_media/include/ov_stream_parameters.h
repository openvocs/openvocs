/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_stream_parameters.h
        @author         Michael J. Beer

        @date           2020-02-07

        ------------------------------------------------------------------------
*/
#ifndef OV_STREAM_PARAMETERS_H
#define OV_STREAM_PARAMETERS_H

#include <inttypes.h>
#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Media stream codec parameters container. */
typedef struct {

    ov_value *codec_parameters; /**< Owned ov_value describing codec settings. */

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_stream_parameters;

/*----------------------------------------------------------------------------*/

/**
 * Adds a COPY of the parameters to the JSON object `target`.
 * params remains untouched and with the caller.
 * @return false if target is no JSON object or could not be extended
 */
bool ov_stream_parameters_to_value(ov_stream_parameters const params,
                                  ov_value *target);

/*----------------------------------------------------------------------------*/

/**
 * Reads the parameters into target_params. target_params owns what it holds:
 * the codec parameters are a COPY of the ones in jv (jv might be freed
 * afterwards). Free with ov_stream_parameters_clear().
 *
 * The codec parameters target_params holds already are freed on success, so
 * the same target_params can be read into again without a leak. Hence
 * target_params MUST be zero-initialized (ov_stream_parameters p = {0}) or
 * cleared with ov_stream_parameters_clear() before: an uninitialized
 * codec_parameters pointer is freed.
 *
 * On error, target_params remains unchanged.
 */
bool ov_stream_parameters_from_value(ov_value const *jv,
                                    ov_stream_parameters *target_params);

/*----------------------------------------------------------------------------*/

/**
 * Frees the codec parameters.
 * @return true if params holds nothing any more, false without params
 */
bool ov_stream_parameters_clear(ov_stream_parameters *params);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
