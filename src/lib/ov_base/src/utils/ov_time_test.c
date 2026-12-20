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
        @file           ov_time_tests.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2017-12-10

        @ingroup        ov_time

        @brief          Unit testing for ov_time


        ------------------------------------------------------------------------
*/

#include "../../include/ov_data_function.h"
#include "ov_time.c"
#include <ctype.h>
#include <ov_test/ov_test.h>
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */
int test_ov_timestamp(void) {

    char *result = ov_timestamp(false);

    // 01234567890123456789
    // 2017-11-20T14:57:01Z

    // structure check only
    testrun(result != NULL);
    testrun(strlen(result) == 20);
    for (int i = 0; i < 20; i++) {

        if (i == 19) {
            testrun(result[19] == 'Z');
        } else if (i == 16) {
            testrun(result[16] == ':');
        } else if (i == 13) {
            testrun(result[13] == ':');
        } else if (i == 10) {
            testrun(result[10] == 'T');
        } else if (i == 7) {
            testrun(result[7] == '-');
        } else if (i == 4) {
            testrun(result[4] == '-');
        } else {
            testrun(isdigit(result[i]));
        }
    }
    free(result);

    // 01234567890123456789012345678
    // 2017-11-20T14:57:01.123456Z

    result = ov_timestamp(true);
    testrun(result != NULL);
    testrun(strlen(result) == 27);
    for (int i = 0; i < 20; i++) {

        if (i == 26) {
            testrun(result[19] == 'Z');
        } else if (i == 19) {
            testrun(result[16] == ':');
        } else if (i == 16) {
            testrun(result[16] == ':');
        } else if (i == 13) {
            testrun(result[13] == ':');
        } else if (i == 10) {
            testrun(result[10] == 'T');
        } else if (i == 7) {
            testrun(result[7] == '-');
        } else if (i == 4) {
            testrun(result[4] == '-');
        } else {
            testrun(isdigit(result[i]));
        }
    }
    free(result);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_timestamp_write_to(void) {

    char result[30];

    testrun(!ov_timestamp_write_to(true, NULL, 0));
    testrun(!ov_timestamp_write_to(true, result, 0));
    testrun(!ov_timestamp_write_to(true, result, 27));
    testrun(!ov_timestamp_write_to(false, result, 20));

    testrun(ov_timestamp_write_to(false, result, 21));

    // 01234567890123456789
    // 2017-11-20T14:57:01Z

    // structure check only
    testrun(strlen(result) == 20);
    for (int i = 0; i < 20; i++) {

        if (i == 19) {
            testrun(result[19] == 'Z');
        } else if (i == 16) {
            testrun(result[16] == ':');
        } else if (i == 13) {
            testrun(result[13] == ':');
        } else if (i == 10) {
            testrun(result[10] == 'T');
        } else if (i == 7) {
            testrun(result[7] == '-');
        } else if (i == 4) {
            testrun(result[4] == '-');
        } else {
            testrun(isdigit(result[i]));
        }
    }

    testrun(!ov_timestamp_write_to(true, result, 27));
    testrun(ov_timestamp_write_to(false, result, 21));
    // structure check only
    testrun(strlen(result) == 20);

    testrun(ov_timestamp_write_to(true, result, 28));

    // 01234567890123456789012345678
    // 2017-11-20T14:57:01.123456Z
    testrun(result != NULL);
    testrun(strlen(result) == 27);
    for (int i = 0; i < 20; i++) {

        if (i == 26) {
            testrun(result[19] == 'Z');
        } else if (i == 19) {
            testrun(result[16] == ':');
        } else if (i == 16) {
            testrun(result[16] == ':');
        } else if (i == 13) {
            testrun(result[13] == ':');
        } else if (i == 10) {
            testrun(result[10] == 'T');
        } else if (i == 7) {
            testrun(result[7] == '-');
        } else if (i == 4) {
            testrun(result[4] == '-');
        } else {
            testrun(isdigit(result[i]));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_time_string(void) {

    time_t t;
    time(&t);

    struct timeval tv;

    size_t size = 30;
    char time_utc[size];

    char *result = ov_time_string(TIME_SCOPE_SECOND);

    testrun(0 == gettimeofday(&tv, NULL));

    testrun(strftime(time_utc, size, "%F %T", gmtime(&tv.tv_sec)));
    testrun(strlen(time_utc) == strlen(result));
    testrun(strncmp(result, time_utc, strlen(time_utc)) == 0);
    free(result);

    result = ov_time_string(TIME_SCOPE_MINUTE);
    testrun(strftime(time_utc, size, "%F %R", gmtime(&tv.tv_sec)));
    testrun(strlen(time_utc) == strlen(result));
    testrun(strncmp(result, time_utc, strlen(time_utc)) == 0);
    free(result);

    result = ov_time_string(TIME_SCOPE_HOUR);
    testrun(strftime(time_utc, size, "%F %H", gmtime(&tv.tv_sec)));
    testrun(strlen(time_utc) == strlen(result));
    testrun(strncmp(result, time_utc, strlen(time_utc)) == 0);
    free(result);

    result = ov_time_string(TIME_SCOPE_DAY);
    testrun(strftime(time_utc, size, "%F", gmtime(&tv.tv_sec)));
    testrun(strlen(time_utc) == strlen(result));
    testrun(strncmp(result, time_utc, strlen(time_utc)) == 0);
    free(result);

    result = ov_time_string(TIME_SCOPE_MONTH);
    testrun(strftime(time_utc, size, "%Y-%m", gmtime(&tv.tv_sec)));
    testrun(strlen(time_utc) == strlen(result));
    testrun(strncmp(result, time_utc, strlen(time_utc)) == 0);
    free(result);

    result = ov_time_string(TIME_SCOPE_YEAR);
    testrun(strftime(time_utc, size, "%Y", gmtime(&tv.tv_sec)));
    testrun(strlen(time_utc) == strlen(result));
    testrun(strncmp(result, time_utc, strlen(time_utc)) == 0);
    free(result);

    // TIME_SCOPE_MILLISECOND

    result = ov_time_string(TIME_SCOPE_MILLISECOND);

    // 01234567890123456789012
    // 2017-11-20 14:57:01.123

    // structure check only
    testrun(result != NULL);
    testrun(strlen(result) == 23);
    for (int i = 0; i < 23; i++) {

        if (i == 19) {
            testrun(result[19] == '.');
        } else if (i == 16) {
            testrun(result[16] == ':');
        } else if (i == 13) {
            testrun(result[13] == ':');
        } else if (i == 10) {
            testrun(result[10] == ' ');
        } else if (i == 7) {
            testrun(result[7] == '-');
        } else if (i == 4) {
            testrun(result[4] == '-');
        } else {
            testrun(isdigit(result[i]));
        }
    }
    free(result);

    result = ov_time_string(TIME_SCOPE_MICROSECOND);
    // 01234567890123456789012345678
    // 2017-11-20 14:57:01.123456
    testrun(result != NULL);
    testrun(strlen(result) == 26);
    for (int i = 0; i < 26; i++) {

        if (i == 19) {
            testrun(result[19] == '.');
        } else if (i == 16) {
            testrun(result[16] == ':');
        } else if (i == 13) {
            testrun(result[13] == ':');
        } else if (i == 10) {
            testrun(result[10] == ' ');
        } else if (i == 7) {
            testrun(result[7] == '-');
        } else if (i == 4) {
            testrun(result[4] == '-');
        } else {
            testrun(isdigit(result[i]));
        }
    }
    free(result);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_time_write_to(void) {

    size_t i = 0;
    size_t size = 50;
    char result[size];
    memset(result, 0, size);

    testrun(!ov_time_write_to(TIME_SCOPE_YEAR, NULL, 0));
    testrun(!ov_time_write_to(TIME_SCOPE_YEAR, result, 0));

    testrun(!ov_time_write_to(TIME_SCOPE_YEAR, result, 4));
    testrun(result[0] == 0);
    testrun(ov_time_write_to(TIME_SCOPE_YEAR, result, 5));
    testrun(strlen(result) == 4);
    for (i = 0; i < strlen(result); i++) {
        testrun(isdigit(result[i]));
    }
    memset(result, 0, size);

    testrun(!ov_time_write_to(TIME_SCOPE_MONTH, result, 7));
    testrun(result[0] == 0);
    testrun(ov_time_write_to(TIME_SCOPE_MONTH, result, 8));
    testrun(strlen(result) == 7);
    for (i = 0; i < strlen(result); i++) {
        if (i == 4) {
            testrun(result[i] == '-');
        } else {
            testrun(isdigit(result[i]));
        }
    }
    memset(result, 0, size);

    testrun(!ov_time_write_to(TIME_SCOPE_DAY, result, 10));
    testrun(result[0] == 0);
    testrun(ov_time_write_to(TIME_SCOPE_DAY, result, 11));
    testrun(strlen(result) == 10);
    for (i = 0; i < strlen(result); i++) {

        if (i == 4) {
            testrun(result[i] == '-');
        } else if (i == 7) {
            testrun(result[i] == '-');
        } else {
            testrun(isdigit(result[i]));
        }
    }
    memset(result, 0, size);

    testrun(!ov_time_write_to(TIME_SCOPE_HOUR, result, 13));
    testrun(result[0] == 0);
    testrun(ov_time_write_to(TIME_SCOPE_HOUR, result, 14));
    testrun(strlen(result) == 13);
    for (i = 0; i < strlen(result); i++) {

        if (i == 4) {
            testrun(result[i] == '-');
        } else if (i == 7) {
            testrun(result[i] == '-');
        } else if (i == 10) {
            testrun(result[i] == ' ');
        } else {
            testrun(isdigit(result[i]));
        }
    }
    memset(result, 0, size);

    testrun(result[0] == 0);
    testrun(!ov_time_write_to(TIME_SCOPE_MINUTE, result, 16));
    testrun(result[0] == 0);
    testrun(ov_time_write_to(TIME_SCOPE_MINUTE, result, 17));
    testrun(strlen(result) == 16);
    for (i = 0; i < strlen(result); i++) {

        if (i == 4) {
            testrun(result[i] == '-');
        } else if (i == 7) {
            testrun(result[i] == '-');
        } else if (i == 10) {
            testrun(result[i] == ' ');
        } else if (i == 13) {
            testrun(result[i] == ':');
        } else {
            testrun(isdigit(result[i]));
        }
    }
    memset(result, 0, size);

    testrun(!ov_time_write_to(TIME_SCOPE_SECOND, result, 19));
    testrun(result[0] == 0);
    testrun(ov_time_write_to(TIME_SCOPE_SECOND, result, 20));
    testrun(strlen(result) == 19);
    for (i = 0; i < strlen(result); i++) {

        if (i == 4) {
            testrun(result[i] == '-');
        } else if (i == 7) {
            testrun(result[i] == '-');
        } else if (i == 10) {
            testrun(result[i] == ' ');
        } else if (i == 13) {
            testrun(result[i] == ':');
        } else if (i == 16) {
            testrun(result[i] == ':');
        } else {
            testrun(isdigit(result[i]));
        }
    }
    memset(result, 0, size);

    testrun(!ov_time_write_to(TIME_SCOPE_MILLISECOND, result, 23));
    testrun(result[0] == 0);
    testrun(ov_time_write_to(TIME_SCOPE_MILLISECOND, result, 24));
    testrun(strlen(result) == 23);
    for (i = 0; i < strlen(result); i++) {

        if (i == 4) {
            testrun(result[i] == '-');
        } else if (i == 7) {
            testrun(result[i] == '-');
        } else if (i == 10) {
            testrun(result[i] == ' ');
        } else if (i == 13) {
            testrun(result[i] == ':');
        } else if (i == 16) {
            testrun(result[i] == ':');
        } else if (i == 19) {
            testrun(result[i] == '.');
        } else {
            testrun(isdigit(result[i]));
        }
    }
    memset(result, 0, size);

    testrun(!ov_time_write_to(TIME_SCOPE_MICROSECOND, result, 26));
    testrun(result[0] == 0);
    testrun(ov_time_write_to(TIME_SCOPE_MICROSECOND, result, 27));
    testrun(strlen(result) == 26);
    for (i = 0; i < strlen(result); i++) {

        if (i == 4) {
            testrun(result[i] == '-');
        } else if (i == 7) {
            testrun(result[i] == '-');
        } else if (i == 10) {
            testrun(result[i] == ' ');
        } else if (i == 13) {
            testrun(result[i] == ':');
        } else if (i == 16) {
            testrun(result[i] == ':');
        } else if (i == 19) {
            testrun(result[i] == '.');
        } else {
            testrun(isdigit(result[i]));
        }
    }
    memset(result, 0, size);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_time_to_string(void) {

    uint64_t ref_epoch = 1651771106;
    char const *ref_sec_str = "2022-05-05T17:18:26Z";
    char const *ref_usec_str = "2022-05-05T17:18:26.000000Z";

    testrun(!ov_time_to_string(0, 0, 0, 0));

    char tstr[40] = {0};

    testrun(!ov_time_to_string(tstr, 0, 0, 0));
    testrun(!ov_time_to_string(0, sizeof(tstr), 0, 0));
    testrun(!ov_time_to_string(tstr, sizeof(tstr), 0, 0));
    testrun(!ov_time_to_string(0, 0, ref_epoch, 0));
    testrun(!ov_time_to_string(tstr, 0, ref_epoch, 0));
    testrun(!ov_time_to_string(0, sizeof(tstr), ref_epoch, 0));
    testrun(!ov_time_to_string(tstr, sizeof(tstr), ref_epoch, 0));
    testrun(!ov_time_to_string(0, 0, 0, SEC));
    testrun(!ov_time_to_string(tstr, 0, 0, SEC));
    testrun(!ov_time_to_string(0, sizeof(tstr), 0, SEC));

    // Epoch 0 is January 1st, 00:00
    testrun(ov_time_to_string(tstr, sizeof(tstr), 0, SEC));
    testrun(0 == strcmp("1970-01-01T00:00:00Z", tstr));

    testrun(ov_time_to_string(tstr, sizeof(tstr), 0, USEC));
    testrun(0 == strcmp("1970-01-01T00:00:00.000000Z", tstr));

    testrun(ov_time_to_string(tstr, sizeof(tstr), ref_epoch, SEC));
    testrun(0 == strcmp(ref_sec_str, tstr));

    testrun(
        ov_time_to_string(tstr, sizeof(tstr), 1000 * 1000 * ref_epoch, USEC));
    testrun(0 == strcmp(ref_usec_str, tstr));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_timestamp_parse(void) {

    char const *ref_sec_str = "2022-05-05T17:18:26Z";

    uint16_t y = 0;
    uint8_t mo = 0;
    uint8_t d = 0;
    uint8_t h = 0;
    uint8_t m = 0;
    uint8_t s = 0;

    testrun(ov_timestamp_parse(ref_sec_str, &y, &mo, &d, &h, &m, &s));

    testrun(s == 26);
    testrun(m == 18);
    testrun(h == 17);
    testrun(d == 5);
    testrun(mo == 5);
    testrun(y == 2022);

    testrun(
        !ov_timestamp_parse("2022-05-05T17:18:26", &y, &mo, &d, &h, &m, &s));
    testrun(
        !ov_timestamp_parse("2022-05-05T17:18:26z", &y, &mo, &d, &h, &m, &s));
    testrun(
        !ov_timestamp_parse("2022-05-05T17-18-26Z", &y, &mo, &d, &h, &m, &s));
    testrun(
        !ov_timestamp_parse("2022-05-05T17:18:2Z", &y, &mo, &d, &h, &m, &s));
    testrun(
        !ov_timestamp_parse("2022-05-05T17:1:26Z", &y, &mo, &d, &h, &m, &s));
    testrun(
        !ov_timestamp_parse("2022-05-05T1:18:26Z", &y, &mo, &d, &h, &m, &s));
    testrun(
        !ov_timestamp_parse("2022-05-5T17:18:26Z", &y, &mo, &d, &h, &m, &s));
    testrun(
        !ov_timestamp_parse("2022-5-05T17:18:26Z", &y, &mo, &d, &h, &m, &s));
    testrun(
        !ov_timestamp_parse("202-05-05T17:18:26Z", &y, &mo, &d, &h, &m, &s));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_timestamp_from_data(void) {

    char *r = ov_timestamp_from_data(2022, 12, 31, 23, 59, 59);
    testrun(0 == strcmp(r, "2022-12-31T23:59:59Z"));
    free(r);

    r = ov_timestamp_from_data(2022, 1, 1, 0, 0, 0);
    testrun(0 == strcmp(r, "2022-01-01T00:00:00Z"));
    free(r);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_time_to_epoch(void) {

    // known values, UTC
    testrun(0 == ov_time_to_epoch((ov_time){1970, 1, 1, 0, 0, 0}));
    testrun(1 == ov_time_to_epoch((ov_time){1970, 1, 1, 0, 0, 1}));
    testrun(86400 == ov_time_to_epoch((ov_time){1970, 1, 2, 0, 0, 0}));
    testrun(951782400 == ov_time_to_epoch((ov_time){2000, 2, 29, 0, 0, 0}));
    testrun(1672531199 == ov_time_to_epoch((ov_time){2022, 12, 31, 23, 59, 59}));
    testrun(1672531200 == ov_time_to_epoch((ov_time){2023, 1, 1, 0, 0, 0}));

    // independent of the local time zone and DST
    const char *tz = getenv("TZ");
    char *saved = tz ? strdup(tz) : NULL;

    setenv("TZ", "Europe/Berlin", 1);
    tzset();
    testrun(1688169600 == ov_time_to_epoch((ov_time){2023, 7, 1, 0, 0, 0}));
    testrun(1672531200 == ov_time_to_epoch((ov_time){2023, 1, 1, 0, 0, 0}));

    if (saved) {
        setenv("TZ", saved, 1);
        free(saved);
    } else {
        unsetenv("TZ");
    }
    tzset();

    // out of range time fields are normalized (used by ov_timed)
    testrun(1672531200 + 75 ==
            ov_time_to_epoch((ov_time){2023, 1, 1, 0, 0, 75}));
    testrun(1672531200 + 90 * 60 ==
            ov_time_to_epoch((ov_time){2023, 1, 1, 0, 90, 0}));

    // the current timestamp matches the system clock
    uint64_t now = (uint64_t)time(NULL);
    uint64_t epoch = ov_time_to_epoch(ov_timestamp_create());
    testrun(epoch + 2 >= now);
    testrun(epoch <= now + 2);

    // round trip through the string format
    testrun(1672531199 == ov_time_to_epoch(ov_timestamp_from_string(
                              "2022-12-31T23:59:59Z")));

    // invalid input
    testrun(0 == ov_time_to_epoch((ov_time){0}));
    testrun(0 == ov_time_to_epoch(ov_timestamp_from_string("invalid")));
    testrun(0 == ov_time_to_epoch((ov_time){2023, 0, 1, 0, 0, 0}));
    testrun(0 == ov_time_to_epoch((ov_time){2023, 1, 0, 0, 0, 0}));
    testrun(0 == ov_time_to_epoch((ov_time){1969, 12, 31, 23, 59, 59}));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_timestamp_fields(void) {

    uint16_t year = 0;
    uint8_t month = 0, day = 0, hour = 0, minute = 0, second = 0;

#define PARSE(string)                                                          \
    ov_timestamp_parse(string, &year, &month, &day, &hour, &minute, &second)

    testrun(PARSE("2017-11-20T14:57:01Z"));
    testrun(2017 == year);
    testrun(11 == month);
    testrun(20 == day);
    testrun(14 == hour);
    testrun(57 == minute);
    testrun(1 == second);

    testrun(PARSE("0000-01-01T00:00:00Z"));
    testrun(PARSE("9999-12-31T23:59:59Z"));
    testrun(PARSE("2016-12-31T23:59:60Z")); // leap second
    testrun(PARSE("2024-02-29T00:00:00Z"));
    testrun(PARSE("2000-02-29T00:00:00Z"));

    /* Digits in range only: not whatever strtoll reads in 2 characters is
     * a field. */

    const char *invalid[] = {
        "2017-99-99T99:99:99Z", "2017-13-01T00:00:00Z", "2017-00-01T00:00:00Z",
        "2017-01-00T00:00:00Z", "2017-01-32T00:00:00Z", "2017-04-31T00:00:00Z",
        "2023-02-29T00:00:00Z", "1900-02-29T00:00:00Z", "2017-02-30T00:00:00Z",
        "2017-01-01T24:00:00Z", "2017-01-01T00:60:00Z", "2017-01-01T00:00:61Z",
        "2017-+1-01T00:00:00Z", "2017- 1-01T00:00:00Z", "2017-01--1T00:00:00Z",
        "2017-01-01T+1:00:00Z", "2017-01-01T00: 1:00Z", "2017-01-01T00:00:+1Z",
        "+017-01-01T00:00:00Z", " 017-01-01T00:00:00Z", "2017-01-01t00:00:00Z",
        "2017-01-01T00:00:00z", "2017/01/01T00:00:00Z", "2017-01-01T00-00-00Z",
        "2017-01-01T00:00:00",  "2017-01-01T00:00:00ZZ", "",
        "0x17-01-01T00:00:00Z"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        /* Nothing is written if the timestamp is invalid: the fields in
         * front of the invalid one were. */

        year = 7;
        month = day = hour = minute = second = 7;

        if (PARSE(invalid[i])) {
            fprintf(stderr, "parsed %s\n", invalid[i]);
            testrun(false);
        }

        testrun(7 == year);
        testrun(7 == month);
        testrun(7 == day);
        testrun(7 == hour);
        testrun(7 == minute);
        testrun(7 == second);

        // ... and so there is no time and no epoch of it
        ov_time time = ov_timestamp_from_string(invalid[i]);
        testrun(0 == time.year);
        testrun(0 == time.month);
        testrun(0 == time.day);
        testrun(0 == ov_time_to_epoch(time));
    }

#undef PARSE

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_time_to_string_limits(void) {

    char buffer[64] = {0};

    /* A time gmtime has no year for: refused, no NULL to strftime. */

    testrun(!ov_time_to_string(buffer, sizeof(buffer), UINT64_MAX, SEC));
    testrun(!ov_time_to_string(buffer, sizeof(buffer), INT64_MAX, SEC));

    testrun(ov_time_to_string(buffer, sizeof(buffer), 1672531199, SEC));
    testrun(0 == strcmp(buffer, "2022-12-31T23:59:59Z"));

    testrun(ov_time_to_string(buffer, sizeof(buffer),
                              1672531199ULL * 1000 * 1000 + 42, USEC));
    testrun(0 == strcmp(buffer, "2022-12-31T23:59:59.000042Z"));

    // 27 characters and the terminator
    testrun(ov_time_to_string(buffer, 28, 1672531199ULL * 1000 * 1000, USEC));
    testrun(27 == strlen(buffer));

    // a truncated string is a failure
    for (size_t size = 1; size < 28; size++) {
        testrun(!ov_time_to_string(buffer, size, 1672531199ULL * 1000 * 1000,
                                   USEC));
    }

    for (size_t size = 1; size < 21; size++) {
        testrun(!ov_time_to_string(buffer, size, 1672531199, SEC));
    }

    testrun(ov_time_to_string(buffer, 21, 1672531199, SEC));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_days_and_timeouts(void) {

    /* The day has to be one of its month. */

    char *string = ov_timestamp_from_data(2017, 2, 31, 0, 0, 0);
    testrun(NULL == string);

    testrun(NULL == ov_timestamp_from_data(2017, 2, 29, 0, 0, 0));
    testrun(NULL == ov_timestamp_from_data(1900, 2, 29, 0, 0, 0));
    testrun(NULL == ov_timestamp_from_data(2017, 4, 31, 0, 0, 0));
    testrun(NULL == ov_timestamp_from_data(2017, 11, 31, 0, 0, 0));

    string = ov_timestamp_from_data(2016, 2, 29, 23, 59, 59);
    testrun(string);
    testrun(0 == strcmp("2016-02-29T23:59:59Z", string));
    string = ov_data_pointer_free(string);

    string = ov_timestamp_from_data(2000, 2, 29, 0, 0, 0);
    testrun(string);
    string = ov_data_pointer_free(string);

    string = ov_timestamp_from_data(2017, 12, 31, 0, 0, 0);
    testrun(string);
    testrun(0 == strcmp("2017-12-31T00:00:00Z", string));
    string = ov_data_pointer_free(string);

    /* A timeout which never ends is no time of the past. */

    uint64_t now = ov_time_get_current_time_usecs();

    testrun(UINT64_MAX == ov_time_get_abs_timeout_usec(UINT64_MAX));
    testrun(UINT64_MAX == ov_time_get_abs_timeout_usec(UINT64_MAX - 10));
    testrun(now <= ov_time_get_abs_timeout_usec(0));
    testrun(now + 1000 <= ov_time_get_abs_timeout_usec(1000));

    /* The time is not 0 and does not run backwards. (A clock which fails
     * gave 0 once - that case is run by scripts/fault_inject.py.) */

    uint64_t last = ov_time_get_current_time_usecs();
    testrun(0 < last);

    for (size_t i = 0; i < 1000; i++) {

        uint64_t next = ov_time_get_current_time_usecs();
        testrun(last <= next);
        last = next;
    }
    testrun(now + 60000000 > ov_time_get_abs_timeout_usec(1000));

    /* Fractions are written behind the seconds, within the buffer. */

    char buffer[27] = {0};

    testrun(ov_time_write_to(TIME_SCOPE_MICROSECOND, buffer, sizeof(buffer)));
    testrun(26 == strlen(buffer));
    testrun('.' == buffer[19]);

    memset(buffer, 0, sizeof(buffer));
    testrun(ov_time_write_to(TIME_SCOPE_MILLISECOND, buffer, 24));
    testrun(23 == strlen(buffer));
    testrun('.' == buffer[19]);

    testrun(!ov_time_write_to(TIME_SCOPE_MILLISECOND, buffer, 23));
    testrun(!ov_time_write_to(TIME_SCOPE_MICROSECOND, buffer, 26));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_date_and_time_fields(void) {

    /* A timestamp from fields: each field within its range, the day
     * within its month. */

    char *stamp = ov_timestamp_from_data(2024, 2, 29, 23, 59, 59);
    testrun(stamp);
    testrun(0 == strcmp(stamp, "2024-02-29T23:59:59Z"));
    free(stamp);

    stamp = ov_timestamp_from_data(1, 1, 1, 0, 0, 0);
    testrun(stamp);
    testrun(0 == strcmp(stamp, "0001-01-01T00:00:00Z"));
    free(stamp);

    testrun(NULL == ov_timestamp_from_data(2024, 2, 29, 24, 59, 59));
    testrun(NULL == ov_timestamp_from_data(2024, 2, 29, 23, 60, 59));
    // a leap second, as it is parsed
    char *leap = ov_timestamp_from_data(2024, 2, 29, 23, 59, 60);
    testrun(leap && (0 == strcmp("2024-02-29T23:59:60Z", leap)));
    free(leap);
    testrun(NULL == ov_timestamp_from_data(2024, 2, 29, 23, 59, 61));
    testrun(NULL == ov_timestamp_from_data(2024, 13, 1, 0, 0, 0));
    testrun(NULL == ov_timestamp_from_data(2024, 0, 1, 0, 0, 0));
    testrun(NULL == ov_timestamp_from_data(2024, 1, 0, 0, 0, 0));
    testrun(NULL == ov_timestamp_from_data(2024, 1, 32, 0, 0, 0));
    testrun(NULL == ov_timestamp_from_data(2024, 4, 31, 0, 0, 0));
    testrun(NULL == ov_timestamp_from_data(2024, 2, 30, 0, 0, 0));
    // leap years: each 4th, but not each 100th, but each 400th
    testrun(NULL == ov_timestamp_from_data(2023, 2, 29, 0, 0, 0));
    testrun(NULL == ov_timestamp_from_data(1900, 2, 29, 0, 0, 0));
    stamp = ov_timestamp_from_data(2000, 2, 29, 0, 0, 0);
    testrun(stamp);
    free(stamp);
    stamp = ov_timestamp_from_data(2023, 2, 28, 0, 0, 0);
    testrun(stamp);
    free(stamp);

    /* ... and the same rules for a timestamp read. Nothing is written
     * for a timestamp which is none. */

    uint16_t year = 1;
    uint8_t month = 2;
    uint8_t day = 3;
    uint8_t hour = 4;
    uint8_t minute = 5;
    uint8_t second = 6;

    testrun(ov_timestamp_parse("2000-02-29T23:59:60Z", &year, &month, &day,
                               &hour, &minute, &second));
    testrun(2000 == year);
    testrun(2 == month);
    testrun(29 == day);
    testrun(23 == hour);
    testrun(59 == minute);
    testrun(60 == second);

    const char *refused[] = {"1900-02-29T00:00:00Z", "2023-02-29T00:00:00Z",
                             "2024-02-30T00:00:00Z", "2024-04-31T00:00:00Z",
                             "2024-00-01T00:00:00Z", "2024-13-01T00:00:00Z",
                             "2024-01-00T00:00:00Z", "2024-01-32T00:00:00Z",
                             "2024-01-01T24:00:00Z", "2024-01-01T00:60:00Z",
                             "2024-01-01T00:00:61Z", "2024-01-01 00:00:00Z",
                             "2024-01-01T00:00:00",  "2024-01-01T00:00:00ZZ",
                             "2024-01-01T00:00:0aZ", "2024/01/01T00:00:00Z"};

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {

        testrun(!ov_timestamp_parse(refused[i], &year, &month, &day, &hour,
                                    &minute, &second));
        testrun(2000 == year);
        testrun(2 == month);
        testrun(29 == day);
        testrun(23 == hour);
        testrun(59 == minute);
        testrun(60 == second);
    }

    testrun(ov_timestamp_parse("1904-02-29T00:00:00Z", &year, &month, &day,
                               &hour, &minute, &second));
    testrun(1904 == year);
    testrun(0 == second);

    /* A time as string: the unit decides, an unknown unit is refused. */

    char buffer[40] = {0};
    testrun(ov_time_to_string(buffer, sizeof(buffer), 86400 + 61, SEC));
    testrun(0 == strcmp(buffer, "1970-01-02T00:01:01Z"));
    testrun(ov_time_to_string(buffer, sizeof(buffer),
                              (86400 + 61) * 1000000ull + 42, USEC));
    testrun(0 == strcmp(buffer, "1970-01-02T00:01:01.000042Z"));
    testrun(!ov_time_to_string(buffer, sizeof(buffer), 1, 0));
    testrun(!ov_time_to_string(buffer, sizeof(buffer), 1, (ov_time_unit)3));
    testrun(!ov_time_to_string(NULL, sizeof(buffer), 1, SEC));
    testrun(!ov_time_to_string(buffer, 0, 1, USEC));
    // too small for the string: refused, not truncated
    testrun(!ov_time_to_string(buffer, 27, 1, USEC));
    testrun(ov_time_to_string(buffer, 28, 1, USEC));
    testrun(0 == strcmp(buffer, "1970-01-01T00:00:00.000001Z"));
    testrun(!ov_time_to_string(buffer, 20, 1, SEC));
    testrun(ov_time_to_string(buffer, 21, 1, SEC));
    testrun(0 == strcmp(buffer, "1970-01-01T00:00:01Z"));

    // a time which is no time is the epoch for strftime
    struct timeval tv = {.tv_sec = 86400};
    struct tm tm = {0};
    struct tm *utc = utc_of(&tv, &tm);
    testrun(utc == &tm);
    testrun(70 == utc->tm_year);
    testrun(2 == utc->tm_mday);
    testrun(0 == utc->tm_mon);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_time", test_ov_timestamp, test_ov_timestamp_write_to,
            test_ov_timestamp_parse, test_ov_timestamp_from_data,
            test_ov_time_string, test_ov_time_write_to, test_ov_time_to_string,
            test_ov_time_to_epoch, check_timestamp_fields,
            check_time_to_string_limits, check_days_and_timeouts,
            check_date_and_time_fields);
