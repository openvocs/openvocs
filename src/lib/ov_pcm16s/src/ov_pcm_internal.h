/***
        ------------------------------------------------------------------------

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

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_pcm_internal.h

        Conversions of samples shared by ov_pcm16_mod.c and ov_pcm_agc.c,
        and the soft limiter both of them use.
        Not installed publicly.

        Each of the two had its own, and they did not agree on infinity:
        clipped in the one, silence in the other.

        ------------------------------------------------------------------------
*/
#ifndef ov_pcm_internal_h
#define ov_pcm_internal_h

#include <math.h>
#include <stdint.h>

/*----------------------------------------------------------------------------*/

static inline int16_t clip_to_16_bit(int32_t val) {

    if (INT16_MAX < val) {
        return INT16_MAX;
    }

    if (INT16_MIN > val) {
        return INT16_MIN;
    }

    return (int16_t)val;
}

/*----------------------------------------------------------------------------*/

/**
 * Rounds to the nearest integer and clips - infinity as well, it is too
 * large as any other value beyond 32 bit. What is no number becomes
 * silence - converting it would be undefined.
 */
static inline int32_t double_to_32_bit(double val) {

    if (isnan(val)) {
        return 0;
    }

    val = round(val);

    if ((double)INT32_MAX <= val) {
        return INT32_MAX;
    }

    if ((double)INT32_MIN >= val) {
        return INT32_MIN;
    }

    return (int32_t)val;
}

/*----------------------------------------------------------------------------*/

/* Our PCM is 16 bit, even if it is kept in 32 bit words in order to have
 * headroom for mixing. Hence 'full scale' always refers to 16 bit. */
#define FULL_SCALE 32768.0

/* Up to this amplitude, samples are not altered by the soft limiter */
#define COMPRESSION_KNEE (0.75 * FULL_SCALE)

/**
 * Soft knee: linear below the knee, beyond that the remaining headroom is
 * approached asymptotically - whatever the amplitude, the result fits 16
 * bit, and there are no kinks as with clipping.
 *
 * What is no number is silence. Infinity is limited as any other value
 * beyond the knee.
 */
static inline int16_t soft_limit_to_16_bit(double val) {

    if (isnan(val)) {
        return 0;
    }

    const double headroom = (double)INT16_MAX - COMPRESSION_KNEE;
    double amplitude = fabs(val);

    if (amplitude > COMPRESSION_KNEE) {
        amplitude =
            COMPRESSION_KNEE +
            headroom * tanh((amplitude - COMPRESSION_KNEE) / headroom);
    }

    return clip_to_16_bit(
        double_to_32_bit((val < 0.0) ? -amplitude : amplitude));
}

/*----------------------------------------------------------------------------*/

#endif /* ov_pcm_internal_h */
