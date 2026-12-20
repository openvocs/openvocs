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
        @file           ov_imf_test.c
        @author         Markus Toepfer

        @date           2019-07-19

        @ingroup        ov_base

        @brief          Unit tests of


        ------------------------------------------------------------------------
*/
#include "ov_imf.c"
#include "../../include/ov_time.h"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_imf_write_timestamp(void) {

    size_t size = 1000;
    char buffer[size];
    memset(buffer, 0, size);

    char *next = NULL;

    testrun(!ov_imf_write_timestamp(NULL, 0, NULL));
    testrun(!ov_imf_write_timestamp(buffer, 0, NULL));
    testrun(!ov_imf_write_timestamp(NULL, 30, NULL));
    testrun(!ov_imf_write_timestamp(buffer, 29, NULL));

    struct timeval tv;
    testrun(0 == gettimeofday(&tv, NULL));
    struct tm *current = gmtime(&tv.tv_sec);

    testrun(ov_imf_write_timestamp(buffer, 30, &next));
    struct tm value = ov_imf_timestamp_to_tm(buffer, 30, NULL);
    testrun(next == buffer + 29);

    /*
    ov_log_debug("current %i %i %i %i %i %i \n",
            current->tm_mday,
            current->tm_mon,
            current->tm_year,
            current->tm_hour,
            current->tm_min,
            current->tm_sec);

    ov_log_debug("value %i %i %i %i %i %i",
            value.tm_mday,
            value.tm_mon,
            value.tm_year,
            value.tm_hour,
            value.tm_min,
            value.tm_sec);
    */

    testrun(current->tm_mday == value.tm_mday);
    testrun(current->tm_mon == value.tm_mon);
    testrun(current->tm_year == value.tm_year);
    testrun(current->tm_hour == value.tm_hour);
    testrun(current->tm_min == value.tm_min);
    if (current->tm_sec != value.tm_sec)
        testrun(current->tm_sec == value.tm_sec - 1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_imf_timestamp_to_tm(void) {

    struct tm empty = {0};
    size_t size = 1000;
    char buffer[size];
    memset(buffer, 0, size);

    struct timeval tv;
    testrun(0 == gettimeofday(&tv, NULL));
    struct tm *current = gmtime(&tv.tv_sec);

    testrun(ov_imf_write_timestamp(buffer, 30, NULL));

    struct tm value = ov_imf_timestamp_to_tm(buffer, 30, NULL);

    testrun(current->tm_mday == value.tm_mday);
    testrun(current->tm_mon == value.tm_mon);
    testrun(current->tm_year == value.tm_year);
    testrun(current->tm_hour == value.tm_hour);
    testrun(current->tm_min == value.tm_min);
    testrun(current->tm_wday == value.tm_wday);
    if (current->tm_sec != value.tm_sec)
        testrun(current->tm_sec == value.tm_sec - 1);

    value = ov_imf_timestamp_to_tm(NULL, 0, NULL);
    testrun(0 == memcmp(&value, &empty, sizeof(struct tm)));

    value = ov_imf_timestamp_to_tm(buffer, 0, NULL);
    testrun(0 == memcmp(&value, &empty, sizeof(struct tm)));

    value = ov_imf_timestamp_to_tm(NULL, 28, NULL);
    testrun(0 == memcmp(&value, &empty, sizeof(struct tm)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_imf_tm_to_timestamp(void) {

    size_t size = 1000;
    char buffer[size];
    memset(buffer, 0, size);

    char *next = NULL;

    struct timeval tv;
    testrun(0 == gettimeofday(&tv, NULL));
    struct tm *current = gmtime(&tv.tv_sec);

    testrun(!ov_imf_tm_to_timestamp(NULL, NULL, 0, NULL, NULL));
    testrun(!ov_imf_tm_to_timestamp(current, buffer, 0, NULL, NULL));
    testrun(!ov_imf_tm_to_timestamp(current, NULL, 30, NULL, NULL));
    testrun(!ov_imf_tm_to_timestamp(current, buffer, 29, NULL, NULL));
    testrun(!ov_imf_tm_to_timestamp(NULL, buffer, 30, NULL, NULL));

    testrun(ov_imf_tm_to_timestamp(current, buffer, 30, &next, NULL));
    struct tm value = ov_imf_timestamp_to_tm(buffer, 30, NULL);
    testrun(next == buffer + 29);

    testrun(current->tm_mday == value.tm_mday);
    testrun(current->tm_mon == value.tm_mon);
    testrun(current->tm_year == value.tm_year);
    testrun(current->tm_hour == value.tm_hour);
    testrun(current->tm_min == value.tm_min);
    if (current->tm_sec != value.tm_sec)
        testrun(current->tm_sec == value.tm_sec - 1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool tm_is_empty(struct tm value) {

    struct tm empty = {0};

    return (value.tm_mday == empty.tm_mday) && (value.tm_mon == 0) &&
           (value.tm_year == 0) && (value.tm_hour == 0) &&
           (value.tm_min == 0) && (value.tm_sec == 0) && (value.tm_wday == 0);
}

/*----------------------------------------------------------------------------*/

/*  Parse a copy of the string in a buffer of exactly its size, without
 *  terminating zero: some read behind it is found by the sanitizer. */
static struct tm parse_exact(const char *string, size_t *consumed) {

    size_t len = strlen(string);
    char *copy = malloc(len);
    memcpy(copy, string, len);

    char *next = NULL;

    struct tm value = ov_imf_timestamp_to_tm(copy, len, &next);

    if (consumed)
        *consumed = next ? (size_t)(next - copy) : 0;

    free(copy);
    return value;
}

/*----------------------------------------------------------------------------*/

int test_regression_timestamp_to_tm_size(void) {

    size_t consumed = 0;

    /* The date of the RFC has 29 bytes */

    const char *date = "Sun, 06 Nov 1994 08:49:37 GMT";
    testrun(29 == strlen(date));

    struct tm value = parse_exact(date, &consumed);
    testrun(29 == consumed);
    testrun(0 == value.tm_wday);
    testrun(6 == value.tm_mday);
    testrun(10 == value.tm_mon);
    testrun(94 == value.tm_year);
    testrun(8 == value.tm_hour);
    testrun(49 == value.tm_min);
    testrun(37 == value.tm_sec);

    value = ov_imf_timestamp_to_tm(date, 28, NULL);
    testrun(tm_is_empty(value));

    /* something follows */

    value = parse_exact("Sun, 06 Nov 1994 08:49:37 GMT\r\nServer: x", &consumed);
    testrun(29 == consumed);
    testrun(6 == value.tm_mday);

    /* size is honoured: nothing is read behind it */

    char spaces[30];
    memset(spaces, ' ', sizeof(spaces));
    memcpy(spaces, "Sun,", 4);

    char *copy = malloc(sizeof(spaces));
    memcpy(copy, spaces, sizeof(spaces));
    value = ov_imf_timestamp_to_tm(copy, sizeof(spaces), NULL);
    testrun(tm_is_empty(value));
    free(copy);

    testrun(tm_is_empty(parse_exact("Sun, 06 Nov 1994 08:49:37     ", NULL)));
    testrun(tm_is_empty(parse_exact("Sun, 06 Nov 1994 08:49:37   GM", NULL)));
    testrun(tm_is_empty(parse_exact("Sun, 06 Nov 1994              ", NULL)));
    testrun(tm_is_empty(parse_exact("Sun, 06                    Nov", NULL)));
    testrun(tm_is_empty(parse_exact("Sun, 0000000000000000000000000", NULL)));
    testrun(tm_is_empty(parse_exact("Sun, 06 Nov 199400000000000000", NULL)));
    testrun(tm_is_empty(parse_exact("Sun,                        06", NULL)));
    testrun(tm_is_empty(parse_exact("Sun,\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r",
                                    NULL)));

    /* the full date is within the buffer, but not within size */

    const char *padded = "Sun,    06 Nov 1994 08:49:37 GMT";
    value = ov_imf_timestamp_to_tm(padded, 29, NULL);
    testrun(tm_is_empty(value));
    value = ov_imf_timestamp_to_tm(padded, strlen(padded), NULL);
    testrun(6 == value.tm_mday);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_timestamp_to_tm_folding(void) {

    size_t consumed = 0;

    /* CRLF followed by SP or HTAB is folding white space */

    struct tm value =
        parse_exact("Sun,\r\n 06 Nov 1994 08:49:37 GMT", &consumed);
    testrun(6 == value.tm_mday);
    testrun(94 == value.tm_year);
    testrun(31 == consumed);

    value = parse_exact("Sun,   \r\n\t06\r\n Nov\r\n 1994 \r\n 08:49:37\r\n GMT",
                        NULL);
    testrun(6 == value.tm_mday);
    testrun(10 == value.tm_mon);
    testrun(94 == value.tm_year);
    testrun(8 == value.tm_hour);
    testrun(37 == value.tm_sec);

    value = parse_exact("Sun,06 Nov 1994 08:49:37 GMT ", NULL);
    testrun(6 == value.tm_mday);

    /* CRLF followed by anything else ends the line */

    testrun(tm_is_empty(parse_exact("Sun,   \r\nX06 Nov 1994 08:49:37 GMT ",
                                    NULL)));
    testrun(tm_is_empty(parse_exact("Sun, \r\n06 Nov 1994 08:49:37 GMT ",
                                    NULL)));
    testrun(tm_is_empty(parse_exact("Sun, 06\r\nNov 1994 08:49:37 GMT  ",
                                    NULL)));
    testrun(tm_is_empty(parse_exact("Sun, 06 Nov 1994 08:49:37\r\nGMT  ",
                                    NULL)));

    /* white space between the fields is not optional */

    testrun(tm_is_empty(parse_exact("Sun, 06Nov 1994 08:49:37 GMT  ", NULL)));
    testrun(tm_is_empty(parse_exact("Sun, 06 Nov1994 08:49:37 GMT  ", NULL)));
    testrun(tm_is_empty(parse_exact("Sun, 06 Nov 199408:49:37 GMT  ", NULL)));
    testrun(tm_is_empty(parse_exact("Sun, 06 Nov 1994 08:49:37GMT  ", NULL)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_timestamp_to_tm_ranges(void) {

    struct tm value = parse_exact("Fri, 31 Dec 9999 23:59:60 GMT", NULL);
    testrun(5 == value.tm_wday);
    testrun(31 == value.tm_mday);
    testrun(11 == value.tm_mon);
    testrun(9999 - 1900 == value.tm_year);
    testrun(23 == value.tm_hour);
    testrun(59 == value.tm_min);
    testrun(60 == value.tm_sec);

    value = parse_exact("mon, 1 jan 1900 00:00:00 GMT ", NULL);
    testrun(1 == value.tm_wday);
    testrun(1 == value.tm_mday);
    testrun(0 == value.tm_mon);
    testrun(0 == value.tm_year);

    const char *invalid[] = {
        "Sun, 06 Nov 1994 99:-1:77 GMT ", "Sun, 06 Nov 1994 24:00:00 GMT",
        "Sun, 06 Nov 1994 08:60:00 GMT",  "Sun, 06 Nov 1994 08:49:61 GMT",
        "Sun, 06 Nov 1994 -8:49:37 GMT",  "Sun, 06 Nov 1994 08:-9:37 GMT",
        "Sun, 06 Nov 1994 08:49:-7 GMT",  "Sun, 06 Nov 1994 +8:49:37 GMT",
        "Sun, 06 Nov 1994 8:49:37 GMT ",  "Sun, 06 Nov 1994 008:49:37 GMT",
        "Sun, 06 Nov 1994 08:49:370 GMT", "Sun, 06 Nov 1994 08:49 GMT   ",
        "Sun, 00 Nov 1994 08:49:37 GMT",  "Sun, 32 Nov 1994 08:49:37 GMT",
        "Sun, -6 Nov 1994 08:49:37 GMT",  "Sun, 006 Nov 1994 08:49:37 GMT",
        "Sun, 06 Nov 1899 08:49:37 GMT",  "Sun, 06 Nov -994 08:49:37 GMT",
        "Sun, 06 Nov 994 08:49:37 GMT ",  "Sun, 06 Nov 19940 08:49:37 GMT",
        "Sun, 06 Nov   94 08:49:37 GMT",  "Sun, 06 Xyz 1994 08:49:37 GMT",
        "Xyz, 06 Nov 1994 08:49:37 GMT",  "Sun  06 Nov 1994 08:49:37 GMT",
        "Sunday, 06 Nov 1994 08:49:37 GMT", "Sun, 06 Nov 1994 08:49:37 UTC",
        "Sun, 06 Nov 1994 08:49:37 gmt",  "Sun, 06 Nov 1994 08.49.37 GMT",
        "Sun, Nov 06 1994 08:49:37 GMT",  "                             ",
        // no such day
        "Sat, 31 Feb 2024 08:49:37 GMT",  "Thu, 29 Feb 2023 08:49:37 GMT",
        "Thu, 29 Feb 1900 08:49:37 GMT",  "Mon, 31 Apr 2024 08:49:37 GMT",
        "Sun, 31 Nov 1994 08:49:37 GMT",
        // another day of the week
        "Mon, 06 Nov 1994 08:49:37 GMT",  "Sat, 31 Dec 9999 23:59:59 GMT",
    };

    // the last day of February, in leap years and others
    value = parse_exact("Thu, 29 Feb 2024 00:00:00 GMT", NULL);
    testrun(29 == value.tm_mday);
    testrun(4 == value.tm_wday);
    value = parse_exact("Tue, 29 Feb 2000 00:00:00 GMT", NULL);
    testrun(29 == value.tm_mday);
    value = parse_exact("Wed, 28 Feb 1900 00:00:00 GMT", NULL);
    testrun(28 == value.tm_mday);
    value = parse_exact("Thu, 01 Jan 1970 00:00:00 GMT", NULL);
    testrun(4 == value.tm_wday);

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        size_t consumed = 1;
        value = parse_exact(invalid[i], &consumed);

        if (!tm_is_empty(value) || (0 != consumed)) {
            testrun_log("accepted: %s", invalid[i]);
            testrun(false);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_tm_to_timestamp_ranges(void) {

    char buffer[100] = {0};
    char *next = NULL;

    struct tm valid = {.tm_wday = 0,
                       .tm_mday = 6,
                       .tm_mon = 10,
                       .tm_year = 94,
                       .tm_hour = 8,
                       .tm_min = 49,
                       .tm_sec = 37};

    testrun(ov_imf_tm_to_timestamp(&valid, buffer, 30, &next, NULL));
    testrun(0 == strcmp(buffer, "Sun, 06 Nov 1994 08:49:37 GMT"));
    testrun(next == buffer + 29);

    /* the names are read out of arrays */

    struct tm source = valid;

    source.tm_wday = 7;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source.tm_wday = -1;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source.tm_wday = 7000000;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source = valid;

    source.tm_mon = 12;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source.tm_mon = -1;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source = valid;

    source.tm_mday = 0;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source.tm_mday = 32;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source = valid;

    source.tm_year = 10000 - 1900;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source.tm_year = -1901;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source = valid;

    source.tm_hour = 24;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source.tm_hour = -1;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source = valid;

    source.tm_min = 60;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source = valid;

    source.tm_sec = 61;
    testrun(!ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    source.tm_sec = 60;
    testrun(ov_imf_tm_to_timestamp(&source, buffer, 100, &next, NULL));
    testrun(0 == strcmp(buffer, "Sun, 06 Nov 1994 08:49:60 GMT"));

    /* some zone which does not fit: no next behind the buffer */

    next = NULL;
    testrun(!ov_imf_tm_to_timestamp(&valid, buffer, 30, &next, "+0100"));
    testrun(NULL == next);

    testrun(ov_imf_tm_to_timestamp(&valid, buffer, 32, &next, "+0100"));
    testrun(0 == strcmp(buffer, "Sun, 06 Nov 1994 08:49:37 +0100"));
    testrun(next == buffer + 31);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_imf_write_timestamp);
    testrun_test(test_ov_imf_timestamp_to_tm);
    testrun_test(test_ov_imf_tm_to_timestamp);
    testrun_test(test_regression_timestamp_to_tm_size);
    testrun_test(test_regression_timestamp_to_tm_folding);
    testrun_test(test_regression_timestamp_to_tm_ranges);
    testrun_test(test_regression_tm_to_timestamp_ranges);


    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
