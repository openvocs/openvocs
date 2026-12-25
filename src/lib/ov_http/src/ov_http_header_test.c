/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_http_header_test.c
        @author         Markus Töpfer

        @date           2020-12-10

        Unit tests for ov_http_header.c.

        ------------------------------------------------------------------------
*/
#include "ov_http_header.c"
#include <ov_test/testrun.h>

int test_ov_http_pointer_parse_version(void) {

    ov_http_version ver = {0};
    char *buf = "HTTP/1.1";
    size_t len = strlen(buf);

    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version(NULL, 0, NULL));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, NULL));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version(NULL, len, &ver));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_version((uint8_t *)buf, 0, &ver));

    for (size_t i = 0; i < len; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_version((uint8_t *)buf, i, &ver));
    }

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));
    testrun(1 == ver.major);
    testrun(1 == ver.minor);

    // RFC 9112 Section 2.3: HTTP-name is case-sensitive "HTTP/"
    buf = "http/2.1";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));

    buf = "HTTP/2.1";
    len = strlen(buf);

    for (size_t i = 0; i < len; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_version((uint8_t *)buf, i, &ver));
    }

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));
    testrun(2 == ver.major);
    testrun(1 == ver.minor);

    buf = "HTTP/3.763 whatever";
    len = strlen(buf);

    for (size_t i = 0; i < 8; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_version((uint8_t *)buf, i, &ver));
    }

    for (size_t i = 8; i < len; i++) {
        testrun(OV_HTTP_PARSER_SUCCESS ==
                ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));
        testrun(3 == ver.major);
        testrun(7 == ver.minor);
    }

    buf = "HTTP/10.763 whatever";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));

    buf = "HTTP/1:763 whatever";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));

    buf = "HTTP/ 1.1";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));

    buf = "HTTP1.1";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));

    buf = "HTTQ/1.1";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));

    buf = "x";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));

    // Leading whitespace before HTTP-Version is rejected (RFC 9112)
    buf = " HTTP/1.1";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));

    buf = "\nHTTP/1.1";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));

    buf = "\tHTTP/1.1";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));

    buf = " \t \t HTTP/1.1";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_version((uint8_t *)buf, len, &ver));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_pointer_parse_status_line(void) {

    ov_http_status line = {0};
    ov_http_version version = {0};
    // 01234567890123
    char *buf = "HTTP/1.1 200 OK\r\n";
    size_t len = strlen(buf);

    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_status_line(NULL, 0, NULL, NULL, NULL));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_status_line(
                                        (uint8_t *)buf, len, NULL, NULL, NULL));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_status_line(
                                        NULL, len, &line, &version, NULL));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_status_line((uint8_t *)buf, len, &line, NULL,
                                              NULL));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_status_line((uint8_t *)buf, 0, &line,
                                              &version, NULL));

    // the line is complete with its whole lineend only: with 16 of the 17
    // bytes given the byte behind them was read and SUCCESS returned
    for (size_t i = 0; i < len; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_status_line((uint8_t *)buf, len, &line,
                                              &version, NULL));
    testrun(1 == version.major);
    testrun(1 == version.minor);
    testrun(200 == line.code);
    testrun(0 == strncmp("OK", (char *)line.phrase.start, line.phrase.length));

    buf = "HTTP/5.6 201 abc\r\nsomething";
    len = strlen(buf);

    for (size_t i = 0; i < 18; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    for (size_t i = 18; i < len; i++) {
        testrun(OV_HTTP_PARSER_SUCCESS ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_status_line((uint8_t *)buf, len, &line,
                                              &version, NULL));
    testrun(5 == version.major);
    testrun(6 == version.minor);
    testrun(201 == line.code);
    testrun(0 == strncmp("abc", (char *)line.phrase.start, line.phrase.length));

    // 01234567890123457-8-
    buf = "HTTP/5.6 201 abc\r\n";
    len = strlen(buf);

    for (size_t i = 0; i < 18; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    for (size_t i = 18; i < len; i++) {
        testrun(OV_HTTP_PARSER_SUCCESS ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_status_line((uint8_t *)buf, len, &line,
                                              &version, NULL));
    testrun(5 == version.major);
    testrun(6 == version.minor);
    testrun(201 == line.code);
    testrun(0 == strncmp("abc", (char *)line.phrase.start, line.phrase.length));

    // space after version
    buf = "HTTP/5.6201 abc\r";
    len = strlen(buf);

    for (size_t i = 0; i < 9; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    for (size_t i = 9; i < len; i++) {
        testrun(OV_HTTP_PARSER_ERROR ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    // 2 digit code
    buf = "HTTP/5.6 21 abc\r";
    len = strlen(buf);

    for (size_t i = 0; i < 12; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    for (size_t i = 12; i < len; i++) {
        testrun(OV_HTTP_PARSER_ERROR ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    // 4 digit code
    buf = "HTTP/5.6 1234 abc\r";
    len = strlen(buf);

    for (size_t i = 0; i < 13; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    for (size_t i = 13; i < len; i++) {
        testrun(OV_HTTP_PARSER_ERROR ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    // no reason
    buf = "HTTP/5.6 200 \r";
    len = strlen(buf);

    for (size_t i = 0; i < 14; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    for (size_t i = 14; i < len; i++) {
        testrun(OV_HTTP_PARSER_ERROR ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    // version error
    buf = "HTTP5.6 200 \r";
    len = strlen(buf);

    for (size_t i = 0; i < 5; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    for (size_t i = 5; i < len; i++) {
        testrun(OV_HTTP_PARSER_ERROR ==
                ov_http_pointer_parse_status_line((uint8_t *)buf, i, &line,
                                                  &version, NULL));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_pointer_parse_request_line(void) {

    ov_http_request line = {0};
    ov_http_version version = {0};
    // 012345678901234-5-
    char *buf = "GET / HTTP/1.1\r\n";
    size_t len = strlen(buf);

    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line(NULL, 0, NULL, NULL, 0, NULL));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, NULL, NULL,
                                               0, NULL));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_request_line(
                                        NULL, len, &line, NULL, 0, NULL));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line, NULL,
                                               0, NULL));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, 0, &line,
                                               &version, 0, NULL));

    for (size_t i = 0; i < 16; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_request_line((uint8_t *)buf, i, &line,
                                                   &version, 0, NULL));
    }

    for (size_t i = 16; i < len; i++) {
        testrun(OV_HTTP_PARSER_SUCCESS ==
                ov_http_pointer_parse_request_line((uint8_t *)buf, i, &line,
                                                   &version, 0, NULL));
    }

    // check method length
    for (size_t i = 1; i < 3; i++) {
        testrun(OV_HTTP_PARSER_ERROR ==
                ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                                   &version, i, NULL));
    }

    for (size_t i = 4; i < 10; i++) {

        testrun(OV_HTTP_PARSER_SUCCESS ==
                ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                                   &version, i, NULL));
    }

    buf = "whatever /wherever/subever HTTP/1.1\r\n";
    len = strlen(buf);

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));
    // method to long
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 4, NULL));

    // early lineend
    buf = "what\r\never /wherever/subever HTTP/1.1\r\n";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));

    // early lineend
    buf = "whatever /whe\r\nrever/subever HTTP/1.1\r\n";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));

    // early lineend
    buf = "what\r\never /wherever/subever HTTP\r\n/1.1\r\n";
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));

    buf = "whatever/wherever/subever HTTP/1.1\r\n";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));

    buf = "whatever /wherever/subeverHTTP/1.1\r\n";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));

    // invalid token in method
    buf = "what;ever /wherever/subever HTTP/1.1\r\n";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));

    // invalid uri
    buf = "whatever scheme:error\%path HTTP/1.1\r\n";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));

    // invalid version
    buf = "whatever /wherever/subever HTTP1.1\r\n";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_line_uri_limit(void) {

    /* the limit is OV_HTTP_MAX_URI_BYTES on each platform, not PATH_MAX */
    static char buf[OV_HTTP_MAX_URI_BYTES + 64] = {0};
    ov_http_request line = {0};
    ov_http_version version = {0};

    size_t uri_len = 5000; // beyond PATH_MAX of macOS and Linux
    memcpy(buf, "GET /", 5);
    memset(buf + 5, 'a', uri_len - 1);
    memcpy(buf + 4 + uri_len, " HTTP/1.1\r\n", 11);
    size_t len = 4 + uri_len + 11;

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));
    testrun(uri_len == line.uri.length);

    // exactly at the limit
    uri_len = OV_HTTP_MAX_URI_BYTES;
    memset(buf + 5, 'a', uri_len - 1);
    memcpy(buf + 4 + uri_len, " HTTP/1.1\r\n", 11);
    len = 4 + uri_len + 11;
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));

    // one beyond, complete and incomplete
    uri_len = OV_HTTP_MAX_URI_BYTES + 1;
    memset(buf + 5, 'a', uri_len - 1);
    memcpy(buf + 4 + uri_len, " HTTP/1.1\r\n", 11);
    len = 4 + uri_len + 11;
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, len, &line,
                                               &version, 0, NULL));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, 4 + uri_len,
                                               &line, &version, 0, NULL));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_request_line((uint8_t *)buf, 4 + uri_len - 1,
                                               &line, &version, 0, NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_pointer_parse_header_line(void) {

    ov_http_header line = {0};
    // 012345678901 2 3
    char *buf = "field:value\r\nnext";
    size_t len = strlen(buf);

    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_header_line(NULL, 0, NULL, 0, NULL));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_header_line(
                                        (uint8_t *)buf, len, NULL, 0, NULL));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_header_line(NULL, len, &line, 0, NULL));
    testrun(OV_HTTP_PARSER_PROGRESS == ov_http_pointer_parse_header_line(
                                           (uint8_t *)buf, 0, &line, 0, NULL));

    // A header line ends at CRLF (obs-fold is rejected per RFC 9112
    // Section 5.1)
    for (size_t i = 0; i < 13; i++) {
        testrun(OV_HTTP_PARSER_PROGRESS ==
                ov_http_pointer_parse_header_line((uint8_t *)buf, i, &line, 0,
                                                  NULL));
    }

    for (size_t i = 13; i < len; i++) {
        testrun(OV_HTTP_PARSER_SUCCESS ==
                ov_http_pointer_parse_header_line((uint8_t *)buf, i, &line, 0,
                                                  NULL));
    }

    uint8_t *next = NULL;

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)buf, len, &line, 0,
                                              &next));
    testrun(next == (uint8_t *)buf + 13);
    testrun(0 == strncmp("field", (char *)line.name.start, line.name.length));
    testrun(0 == strncmp("value", (char *)line.value.start, line.value.length));

    // OWS around field value is trimmed
    buf = "field:   \t   value   \t \r\nnext";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)buf, len, &line, 0,
                                              &next));
    testrun(next[0] == 'n');
    testrun(0 == strncmp("field", (char *)line.name.start, line.name.length));
    testrun(0 == strncmp("value", (char *)line.value.start, line.value.length));

    // Leading whitespace before field-name is rejected (RFC 9112 Section 5.1)
    buf = "\t field: value\r\nnext";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_header_line(
                                        (uint8_t *)buf, len, &line, 0, &next));

    // obs-fold is rejected (RFC 9112 Section 5.1)
    buf = "field: value\r\n 1\r\n 2\r\nnext";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_header_line(
                                        (uint8_t *)buf, len, &line, 0, &next));

    // error name
    buf = "fie{ld:value\r\nnext";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_PROGRESS == ov_http_pointer_parse_header_line(
                                           (uint8_t *)buf, 4, &line, 0, &next));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_header_line(
                                        (uint8_t *)buf, len, &line, 0, &next));

    // error value
    // 01234567890
    buf = "field:val{ue\r\nnext";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_PROGRESS == ov_http_pointer_parse_header_line(
                                           (uint8_t *)buf, 8, &line, 0, &next));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)buf, len, &line, 0,
                                              &next));

    buf = "field:val\rue\r\nnext";
    len = strlen(buf);
    testrun(OV_HTTP_PARSER_PROGRESS == ov_http_pointer_parse_header_line(
                                           (uint8_t *)buf, 8, &line, 0, &next));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_header_line(
                                        (uint8_t *)buf, len, &line, 0, &next));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_header_get(void) {

    ov_http_header array[10] = {0};
    const ov_http_header *a = array;

    // parse some headers

    char *buf = "x:0\r\n\r\n";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)buf, strlen(buf),
                                              &array[0], 0, NULL));

    buf = "y:2\r\n\r\n";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)buf, strlen(buf),
                                              &array[2], 0, NULL));

    buf = "xz:4\r\n\r\n";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)buf, strlen(buf),
                                              &array[4], 0, NULL));

    testrun(!ov_http_header_get(NULL, 0, NULL));

    testrun(!ov_http_header_get(a, 1, NULL));
    testrun(!ov_http_header_get(a, 0, "x"));
    testrun(!ov_http_header_get(a, 1, NULL));

    const ov_http_header *header = ov_http_header_get(a, 1, "x");
    testrun(header);
    testrun(header == &array[0]);
    testrun(!ov_http_header_get(a, 1, "y"));

    header = ov_http_header_get(a, 3, "y");
    testrun(header);
    testrun(header == &array[2]);
    testrun(!ov_http_header_get(a, 2, "y"));

    header = ov_http_header_get(a, 3, "Y");
    testrun(header);
    testrun(header == &array[2]);

    header = ov_http_header_get(a, 10, "xz");
    testrun(header);
    testrun(header == &array[4]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_header_get_next(void) {

    ov_http_header array[10] = {0};
    const ov_http_header *a = array;

    // parse some headers

    char *buf = "x:0\r\n\r\n";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)buf, strlen(buf),
                                              &array[0], 0, NULL));

    buf = "x:1\r\n\r\n";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)buf, strlen(buf),
                                              &array[1], 0, NULL));

    buf = "x:2\r\n\r\n";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)buf, strlen(buf),
                                              &array[2], 0, NULL));

    buf = "x:4\r\n\r\n";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)buf, strlen(buf),
                                              &array[4], 0, NULL));

    size_t i = 0;
    testrun(!ov_http_header_get_next(NULL, 0, 0, NULL));

    testrun(!ov_http_header_get_next(a, 1, &i, NULL));
    testrun(!ov_http_header_get_next(a, 0, &i, "x"));
    testrun(!ov_http_header_get_next(a, 1, &i, NULL));

    const ov_http_header *header = ov_http_header_get_next(a, 10, &i, "x");
    testrun(header);
    testrun(header == &array[0]);
    testrun(i == 1);

    header = ov_http_header_get_next(a, 10, &i, "x");
    testrun(header);
    testrun(header == &array[1]);
    testrun(i == 2);

    header = ov_http_header_get_next(a, 10, &i, "x");
    testrun(header);
    testrun(header == &array[2]);
    testrun(i == 3);

    header = ov_http_header_get_next(a, 10, &i, "x");
    testrun(header);
    testrun(header == &array[4]);
    testrun(i == 5);

    header = ov_http_header_get_next(a, 10, &i, "x");
    testrun(NULL == header);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_http_parser_state
regression_parse(ov_http_message *msg, const char *string, uint8_t **next) {

    if (!ov_buffer_set(msg->buffer, string, strlen(string)))
        return OV_HTTP_PARSER_ERROR;

    return ov_http_pointer_parse_message(msg, next);
}

/*----------------------------------------------------------------------------*/

static uint8_t *regression_exact(const char *string, size_t *length) {

    /* A copy on the heap of the bytes of the string only, without the
     * terminating 0: a read behind it is seen by the address sanitizer. */

    *length = strlen(string);
    uint8_t *out = malloc(*length);
    if (out)
        memcpy(out, string, *length);
    return out;
}

/*----------------------------------------------------------------------------*/

int test_regression_header_line_bounds(void) {

    ov_http_header line = {0};
    uint8_t *next = NULL;
    size_t len = 0;

    /* A complete header line at exact buffer end succeeds without reading
     * behind the buffer; obs-fold continuation lines are rejected. */

    uint8_t *exact = regression_exact("A: b\r\n", &len);
    testrun(exact);
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line(exact, len, &line, 0, &next));
    testrun(next == exact + len);
    free(exact);

    exact = regression_exact("A: b\r\n c\r\n", &len);
    testrun(exact);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_header_line(exact, len, &line, 0, &next));
    free(exact);

    exact = regression_exact("A: b\r\n c\r\nB", &len);
    testrun(exact);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_header_line(exact, len, &line, 0, &next));
    free(exact);

    /* The limit of a line is the one of its content, however much of its end
     * is there: "A: bb" are 5 bytes */

    const char *lines[] = {"A: bb", "A: bb\r", "A: bb\r\n"};

    for (size_t i = 0; i < 3; i++) {

        const ov_http_parser_state expect =
            (2 == i) ? OV_HTTP_PARSER_SUCCESS : OV_HTTP_PARSER_PROGRESS;

        exact = regression_exact(lines[i], &len);
        testrun(exact);
        testrun(expect ==
                ov_http_pointer_parse_header_line(exact, len, &line, 5, &next));
        testrun(OV_HTTP_PARSER_ERROR ==
                ov_http_pointer_parse_header_line(exact, len, &line, 4, &next));
        free(exact);
    }

    /* obs-fold split across chunks is rejected at header/message level too */

    const char *string = "A: bbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\r\n c";
    len = strlen(string);
    exact = regression_exact(string, &len);
    testrun(exact);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_header_line(exact, len, &line, 0, &next));
    free(exact);

    /* whitespace only in front of nothing is rejected immediately */

    exact = regression_exact(" \t ", &len);
    testrun(exact);
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_header_line(exact, len, &line, 0, &next));
    free(exact);

    exact = regression_exact("A: ", &len);
    testrun(exact);
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_header_line(exact, len, &line, 0, &next));
    free(exact);

    /* A value of whitespace only is an empty value: the length of it was
     * SIZE_MAX - 1 and the line an error. */

    string = "X-Empty: \t \r\nnext";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)string, strlen(string),
                                              &line, 0, &next));
    testrun(line.name.length == strlen("X-Empty"));
    testrun(line.value.length == 0);
    testrun(line.value.start != NULL);
    testrun(0 == strcmp((char *)next, "next"));

    string = "X-Empty:\r\nnext";
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header_line((uint8_t *)string, strlen(string),
                                              &line, 0, &next));
    testrun(line.value.length == 0);
    testrun(0 == strcmp((char *)next, "next"));

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(msg);

    testrun(OV_HTTP_PARSER_SUCCESS ==
            regression_parse(
                msg, "GET / HTTP/1.1\r\nX-Empty: \r\nHost: a\r\n\r\n", &next));
    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(msg->header[0].value.length == 0);
    testrun(msg->header[1].value.length == 1);
    testrun(NULL == msg->header[2].name.start);

    /* obs-fold in a full message is rejected (RFC 9112 Section 5.1) */
    testrun(OV_HTTP_PARSER_ERROR ==
            regression_parse(
                msg, "GET / HTTP/1.1\r\nA: b\r\n c\r\nHost: a\r\n\r\n", &next));

    /* A valid multi-header message never reads behind the buffer */

    string = "GET / HTTP/1.1\r\nA: b\r\nHost: a \r\n\r\n";
    len = strlen(string);

    for (size_t i = 1; i <= len; i++) {

        ov_buffer *buffer_exact = ov_buffer_create(i);
        testrun(buffer_exact);
        testrun(ov_buffer_set(buffer_exact, string, i));

        ov_buffer *keep = msg->buffer;
        msg->buffer = buffer_exact;

        next = NULL;
        ov_http_parser_state state = ov_http_pointer_parse_message(msg, &next);

        if (i < len) {
            testrun(OV_HTTP_PARSER_PROGRESS == state);
        } else {
            testrun(OV_HTTP_PARSER_SUCCESS == state);
            testrun(next == buffer_exact->start + len);
        }

        msg->buffer = keep;
        testrun(NULL == ov_buffer_free(buffer_exact));
    }

    testrun(NULL == ov_http_message_free(msg));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_startline_bounds(void) {

    ov_http_version version = {0};
    ov_http_status status = {0};
    ov_http_request request = {0};
    uint8_t *next = NULL;
    size_t len = 0;

    /* Leading whitespace before HTTP-Version, Status-Line, and Request-Line
     * is rejected immediately without reading behind the buffer. */

    const char *items[] = {"  HTTP/1.1", " ",         " \t ",
                           "\tHTTP/1.1", " HTTP/1.1", "   HT"};

    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {

        uint8_t *exact = regression_exact(items[i], &len);
        testrun(exact);

        testrun(OV_HTTP_PARSER_ERROR ==
                ov_http_pointer_parse_version(exact, len, &version));
        testrun(OV_HTTP_PARSER_ERROR ==
                ov_http_pointer_parse_status_line(exact, len, &status, &version,
                                                  &next));
        free(exact);
    }

    const char *bad_req = " GET /path HTTP/1.1\r\n";
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_request_line((const uint8_t *)bad_req,
                                               strlen(bad_req), &request,
                                               &version, 0, &next));

    /* each length of a valid status line and request line, in a buffer of
     * exactly that length */

    const char *string = "HTTP/1.1 200 OK\r\n";
    len = strlen(string);

    for (size_t i = 1; i <= len; i++) {

        uint8_t *exact = malloc(i);
        testrun(exact);
        memcpy(exact, string, i);

        ov_http_parser_state state = ov_http_pointer_parse_status_line(
            exact, i, &status, &version, &next);

        if (i < len) {
            testrun(OV_HTTP_PARSER_PROGRESS == state);
        } else {
            testrun(OV_HTTP_PARSER_SUCCESS == state);
            testrun(next == exact + len);
            testrun(200 == status.code);
        }

        free(exact);
    }

    string = "GET /path HTTP/1.1\r\n";
    len = strlen(string);

    for (size_t i = 1; i <= len; i++) {

        uint8_t *exact = malloc(i);
        testrun(exact);
        memcpy(exact, string, i);

        ov_http_parser_state state = ov_http_pointer_parse_request_line(
            exact, i, &request, &version, 0, &next);

        if (i < len) {
            testrun(OV_HTTP_PARSER_PROGRESS == state);
        } else {
            testrun(OV_HTTP_PARSER_SUCCESS == state);
            testrun(next == exact + len);
        }

        free(exact);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parse_header_clears_array(void) {

    /* An array which is used again (the message of a connection) kept
     * the headers of the message before behind the ones of the new
     * message: ov_http_header_get looks at each slot, and found them. */

    ov_http_header array[5] = {0};
    uint8_t *next = NULL;

    const char *one = "a: 1\r\nb: 2\r\nc: 3\r\nd: 4\r\n\r\n";
    const char *two = "x: 9\r\n\r\n";

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header((const uint8_t *)one, strlen(one),
                                         array, 5, 0, &next));
    testrun(next == (const uint8_t *)one + strlen(one));
    testrun(ov_http_header_get(array, 5, "a"));
    testrun(ov_http_header_get(array, 5, "d"));

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header((const uint8_t *)two, strlen(two),
                                         array, 5, 0, &next));
    testrun(next == (const uint8_t *)two + strlen(two));
    testrun(ov_http_header_get(array, 5, "x"));
    testrun(!ov_http_header_get(array, 5, "a"));
    testrun(!ov_http_header_get(array, 5, "b"));
    testrun(!ov_http_header_get(array, 5, "c"));
    testrun(!ov_http_header_get(array, 5, "d"));

    for (size_t i = 1; i < 5; i++) {
        testrun(NULL == array[i].name.start);
        testrun(NULL == array[i].value.start);
    }

    // ... and of one which is not complete yet
    const char *part = "y: 8\r\n";

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header((const uint8_t *)one, strlen(one),
                                         array, 5, 0, &next));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_header((const uint8_t *)part, strlen(part),
                                         array, 5, 0, &next));
    testrun(!ov_http_header_get(array, 5, "c"));
    testrun(!ov_http_header_get(array, 5, "d"));

    /* ... and of one which is refused: whoever looks at the array after
     * an error finds nothing of the message before, and nothing of the
     * line which is no header */
    const char *bad = "x: 9\r\nno header\r\n\r\n";

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header((const uint8_t *)one, strlen(one),
                                         array, 5, 0, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_header((const uint8_t *)bad, strlen(bad),
                                         array, 5, 0, &next));
    testrun(next == (const uint8_t *)bad);
    testrun(!ov_http_header_get(array, 5, "a"));
    testrun(!ov_http_header_get(array, 5, "b"));
    testrun(!ov_http_header_get(array, 5, "c"));
    testrun(!ov_http_header_get(array, 5, "d"));

    for (size_t i = 1; i < 5; i++) {
        testrun(NULL == array[i].name.start);
        testrun(0 == array[i].name.length);
        testrun(NULL == array[i].value.start);
        testrun(0 == array[i].value.length);
    }

    // (refused with its first line: nothing at all)
    const char *worse = "no header\r\n\r\n";

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header((const uint8_t *)one, strlen(one),
                                         array, 5, 0, &next));
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_header((const uint8_t *)worse, strlen(worse),
                                         array, 5, 0, &next));
    testrun(next == (const uint8_t *)worse);

    for (size_t i = 0; i < 5; i++) {
        testrun(NULL == array[i].name.start);
        testrun(0 == array[i].name.length);
        testrun(NULL == array[i].value.start);
        testrun(0 == array[i].value.length);
    }

    /* ... and of one with more headers than the array holds: each slot holds
     * a header of the new message, none one of the message before. Number of
     * headers: one less than fit, the most which fit, one more. */
    const char *fits = "p: 1\r\nq: 2\r\nr: 3\r\ns: 4\r\n\r\n";
    const char *full = "p: 1\r\nq: 2\r\nr: 3\r\ns: 4\r\nt: 5\r\n\r\n";
    const char *over = "p: 1\r\nq: 2\r\nr: 3\r\ns: 4\r\nt: 5\r\nu: 6\r\n\r\n";

    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header((const uint8_t *)one, strlen(one),
                                         array, 5, 0, &next));
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_header((const uint8_t *)fits, strlen(fits),
                                         array, 5, 0, &next));
    testrun(next == (const uint8_t *)fits + strlen(fits));
    testrun(ov_http_header_get(array, 5, "s"));
    testrun(!ov_http_header_get(array, 5, "a"));
    testrun(NULL == array[4].name.start);

    // all slots used: the end arrives byte by byte
    for (size_t n = 2; n < 3; n--) {
        testrun(((0 == n) ? OV_HTTP_PARSER_SUCCESS : OV_HTTP_PARSER_PROGRESS) ==
                ov_http_pointer_parse_header((const uint8_t *)full,
                                             strlen(full) - n, array, 5, 0,
                                             &next));
        testrun(next == (const uint8_t *)full + ((0 == n) ? strlen(full) : 0));
        testrun(ov_http_header_get(array, 5, "t"));
    }

    // ... and is none
    const char *wrong = "p: 1\r\nq: 2\r\nr: 3\r\ns: 4\r\nt: 5\r\n\rx";
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_header((const uint8_t *)wrong, strlen(wrong),
                                         array, 5, 0, &next));

    const char *too_many[] = {over};

    for (size_t n = 0; n < 1; n++) {

        const uint8_t *start = (const uint8_t *)too_many[n];
        const uint8_t *end = start + strlen(too_many[n]);

        testrun(OV_HTTP_PARSER_SUCCESS ==
                ov_http_pointer_parse_header((const uint8_t *)one, strlen(one),
                                             array, 5, 0, &next));
        testrun(OV_HTTP_PARSER_OOB ==
                ov_http_pointer_parse_header(start, strlen(too_many[n]), array,
                                             5, 0, &next));
        testrun(next == start);

        testrun(!ov_http_header_get(array, 5, "a"));
        testrun(!ov_http_header_get(array, 5, "b"));
        testrun(!ov_http_header_get(array, 5, "c"));
        testrun(!ov_http_header_get(array, 5, "d"));
        testrun(ov_http_header_get(array, 5, "p"));
        testrun(ov_http_header_get(array, 5, "t"));
        testrun(!ov_http_header_get(array, 5, "u"));

        for (size_t i = 0; i < 5; i++) {
            testrun(array[i].name.start >= start);
            testrun(array[i].name.start < end);
            testrun(array[i].value.start >= start);
            testrun(array[i].value.start < end);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_http_pointer_parse_version);
    testrun_test(test_ov_http_pointer_parse_status_line);
    testrun_test(test_ov_http_pointer_parse_request_line);
    testrun_test(test_request_line_uri_limit);
    testrun_test(test_ov_http_pointer_parse_header_line);
    testrun_test(test_ov_http_header_get);
    testrun_test(test_ov_http_header_get_next);
    testrun_test(test_regression_header_line_bounds);
    testrun_test(test_regression_startline_bounds);
    testrun_test(check_parse_header_clears_array);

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
