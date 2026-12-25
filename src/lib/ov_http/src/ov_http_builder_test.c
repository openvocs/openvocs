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
        @file           ov_http_builder_test.c
        @author         Markus Töpfer

        @date           2020-12-10

        Unit tests for ov_http_builder.c.

        ------------------------------------------------------------------------
*/
#include "ov_http_builder.c"
#include <ov_test/testrun.h>

int test_ov_http_create_status(void) {

    ov_http_message *msg = NULL;

    testrun(!ov_http_create_status((ov_http_message_config){0},
                                   (ov_http_version){0}, (ov_http_status){0}));

    testrun(!ov_http_create_status((ov_http_message_config){0},
                                   (ov_http_version){0},
                                   (ov_http_status){.code = 1}));

    testrun(!ov_http_create_status(
        (ov_http_message_config){0}, (ov_http_version){0},
        (ov_http_status){.phrase.start = (uint8_t *)"x"}));

    testrun(!ov_http_create_status((ov_http_message_config){0},
                                   (ov_http_version){0},
                                   (ov_http_status){.phrase.length = 1}));

    testrun(!ov_http_create_status(
        (ov_http_message_config){0}, (ov_http_version){0},
        (ov_http_status){.phrase.start = (uint8_t *)"x", .phrase.length = 1}));

    testrun(!ov_http_create_status(
        (ov_http_message_config){0}, (ov_http_version){0},
        (ov_http_status){
            .code = 99, .phrase.start = (uint8_t *)"x", .phrase.length = 1}));

    testrun(!ov_http_create_status(
        (ov_http_message_config){0}, (ov_http_version){0},
        (ov_http_status){
            .code = 1000, .phrase.start = (uint8_t *)"x", .phrase.length = 1}));

    // min valid input
    msg = ov_http_create_status(
        (ov_http_message_config){0}, (ov_http_version){0},
        (ov_http_status){
            .code = 100, .phrase.start = (uint8_t *)"x", .phrase.length = 1});

    testrun(msg);
    uint8_t *next = NULL;
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_status_line(msg->buffer->start,
                                              msg->buffer->length, &msg->status,
                                              &msg->version, &next));

    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(100 == msg->status.code);
    testrun(0 == msg->version.major);
    testrun(0 == msg->version.minor);
    testrun(0 == strncmp("x", (char *)msg->status.phrase.start,
                         msg->status.phrase.length));
    testrun(0 == strncmp("HTTP/0.0 100 x\r\n", (char *)msg->buffer->start,
                         msg->buffer->length));
    msg = ov_http_message_free(msg);

    ov_http_status status = {
        .code = 0, .phrase.start = (uint8_t *)"test", .phrase.length = 4};

    // check 3 digit code only
    for (size_t i = 0; i < 2000; i++) {

        status.code = i;

        if (i < 100) {

            testrun(!ov_http_create_status((ov_http_message_config){0},
                                           (ov_http_version){0}, status));

        } else if (i > 999) {

            testrun(!ov_http_create_status((ov_http_message_config){0},
                                           (ov_http_version){0}, status));

        } else {

            msg = ov_http_create_status((ov_http_message_config){0},
                                        (ov_http_version){0}, status);

            testrun(msg);
            testrun(OV_HTTP_PARSER_SUCCESS ==
                    ov_http_pointer_parse_status_line(
                        msg->buffer->start, msg->buffer->length, &msg->status,
                        &msg->version, &next));

            testrun(next == msg->buffer->start + msg->buffer->length);
            testrun(i == msg->status.code);
            testrun(0 == msg->version.major);
            testrun(0 == msg->version.minor);
            testrun(0 == strncmp("test", (char *)msg->status.phrase.start,
                                 msg->status.phrase.length));
            msg = ov_http_message_free(msg);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_status_not_found(void) {

    ov_http_message *in = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "method", "uri");

    testrun(in);

    ov_http_message *out = ov_http_status_not_found(in);
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(out, NULL));
    testrun(out->status.code == 404);
    testrun(0 == memcmp(OV_HTTP_NOT_FOUND, out->status.phrase.start,
                        out->status.phrase.length));

    in = ov_http_message_free(in);
    out = ov_http_message_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_status_forbidden(void) {

    ov_http_message *in = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "method", "uri");

    testrun(in);

    ov_http_message *out = ov_http_status_forbidden(in);
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(out, NULL));
    testrun(out->status.code == 403);
    testrun(0 == memcmp(OV_HTTP_FORBIDDEN, out->status.phrase.start,
                        out->status.phrase.length));

    in = ov_http_message_free(in);
    out = ov_http_message_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_create_status_string(void) {

    ov_http_message *msg = NULL;

    testrun(!ov_http_create_status_string((ov_http_message_config){0},
                                          (ov_http_version){0}, 0, "test"));

    testrun(!ov_http_create_status_string((ov_http_message_config){0},
                                          (ov_http_version){0}, 100, NULL));

    // min valid input
    msg = ov_http_create_status_string((ov_http_message_config){0},
                                       (ov_http_version){0}, 100, "x");

    testrun(msg);
    uint8_t *next = NULL;
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_status_line(msg->buffer->start,
                                              msg->buffer->length, &msg->status,
                                              &msg->version, &next));

    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(100 == msg->status.code);
    testrun(0 == msg->version.major);
    testrun(0 == msg->version.minor);
    testrun(0 == strncmp("x", (char *)msg->status.phrase.start,
                         msg->status.phrase.length));
    testrun(0 == strncmp("HTTP/0.0 100 x\r\n", (char *)msg->buffer->start,
                         msg->buffer->length));
    msg = ov_http_message_free(msg);

    // check 3 digit code only
    for (size_t i = 0; i < 2000; i++) {

        if (i < 100) {

            testrun(!ov_http_create_status_string(
                (ov_http_message_config){0}, (ov_http_version){0}, i, "test"));

        } else if (i > 999) {

            testrun(!ov_http_create_status_string(
                (ov_http_message_config){0}, (ov_http_version){0}, i, "test"));

        } else {

            msg = ov_http_create_status_string((ov_http_message_config){0},
                                               (ov_http_version){0}, i, "test");

            testrun(msg);
            testrun(OV_HTTP_PARSER_SUCCESS ==
                    ov_http_pointer_parse_status_line(
                        msg->buffer->start, msg->buffer->length, &msg->status,
                        &msg->version, &next));

            testrun(next == msg->buffer->start + msg->buffer->length);
            testrun(i == msg->status.code);
            testrun(0 == msg->version.major);
            testrun(0 == msg->version.minor);
            testrun(0 == strncmp("test", (char *)msg->status.phrase.start,
                                 msg->status.phrase.length));
            msg = ov_http_message_free(msg);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_create_request(void) {

    ov_http_message *msg = NULL;

    testrun(!ov_http_create_request((ov_http_message_config){0},
                                    (ov_http_version){0},
                                    (ov_http_request){0}));

    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, (ov_http_version){0},
        (ov_http_request){.method.start = NULL,
                          .method.length = 6,
                          .uri.start = (uint8_t *)"/",
                          .uri.length = 1}));

    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, (ov_http_version){0},
        (ov_http_request){.method.start = (uint8_t *)"method",
                          .method.length = 0,
                          .uri.start = (uint8_t *)"/",
                          .uri.length = 1}));

    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, (ov_http_version){0},
        (ov_http_request){.method.start = (uint8_t *)"method",
                          .method.length = 6,
                          .uri.start = NULL,
                          .uri.length = 1}));

    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, (ov_http_version){0},
        (ov_http_request){.method.start = (uint8_t *)"method",
                          .method.length = 6,
                          .uri.start = (uint8_t *)"/",
                          .uri.length = 0}));

    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, (ov_http_version){0},
        (ov_http_request){.method.start = (uint8_t *)"methodislongerasmaxlength"
                                                     "default",
                          .method.length = IMPL_DEFAULT_MAX_METHOD_NAME + 1,
                          .uri.start = (uint8_t *)"/",
                          .uri.length = 1}));

    // min valid input
    msg = ov_http_create_request(
        (ov_http_message_config){0}, (ov_http_version){0},
        (ov_http_request){.method.start = (uint8_t *)"method",
                          .method.length = 6,
                          .uri.start = (uint8_t *)"/",
                          .uri.length = 1});

    testrun(msg);
    uint8_t *next = NULL;
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_request_line(
                msg->buffer->start, msg->buffer->length, &msg->request,
                &msg->version, IMPL_DEFAULT_MAX_METHOD_NAME, &next));

    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(0 == strncmp("method", (char *)msg->request.method.start,
                         msg->request.method.length));
    testrun(0 == strncmp("/", (char *)msg->request.uri.start,
                         msg->request.uri.length));
    testrun(0 == strncmp("method / HTTP/0.0\r\n", (char *)msg->buffer->start,
                         msg->buffer->length));
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_create_request_string(void) {

    ov_http_message *msg = NULL;

    testrun(!ov_http_create_request_string((ov_http_message_config){0},
                                           (ov_http_version){0}, NULL, NULL));

    testrun(!ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){0}, "method", NULL));

    testrun(!ov_http_create_request_string((ov_http_message_config){0},
                                           (ov_http_version){0}, NULL, "/"));

    testrun(!ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){0},
        "methodislongerasmaxlengthdefault", "/"));

    // multi-digit HTTP version rejected
    testrun(!ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 10, .minor = 1},
        "GET", "/"));
    testrun(!ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 10},
        "GET", "/"));
    testrun(!ov_http_create_status_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 10, .minor = 0},
        200, "OK"));
    // non-ASCII bytes in method or URI rejected
    testrun(!ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "G\x80T", "/"));
    testrun(!ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/\xff"));

    // min valid input
    msg = ov_http_create_request_string((ov_http_message_config){0},
                                        (ov_http_version){0}, "method", "/");

    testrun(msg);
    uint8_t *next = NULL;
    testrun(OV_HTTP_PARSER_SUCCESS ==
            ov_http_pointer_parse_request_line(
                msg->buffer->start, msg->buffer->length, &msg->request,
                &msg->version, IMPL_DEFAULT_MAX_METHOD_NAME, &next));

    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(0 == strncmp("method", (char *)msg->request.method.start,
                         msg->request.method.length));
    testrun(0 == strncmp("/", (char *)msg->request.uri.start,
                         msg->request.uri.length));
    testrun(0 == strncmp("method / HTTP/0.0\r\n", (char *)msg->buffer->start,
                         msg->buffer->length));
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_is_request(void) {

    ov_http_message *msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){0}, "method", "/");

    testrun(msg);
    testrun(ov_http_message_close_header(msg));

    // the start line is read from the buffer, parsed before or not
    testrun(ov_http_is_request(msg, "method"));

    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, NULL));
    testrun(ov_http_is_request(msg, "method"));

    // methods are case-sensitive (RFC 9110 9.1)
    testrun(!ov_http_is_request(msg, "Method"));
    testrun(!ov_http_is_request(msg, "METHOD"));
    testrun(!ov_http_is_request(msg, "metho"));
    testrun(!ov_http_is_request(msg, "methods"));

    testrun(!ov_http_is_request(NULL, "method"));
    testrun(!ov_http_is_request(msg, NULL));
    testrun(!ov_http_is_request(msg, ""));

    msg = ov_http_message_free(msg);

    // the method of the request is the start of the method asked for only:
    // "G" was GET, as the length of the request was used for the compare
    msg = ov_http_create_request_string((ov_http_message_config){0},
                                        (ov_http_version){0}, "G", "/");
    testrun(msg);
    testrun(ov_http_message_close_header(msg));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, NULL));
    testrun(ov_http_is_request(msg, "G"));
    testrun(!ov_http_is_request(msg, "g"));
    testrun(!ov_http_is_request(msg, "GET"));
    testrun(!ov_http_is_request(msg, OV_HTTP_METHOD_GET));

    msg = ov_http_message_free(msg);

    /* The start line is read from the buffer as it is now: headers added
     * grow the buffer (realloc), pointers into the old one were read. */

    msg = ov_http_create_request_string(
        (ov_http_message_config){.buffer.default_size = 64},
        (ov_http_version){.major = 1, .minor = 1}, "GET", "/");
    testrun(msg);

    for (size_t i = 0; i < 50; i++) {
        testrun(ov_http_message_add_header_string(
            msg, "x-header", "some value to let the buffer grow"));
        testrun(NULL == msg->request.method.start);
        testrun(NULL == msg->request.uri.start);
        testrun(NULL == msg->status.phrase.start);
    }

    testrun(msg->buffer->capacity > 64);
    testrun(ov_http_message_close_header(msg));
    testrun(ov_http_is_request(msg, "GET"));
    testrun(!ov_http_is_request(msg, "HEAD"));

    msg = ov_http_message_free(msg);

    msg = ov_http_create_status_string(
        (ov_http_message_config){.buffer.default_size = 64},
        (ov_http_version){.major = 1, .minor = 1}, 200, "OK");
    testrun(msg);
    testrun(ov_http_message_add_header(
        msg, (ov_http_header){
                 .name = {.start = (uint8_t *)"a", .length = 1},
                 .value = {.start = (uint8_t *)"b", .length = 1}}));
    testrun(NULL == msg->status.phrase.start);
    testrun(0 == msg->status.code);
    testrun(!ov_http_is_request(msg, "GET"));

    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_add_header(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});

    // check empty msg (no startline)
    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name.start = (uint8_t *)"x",
                              .name.length = 1,
                              .value.start = (uint8_t *)"y",
                              .value.length = 1}));

    msg = ov_http_message_free(msg);
    msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    testrun(msg);

    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name.start = NULL,
                              .name.length = 1,
                              .value.start = (uint8_t *)"y",
                              .value.length = 1}));

    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name.start = (uint8_t *)"x",
                              .name.length = 0,
                              .value.start = (uint8_t *)"y",
                              .value.length = 1}));

    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name.start = (uint8_t *)"x",
                              .name.length = 1,
                              .value.start = NULL,
                              .value.length = 1}));

    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name.start = (uint8_t *)"x",
                              .name.length = 1,
                              .value.start = (uint8_t *)"y",
                              .value.length = 0}));

    testrun(ov_http_message_add_header(
        msg, (ov_http_header){.name.start = (uint8_t *)"x",
                              .name.length = 1,
                              .value.start = (uint8_t *)"y",
                              .value.length = 1}));

    testrun(0 == strncmp("GET / HTTP/1.1\r\nx:y\r\n",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    testrun(0 != msg->header[0].name.start);
    testrun(0 == msg->header[1].name.start);
    testrun(0 == strncmp("x", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("y", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));
    msg = ov_http_message_free(msg);

    msg = ov_http_create_status_string((ov_http_message_config){0},
                                       (ov_http_version){0}, 100, "c");

    testrun(msg);

    testrun(ov_http_message_add_header(
        msg, (ov_http_header){.name.start = (uint8_t *)"x",
                              .name.length = 1,
                              .value.start = (uint8_t *)"y",
                              .value.length = 1}));

    testrun(0 == strncmp("HTTP/0.0 100 c\r\nx:y\r\n",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    testrun(0 != msg->header[0].name.start);
    testrun(0 == strncmp("x", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("y", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));
    msg = ov_http_message_free(msg);

    // check max bytes header line
    msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    msg->config.header.max_bytes_line = 5;
    testrun(ov_http_message_add_header(
        msg, (ov_http_header){.name.start = (uint8_t *)"x",
                              .name.length = 1,
                              .value.start = (uint8_t *)"y",
                              .value.length = 1}));

    testrun(0 == strncmp("GET / HTTP/1.1\r\nx:y\r\n",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    testrun(0 != msg->header[0].name.start);
    testrun(0 == strncmp("x", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("y", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));

    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name.start = (uint8_t *)"x",
                              .name.length = 1,
                              .value.start = (uint8_t *)"yz",
                              .value.length = 2}));

    // check buffer is unchanged
    testrun(0 == strncmp("GET / HTTP/1.1\r\nx:y\r\n",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    testrun(0 != msg->header[0].name.start);
    testrun(0 == msg->header[1].name.start);
    testrun(0 == strncmp("x", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("y", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));

    msg->config.header.max_bytes_line = 6;
    testrun(ov_http_message_add_header(
        msg, (ov_http_header){.name.start = (uint8_t *)"x",
                              .name.length = 1,
                              .value.start = (uint8_t *)"yz",
                              .value.length = 2}));

    // check buffer contains both headers
    testrun(0 == strncmp("GET / HTTP/1.1\r\nx:y\r\nx:yz\r\n",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    testrun(0 != msg->header[0].name.start);
    testrun(0 != msg->header[1].name.start);
    testrun(0 == strncmp("x", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("y", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));
    testrun(0 == strncmp("x", (char *)msg->header[1].name.start,
                         msg->header[1].name.length));
    testrun(0 == strncmp("yz", (char *)msg->header[1].value.start,
                         msg->header[1].value.length));
    msg = ov_http_message_free(msg);

    // check self extending of the msg->buffer in line with message config

    msg = ov_http_create_request_string(
        (ov_http_message_config){.header.capacity = 1000,
                                 .buffer.default_size = 50},
        (ov_http_version){.major = 1, .minor = 1}, "GET", "/");

    testrun(msg->buffer->capacity == 50);

    size_t count = 0;
    while (msg->buffer->capacity < 250) {

        testrun(ov_http_message_add_header(
            msg, (ov_http_header){.name.start = (uint8_t *)"x",
                                  .name.length = 1,
                                  .value.start = (uint8_t *)"y",
                                  .value.length = 1}));

        count++;
    }

    // fprintf(stdout, "%s", (char*) msg->buffer->start);
    testrun(msg->buffer->capacity == 250);
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    for (size_t i = 0; i < count; i++) {
        testrun(0 != msg->header[i].name.start);
    }
    testrun(0 == msg->header[count].name.start);
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_add_content_type(void) {

    ov_http_message *msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    testrun(0 == memcmp("GET / HTTP/1.1\r\n", msg->buffer->start,
                        msg->buffer->length));

    char *mime = "mime";

    testrun(!ov_http_message_add_content_type(NULL, NULL, NULL));
    testrun(!ov_http_message_add_content_type(msg, NULL, NULL));
    testrun(!ov_http_message_add_content_type(NULL, mime, NULL));

    testrun(ov_http_message_add_content_type(msg, mime, NULL));
    testrun(0 == memcmp("GET / HTTP/1.1\r\nContent-Type:mime\r\n",
                        msg->buffer->start, msg->buffer->length));

    testrun(ov_http_message_add_content_type(msg, mime, "utf-8"));
    testrun(0 == memcmp("GET / HTTP/1.1\r\n"
                        "Content-Type:mime\r\n"
                        "Content-Type:mime;charset=utf-8\r\n",
                        msg->buffer->start, msg->buffer->length));

    msg = ov_http_message_free(msg);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_set_date(void) {

    ov_http_message *msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    testrun(0 == memcmp("GET / HTTP/1.1\r\n", msg->buffer->start,
                        msg->buffer->length));

    testrun(!ov_http_message_set_date(NULL));
    testrun(ov_http_message_set_date(msg));

    // here we check the DATA header is added
    char *check = "GET / HTTP/1.1\r\nDate:";
    testrun(0 == memcmp(check, msg->buffer->start, strlen(check)));

    msg = ov_http_message_free(msg);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_set_content_length(void) {

    ov_http_message *msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    testrun(0 == memcmp("GET / HTTP/1.1\r\n", msg->buffer->start,
                        msg->buffer->length));

    testrun(!ov_http_message_set_content_length(NULL, 0));

    testrun(ov_http_message_set_content_length(msg, 0));
    testrun(0 == memcmp("GET / HTTP/1.1\r\n"
                        "Content-Length:0\r\n",
                        msg->buffer->start, msg->buffer->length));

    testrun(ov_http_message_set_content_length(msg, 100));
    testrun(0 == memcmp("GET / HTTP/1.1\r\n"
                        "Content-Length:0\r\n"
                        "Content-Length:100\r\n",
                        msg->buffer->start, msg->buffer->length));

    testrun(ov_http_message_set_content_length(msg, 123456));
    testrun(0 == memcmp("GET / HTTP/1.1\r\n"
                        "Content-Length:0\r\n"
                        "Content-Length:100\r\n"
                        "Content-Length:123456\r\n",
                        msg->buffer->start, msg->buffer->length));

    msg = ov_http_message_free(msg);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_add_header_string(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});

    // check empty msg (no startline)
    testrun(!ov_http_message_add_header_string(msg, "x", "y"));

    msg = ov_http_message_free(msg);
    msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    testrun(msg);

    testrun(!ov_http_message_add_header_string(msg, NULL, NULL));
    testrun(!ov_http_message_add_header_string(msg, "x", NULL));
    testrun(!ov_http_message_add_header_string(msg, NULL, "y"));

    testrun(ov_http_message_add_header_string(msg, "x", "y"));

    testrun(0 == strncmp("GET / HTTP/1.1\r\nx:y\r\n",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    testrun(0 != msg->header[0].name.start);
    testrun(0 == msg->header[1].name.start);
    testrun(0 == strncmp("x", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("y", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));
    msg = ov_http_message_free(msg);

    msg = ov_http_create_status_string((ov_http_message_config){0},
                                       (ov_http_version){0}, 100, "c");

    testrun(msg);

    testrun(ov_http_message_add_header_string(msg, "x", "y"));

    testrun(0 == strncmp("HTTP/0.0 100 c\r\nx:y\r\n",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    testrun(0 != msg->header[0].name.start);
    testrun(0 == strncmp("x", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("y", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));
    msg = ov_http_message_free(msg);

    // check max bytes header line
    msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    msg->config.header.max_bytes_line = 5;
    testrun(ov_http_message_add_header_string(msg, "x", "y"));

    testrun(0 == strncmp("GET / HTTP/1.1\r\nx:y\r\n",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    testrun(0 != msg->header[0].name.start);
    testrun(0 == strncmp("x", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("y", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));

    testrun(!ov_http_message_add_header_string(msg, "x", "yz"));

    // check buffer is unchanged
    testrun(0 == strncmp("GET / HTTP/1.1\r\nx:y\r\n",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    testrun(0 != msg->header[0].name.start);
    testrun(0 == msg->header[1].name.start);
    testrun(0 == strncmp("x", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("y", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));

    msg->config.header.max_bytes_line = 6;
    testrun(ov_http_message_add_header_string(msg, "x", "yz"));

    // check buffer contains both headers
    testrun(0 == strncmp("GET / HTTP/1.1\r\nx:y\r\nx:yz\r\n",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    testrun(0 != msg->header[0].name.start);
    testrun(0 != msg->header[1].name.start);
    testrun(0 == strncmp("x", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("y", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));
    testrun(0 == strncmp("x", (char *)msg->header[1].name.start,
                         msg->header[1].name.length));
    testrun(0 == strncmp("yz", (char *)msg->header[1].value.start,
                         msg->header[1].value.length));
    msg = ov_http_message_free(msg);

    // check self extending of the msg->buffer in line with message config

    msg = ov_http_create_request_string(
        (ov_http_message_config){.header.capacity = 1000,
                                 .buffer.default_size = 50},
        (ov_http_version){.major = 1, .minor = 1}, "GET", "/");

    testrun(msg->buffer->capacity == 50);

    size_t count = 0;
    while (msg->buffer->capacity < 250) {

        testrun(ov_http_message_add_header_string(msg, "x", "y"));
        count++;
    }

    // fprintf(stdout, "%s", (char*) msg->buffer->start);
    testrun(msg->buffer->capacity == 250);
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, NULL));
    for (size_t i = 0; i < count; i++) {
        testrun(0 != msg->header[i].name.start);
    }
    testrun(0 == msg->header[count].name.start);
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_close_header(void) {

    ov_http_message *msg = ov_http_message_create((ov_http_message_config){0});
    testrun(!ov_http_message_close_header(NULL));
    testrun(ov_http_message_close_header(msg));
    testrun(0 ==
            strncmp("\r\n", (char *)msg->buffer->start, msg->buffer->length));
    msg = ov_http_message_free(msg);

    msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    testrun(msg);
    testrun(ov_http_message_add_header_string(msg, "1", "1"));
    testrun(ov_http_message_add_header_string(msg, "2", "2"));
    testrun(ov_http_message_add_header_string(msg, "3", "3"));
    testrun(ov_http_message_close_header(msg));

    // 012345678901234-5-
    testrun(0 == strncmp("GET / HTTP/1.1\r\n1:1\r\n2:2\r\n3:3\r\n\r\n",
                         (char *)msg->buffer->start, msg->buffer->length));
    msg = ov_http_message_free(msg);

    // check self extending of the msg->buffer in line with message config

    msg = ov_http_create_request_string(
        (ov_http_message_config){.header.capacity = 1000,
                                 .buffer.default_size = 17},
        (ov_http_version){.major = 1, .minor = 1}, "GET", "/");

    testrun(msg->buffer->capacity == 17);
    testrun(msg->buffer->length == 16);
    testrun(ov_http_message_close_header(msg));
    testrun(0 == strncmp("GET / HTTP/1.1\r\n\r\n", (char *)msg->buffer->start,
                         msg->buffer->length));
    testrun(msg->buffer->capacity == 34);
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_add_body(void) {

    ov_http_message *msg = msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    testrun(msg);
    testrun(ov_http_message_add_header_string(msg, "1", "1"));
    testrun(ov_http_message_add_header_string(msg, "2", "2"));
    testrun(ov_http_message_add_header_string(msg, "3", "3"));
    testrun(ov_http_message_close_header(msg));

    testrun(!ov_http_message_add_body(
        NULL, (ov_memory_pointer){.start = NULL, .length = 0}));

    testrun(!ov_http_message_add_body(
        msg, (ov_memory_pointer){.start = NULL, .length = 0}));

    testrun(!ov_http_message_add_body(
        msg, (ov_memory_pointer){.start = (uint8_t *)"body", .length = 0}));

    testrun(!ov_http_message_add_body(
        NULL, (ov_memory_pointer){.start = NULL, .length = 4}));

    testrun(!ov_http_message_add_body(
        NULL, (ov_memory_pointer){.start = (uint8_t *)"body", .length = 4}));

    testrun(ov_http_message_add_body(
        msg, (ov_memory_pointer){.start = (uint8_t *)"body", .length = 4}));

    testrun(0 == strncmp("GET / HTTP/1.1\r\n1:1\r\n2:2\r\n3:3\r\n\r\nbody",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, NULL));
    testrun(0 == strncmp("GET", (char *)msg->request.method.start,
                         msg->request.method.length));
    testrun(0 == strncmp("/", (char *)msg->request.uri.start,
                         msg->request.uri.length));
    testrun(1 == msg->version.major);
    testrun(1 == msg->version.minor);
    // no Content-Length set, so no body known (strncmp with NULL was UB)
    testrun(NULL == msg->body.start);
    testrun(0 == msg->body.length);
    testrun(0 == strncmp("1", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("1", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));
    testrun(0 == strncmp("2", (char *)msg->header[1].name.start,
                         msg->header[1].name.length));
    testrun(0 == strncmp("2", (char *)msg->header[1].value.start,
                         msg->header[1].value.length));
    testrun(0 == strncmp("3", (char *)msg->header[2].name.start,
                         msg->header[1].name.length));
    testrun(0 == strncmp("3", (char *)msg->header[2].value.start,
                         msg->header[1].value.length));
    testrun(0 == msg->header[3].value.start);
    msg = ov_http_message_free(msg);

    // check adding body with unclosed header
    msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    testrun(msg);
    testrun(ov_http_message_add_header_string(msg, "1", "1"));
    testrun(ov_http_message_add_header_string(msg, "2", "2"));
    testrun(ov_http_message_add_header_string(msg, "3", "3"));
    testrun(!ov_http_message_add_body(
        msg, (ov_memory_pointer){.start = (uint8_t *)"body", .length = 4}));

    testrun(ov_http_message_close_header(msg));
    testrun(ov_http_message_add_body(
        msg, (ov_memory_pointer){.start = (uint8_t *)"body", .length = 4}));
    msg = ov_http_message_free(msg);

    // check extending buffer

    msg = ov_http_create_request_string(
        (ov_http_message_config){.header.capacity = 100,
                                 .buffer.default_size = 20},
        (ov_http_version){.major = 1, .minor = 1}, "GET", "/");

    testrun(ov_http_message_close_header(msg));
    testrun(msg->buffer->capacity == 20);

    testrun(ov_http_message_add_body(
        msg, (ov_memory_pointer){.start = (uint8_t *)"body", .length = 4}));

    testrun(msg->buffer->capacity > 20);
    msg = ov_http_message_free(msg);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_http_message_add_body_string(void) {

    ov_http_message *msg = msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    testrun(msg);
    testrun(ov_http_message_add_header_string(msg, "1", "1"));
    testrun(ov_http_message_add_header_string(msg, "2", "2"));
    testrun(ov_http_message_add_header_string(msg, "3", "3"));
    testrun(ov_http_message_close_header(msg));

    testrun(!ov_http_message_add_body_string(NULL, NULL));
    testrun(!ov_http_message_add_body_string(msg, NULL));
    testrun(!ov_http_message_add_body_string(NULL, "body"));

    testrun(ov_http_message_add_body_string(msg, "body"));

    testrun(0 == strncmp("GET / HTTP/1.1\r\n1:1\r\n2:2\r\n3:3\r\n\r\nbody",
                         (char *)msg->buffer->start, msg->buffer->length));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(msg, NULL));
    testrun(0 == strncmp("GET", (char *)msg->request.method.start,
                         msg->request.method.length));
    testrun(0 == strncmp("/", (char *)msg->request.uri.start,
                         msg->request.uri.length));
    testrun(1 == msg->version.major);
    testrun(1 == msg->version.minor);
    // no Content-Length set, so no body known (strncmp with NULL was UB)
    testrun(NULL == msg->body.start);
    testrun(0 == msg->body.length);
    testrun(0 == strncmp("1", (char *)msg->header[0].name.start,
                         msg->header[0].name.length));
    testrun(0 == strncmp("1", (char *)msg->header[0].value.start,
                         msg->header[0].value.length));
    testrun(0 == strncmp("2", (char *)msg->header[1].name.start,
                         msg->header[1].name.length));
    testrun(0 == strncmp("2", (char *)msg->header[1].value.start,
                         msg->header[1].value.length));
    testrun(0 == strncmp("3", (char *)msg->header[2].name.start,
                         msg->header[1].name.length));
    testrun(0 == strncmp("3", (char *)msg->header[2].value.start,
                         msg->header[1].value.length));
    testrun(0 == msg->header[3].value.start);
    msg = ov_http_message_free(msg);

    // check adding body with unclosed header
    msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    testrun(msg);
    testrun(ov_http_message_add_header_string(msg, "1", "1"));
    testrun(ov_http_message_add_header_string(msg, "2", "2"));
    testrun(ov_http_message_add_header_string(msg, "3", "3"));
    testrun(!ov_http_message_add_body_string(msg, "body"));

    testrun(ov_http_message_close_header(msg));
    testrun(ov_http_message_add_body_string(msg, "body"));
    msg = ov_http_message_free(msg);

    // check extending buffer

    msg = ov_http_create_request_string(
        (ov_http_message_config){.header.capacity = 100,
                                 .buffer.default_size = 20},
        (ov_http_version){.major = 1, .minor = 1}, "GET", "/");

    testrun(ov_http_message_close_header(msg));
    testrun(msg->buffer->capacity == 20);
    testrun(ov_http_message_add_body_string(msg, "body"));
    testrun(msg->buffer->capacity == 40);
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_regression_security_hardening(void) {

    // 1. Startline exceeding buffer capacity must return NULL (no OOB length)
    ov_http_message_config tiny = {.buffer.default_size = 16,
                                   .header.capacity = 4};
    testrun(NULL == ov_http_create_request_string(
                        tiny, (ov_http_version){.major = 1, .minor = 1}, "GET",
                        "/very/long/uri/that/exceeds/sixteen/bytes"));
    testrun(NULL == ov_http_create_status_string(
                        tiny, (ov_http_version){.major = 1, .minor = 1}, 200,
                        "A very long reason phrase exceeding sixteen bytes"));

    // 2. CRLF injection rejected in startline & header builders
    ov_http_message *msg = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/ok");
    testrun(msg);
    testrun(!ov_http_message_add_header_string(msg, "X-A", "val\r\nX-Evil: 1"));
    testrun(!ov_http_message_add_header_string(msg, "X-A\r\n", "val"));
    msg = ov_http_message_free(msg);
    testrun(NULL == ov_http_create_request_string(
                        (ov_http_message_config){0},
                        (ov_http_version){.major = 1, .minor = 1}, "GET",
                        "/ok\r\nX-Injected: 1"));

    // 3. Leading NUL byte rejected by ov_http_message_pop (not PROGRESS forever)
    ov_buffer *buf = ov_buffer_create(16);
    buf->start[0] = '\0';
    buf->start[1] = 'G';
    buf->length = 2;
    ov_http_parser_state st = OV_HTTP_PARSER_SUCCESS;
    ov_http_message_config cfg = {0};
    testrun(NULL == ov_http_message_pop(&buf, &cfg, &st));
    testrun(OV_HTTP_PARSER_ERROR == st);
    buf = ov_buffer_free(buf);

    // 4. Transfer-Encoding: chunked;foo=bar rejected
    const char *bad_te = "POST / HTTP/1.1\r\n"
                         "Transfer-Encoding: chunked;foo=bar\r\n"
                         "\r\n0\r\n\r\n";
    msg = ov_http_message_create((ov_http_message_config){0});
    testrun(ov_buffer_set(msg->buffer, bad_te, strlen(bad_te)));
    testrun(OV_HTTP_PARSER_ERROR == ov_http_pointer_parse_message(msg, NULL));
    msg = ov_http_message_free(msg);

    // 5. Folded header exceeding max_bytes_line rejected
    ov_http_header hdr = {0};
    uint8_t *nxt = NULL;
    const char *big_fold = "X-Fold: a\r\n bbbbbbbbbbbbbbbbbbbb\r\n";
    testrun(OV_HTTP_PARSER_ERROR ==
            ov_http_pointer_parse_header_line((const uint8_t *)big_fold,
                                              strlen(big_fold), &hdr, 16,
                                              &nxt));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define MP(s) ((ov_memory_pointer){.start = (uint8_t *)(s), .length = sizeof(s) - 1})

static int check_builder_injection_and_limits(void) {

    ov_http_message_config small = {.buffer.default_size = 16};
    ov_http_version v11 = {.major = 1, .minor = 1};
    ov_http_message *msg = NULL;

    /* status line: line breaks and NUL within the phrase are refused */

    testrun(!ov_http_create_status(
        (ov_http_message_config){0}, v11,
        (ov_http_status){.code = 200, .phrase = MP("O\rK")}));
    testrun(!ov_http_create_status(
        (ov_http_message_config){0}, v11,
        (ov_http_status){.code = 200, .phrase = MP("O\nK")}));
    testrun(!ov_http_create_status(
        (ov_http_message_config){0}, v11,
        (ov_http_status){.code = 200, .phrase = MP("O\0K")}));
    testrun(!ov_http_create_status(
        (ov_http_message_config){0}, v11,
        (ov_http_status){.code = 200,
                         .phrase = {.start = (uint8_t *)"OK",
                                    .length = (size_t)INT_MAX + 1}}));

    testrun(!ov_http_create_status_string((ov_http_message_config){0}, v11,
                                          200, "O\rK"));
    testrun(!ov_http_create_status_string((ov_http_message_config){0}, v11,
                                          200, "O\nK"));

    /* status line MUST fit the buffer: "HTTP/1.1 200 OK\r\n" are 17 bytes */

    testrun(!ov_http_create_status(small, v11,
                                   (ov_http_status){.code = 200,
                                                    .phrase = MP("OK")}));
    testrun(!ov_http_create_status_string(small, v11, 200, "OK"));

    msg = ov_http_create_status_string(
        (ov_http_message_config){.buffer.default_size = 18}, v11, 200, "OK");
    testrun(msg);
    testrun(17 == msg->buffer->length);
    testrun(0 == memcmp("HTTP/1.1 200 OK\r\n", msg->buffer->start, 17));
    msg = ov_http_message_free(msg);

    msg = ov_http_create_status(
        (ov_http_message_config){.buffer.default_size = 18}, v11,
        (ov_http_status){.code = 200, .phrase = MP("OK")});
    testrun(msg);
    testrun(17 == msg->buffer->length);
    msg = ov_http_message_free(msg);

    /* request line */

    static char long_uri[OV_HTTP_MAX_URI_BYTES + 10] = {0};
    memset(long_uri, 'a', OV_HTTP_MAX_URI_BYTES + 1);
    long_uri[0] = '/';

    testrun(!ov_http_create_request(
        (ov_http_message_config){.buffer.default_size = OV_HTTP_MAX_URI_BYTES + 100}, v11,
        (ov_http_request){.method = MP("GET"),
                          .uri = {.start = (uint8_t *)long_uri,
                                  .length = OV_HTTP_MAX_URI_BYTES + 1}}));
    testrun(!ov_http_create_request_string(
        (ov_http_message_config){.buffer.default_size = OV_HTTP_MAX_URI_BYTES + 100}, v11,
        "GET", long_uri));

    long_uri[OV_HTTP_MAX_URI_BYTES] = 0;
    msg = ov_http_create_request_string(
        (ov_http_message_config){.buffer.default_size = OV_HTTP_MAX_URI_BYTES + 100}, v11,
        "GET", long_uri);
    testrun(msg);
    testrun(OV_HTTP_MAX_URI_BYTES + 15 == msg->buffer->length);
    msg = ov_http_message_free(msg);

    msg = ov_http_create_request(
        (ov_http_message_config){.buffer.default_size = OV_HTTP_MAX_URI_BYTES + 100}, v11,
        (ov_http_request){.method = MP("GET"),
                          .uri = {.start = (uint8_t *)long_uri,
                                  .length = OV_HTTP_MAX_URI_BYTES}});
    testrun(msg);
    testrun(OV_HTTP_MAX_URI_BYTES + 15 == msg->buffer->length);
    msg = ov_http_message_free(msg);

    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("G\rT"), .uri = MP("/")}));
    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("G\nT"), .uri = MP("/")}));
    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("G\0T"), .uri = MP("/")}));
    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("GET"), .uri = MP("/a\r\nx:y")}));
    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("GET"), .uri = MP("/a\nb")}));
    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("GET"), .uri = MP("/a\0b")}));
    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("G T"), .uri = MP("/")}));
    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("G\tT"), .uri = MP("/")}));
    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("G\x7fT"), .uri = MP("/")}));
    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("GET"), .uri = MP("/a b")}));
    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("GET"), .uri = MP("/a\x7f")}));
    testrun(!ov_http_create_request(
        (ov_http_message_config){0}, v11,
        (ov_http_request){.method = MP("GET"), .uri = MP("/a\x01")}));

    // "GET /abc HTTP/1.1\r\n" are 19 bytes
    testrun(!ov_http_create_request(
        (ov_http_message_config){.buffer.default_size = 19}, v11,
        (ov_http_request){.method = MP("GET"), .uri = MP("/abc")}));
    testrun(!ov_http_create_request_string(
        (ov_http_message_config){.buffer.default_size = 19}, v11, "GET",
        "/abc"));
    msg = ov_http_create_request(
        (ov_http_message_config){.buffer.default_size = 20}, v11,
        (ov_http_request){.method = MP("GET"), .uri = MP("/abc")});
    testrun(msg);
    testrun(19 == msg->buffer->length);
    testrun(0 == memcmp("GET /abc HTTP/1.1\r\n", msg->buffer->start, 19));
    msg = ov_http_message_free(msg);

    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           NULL, "/"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "", "/"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "GET", NULL));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "GET", ""));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "G\rT", "/"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "G\nT", "/"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "GET", "/\r\nx:y"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "GET", "/\nx"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "G T", "/"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "G\tT", "/"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "GET", "/a b"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "GET", "/a\tb"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "G\x01T", "/"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "G\x1fT", "/"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "G\x7fT", "/"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "GET", "/a\x01" "b"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "GET", "/a\x1f" "b"));
    testrun(!ov_http_create_request_string((ov_http_message_config){0}, v11,
                                           "GET", "/a\x7f" "b"));

    /* header: names and values which would break the framing */

    msg = ov_http_create_status_string((ov_http_message_config){0}, v11, 200,
                                       "OK");
    testrun(msg);
    size_t len = msg->buffer->length;

    /* ... and each name which is no token (RFC 9110 5.1), as the parser
     * refuses it: separators, control bytes, DEL, bytes above */
    const char *bad_names[] = {"a\rb", "a\nb", "a:b",  "a b",   "a\tb",
                               "",      "a(b",  "(",    "a)b",   "a<b",
                               "a>b",   "a@b",  "a,b",  "a;b",   "a\\b",
                               "a\"b",  "a/b",  "a[b",  "a]b",   "a?b",
                               "a=b",   "a{b",  "a}b",  "a\x01" "b", "\x1f",
                               "a\x7f" "b", "a\x80" "b", "\xff"};

    for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); i++) {

        testrun(!ov_http_message_add_header_string(msg, bad_names[i], "v"));

        if (0 != bad_names[i][0])
            testrun(!ov_http_message_add_header(
                msg, (ov_http_header){
                         .name = {.start = (uint8_t *)bad_names[i],
                                  .length = strlen(bad_names[i])},
                         .value = MP("v")}));

        testrun(len == msg->buffer->length);
    }

    // tokens: each tchar of RFC 9110 5.6.2
    const char *good_names[] = {"a", "X-Custom_1", "!#$%&'*+-.^_`|~",
                                "0123456789AZaz"};

    for (size_t i = 0; i < sizeof(good_names) / sizeof(good_names[0]); i++) {

        ov_http_message *good = ov_http_create_status_string(
            (ov_http_message_config){0}, v11, 200, "OK");
        testrun(good);
        testrun(ov_http_message_add_header_string(good, good_names[i], "v"));
        testrun(ov_http_message_add_header(
            good, (ov_http_header){
                      .name = {.start = (uint8_t *)good_names[i],
                               .length = strlen(good_names[i])},
                      .value = MP("v")}));
        good = ov_http_message_free(good);
    }

    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name = MP("a\0b"), .value = MP("v")}));
    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name = MP("a"), .value = MP("v\rw")}));
    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name = MP("a"), .value = MP("v\nw")}));
    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name = MP("a"), .value = MP("v\0w")}));
    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name = {.start = (uint8_t *)"a",
                                       .length = (size_t)INT_MAX + 1},
                              .value = MP("v")}));
    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name = MP("a"),
                              .value = {.start = (uint8_t *)"v",
                                        .length = (size_t)INT_MAX + 1}}));
    testrun(!ov_http_message_add_header_string(msg, "a", "v\rw"));
    testrun(!ov_http_message_add_header_string(msg, "a", "v\nw"));
    testrun(!ov_http_message_add_header_string(msg, "a", "v\r\nSet-Cookie:x"));

    /* RFC 9110 5.5: no control characters within a field value, but the
     * tab. Only CR, LF and NUL were refused. */

    for (int c = 1; c < 256; c++) {

        char value[4] = {'v', (char)c, 'w', 0};

        bool invalid = ((c < 0x20) && ('\t' != c)) || (0x7f == c);

        testrun(len == msg->buffer->length);

        testrun(invalid != ov_http_message_add_header_string(msg, "a", value));
        msg->buffer->length = len;

        testrun(invalid !=
                ov_http_message_add_header(
                    msg, (ov_http_header){.name = MP("a"),
                                          .value = {.start = (uint8_t *)value,
                                                    .length = 3}}));
        msg->buffer->length = len;
    }

    testrun(len == msg->buffer->length);
    testrun(0 == memcmp("HTTP/1.1 200 OK\r\n", msg->buffer->start, len));

    /* a buffer in some inconsistent state is refused everywhere */

    size_t capacity = msg->buffer->capacity;
    msg->buffer->length = capacity + 1;
    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name = MP("a"), .value = MP("v")}));
    testrun(!ov_http_message_add_header_string(msg, "a", "v"));
    testrun(!ov_http_message_close_header(msg));
    testrun(!ov_http_message_add_body(msg, MP("body")));
    testrun(!ov_http_message_add_body_string(msg, "body"));
    testrun(!ov_http_is_request(msg, "GET"));
    msg->buffer->length = len;

    uint8_t *start = msg->buffer->start;
    msg->buffer->start = NULL;
    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name = MP("a"), .value = MP("v")}));
    testrun(!ov_http_message_add_header_string(msg, "a", "v"));
    testrun(!ov_http_message_close_header(msg));
    testrun(!ov_http_message_add_body(msg, MP("body")));
    testrun(!ov_http_message_add_body_string(msg, "body"));
    testrun(!ov_http_is_request(msg, "GET"));
    msg->buffer->start = start;

    ov_buffer *buffer = msg->buffer;
    msg->buffer = NULL;
    testrun(!ov_http_message_add_header(
        msg, (ov_http_header){.name = MP("a"), .value = MP("v")}));
    testrun(!ov_http_message_add_header_string(msg, "a", "v"));
    testrun(!ov_http_message_close_header(msg));
    testrun(!ov_http_message_add_body(msg, MP("body")));
    testrun(!ov_http_message_add_body_string(msg, "body"));
    testrun(!ov_http_is_request(msg, "GET"));
    testrun(!ov_http_message_set_date(msg));
    testrun(!ov_http_message_set_content_length(msg, 1));
    testrun(!ov_http_message_set_content_range(msg, 10, 1, 2));
    testrun(!ov_http_message_add_content_type(msg, "text/html", NULL));
    testrun(!ov_http_message_add_content_type(msg, "text/html", "utf-8"));
    msg->buffer = buffer;

    /* body: the header MUST be closed with an empty line */

    testrun(!ov_http_message_add_body(msg, MP("body")));
    testrun(!ov_http_message_add_body_string(msg, "body"));
    testrun(!ov_http_message_add_body_string(msg, ""));
    testrun(len == msg->buffer->length);

    // ...\n\n, ...\r\r\n, ...x\n\r\n instead of \r\n\r\n
    const char *unclosed[] = {"HTTP/1.1 200 OK\r\na:b\n\n",
                              "HTTP/1.1 200 OK\r\na:b\r\r\n",
                              "HTTP/1.1 200 OK\r\na:b\n\r\n",
                              "HTTP/1.1 200 OK\r\na:b\r\n\rx",
                              "HTTP/1.1 200 OK\r\na:bx\n\r\n", "\r\n\r\n"};

    for (size_t i = 0; i < sizeof(unclosed) / sizeof(unclosed[0]); i++) {

        testrun(ov_buffer_set(msg->buffer, unclosed[i], strlen(unclosed[i])));
        testrun(!ov_http_message_add_body(msg, MP("body")));
        testrun(!ov_http_message_add_body_string(msg, "body"));
        testrun(strlen(unclosed[i]) == msg->buffer->length);
    }

    msg = ov_http_message_free(msg);

    /* header and body larger than the buffer let the buffer grow */

    msg = ov_http_create_status_string(
        (ov_http_message_config){.buffer.default_size = 18}, v11, 200, "OK");
    testrun(msg);
    testrun(18 == msg->buffer->capacity);
    testrun(ov_http_message_close_header(msg));
    testrun(19 == msg->buffer->length);
    testrun(msg->buffer->capacity > 19);
    testrun(0 == memcmp("HTTP/1.1 200 OK\r\n\r\n", msg->buffer->start, 19));
    testrun(ov_http_message_add_body_string(
        msg, "some body larger than the default size of the buffer"));
    testrun(19 + 52 == msg->buffer->length);
    testrun(msg->buffer->capacity > 19 + 52);
    testrun(0 == memcmp("HTTP/1.1 200 OK\r\n\r\n"
                        "some body larger than the default size of the buffer",
                        msg->buffer->start, msg->buffer->length));
    testrun(0 == msg->buffer->start[msg->buffer->length]);
    // a body is added behind the empty line only
    testrun(!ov_http_message_add_body(msg, MP("++")));
    testrun(!ov_http_message_add_body_string(msg, "++"));
    testrun(19 + 52 == msg->buffer->length);
    msg = ov_http_message_free(msg);

    /* a line longer than max_bytes_line is refused and wiped */

    msg = ov_http_create_status_string(
        (ov_http_message_config){.header.max_bytes_line = 20}, v11, 200, "OK");
    testrun(msg);
    len = msg->buffer->length;
    testrun(!ov_http_message_set_content_range(msg, 1000000, 100000, 200000));
    testrun(len == msg->buffer->length);
    testrun(0 == msg->buffer->start[len]);
    testrun(!ov_http_message_add_content_type(msg, "application/json",
                                              "utf-8"));
    testrun(!ov_http_message_add_content_type(msg, "application/octet-stream",
                                              NULL));
    testrun(len == msg->buffer->length);
    testrun(ov_http_message_add_content_type(msg, "a/b", NULL));
    testrun(0 == memcmp("HTTP/1.1 200 OK\r\nContent-Type:a/b\r\n",
                        msg->buffer->start, msg->buffer->length));
    msg = ov_http_message_free(msg);

    /* content range */

    msg = ov_http_create_status_string((ov_http_message_config){0}, v11, 206,
                                       "Partial Content");
    testrun(msg);
    testrun(!ov_http_message_set_content_range(NULL, 100, 1, 2));
    testrun(ov_http_message_set_content_range(msg, 100, 1, 2));
    testrun(0 == memcmp("HTTP/1.1 206 Partial Content\r\n"
                        "Content-Range:bytes 1-2/100\r\n",
                        msg->buffer->start, msg->buffer->length));
    msg = ov_http_message_free(msg);

    /* responses built from a source without a usable start line config */

    testrun(!ov_http_status_not_found(NULL));
    testrun(!ov_http_status_forbidden(NULL));

    ov_http_message src = {.config.buffer.default_size = 16,
                           .version = v11};

    // status line does not fit the buffer of the config of the source
    testrun(!ov_http_status_not_found(&src));
    testrun(!ov_http_status_forbidden(&src));

    // date header exceeds the max line
    src.config.buffer.default_size = 100;
    src.config.header.max_bytes_line = 10;
    testrun(!ov_http_status_not_found(&src));
    testrun(!ov_http_status_forbidden(&src));

    // date header ok (37 bytes), content type of not found too long,
    // forbidden is fine
    src.config.header.max_bytes_line = 37;
    testrun(!ov_http_status_not_found(&src));
    msg = ov_http_status_forbidden(&src);
    testrun(msg);
    testrun(0 == memcmp("HTTP/1.1 403 Forbidden\r\nDate:", msg->buffer->start,
                        29));
    testrun(0 == memcmp("\r\nContent-Length:0\r\n\r\n",
                        msg->buffer->start + msg->buffer->length - 22, 22));
    msg = ov_http_message_free(msg);

    // defaults: the whole page is built
    src.config.header.max_bytes_line = 0;
    msg = ov_http_status_not_found(&src);
    testrun(msg);
    testrun(0 == memcmp("HTTP/1.1 404 Not Found\r\nDate:", msg->buffer->start,
                        29));
    testrun(NULL != strstr((char *)msg->buffer->start,
                           "\r\nContent-Length:123\r\n"
                           "Content-Type:text/html; charset=utf-8\r\n\r\n"
                           "<!doctype html>"));
    msg = ov_http_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_pointers_after_buffer_moved(void) {

    /* The pointers of a parsed message point into its buffer. Something
     * added moved the buffer (realloc), and they pointed to memory which
     * was freed. They are reset then: the message is to be parsed again. */

    ov_http_message *msg = ov_http_create_request_string(
        (ov_http_message_config){.buffer.default_size = 64},
        (ov_http_version){.major = 1, .minor = 1}, "GET", "/index.html");
    testrun(msg);
    testrun(ov_http_message_add_header_string(msg, "host", "openvocs.test"));

    // not closed yet: the start line and the header are parsed
    uint8_t *next = NULL;
    testrun(OV_HTTP_PARSER_PROGRESS ==
            ov_http_pointer_parse_message(msg, &next));

    const uintptr_t start = (uintptr_t)msg->buffer->start;
    const uint8_t *method = msg->request.method.start;
    testrun(method == msg->buffer->start);
    testrun(3 == msg->request.method.length);

    // added without a move: as they were
    testrun(ov_http_message_add_header_string(msg, "a", "b"));

    if (start == (uintptr_t)msg->buffer->start) {
        testrun(method == msg->request.method.start);
    }

    /* The buffer grows until it is moved. Something is allocated behind it
     * each time, so that it is not extended in place. */
    char value[512] = {0};
    memset(value, 'x', sizeof(value) - 1);

    void *behind[200] = {0};
    bool moved = false;

    for (size_t i = 0; (i < 200) && !moved; i++) {

        behind[i] = malloc(msg->buffer->capacity);
        testrun(behind[i]);

        testrun(ov_http_message_add_header_string(msg, "x-fill", value));
        moved = (start != (uintptr_t)msg->buffer->start);

        if (!moved)
            testrun(method == msg->request.method.start);
    }

    for (size_t i = 0; i < 200; i++)
        free(behind[i]);

    testrun(moved);

    testrun(NULL == msg->request.method.start);
    testrun(0 == msg->request.method.length);
    testrun(NULL == msg->request.uri.start);
    testrun(NULL == msg->status.phrase.start);
    testrun(NULL == msg->body.start);
    testrun(NULL == msg->chunk.start);

    for (size_t i = 0; i < msg->config.header.capacity; i++) {
        testrun(NULL == msg->header[i].name.start);
        testrun(NULL == msg->header[i].value.start);
    }

    // what does not point to the buffer stays
    testrun(1 == msg->version.major);
    testrun(1 == msg->version.minor);

    // the start line is found again nevertheless
    testrun(ov_http_is_request(msg, "GET"));

    msg = ov_http_message_free(msg);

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

    testrun_test(test_ov_http_create_status);
    testrun_test(test_ov_http_create_status_string);
    testrun_test(test_ov_http_status_not_found);
    testrun_test(test_ov_http_status_forbidden);
    testrun_test(test_ov_http_create_request);
    testrun_test(test_ov_http_create_request_string);
    testrun_test(test_ov_http_is_request);
    testrun_test(test_ov_http_message_add_header);
    testrun_test(test_ov_http_message_add_header_string);
    testrun_test(test_ov_http_message_add_content_type);
    testrun_test(test_ov_http_message_set_date);
    testrun_test(test_ov_http_message_set_content_length);
    testrun_test(test_ov_http_message_close_header);
    testrun_test(test_ov_http_message_add_body);
    testrun_test(test_ov_http_message_add_body_string);
    testrun_test(test_regression_security_hardening);
    testrun_test(check_builder_injection_and_limits);
    testrun_test(check_pointers_after_buffer_moved);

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
