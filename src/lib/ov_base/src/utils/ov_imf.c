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
        @file           ov_imf.c
        @author         Markus Toepfer

        @date           2019-07-19

        @ingroup        ov_base

        @brief          Implementation of


        ------------------------------------------------------------------------
*/
#include "../../include/ov_imf.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <time.h>

static const char *days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};

static const char *month[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

/*----------------------------------------------------------------------------*/

static int get_day_index(const char *string) {

    if (!string)
        goto error;

    for (size_t i = 0; i < 7; i++) {

        if (0 == strncasecmp(string, days[i], 3))
            return (int)i;
    }

error:
    return -1;
}

/*----------------------------------------------------------------------------*/

static int get_month_index(const char *string) {

    if (!string)
        goto error;

    for (size_t i = 0; i < 12; i++) {

        if (0 == strncasecmp(string, month[i], 3))
            return (int)i;
    }

error:
    return -1;
}

/*----------------------------------------------------------------------------*/

bool ov_imf_tm_to_timestamp(const struct tm *source, char *buffer, size_t size,
                            char **next, const char *zone) {

    if (!source || !buffer || size < 30)
        goto error;

    /* The names are read out of arrays, and the timestamp has a fixed
     * amount of digits for each field. */

    if ((source->tm_wday < 0) || (source->tm_wday > 6))
        goto error;

    if ((source->tm_mon < 0) || (source->tm_mon > 11))
        goto error;

    if ((source->tm_mday < 1) || (source->tm_mday > 31))
        goto error;

    if ((source->tm_year < -1900) || (source->tm_year > 9999 - 1900))
        goto error;

    if ((source->tm_hour < 0) || (source->tm_hour > 23))
        goto error;

    if ((source->tm_min < 0) || (source->tm_min > 59))
        goto error;

    // 60 is some leap second
    if ((source->tm_sec < 0) || (source->tm_sec > 60))
        goto error;

    int r =
        snprintf(buffer, size, "%s, %02d %s %04i %02d:%02d:%02d %s",
                 days[source->tm_wday], source->tm_mday, month[source->tm_mon],
                 1900 + source->tm_year, source->tm_hour, source->tm_min,
                 source->tm_sec, zone ? zone : "GMT");

    if (r < 1)
        goto error;

    // cut by the size of the buffer (e.g. some long zone)
    if ((size_t)r >= size)
        goto error;

    if (next)
        *next = buffer + r;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_imf_write_timestamp(char *start, size_t size, char **next) {

    if (!start || size < 30)
        goto error;

    // Sun, 06 Nov 1994 08:49:37 GMT    ; IMF-fixdate
    // Fri, 19 Jul 2019 14:46:52 GMT
    struct timeval tv;

    if (0 != gettimeofday(&tv, NULL))
        goto error;

    struct tm current = {0};

    if (!gmtime_r(&tv.tv_sec, &current))
        goto error;

    return ov_imf_tm_to_timestamp(&current, start, size, next, NULL);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool is_wsp(char c) { return (c == ' ') || (c == '\t'); }

/*----------------------------------------------------------------------------*/

/**
        Move over folding white space, never behind end.

        FWS = ([*WSP CRLF] 1*WSP)

        A CRLF is part of the white space only if some SP / HTAB follows,
        anything else ends the header line.

        @returns pointer behind the white space (ptr if there is none)
*/
static const char *move_folded_white_space(const char *ptr, const char *end) {

    while (ptr < end) {

        if (is_wsp(*ptr)) {

            ptr++;

        } else if (((end - ptr) >= 3) && (ptr[0] == '\r') &&
                   (ptr[1] == '\n') && is_wsp(ptr[2])) {

            ptr += 3;

        } else {

            break;
        }
    }

    return ptr;
}

/*----------------------------------------------------------------------------*/

/**
        Parse at least min and at most max digits, never behind end.
        No sign, no white space.
*/
static const char *parse_digits(const char *ptr, const char *end, size_t min,
                                size_t max, int *out) {

    int value = 0;
    size_t count = 0;

    while ((ptr < end) && (count < max) && isdigit((unsigned char)*ptr)) {

        value = value * 10 + (*ptr - '0');
        ptr++;
        count++;
    }

    if (count < min)
        return NULL;

    // more digits than allowed
    if ((ptr < end) && isdigit((unsigned char)*ptr))
        return NULL;

    *out = value;
    return ptr;
}

/*----------------------------------------------------------------------------*/

/* @param year  full year (Gregorian), mon 0-11 */
static int days_of_month(int year, int mon) {

    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

    bool leap = ((0 == year % 4) && (0 != year % 100)) || (0 == year % 400);

    return ((1 == mon) && leap) ? 29 : days[mon];
}

/*----------------------------------------------------------------------------*/

/* Day of the week (0 = Sunday) of a Gregorian date, mon 0-11 */
static int weekday_of(int year, int mon, int mday) {

    static const int offset[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};

    if (mon < 2)
        year -= 1;

    return (year + year / 4 - year / 100 + year / 400 + offset[mon] + mday) % 7;
}

/*----------------------------------------------------------------------------*/

struct tm ov_imf_timestamp_to_tm(const char *start, size_t size, char **next) {

    // Sun, 6 Nov 1994 08:49:37 GMT == 28 bytes (or 29 with 2-digit day)

    if (!start || size < 28)
        goto error;

    /*
     *      Problem is locale setting for Day and Month,
     *      we want to avoid any locale issue and use
     *      the English names only.
     *
     *      Easy solution programming wise would be to change
     *      the locale of the host we are running at.
     *      But that may cause unrelated (non thread safe) problems.
     *
     *      So everything is parsed by hand, within [start, start + size).
     *      The string does NOT need to be zero terminated.
     */

    struct tm parsed = {0};
    memset(&parsed, 0, sizeof(struct tm));

    const char *ptr = start;
    const char *end = start + size;
    const char *nxt = NULL;

    // DAY NAME

    parsed.tm_wday = get_day_index(ptr);
    if (parsed.tm_wday < 0)
        goto error;

    ptr += 3;

    if (*ptr != ',')
        goto error;

    ptr = move_folded_white_space(ptr + 1, end);

    // DAY
    ptr = parse_digits(ptr, end, 1, 2, &parsed.tm_mday);
    if (!ptr)
        goto error;
    if ((parsed.tm_mday < 1) || (parsed.tm_mday > 31))
        goto error;
    nxt = move_folded_white_space(ptr, end);
    if (nxt == ptr)
        goto error;
    ptr = nxt;

    // MONTH
    if ((end - ptr) < 3)
        goto error;
    parsed.tm_mon = get_month_index(ptr);
    if (parsed.tm_mon < 0)
        goto error;
    ptr = ptr + 3;
    nxt = move_folded_white_space(ptr, end);
    if (nxt == ptr)
        goto error;
    ptr = nxt;

    // YEAR
    ptr = parse_digits(ptr, end, 4, 4, &parsed.tm_year);
    if (!ptr)
        goto error;
    if (parsed.tm_year < 1900)
        goto error;
    nxt = move_folded_white_space(ptr, end);
    if (nxt == ptr)
        goto error;
    ptr = nxt;

    // a date which does not exist, or another day than the one named
    if ((parsed.tm_mday > days_of_month(parsed.tm_year, parsed.tm_mon)) ||
        (parsed.tm_wday !=
         weekday_of(parsed.tm_year, parsed.tm_mon, parsed.tm_mday)))
        goto error;

    parsed.tm_year = parsed.tm_year - 1900;

    // HOUR
    ptr = parse_digits(ptr, end, 2, 2, &parsed.tm_hour);
    if (!ptr || (ptr >= end) || (*ptr != ':'))
        goto error;
    if (parsed.tm_hour > 23)
        goto error;
    ptr++;

    // MIN
    ptr = parse_digits(ptr, end, 2, 2, &parsed.tm_min);
    if (!ptr || (ptr >= end) || (*ptr != ':'))
        goto error;
    if (parsed.tm_min > 59)
        goto error;
    ptr++;

    // SEC (60 is some leap second)
    ptr = parse_digits(ptr, end, 2, 2, &parsed.tm_sec);
    if (!ptr)
        goto error;
    if (parsed.tm_sec > 60)
        goto error;
    nxt = move_folded_white_space(ptr, end);
    if (nxt == ptr)
        goto error;
    ptr = nxt;

    // check for GMT
    if ((end - ptr) < 3)
        goto error;
    if (0 != strncmp(ptr, "GMT", 3))
        goto error;
    ptr += 3;

    parsed.tm_isdst = 0;

    if (next)
        *next = (char *)ptr;

    return parsed;
error:
    return (struct tm){0};
}
