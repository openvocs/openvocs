/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_VAD_CONFIG_H
#define OV_VAD_CONFIG_H

#include "ov_value.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*----------------------------------------------------------------------------*/

/**
 * Voice Activity Detection (VAD) threshold configuration.
 */
typedef struct {

    /**
     * Maximum zero-crossing rate in Hertz (sign changes per second; a tone of
     * frequency f Hz has 2*f crossings). Signals above this rate are not
     * considered voice.
     */
    double zero_crossings_rate_threshold_hertz;

    /**
     * Power-level density threshold in dBFS relative to 16-bit full scale
     * (usually negative). Signals at or below this power are not considered
     * voice.
     */
    double powerlevel_density_threshold_db;

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_vad_config;

/*----------------------------------------------------------------------------*/

/**
 * Measured Voice Activity Detection (VAD) signal parameters for a PCM frame.
 */
typedef struct {

    /** Number of zero crossings divided by the sample count. */
    double zero_crossings_per_sample;

    /** Mean of squared sample amplitudes across the frame. */
    double powerlevel_density_per_sample;

} ov_vad_parameters;
/* The layout is frozen: no member is added to it. */

/*----------------------------------------------------------------------------*/

/**
 * Parses an ov_vad_config from an ov_value object.
 *
 * @param json Source ov_value object (NULL yields zero-initialized defaults).
 * @return Parsed VAD configuration.
 */
ov_vad_config ov_vad_config_from_value(ov_value const *json);

/*----------------------------------------------------------------------------*/

/**
 * Serializes an ov_vad_config into an ov_value object.
 *
 * @param vad_cfg VAD configuration to serialize.
 * @param target  Optional existing ov_value object to populate; if NULL a new
 *                object is allocated.
 * @return Populated ov_value object, or NULL on allocation failure.
 */
ov_value *ov_vad_config_to_value(ov_vad_config vad_cfg, ov_value *target);

/*----------------------------------------------------------------------------*/
#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
