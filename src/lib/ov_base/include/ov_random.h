/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_random.h
        @author         Michael Beer
        @author         Markus Toepfer

        @date           2019-08-02

        @ingroup        ov_random

        All values are taken from the operating system CSPRNG
        (getentropy(3)) and are suitable for security relevant purposes
        such as keys, cookies and session ids.

        If no entropy is available, functions returning bool fail, while
        ov_random_uint32, ov_random_uint64, ov_random_range and
        ov_random_string abort the process rather than return predictable
        values.

        ------------------------------------------------------------------------
*/
#ifndef ov_random_h
#define ov_random_h

#include <inttypes.h>
#include <stdbool.h>
#include <stdlib.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
        Create some random bytes.

        @param buffer   buffer to write to
        @param size     size of the buffer to write to
*/
bool ov_random_bytes_with_zeros(uint8_t *buffer, size_t size);

/*----------------------------------------------------------------------------*/

/**
        Create some random bytes.

        @note this function will set at least one bit in each byte of the buffer
        if you want to have some random buffer including \0 buffer item, use
        ov_random_bytes_with_zeros()

        @param buffer   buffer to write to
        @param size     size of the buffer to write to
*/
bool ov_random_bytes(uint8_t *buffer, size_t size);

/*----------------------------------------------------------------------------*/

/**
        Creates a random string of length length .
        The length includes the terminal 0 .

        Thus ov_random_string(&my_buffer, 1, 0) will create an empty
   string. A length of 0 has no room for the terminal 0 and fails. If *buffer == 0, a new buffer will be allocated and *buffer pointed
   to the address of this new buffer. If *buffer != 0, this function assumes
   that *buffer is a pointer to a buffer of a size of at least length bytes.

        @param buffer           pointer to target buffer pointer (allocated if *buffer == NULL)
        @param length           length of the string including the trailing NUL byte
        @param alphabet_in      if not 0, uses the chars listed in this string
                                to fill the buffer

        @return                 true on success, false otherwise
 */
bool ov_random_string(char **buffer, size_t length, const char *alphabet_in);

/*----------------------------------------------------------------------------*/

/**
        Create a random uint32_t
*/
uint32_t ov_random_uint32(void);

/*----------------------------------------------------------------------------*/

/**
        Create a random uint64_t

*/
uint64_t ov_random_uint64(void);

/*----------------------------------------------------------------------------*/

/**
        Create a uniformly distributed random uint64_t in [min, max],
        both bounds inclusive.

        @param min min value to create
        @param max max value to create, 0 means INT64_MAX

        @returns 0 on error (min > max)
*/
uint64_t ov_random_range(uint64_t min, uint64_t max);

/*----------------------------------------------------------------------------*/

/**
 * Gives up to 2 gauss distributed random values with variance 1 and mean
 * value 0. They are not limited: about a third is below -1.0 or above 1.0.
 *
 * @param r1 pointer to write first random value
 * @param r2 pointer to write second random value, might be 0 if none desired
 * @return true if the values were written, false on error
 */
bool ov_random_gaussian(double *r1, double *r2);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_random_h */
