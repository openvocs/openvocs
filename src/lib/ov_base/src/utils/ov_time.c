/***
        ------------------------------------------------------------------------

        Copyright 2017 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_time.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2017-12-10

        @brief          Implementation of ov_time

        ------------------------------------------------------------------------
*/
#include "../../include/ov_time.h"
#include "../../include/ov_utils.h"
#include <inttypes.h>
#include <stdatomic.h>
#include <string.h>

/**
 * The time as UTC, in the struct of the caller. Not gmtime, which returns
 * a struct shared by all threads: the time of another thread would be
 * formatted if both are here at the same time.
 */
static struct tm *utc_of(const struct timeval *tv, struct tm *tm) {

    struct tm *result = gmtime_r(&tv->tv_sec, tm);

    // strftime needs a struct: the epoch if the time cannot be converted
    if (0 == result) {
        memset(tm, 0, sizeof(*tm));
        tm->tm_mday = 1;
        tm->tm_year = 70;
        result = tm;
    }

    return result;
}

/*----------------------------------------------------------------------------*/

char *ov_timestamp(bool micro) {

    struct timeval tv;

    size_t size = 30;
    char time_buf[30] = {0};
    char *time_utc = calloc(size, sizeof(char));

    if (!time_utc)
        return NULL;

    if (0 != gettimeofday(&tv, NULL))
        goto error;

    if (!micro) {
        if (!strftime(time_utc, size, "%FT%TZ", utc_of(&tv, &(struct tm){0})))
            goto error;
        return time_utc;
    }

    if (!strftime(time_buf, size, "%FT%T", utc_of(&tv, &(struct tm){0})))
        goto error;

    int written = snprintf(time_utc, size, "%s.%.6" PRIi64 "Z", time_buf,
                           (int64_t)(tv.tv_usec));
    if ((written < 0) || ((size_t)written >= size))
        goto error;

    return time_utc;
error:
    free(time_utc);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_timestamp_write_to(bool micro, char *buffer, size_t size) {

    if ((NULL == buffer) || (size < 21))
        return false;

    if (micro)
        if (size < 28)
            return false;

    struct timeval tv;
    char time_utc[25];

    if (0 != gettimeofday(&tv, NULL))
        return false;

    if (!micro) {

        if (!strftime(buffer, size, "%FT%TZ", utc_of(&tv, &(struct tm){0})))
            return false;
        return true;
    }

    if (!strftime(time_utc, 25, "%FT%T", utc_of(&tv, &(struct tm){0})))
        return false;

    int written = snprintf(buffer, size, "%s.%.6" PRIi64 "Z", time_utc,
                           (int64_t)(tv.tv_usec));
    if ((written < 0) || ((size_t)written >= size))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

char *ov_time_string(ov_time_scope_t scope) {

    struct timeval tv;

    size_t size = 30;
    char time_buf[30] = {0};
    char *time_utc = calloc(size, sizeof(char));

    if (!time_utc)
        return NULL;

    // the error path frees time_utc
    if (0 != gettimeofday(&tv, NULL))
        goto error;

    switch (scope) {

    case TIME_SCOPE_YEAR:
        if (!strftime(time_utc, size, "%Y", utc_of(&tv, &(struct tm){0})))
            goto error;
        break;
    case TIME_SCOPE_MONTH:
        if (!strftime(time_utc, size, "%Y-%m", utc_of(&tv, &(struct tm){0})))
            goto error;
        break;
    case TIME_SCOPE_DAY:
        if (!strftime(time_utc, size, "%F", utc_of(&tv, &(struct tm){0})))
            goto error;
        break;
    case TIME_SCOPE_HOUR:
        if (!strftime(time_utc, size, "%F %H", utc_of(&tv, &(struct tm){0})))
            goto error;
        break;
    case TIME_SCOPE_MINUTE:
        if (!strftime(time_utc, size, "%F %R", utc_of(&tv, &(struct tm){0})))
            goto error;
        break;
    case TIME_SCOPE_SECOND:
        if (!strftime(time_utc, size, "%F %T", utc_of(&tv, &(struct tm){0})))
            goto error;
        break;
    case TIME_SCOPE_MILLISECOND:
        if (!strftime(time_buf, size, "%F %T", utc_of(&tv, &(struct tm){0})))
            goto error;
        {
            int written = snprintf(time_utc, size, "%s.%.3" PRIi64, time_buf,
                                   (int64_t)(tv.tv_usec) / 1000);
            if ((written < 0) || ((size_t)written >= size))
                goto error;
        }
        break;
    case TIME_SCOPE_MICROSECOND:
        if (!strftime(time_buf, size, "%F %T", utc_of(&tv, &(struct tm){0})))
            goto error;
        {
            int written = snprintf(time_utc, size, "%s.%.6" PRIi64, time_buf,
                                   (int64_t)(tv.tv_usec));
            if ((written < 0) || ((size_t)written >= size))
                goto error;
        }
        break;

    default:
        goto error;
    }

    return time_utc;
error:
    free(time_utc);
    return NULL;
}

/*----------------------------------------------------------------------------*/

char *ov_timestamp_from_data(uint16_t year, uint8_t month, uint8_t day,
                             uint8_t hour, uint8_t minute, uint8_t second) {

    size_t size = 30;
    char *time_utc = calloc(size, sizeof(char));

    if (!time_utc)
        return NULL;

    if (month > 12)
        goto error;
    if (day > 31)
        goto error;
    if (day == 0)
        goto error;
    if (month == 0)
        goto error;

    /* The day of the month it is in: the 31st of February was written
     * as a timestamp. */

    static const uint8_t days_of_month[] = {31, 28, 31, 30, 31, 30,
                                            31, 31, 30, 31, 30, 31};

    bool leap_year =
        (0 == year % 4) && ((0 != year % 100) || (0 == year % 400));

    uint8_t days = days_of_month[month - 1];

    if ((2 == month) && leap_year)
        days = 29;

    if (day > days)
        goto error;
    if (hour > 23)
        goto error;
    if (minute > 59)
        goto error;
    // 60 is a leap second, as ov_timestamp_parse takes it
    if (second > 60)
        goto error;

    int written =
        snprintf(time_utc, size, "%.04i-%.02i-%.02iT%.02i:%.02i:%.02iZ", year,
                 month, day, hour, minute, second);
    if ((written < 0) || ((size_t)written >= size))
        goto error;

    return time_utc;
error:
    if (time_utc)
        free(time_utc);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_timestamp_parse(const char *timestamp, uint16_t *year, uint8_t *month,
                        uint8_t *day, uint8_t *hour, uint8_t *minute,
                        uint8_t *second) {

    if (!timestamp || !year || !month || !day || !hour || !minute || !second)
        return false;

    /* Exactly 2017-11-20T14:57:01Z, with fields of a date and a time.
     * Digits only and checked ranges, not strtoll: 2017-99-99T99:99:99Z
     * and signed fields ("+1", " 1") are refused. Nothing is written
     * unless all fields are valid. */

    static const char format[] = "dddd-dd-ddTdd:dd:ddZ";

    if (strlen(timestamp) != sizeof(format) - 1)
        return false;

    for (size_t i = 0; i < sizeof(format) - 1; i++) {

        if ('d' == format[i]) {

            if ((timestamp[i] < '0') || (timestamp[i] > '9'))
                return false;

        } else if (timestamp[i] != format[i]) {

            return false;
        }
    }

#define OV_TIME_2_DIGITS(pos)                                                  \
    (uint8_t)(((timestamp[pos] - '0') * 10) + (timestamp[(pos) + 1] - '0'))

    uint16_t y = (uint16_t)(((timestamp[0] - '0') * 1000) +
                            ((timestamp[1] - '0') * 100) +
                            ((timestamp[2] - '0') * 10) + (timestamp[3] - '0'));

    uint8_t mo = OV_TIME_2_DIGITS(5);
    uint8_t d = OV_TIME_2_DIGITS(8);
    uint8_t h = OV_TIME_2_DIGITS(11);
    uint8_t mi = OV_TIME_2_DIGITS(14);
    uint8_t sec = OV_TIME_2_DIGITS(17);

#undef OV_TIME_2_DIGITS

    static const uint8_t days[] = {31, 29, 31, 30, 31, 30,
                                   31, 31, 30, 31, 30, 31};

    if ((mo < 1) || (mo > 12))
        return false;

    if ((d < 1) || (d > days[mo - 1]))
        return false;

    // 29th of February
    if ((2 == mo) && (29 == d) &&
        !((0 == y % 4) && ((0 != y % 100) || (0 == y % 400))))
        return false;

    // 60 is a leap second
    if ((h > 23) || (mi > 59) || (sec > 60))
        return false;

    *year = y;
    *month = mo;
    *day = d;
    *hour = h;
    *minute = mi;
    *second = sec;

    return true;
}

/*----------------------------------------------------------------------------*/

ov_time ov_timestamp_create(void) {

    char *timestamp = ov_timestamp(false);
    ov_time out = ov_timestamp_from_string(timestamp);
    free(timestamp);
    return out;
}

/*----------------------------------------------------------------------------*/

bool ov_time_write_to(ov_time_scope_t scope, char *buffer, size_t size) {

    if (!buffer || size < 5)
        return false;

    struct timeval tv;

    if (0 != gettimeofday(&tv, NULL))
        return false;

    switch (scope) {

    case TIME_SCOPE_YEAR:

        if (size < 5)
            return false;

        if (!strftime(buffer, size, "%Y", utc_of(&tv, &(struct tm){0})))
            return false;

        break;

    case TIME_SCOPE_MONTH:

        if (size < 8)
            return false;

        if (!strftime(buffer, size, "%Y-%m", utc_of(&tv, &(struct tm){0})))
            return false;
        break;

    case TIME_SCOPE_DAY:

        if (size < 11)
            return false;

        if (!strftime(buffer, size, "%F", utc_of(&tv, &(struct tm){0})))
            return false;
        break;

    case TIME_SCOPE_HOUR:

        if (size < 14)
            return false;

        if (!strftime(buffer, size, "%F %H", utc_of(&tv, &(struct tm){0})))
            return false;
        break;

    case TIME_SCOPE_MINUTE:

        if (size < 17)
            return false;

        if (!strftime(buffer, size, "%F %R", utc_of(&tv, &(struct tm){0})))
            return false;
        break;

    case TIME_SCOPE_SECOND:

        if (size < 20)
            return false;

        if (!strftime(buffer, size, "%F %T", utc_of(&tv, &(struct tm){0})))
            return false;
        break;

    case TIME_SCOPE_MILLISECOND:

        if (size < 24)
            return false;

        if (!strftime(buffer, size, "%F %T", utc_of(&tv, &(struct tm){0})))
            return false;

        /* Appended behind what is written, with the size which is left
         * there: it was written at 19 with the size of the entire
         * buffer. */
        {
            size_t used = strlen(buffer);
            int written = snprintf(buffer + used, size - used, ".%.3" PRIi64,
                                   (int64_t)(tv.tv_usec) / 1000);

            if ((written < 0) || ((size_t)written >= size - used))
                return false;
        }

        break;

    case TIME_SCOPE_MICROSECOND:

        if (size < 27)
            return false;

        if (!strftime(buffer, size, "%F %T", utc_of(&tv, &(struct tm){0})))
            return false;

        {
            size_t used = strlen(buffer);
            int written = snprintf(buffer + used, size - used, ".%.6" PRIi64,
                                   (int64_t)(tv.tv_usec));

            if ((written < 0) || ((size_t)written >= size - used))
                return false;
        }

        break;

    default:
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_time_get_abs_timeout_usec(uint64_t rel_timeout_usec) {

    uint64_t abs_timeout_usec = ov_time_get_current_time_usecs();

    /* A timeout as UINT64_MAX ("never") wrapped to a time in the past.
     * The latest time there is instead. */
    if (rel_timeout_usec > UINT64_MAX - abs_timeout_usec)
        return UINT64_MAX;

    abs_timeout_usec += rel_timeout_usec;

    return abs_timeout_usec;
}

/*---------------------------------------------------------------------------*/

uint64_t ov_time_get_current_time_usecs(void) {

    /* The time of the last call. A clock which fails does not give 0: a
     * time long ago sets timers to times which never come, and makes the
     * time run backwards. The time does not run backwards here: without a
     * clock, it stands still. */
    static _Atomic uint64_t last_usecs = 0;

    struct timespec time_absolute;

    memset(&time_absolute, 0, sizeof(struct timespec));

    if (0 != clock_gettime(CLOCK_MONOTONIC, &time_absolute))
        return atomic_load(&last_usecs);

    uint64_t now_usecs = (uint64_t)time_absolute.tv_sec;
    now_usecs *= 1000 * 1000;
    now_usecs += (uint64_t)(time_absolute.tv_nsec / 1000);

    uint64_t last = atomic_load(&last_usecs);

    while ((last < now_usecs) &&
           !atomic_compare_exchange_weak(&last_usecs, &last, now_usecs)) {
    }

    return (last > now_usecs) ? last : now_usecs;
}

/*----------------------------------------------------------------------------*/

static bool time_to_string_sec_nocheck(char *target, size_t size,
                                       uint64_t timeval) {

    OV_ASSERT(0 != target);
    OV_ASSERT(0 < size);

    // not a time_t: else UINT64_MAX is the second before 1970
    if (timeval > (uint64_t)INT64_MAX)
        return false;

    const time_t tv = (time_t)timeval;

    /* A time behind the years a struct tm holds has no broken down time:
     * gmtime_r returns NULL, which must not go to strftime. */
    struct tm tm = {0};

    if (!gmtime_r(&tv, &tm))
        return false;

    return 0 < strftime(target, size, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

/*----------------------------------------------------------------------------*/

static bool time_to_string_usec_nocheck(char *target, size_t size,
                                        uint64_t timeval) {

    OV_ASSERT(0 != target);
    OV_ASSERT(0 < size);

    const uint64_t USECS_PER_SEC = 1000 * 1000;

    time_t secs = (time_t)(timeval / USECS_PER_SEC);
    uint64_t usec = timeval - USECS_PER_SEC * (uint64_t)secs;

    OV_ASSERT(USECS_PER_SEC * (uint64_t)secs <= timeval);

    char buf[30] = {0};

    const size_t bufsize = sizeof(buf) / sizeof(buf[0]);

    struct tm tm = {0};

    if (!gmtime_r(&secs, &tm))
        return false;

    if (0 == strftime(buf, bufsize, "%Y-%m-%dT%H:%M:%S", &tm)) {
        return false;
    }

    // a truncated string is a failure
    int written = snprintf(target, size, "%s.%.6" PRIu64 "Z", buf, usec);

    return (0 < written) && ((size_t)written < size);
}

/*----------------------------------------------------------------------------*/

bool ov_time_to_string(char *target, size_t size, uint64_t timeval,
                       ov_time_unit unit) {

    if (0 >= unit) {
        return false;
    }

    if ((0 == target) || (0 == size)) {
        goto error;
    }

    switch (unit) {

    case SEC:

        return time_to_string_sec_nocheck(target, size, timeval);

    case USEC:

        return time_to_string_usec_nocheck(target, size, timeval);
    }

error:

    return false;
}

/*----------------------------------------------------------------------------*/

ov_time ov_timestamp_from_string(const char *timestamp) {

    ov_time out = {0};

    if (!timestamp)
        return out;

    ov_timestamp_parse(timestamp, &out.year, &out.month, &out.day, &out.hour,
                       &out.minute, &out.second);

    return out;
}
/*----------------------------------------------------------------------------*/

char *ov_timestamp_to_string(ov_time time) {

    return ov_timestamp_from_data(time.year, time.month, time.day, time.hour,
                                  time.minute, time.second);
}

/*----------------------------------------------------------------------------*/

uint64_t ov_time_to_epoch(ov_time time) {

    /* year, month and day are required, 0 is what ov_timestamp_from_string
     * returns for an unparsable timestamp */
    if ((0 == time.year) || (0 == time.month) || (0 == time.day))
        return 0;

    struct tm tm;
    memset(&tm, 0, sizeof(tm));

    // struct tm counts years from 1900 and months from 0
    tm.tm_year = (int)time.year - 1900;
    tm.tm_mon = (int)time.month - 1;
    tm.tm_mday = time.day;
    tm.tm_hour = time.hour;
    tm.tm_min = time.minute;
    tm.tm_sec = time.second;

    /* ov_time is UTC (ov_timestamp uses gmtime), so use timegm, not mktime,
     * which would apply the local time zone and DST.
     * Out of range fields are normalized, e.g. second 75 is 1:15 later. */
    time_t epoch = timegm(&tm);

    if (epoch < 0)
        return 0;

    return (uint64_t)epoch;
}