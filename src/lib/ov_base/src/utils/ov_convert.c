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
        @file           ov_convert.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-03-06

        @ingroup        ov_basics

        @brief          Implementation of basic convertions.


        ------------------------------------------------------------------------
*/
#include "../../include/ov_convert.h"
#include "../../include/ov_utils.h"
#include <errno.h>
#include <locale.h>
#include <math.h>
#include <pthread.h>
#if defined(__APPLE__)
#include <xlocale.h>
#endif

static pthread_once_t g_convert_c_locale_once = PTHREAD_ONCE_INIT;
static locale_t g_convert_c_locale = (locale_t)0;

static void init_convert_c_locale(void) {
    g_convert_c_locale = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STRING TO ...
 *
 *      ------------------------------------------------------------------------
 */

/* A terminated copy of a string of some size.
 *
 * The size given by the caller often is the size of some input: some MiB
 * of digits must not go to an array on the stack. Short strings use the
 * buffer of the caller, long ones the heap (free with convert_copy_free). */
static char *convert_copy(const char *string, uint64_t size, char *local,
                          size_t local_size) {

    char *copy = local;

    if (size >= local_size) {

        if (size >= SIZE_MAX)
            return NULL;

        copy = malloc(size + 1);
        if (!copy)
            return NULL;
    }

    memcpy(copy, string, size);
    copy[size] = 0;
    return copy;
}

/*----------------------------------------------------------------------------*/

/* Length of the string without 0 bytes at its end: the size given MAY be
 * the size of a buffer with a terminated string. 0 bytes within the string
 * are part of it (and no part of a number). */
static uint64_t convert_length(const char *string, uint64_t size) {

    while ((size > 0) && (0 == string[size - 1]))
        size--;

    return size;
}

/*----------------------------------------------------------------------------*/

static void convert_copy_free(char *copy, const char *local) {

    if (copy && (copy != local))
        free(copy);
}

/*----------------------------------------------------------------------------*/

bool ov_convert_string_to_uint(const char *string, uint64_t size,
                               uint64_t *number, uint64_t max) {

    if (!string || size < 1 || !number)
        return false;

    /* Digits only, of a value up to max. Not strtoll: it clamps values
     * above INT64_MAX to INT64_MAX with success, and accepts a sign,
     * leading whitespace and stops at a 0 byte. */

    uint64_t value = 0;

    size = convert_length(string, size);
    if (0 == size)
        goto error;

    for (uint64_t i = 0; i < size; i++) {

        if ((string[i] < '0') || (string[i] > '9'))
            goto error;

        uint64_t digit = (uint64_t)(string[i] - '0');

        if (value > (UINT64_MAX - digit) / 10)
            goto error;

        value = (value * 10) + digit;
    }

    if (value > max)
        goto error;

    *number = value;
    return true;

error:
    *number = 0;
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_convert_string_to_uint64(const char *string, uint64_t size,
                                 uint64_t *number) {

    if (!string || !number)
        return false;

    return ov_convert_string_to_uint(string, size, number, UINT64_MAX);
}

/*----------------------------------------------------------------------------*/

bool ov_convert_string_to_uint32(const char *string, uint64_t size,
                                 uint32_t *number) {

    if (!number)
        return false;

    uint64_t nbr = 0;

    if (!ov_convert_string_to_uint(string, size, &nbr, UINT32_MAX)) {
        *number = 0;
        return false;
    }

    *number = (uint32_t)nbr;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_convert_string_to_uint16(const char *string, uint64_t size,
                                 uint16_t *number) {

    if (!number)
        return false;

    uint64_t nbr = 0;

    if (!ov_convert_string_to_uint(string, size, &nbr, UINT16_MAX)) {
        *number = 0;
        return false;
    }

    *number = (uint16_t)nbr;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_convert_string_to_int64(const char *string, uint64_t size,
                                int64_t *number) {

    if (!string || size < 1 || !number)
        return false;

    /* An optional minus and digits. Values out of range are refused, not
     * returned as INT64_MAX or INT64_MIN with success. */

    size = convert_length(string, size);
    if (0 == size)
        goto error;

    bool negative = ('-' == string[0]);
    uint64_t magnitude = 0;

    const uint64_t limit =
        negative ? ((uint64_t)INT64_MAX + 1) : (uint64_t)INT64_MAX;

    if (negative) {

        string++;
        size--;

        if (0 == size)
            goto error;
    }

    if (!ov_convert_string_to_uint(string, size, &magnitude, limit))
        goto error;

    if (negative) {

        // INT64_MIN has no positive counterpart
        *number = (magnitude > (uint64_t)INT64_MAX)
                      ? INT64_MIN
                      : -(int64_t)magnitude;
    } else {

        *number = (int64_t)magnitude;
    }

    return true;

error:
    *number = 0;
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_convert_string_to_double(const char *string, uint64_t size,
                                 double *number) {

    if (!string || size < 1 || !number)
        return false;

    char *ptr = NULL;
    char local[64];
    char *buffer = NULL;

    /* A decimal number with a finite value. Whatever strtod takes was
     * accepted: inf, nan, hex floats, leading whitespace, the part in
     * front of a 0 byte, and 1e999 as infinity. */

    size = convert_length(string, size);
    if (0 == size)
        goto error;

    for (uint64_t i = 0; i < size; i++) {

        switch (string[i]) {

        case '0':
        case '1':
        case '2':
        case '3':
        case '4':
        case '5':
        case '6':
        case '7':
        case '8':
        case '9':
        case '+':
        case '-':
        case '.':
        case 'e':
        case 'E':
            break;

        default:
            goto error;
        }
    }

    buffer = convert_copy(string, size, local, sizeof(local));
    if (!buffer)
        goto error;

    pthread_once(&g_convert_c_locale_once, init_convert_c_locale);
    int saved_errno = errno;
    locale_t old_loc = (locale_t)0;
    if (g_convert_c_locale)
        old_loc = uselocale(g_convert_c_locale);

    errno = 0;
    *number = strtod(buffer, &ptr);
    int strtod_errno = errno;

    if (old_loc)
        uselocale(old_loc);
    errno = (0 != strtod_errno) ? strtod_errno : saved_errno;

    if ((ptr == buffer) || (*ptr != 0) || !isfinite(*number))
        goto error;

    convert_copy_free(buffer, local);
    return true;

error:
    convert_copy_free(buffer, local);
    *number = 0;
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_convert_hex_string_to_uint64(const char *string, size_t size,
                                     uint64_t *number) {

    if (!string || size < 1 || !number)
        return false;

    /* The hex digits at the start of the string, at least one, an
     * optional 0x in front. Not strtoll, which takes "zz" as 0 and "-1" as
     * 0xffffffffffffffff with success. */

    size_t i = 0;

    if ((size >= 2) && ('0' == string[0]) &&
        (('x' == string[1]) || ('X' == string[1])))
        i = 2;

    uint64_t value = 0;
    size_t digits = 0;

    for (; i < size; i++) {

        uint64_t digit = 0;
        char c = string[i];

        if ((c >= '0') && (c <= '9')) {
            digit = (uint64_t)(c - '0');
        } else if ((c >= 'a') && (c <= 'f')) {
            digit = (uint64_t)(c - 'a') + 10;
        } else if ((c >= 'A') && (c <= 'F')) {
            digit = (uint64_t)(c - 'A') + 10;
        } else {
            break;
        }

        // more than 64 bit
        if (value >> 60)
            goto error;

        value = (value << 4) | digit;
        digits++;
    }

    if (0 == digits)
        goto error;

    *number = value;
    return true;

error:
    *number = 0;
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DOUBLE TO ...
 *
 *      ------------------------------------------------------------------------
 */

bool ov_convert_double_to_string(double number, char **string, size_t *size) {

    if (!string || !size)
        return false;

    char local[100];
    pthread_once(&g_convert_c_locale_once, init_convert_c_locale);
    locale_t old_loc = (locale_t)0;
    if (g_convert_c_locale)
        old_loc = uselocale(g_convert_c_locale);

    /* The shortest one which is read as the same number: %g alone has 6
     * digits. (NAN equals nothing.) */
    int n = 0;
    for (int digits = 6; digits <= 17; digits++) {
        n = snprintf(local, sizeof(local), "%.*g", digits, number);
        if (!(strtod(local, NULL) < number) && !(strtod(local, NULL) > number))
            break;
    }

    if (old_loc)
        uselocale(old_loc);

    if ((n <= 0) || ((size_t)n >= sizeof(local)))
        return false;

    size_t used = (size_t)n;

    if (*string) {

        // copy to buffer
        if (*size < used)
            return false;

        if (!memcpy(*string, local, used))
            return false;

        // terminated if there is room for it
        if (*size > used)
            (*string)[used] = 0;

    } else {

        *string = calloc(used + 1, sizeof(char));
        if (!*string)
            return false;

        if (!memcpy(*string, local, used)) {
            free(*string);
            *string = NULL;
            return false;
        }
    }

    *size = used;
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      INT TO ...
 *
 *      ------------------------------------------------------------------------
 */

bool ov_convert_int64_to_string(int64_t number, char **string, size_t *size) {

    if (!string || !size)
        return false;

    char local[100];
    int n = snprintf(local, sizeof(local), "%" PRIi64, number);
    if ((n <= 0) || ((size_t)n >= sizeof(local)))
        return false;

    size_t used = (size_t)n;

    if (*string) {

        // copy to buffer
        if (*size < used)
            return false;

        if (!memcpy(*string, local, used))
            return false;

        // terminated if there is room for it
        if (*size > used)
            (*string)[used] = 0;

    } else {

        *string = calloc(used + 1, sizeof(char));
        if (!*string)
            return false;

        if (!memcpy(*string, local, used)) {
            free(*string);
            *string = NULL;
            return false;
        }
    }

    *size = used;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_convert_uint64_to_string(uint64_t number, char **string, size_t *size) {

    if (!string || !size)
        return false;

    char local[100];
    int n = snprintf(local, sizeof(local), "%" PRIu64, number);
    if ((n <= 0) || ((size_t)n >= sizeof(local)))
        return false;

    size_t used = (size_t)n;

    if (*string) {

        // copy to buffer
        if (*size < used)
            return false;

        if (!memcpy(*string, local, used))
            return false;

        // terminated if there is room for it
        if (*size > used)
            (*string)[used] = 0;

    } else {

        *string = calloc(used + 1, sizeof(char));
        if (!*string)
            return false;

        if (!memcpy(*string, local, used)) {
            free(*string);
            *string = NULL;
            return false;
        }
    }

    *size = used;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_convert_uint32_to_string(uint32_t number, char **string, size_t *size) {

    if (!string || !size)
        return false;

    char local[100];
    // %i printed numbers above INT32_MAX as negative
    int n = snprintf(local, sizeof(local), "%" PRIu32, number);
    if ((n <= 0) || ((size_t)n >= sizeof(local)))
        return false;

    size_t used = (size_t)n;

    if (*string) {

        // copy to buffer
        if (*size < used)
            return false;

        if (!memcpy(*string, local, used))
            return false;

        // terminated if there is room for it
        if (*size > used)
            (*string)[used] = 0;

    } else {

        *string = calloc(used + 1, sizeof(char));
        if (!*string)
            return false;

        if (!memcpy(*string, local, used)) {
            free(*string);
            *string = NULL;
            return false;
        }
    }

    *size = used;
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      HEX to BINARY ...
 *
 *      ------------------------------------------------------------------------
 */

bool ov_convert_binary_to_hex(const uint8_t *binary, size_t binary_length,
                              uint8_t **out, size_t *out_length) {

    bool created = false;

    if (!binary || !out || !out_length || binary_length < 1)
        goto error;

    if (binary_length > ((SIZE_MAX - 1) / 2))
        goto error;

    size_t hex_len = binary_length * 2;

    if (*out) {

        if (*out_length < hex_len + 1)
            goto error;

    } else {

        *out = calloc(hex_len + 1, sizeof(uint8_t));
        if (!*out)
            goto error;

        created = true;
    }

    uint8_t *ptr = *out;

    for (size_t i = 0; i < binary_length; i++) {

        ptr[i * 2] = (uint8_t) "0123456789ABCDEF"[binary[i] >> 4];
        ptr[i * 2 + 1] = (uint8_t) "0123456789ABCDEF"[binary[i] & 0x0F];
    }
    ptr[hex_len] = 0;
    *out_length = hex_len;

    return true;
error:
    if (created) {
        free(*out);
        *out = NULL;
    }
    return false;
}

/*---------------------------------------------------------------------------*/

static bool hextobin(const char hex, char *out) {

    if (!out)
        goto error;

    switch (tolower((unsigned char)hex)) {

    case 'a':
        *out = 10;
        break;
    case 'b':
        *out = 11;
        break;
    case 'c':
        *out = 12;
        break;
    case 'd':
        *out = 13;
        break;
    case 'e':
        *out = 14;
        break;
    case 'f':
        *out = 15;
        break;
    case '0':
        *out = 0;
        break;
    case '1':
        *out = 1;
        break;
    case '2':
        *out = 2;
        break;
    case '3':
        *out = 3;
        break;
    case '4':
        *out = 4;
        break;
    case '5':
        *out = 5;
        break;
    case '6':
        *out = 6;
        break;
    case '7':
        *out = 7;
        break;
    case '8':
        *out = 8;
        break;
    case '9':
        *out = 9;
        break;
    default:
        goto error;
    }

    return true;

error:
    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_convert_hex_to_binary(const uint8_t *hex, size_t hex_length,
                              uint8_t **out, size_t *out_length) {

    /* The cleaned input is kept on the heap, not on the stack: the input
     * may be of any size. Allocated after the size is checked. */

    bool created = false;
    uint8_t *clean = NULL;

    if (!hex || !out || !out_length || hex_length < 1)
        goto error;

    clean = calloc(hex_length, 1);
    if (!clean)
        goto error;

    size_t count = 0;

    char c = 0;

    for (size_t i = 0; i < hex_length; i++) {

        // allow and ignore spaces
        if (isspace((unsigned char)hex[i]))
            continue;

        // allow and ignore 0x prefixes at byte boundaries
        if ((0 == (count % 2)) && (hex[i] == '0') && (i + 1 < hex_length) &&
            ((hex[i + 1] == 'x') || (hex[i + 1] == 'X'))) {

            if ((hex_length - i) < 4)
                goto error;

            // check followed by 2 valid hex chars
            if (!hextobin((char)hex[i + 2], &c))
                goto error;
            if (!hextobin((char)hex[i + 3], &c))
                goto error;

            i++;
            continue;
        }

        if (!hextobin((char)hex[i], &c))
            goto error;

        clean[count] = (uint8_t)tolower((unsigned char)hex[i]);
        count++;
    }

    if ((0 == count) || ((count % 2) != 0))
        goto error;

    if (*out) {

        if (*out_length < (count / 2))
            goto error;

    } else {

        *out = calloc((count / 2) + 1, sizeof(uint8_t));
        if (!*out)
            goto error;

        created = true;
    }

    *out_length = (count / 2);

    uint8_t *ptr = *out;
    char one = 0;
    char two = 0;

    size_t k = 0;
    for (size_t i = 0; i < count; i += 2) {

        if (!hextobin((char)clean[i], &one) ||
            !hextobin((char)clean[i + 1], &two))
            goto error;
        ptr[k] = (uint8_t)((one << 4) | two);
        k++;
    }

    free(clean);
    return true;

error:
    if (clean)
        free(clean);
    if (created) {
        free(*out);
        *out = NULL;
    }
    return false;
}

/*----------------------------------------------------------------------------*/

double ov_convert_from_db(double db) {

    double log_of_10 = log(10.0);

    return exp(log_of_10 * (db / 10.0));
}

/*----------------------------------------------------------------------------*/

/* Multipliers of 0, 10, 20 .. 100 percent */
static const uint8_t vol_percent_to_multiplier[11] = {

    0,  1,  11, 14, 15, 26,
    46, 55, 70, 99, 100

};

uint8_t ov_convert_from_vol_percent(uint8_t percent,
                                    uint8_t db_drop_per_decade) {

    UNUSED(db_drop_per_decade);

    if (0 == percent)
        return 0;

    if (100 <= percent)
        return 100;

    const unsigned index = percent / 10;
    const unsigned lower = vol_percent_to_multiplier[index];
    const unsigned upper = vol_percent_to_multiplier[index + 1];

    // linear between the table entries, rounded down
    const unsigned multiplier =
        lower + ((upper - lower) * (percent % 10)) / 10;

    // only 0 percent is mute
    return (0 == multiplier) ? 1 : (uint8_t)multiplier;
}

/*----------------------------------------------------------------------------*/

uint8_t ov_convert_to_vol_percent(uint8_t multiplier,
                                  uint8_t db_drop_per_decade) {

    if (0 == multiplier)
        return 0;

    /* The lowest percentage which is at least as loud. 1 .. 10 percent have
     * the same multiplier, it stands for the table entry 10. */

    for (uint8_t percent = 10; percent < 100; ++percent) {

        if (ov_convert_from_vol_percent(percent, db_drop_per_decade) >=
            multiplier)
            return percent;
    }

    return 100;
}

/*----------------------------------------------------------------------------*/
