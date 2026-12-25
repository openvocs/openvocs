/***
        ------------------------------------------------------------------------

        Copyright 2018 German Aerospace Center DLR e.V. (GSOC)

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

        ------------------------------------------------------------------------
*//**
        @file           ov_convert.h
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-03-06

        @ingroup        ov_base

        @brief          Definition of basic convertions.


        ------------------------------------------------------------------------
*/
#ifndef ov_convert_h
#define ov_convert_h

#include <ctype.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ov_log/ov_log.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * Give number of samples within a particular number of milli seconds.
 * Requires a samplerate obviously.
 */
#define ov_convert_msecs_to_samples(msecs, samplerate_hz)                      \
    (((uint64_t)(msecs) * (uint64_t)(samplerate_hz)) / 1000)

/**
 * Give time span in msecs formed by a number of samples.
 * Requires a samplerate obviously.
 * Returns 0 in case of the samplerate being 0.
 */
#define ov_convert_samples_to_msecs(samples, samplerate_hz)                    \
    (0 == (samplerate_hz)                                                      \
         ? 0                                                                   \
         : (((uint64_t)(samples)*1000) / (uint64_t)(samplerate_hz)))

/*
 *      ------------------------------------------------------------------------
 *
 *      STRING TO ...
 *
 *      In general:
 *      If the string up to size fits with the type required in the output
 *      number, the conversion will be done and written to the pointer at
 *      number.
 *
 *      ------------------------------------------------------------------------
 */

/** Convert a string of up to size bytes into an unsigned integer <= max. */
bool ov_convert_string_to_uint(const char *string, uint64_t size,
                               uint64_t *number, uint64_t max);

/** Convert a string of up to size bytes into a uint64_t. */
bool ov_convert_string_to_uint64(const char *string, uint64_t size,
                                 uint64_t *number);

/** Convert a string of up to size bytes into a uint32_t. */
bool ov_convert_string_to_uint32(const char *string, uint64_t size,
                                 uint32_t *number);

/** Convert a string of up to size bytes into a uint16_t. */
bool ov_convert_string_to_uint16(const char *string, uint64_t size,
                                 uint16_t *number);

/** Convert a string of up to size bytes into an int64_t. */
bool ov_convert_string_to_int64(const char *string, uint64_t size,
                                int64_t *number);

/** Convert a string of up to size bytes into a double. */
bool ov_convert_string_to_double(const char *string, uint64_t size,
                                 double *number);

/*
 *      ------------------------------------------------------------------------
 *
 *      DOUBLE TO ...
 *
 *      In general two input modes are supported:
 *
 *      (1)     a preallocated string of size
 *              The resulting string will be copied to the preallocated string
 *              and the size will be set to the actual used length.
 *
 *      (2)     a string pointer to NULL
 *              The resulting string will be allocated and the size wil be
 *              set to the actual used length.
 *
 *      ------------------------------------------------------------------------
 */

/** Format a double as a decimal string (preallocated or allocated output): the
 * shortest one which is read as the same number. */
bool ov_convert_double_to_string(double number, char **string, size_t *size);

/*
 *      ------------------------------------------------------------------------
 *
 *      INT TO ...
 *
 *      In general two input modes are supported:
 *
 *      (1)     a preallocated string of size
 *              The resulting string will be copied to the preallocated string
 *              and the size will be set to the actual used length.
 *
 *      (2)     a string pointer to NULL
 *              The resulting string will be allocated and the size wil be
 *              set to the actual used length.
 *      ------------------------------------------------------------------------
 */

/** Format an int64_t as a decimal string (preallocated or allocated output). */
bool ov_convert_int64_to_string(int64_t number, char **string, size_t *size);

/** Format a uint64_t as a decimal string (preallocated or allocated output). */
bool ov_convert_uint64_to_string(uint64_t number, char **string, size_t *size);

/** Format a uint32_t as a decimal string (preallocated or allocated output). */
bool ov_convert_uint32_to_string(uint32_t number, char **string, size_t *size);

/*
 *      ------------------------------------------------------------------------
 *
 *      Additional convertions
 *
 *      ------------------------------------------------------------------------
 */

/**
        Convert the input string to an UINT64 value. Any length is fine, as
        long as the value is of 64 bit at most.
*/
bool ov_convert_hex_string_to_uint64(const char *string, size_t size,
                                     uint64_t *number);

/*
 *      ------------------------------------------------------------------------
 *
 *      HEX to BINARY and BACK
 *
 *      In general two input modes are supported:
 *
 *      (1)     a preallocated out of size
 *              The resulting string will be copied to the preallocated out
 *              and the size will be set to the actual used length.
 *
 *      (2)     a out pointer to NULL
 *              The resulting string will be allocated and the size wil be
 *              set to the actual used length.
 *
 *      ------------------------------------------------------------------------
 */

/** Encode a binary buffer into a hexadecimal string. */
bool ov_convert_binary_to_hex(const uint8_t *binary, size_t binary_length,
                              uint8_t **out, size_t *out_length);

/** Decode a hexadecimal string into raw binary bytes. */
bool ov_convert_hex_to_binary(const uint8_t *hex, size_t hex_length,
                              uint8_t **out, size_t *out_length);

/**
 * Convert a decibel value to a power ratio: 10^(db / 10).
 *
 * This is a power factor, not an amplitude factor (that would be
 * 10^(db / 20)), e.g. 10 dB gives 10, 20 dB gives 100.
 */
double ov_convert_from_db(double db);

/**
 * Convert a volume percentage to a multiplier of 0 .. 100.
 *
 * Follows a fixed table for 0, 10, 20 .. 100 percent, linear between its
 * entries. A higher percentage is never less loud, only 0 percent is mute, more
 * than 100 percent is 100.
 *
 * @param percent               volume percentage
 * @param db_drop_per_decade    unused, has no influence on the result
 */
uint8_t ov_convert_from_vol_percent(uint8_t percent,
                                    uint8_t db_drop_per_decade);

/**
 * Convert a multiplier of 0 .. 100 to a volume percentage.
 *
 * Inverse of ov_convert_from_vol_percent: the lowest percentage whose
 * multiplier is at least the one given (10 for the multiplier 1, which is the
 * one of 1 .. 10 percent). For each multiplier ov_convert_from_vol_percent
 * returns, the percentage converts back to this multiplier.
 *
 * @param multiplier            more than 100 is 100
 * @param db_drop_per_decade    unused, has no influence on the result
 */
uint8_t ov_convert_to_vol_percent(uint8_t multiplier,
                                  uint8_t db_drop_per_decade);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_convert_h */
