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
        @author         Michael Beer
        @author         Markus Toepfer

        ------------------------------------------------------------------------
*/
#include "../../include/ov_random.h"
#include "../../include/ov_time.h"
#include "../../include/ov_utils.h"
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(__APPLE__)
// getentropy
#include <sys/random.h>
#endif

/*****************************************************************************
                                Entropy source
 ****************************************************************************/

/*
 * All random numbers are taken from the operating system CSPRNG via
 * getentropy(3) (POSIX.1-2024; Linux/glibc >= 2.25, macOS, *BSD).
 * They are suitable for security relevant purposes such as keys, cookies,
 * session ids and WebSocket masks.
 *
 * getentropy does not fail for valid arguments on supported systems. If it
 * does, the functions returning bool fail. The functions without an error
 * return value abort the process instead of returning predictable values.
 */

#define GETENTROPY_MAX 256

static bool fill_random(void *buffer, size_t size) {

    uint8_t *ptr = buffer;

    while (size > 0) {

        size_t chunk = size < GETENTROPY_MAX ? size : GETENTROPY_MAX;

        if (0 != getentropy(ptr, chunk)) {
            char errbuf[128] = {0};
            ov_log_error("getentropy failed: %s",
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            return false;
        }

        ptr += chunk;
        size -= chunk;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void fill_random_or_abort(void *buffer, size_t size) {

    if (!fill_random(buffer, size)) {
        ov_log_error("No entropy available - aborting");
        abort();
    }
}

/*----------------------------------------------------------------------------*/

bool ov_random_bytes_with_zeros(uint8_t *buffer, size_t size) {

    if (!buffer || size < 1)
        return false;

    return fill_random(buffer, size);
}

/*----------------------------------------------------------------------------*/

bool ov_random_bytes(uint8_t *buffer, size_t size) {

    if (!buffer || size < 1)
        return false;

    if (!fill_random(buffer, size))
        return false;

    // redraw zero bytes, uniform over 1..255
    for (size_t i = 0; i < size; i++) {

        while (0 == buffer[i]) {
            if (!fill_random(buffer + i, 1))
                return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_random_string(char **buffer, size_t length, const char *alphabet_in) {

    const char *alphabet = OV_OR_DEFAULT(
        alphabet_in, "1234567890ABCDEFGHJKMNPQRSTWXZabcdefghjkmnpqrstwxz");

    if (!buffer || (0 == length) || (0 == alphabet[0]))
        goto error;

    size_t alphabet_max_index = strlen(alphabet) - 1;
    char *pointer = 0;

    if (0 == *buffer) {
        pointer = calloc(length, sizeof(char));
        if (!pointer)
            goto error;
        *buffer = pointer;
    } else {
        pointer = *buffer;
    }

    for (size_t index = 0; index < length - 1; ++index) {

        // ov_random_range treats max 0 as INT64_MAX, never call it with 0
        pointer[index] =
            (0 == alphabet_max_index)
                ? alphabet[0]
                : alphabet[ov_random_range(0, alphabet_max_index)];
    }

    pointer[length - 1] = 0;

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

uint32_t ov_random_uint32(void) {

    uint32_t out = 0;
    fill_random_or_abort(&out, sizeof(out));
    return out;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_random_uint64(void) {

    uint64_t out = 0;
    fill_random_or_abort(&out, sizeof(out));
    return out;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_random_range(uint64_t min, uint64_t max) {

    // keep the documented convention: max 0 means "no upper limit"
    if (0 == max) {
        max = INT64_MAX;
    }

    if (min > max) {
        goto error;
    }

    if (min == max) {
        return min;
    }

    uint64_t span = max - min;

    if (UINT64_MAX == span)
        return ov_random_uint64();

    /* Uniform over [min, max] (both inclusive): reject the lowest
     * 2^64 mod n values, so that the remaining range is a multiple of n
     * and r % n carries no modulo bias. */

    uint64_t n = span + 1;
    uint64_t threshold = (0 - n) % n;
    uint64_t r = 0;

    do {
        r = ov_random_uint64();
    } while (r < threshold);

    return min + (r % n);

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static double rnd_unit_interval(void) {

    static const double SCALE_FACTOR = 2.0 / ((double)UINT32_MAX);

    double rnd = ov_random_uint32();
    rnd *= SCALE_FACTOR;

    rnd -= 1.0;

    return rnd;
}

/*----------------------------------------------------------------------------*/

bool ov_random_gaussian(double *r1, double *r2) {

    if ((0 == r1) && (0 == r2)) {
        return false;
    }

    // Knuth, TAOCP Vol. 1, pp. 122:
    // 'Algorithm P'

    double v1 = 0.0;
    double v2 = 0.0;
    double s = 0.0;

    do {

        v1 = rnd_unit_interval();
        v2 = rnd_unit_interval();

        s = v1 * v1 + v2 * v2;

    } while (s >= 1.0);

    // s may be 0 (both values 0), which is handled below
    OV_ASSERT(s < 1.0);

    if (0 != s) {
        double l = log(s);
        s = -2.0 * l / s;
        s = sqrt(s);
    }

    if (0 != r1) {
        *r1 = v1 * s;
    }

    if (0 != r2) {
        *r2 = v2 * s;
    }

    return true;
}

/*----------------------------------------------------------------------------*/
