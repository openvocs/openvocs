/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sip_builder_test.c
        @author         Markus Töpfer

        @date           2022-03-04

        Unit tests for ov_sip_builder.c.

        ------------------------------------------------------------------------
*/
#include "ov_sip_builder.c"
#include <ov_test/testrun.h>

static ov_sip_parser_state parse_string(const char *data,
                                        ov_sip_message **out,
                                        size_t *consumed) {

    uint8_t *next = NULL;

    ov_sip_parser_state state = ov_sip_parse_message_buffer(
        (uint8_t *)data, strlen(data), &next, out);

    if (consumed)
        *consumed = next - (uint8_t *)data;

    return state;
}

/*----------------------------------------------------------------------------*/

int test_regression_create_startline(void) {

    ov_sip_message_config config = {0};
    ov_sip_version version = {.major = 2, .minor = 0};

    /* Startline longer than the default buffer, uri within PATH_MAX (which
     * is 1024 on macOS) */

    char uri[PATH_MAX - 5] = {0};
    const size_t uri_length = sizeof(uri) - 1;
    config.buffer.default_size = uri_length;
    memset(uri, 'a', uri_length);
    memcpy(uri, "sip:", 4);
    memcpy(uri + uri_length - 2, "@b", 2); // a (long) user at host b

    ov_sip_message *msg = ov_sip_create_request(config, version, "INVITE", uri);
    testrun(msg);
    testrun(msg->buffer->length == strlen("INVITE  SIP/2.0\r\n") + uri_length);
    testrun(msg->buffer->length < msg->buffer->capacity);
    testrun(strlen((char *)msg->buffer->start) == msg->buffer->length);
    testrun(ov_sip_message_add_header(msg, "Via", "x"));
    testrun(ov_sip_message_close_header(msg));
    testrun(msg->buffer->length <= msg->buffer->capacity);
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun(uri_length == msg->request.uri.length);
    msg = ov_sip_message_free(msg);
    config = (ov_sip_message_config){0};

    char phrase[5001] = {0};
    memset(phrase, 'p', 5000);

    msg = ov_sip_create_status(config, version, 200, phrase);
    testrun(msg);
    testrun(msg->buffer->length == strlen("SIP/2.0 200 \r\n") + 5000);
    testrun(msg->buffer->length < msg->buffer->capacity);
    testrun(ov_sip_message_add_header(msg, "Via", "x"));
    testrun(ov_sip_message_close_header(msg));
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun(5000 == msg->status.phrase.length);
    msg = ov_sip_message_free(msg);

    /* the usual ones still work */

    msg = ov_sip_create_request(config, version, "INVITE", "sip:a@b");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "INVITE sip:a@b SIP/2.0\r\n"));
    msg = ov_sip_message_free(msg);

    msg = ov_sip_create_status(config, version, 404, "Not Found");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "SIP/2.0 404 Not Found\r\n"));
    msg = ov_sip_message_free(msg);

    testrun(!ov_sip_create_status(config, version, 99, "x"));
    testrun(!ov_sip_create_status(config, version, 200, NULL));
    testrun(!ov_sip_create_request(config, version, NULL, "sip:a@b"));
    testrun(!ov_sip_create_request(config, version, "INVITE", NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_message_templates(void) {

    /* The startline was copied with the capacity of the message buffer
     * out of some array of 1024 bytes. */

    ov_sip_message *msg = ov_sip_message_register("a@b");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "REGISTER sip:a@b SIP/2.0\r\n"));
    msg = ov_sip_message_free(msg);

    msg = ov_sip_message_options("a@b");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "OPTIONS sip:a@b SIP/2.0\r\n"));
    msg = ov_sip_message_free(msg);

    msg = ov_sip_message_bye("a@b");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "BYE sip:a@b SIP/2.0\r\n"));
    msg = ov_sip_message_free(msg);

    msg = ov_sip_message_invite("a@b");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "INVITE sip:a@b SIP/2.0\r\n"));
    testrun(ov_sip_message_add_header(msg, "Via", "x"));
    testrun(ov_sip_message_close_header(msg));
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun(ov_sip_is_request(msg, "INVITE"));
    msg = ov_sip_message_free(msg);

    msg = ov_sip_message_ack("a@b");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "ACK sip:a@b SIP/2.0\r\n"));
    msg = ov_sip_message_free(msg);

    msg = ov_sip_message_cancel("a@b");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "CANCEL sip:a@b SIP/2.0\r\n"));
    msg = ov_sip_message_free(msg);

    msg = ov_sip_message_response(180, "Ringing");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "SIP/2.0 180 Ringing\r\n"));
    msg = ov_sip_message_free(msg);

    testrun(!ov_sip_message_register(NULL));
    testrun(!ov_sip_message_response(200, NULL));

    /* some uri longer than the array: the line is not cut */

    char uri[2001] = {0};
    memset(uri, 'u', 2000);

    msg = ov_sip_message_invite(uri);
    testrun(msg);
    testrun(msg->buffer->length == strlen("INVITE sip: SIP/2.0\r\n") + 2000);
    testrun(msg->buffer->length < msg->buffer->capacity);
    testrun('\n' == msg->buffer->start[msg->buffer->length - 1]);
    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_is_request(void) {

    ov_sip_message *out = NULL;

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INV sip:a@b SIP/2.0\r\n\r\n", &out, NULL));
    testrun(out);
    testrun(ov_sip_is_request(out, "INV"));
    testrun(!ov_sip_is_request(out, "INVITE"));
    testrun(!ov_sip_is_request(out, "I"));
    out = ov_sip_message_free(out);

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\n\r\n", &out, NULL));
    testrun(out);
    testrun(ov_sip_is_request(out, "INVITE"));
    // methods are case-sensitive (RFC 3261 7.1)
    testrun(!ov_sip_is_request(out, "invite"));
    testrun(!ov_sip_is_request(out, "Invite"));
    testrun(!ov_sip_is_request(out, "INVITEXYZ"));
    testrun(!ov_sip_is_request(out, "INV"));
    testrun(!ov_sip_is_request(out, ""));
    testrun(!ov_sip_is_request(out, NULL));
    testrun(!ov_sip_is_request(NULL, "INVITE"));
    out = ov_sip_message_free(out);

    // an extension method in lower case is another method
    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("invite sip:a@b SIP/2.0\r\n\r\n", &out, NULL));
    testrun(out);
    testrun(ov_sip_is_request(out, "invite"));
    testrun(!ov_sip_is_request(out, "INVITE"));
    out = ov_sip_message_free(out);

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("SIP/2.0 200 OK\r\n\r\n", &out, NULL));
    testrun(out);
    testrun(!ov_sip_is_request(out, "SIP/2.0"));
    out = ov_sip_message_free(out);

    /* the same as ov_sip_message_method_is for a request, but a response
     * is no request, whatever its CSeq says */

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("SIP/2.0 200 OK\r\nCSeq: 1 INVITE\r\n\r\n", &out,
                         NULL));
    testrun(out);
    testrun(ov_sip_message_method_is(out, "INVITE"));
    testrun(!ov_sip_is_request(out, "INVITE"));
    out = ov_sip_message_free(out);

    /* a built message: its start line was never parsed into it, and the
     * buffer moves while it grows */

    out = ov_sip_message_options("a@b");
    testrun(out);
    testrun(ov_sip_is_request(out, "OPTIONS"));
    testrun(!ov_sip_is_request(out, "OPTION"));

    char value[200] = {0};
    memset(value, 'v', sizeof(value) - 1);
    size_t capacity = out->buffer->capacity;
    for (size_t i = 0; i < 64; i++)
        testrun(ov_sip_message_add_header(out, "X-Grow", value));
    testrun(out->buffer->capacity > capacity);

    testrun(ov_sip_is_request(out, "OPTIONS"));
    testrun(!ov_sip_is_request(out, "INVITE"));
    out = ov_sip_message_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t count_header(const ov_sip_message *msg, const char *name) {

    size_t count = 0;
    size_t index = 0;

    while (ov_sip_header_get_next(msg->header, msg->config.header.capacity,
                                  &index, name))
        count++;

    return count;
}

/*----------------------------------------------------------------------------*/

int test_regression_ack_from_msg(void) {

    ov_sip_message *in = NULL;

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\n"
                         "Via: v1\r\n"
                         "CSeq: 7 INVITE\r\n"
                         "Vi: keep\r\n"
                         "Cs: keep\r\n"
                         "Call-ID: abc\r\n"
                         "Content-Length: 3\r\n"
                         "\r\n"
                         "xyz",
                         &in, NULL));
    testrun(in);

    testrun(!ov_sip_message_ack_from_msg(NULL, "v2"));
    testrun(!ov_sip_message_ack_from_msg(in, NULL));

    ov_sip_message *ack = ov_sip_message_ack_from_msg(in, "v2");
    testrun(ack);

    testrun(ov_sip_is_request(ack, "ACK"));
    testrun(0 == strncmp("sip:a@b", (char *)ack->request.uri.start,
                         ack->request.uri.length));

    /* CSeq in the usual spelling is replaced, not doubled */

    testrun(1 == count_header(ack, "CSeq"));
    const ov_sip_header *header = ov_sip_header_get_unique(
        ack->header, ack->config.header.capacity, "cseq");
    testrun(header);
    testrun(5 == header->value.length);
    testrun(0 == strncmp("7 ACK", (char *)header->value.start, 5));

    testrun(1 == count_header(ack, "Via"));
    header = ov_sip_header_get_unique(ack->header, ack->config.header.capacity,
                                      "Via");
    testrun(header);
    testrun(2 == header->value.length);
    testrun(0 == strncmp("v2", (char *)header->value.start, 2));

    /* Some prefix of a name is some other header */

    testrun(1 == count_header(ack, "Vi"));
    testrun(1 == count_header(ack, "Cs"));
    testrun(1 == count_header(ack, "Call-ID"));

    /* The ACK has no body */

    testrun(0 == count_header(ack, "Content-Length"));
    testrun(0 == ack->body.length);

    ack = ov_sip_message_free(ack);
    in = ov_sip_message_free(in);

    /* compact form of via, any case of cseq */

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\n"
                         "v: v1\r\n"
                         "CSEQ: 18446744073709551615 INVITE\r\n"
                         "\r\n",
                         &in, NULL));
    testrun(in);
    ack = ov_sip_message_ack_from_msg(in, "v2");
    testrun(ack);
    testrun(0 == count_header(ack, "v"));
    testrun(1 == count_header(ack, "Via"));
    testrun(1 == count_header(ack, "CSeq"));
    header = ov_sip_header_get_unique(ack->header, ack->config.header.capacity,
                                      "CSeq");
    testrun(header);
    testrun(0 == strncmp("18446744073709551615 ACK",
                         (char *)header->value.start, header->value.length));
    ack = ov_sip_message_free(ack);
    in = ov_sip_message_free(in);

    /* CSeq missing, without number, out of range or without method */

    const char *bad[] = {"INVITE sip:a@b SIP/2.0\r\nVia: v1\r\n\r\n",
                         "INVITE sip:a@b SIP/2.0\r\nCSeq: INVITE\r\n\r\n",
                         "INVITE sip:a@b SIP/2.0\r\nCSeq: -7 INVITE\r\n\r\n",
                         "INVITE sip:a@b SIP/2.0\r\nCSeq: 7\r\n\r\n",
                         "INVITE sip:a@b SIP/2.0\r\n"
                         "CSeq: 18446744073709551616 INVITE\r\n\r\n",
                         "INVITE sip:a@b SIP/2.0\r\nCSeq: 7 INVITE\r\n"
                         "CSeq: 8 INVITE\r\n\r\n",
                         // some response has no uri
                         "SIP/2.0 200 OK\r\nCSeq: 7 INVITE\r\n\r\n"};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        testrun(OV_SIP_PARSER_SUCCESS == parse_string(bad[i], &in, NULL));
        testrun(in);
        testrun(!ov_sip_message_ack_from_msg(in, "v2"));
        in = ov_sip_message_free(in);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_copy(void) {

    ov_sip_message *in = NULL;
    ov_sip_message *out = NULL;

    testrun(!ov_sip_message_copy(NULL));
    testrun(!ov_sip_message_copy_header(NULL));

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nVia: v1\r\nl: 3\r\n\r\nxyz",
                         &in, NULL));
    testrun(in);

    out = ov_sip_message_copy(in);
    testrun(out);
    testrun(out->buffer->length == in->buffer->length);
    testrun(0 ==
            memcmp(out->buffer->start, in->buffer->start, in->buffer->length));
    out = ov_sip_message_free(out);

    out = ov_sip_message_copy_header(in);
    testrun(out);
    testrun(ov_buffer_equals(out->buffer,
                             "INVITE sip:a@b SIP/2.0\r\nVia:v1\r\nl:3\r\n"));
    out = ov_sip_message_free(out);
    in = ov_sip_message_free(in);

    /* some response has no method and no uri */

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("SIP/2.0 180 Ringing\r\nVia: v1\r\n\r\n", &in, NULL));
    testrun(in);

    out = ov_sip_message_copy_header(in);
    testrun(out);
    testrun(ov_buffer_equals(out->buffer, "SIP/2.0 180 Ringing\r\nVia:v1\r\n"));
    out = ov_sip_message_free(out);
    in = ov_sip_message_free(in);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_regression_add_content_type(void) {

    ov_sip_message *msg = ov_sip_message_invite("a@b");
    testrun(msg);

    testrun(!ov_sip_message_add_content_type(NULL, "application/sdp", NULL));
    testrun(!ov_sip_message_add_content_type(msg, NULL, "utf-8"));

    testrun(ov_sip_message_add_content_type(msg, "application/sdp", "utf-8"));
    testrun(ov_sip_message_add_content_type(msg, "text/plain", NULL));
    testrun(ov_buffer_equals(msg->buffer,
                             "INVITE sip:a@b SIP/2.0\r\n"
                             "Content-Type:application/sdp;charset=utf-8\r\n"
                             "Content-Type:text/plain\r\n"));

    /* nothing of the size of the input on the stack */

    size_t size = 32 * 1024 * 1024;
    char *charset = calloc(1, size);
    testrun(charset);
    memset(charset, 'c', size - 1);

    size_t length = msg->buffer->length;
    testrun(!ov_sip_message_add_content_type(msg, "text/plain", charset));
    testrun(!ov_sip_message_add_content_type(msg, charset, "utf-8"));
    testrun(length == msg->buffer->length);

    free(charset);
    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_regression_line_ends(void) {

    const char *bad[] = {"x\r\nEvil: 1", "x\r\n", "x\n y", "x\ry", "x\r"};

    ov_sip_message_config config = {0};
    ov_sip_version version = {.major = 2, .minor = 0};

    ov_sip_message *msg = ov_sip_message_response(200, "OK");
    testrun(msg);
    size_t length = msg->buffer->length;

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        ov_memory_pointer ptr = {.start = (const uint8_t *)bad[i],
                                 .length = strlen(bad[i])};
        ov_memory_pointer good = {.start = (const uint8_t *)"x", .length = 1};

        testrun(!ov_sip_message_add_header(msg, "Via", bad[i]));
        testrun(!ov_sip_message_add_header(msg, bad[i], "x"));
        testrun(!ov_sip_message_add_ptr_header(msg, "Via", &ptr));
        testrun(!ov_sip_message_add_ptr_header(msg, bad[i], &good));

        ov_sip_header header = {.name = good, .value = ptr};
        testrun(!ov_sip_message_add_header_copy(msg, &header));
        header = (ov_sip_header){.name = ptr, .value = good};
        testrun(!ov_sip_message_add_header_copy(msg, &header));

        testrun(length == msg->buffer->length);

        testrun(!ov_sip_message_response(200, bad[i]));
        testrun(!ov_sip_message_register(bad[i]));
        testrun(!ov_sip_create_status(config, version, 200, bad[i]));
        testrun(!ov_sip_create_request(config, version, "INVITE", bad[i]));
        testrun(!ov_sip_create_request(config, version, bad[i], "sip:x"));
    }

    // a folded value is one header
    testrun(ov_sip_message_add_header(msg, "Subject", "a\r\n b"));
    testrun(msg->buffer->length > length);

    msg = ov_sip_message_free(msg);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      BRANCH COVERAGE
 *
 *      ------------------------------------------------------------------------
 */

static bool set_buffer(ov_sip_message *msg, const char *string) {

    return ov_buffer_set(msg->buffer, string, strlen(string));
}

/*----------------------------------------------------------------------------*/

static ov_sip_parser_state parse_config(const char *data,
                                        ov_sip_message_config config,
                                        ov_sip_message **out) {

    uint8_t *next = NULL;

    return ov_sip_parse_message_buffer_config((const uint8_t *)data,
                                              strlen(data), config, &next, out);
}

/*----------------------------------------------------------------------------*/

int test_line_end_and_header_value(void) {

    testrun(!has_line_end(NULL));
    testrun(!has_line_end(""));
    testrun(!has_line_end("abc"));
    testrun(has_line_end("a\rb"));
    testrun(has_line_end("a\nb"));
    testrun(has_line_end("\r\n"));

    testrun(is_header_value((const uint8_t *)"", 0));
    testrun(is_header_value((const uint8_t *)"abc", 3));
    testrun(is_header_value((const uint8_t *)"a\r\n b", 5));
    testrun(is_header_value((const uint8_t *)"a\r\n\tb", 5));
    testrun(is_header_value((const uint8_t *)"a\r\n b\r\n\tc", 9));

    // CR without LF, with enough bytes behind it
    testrun(!is_header_value((const uint8_t *)"a\rbcd", 5));
    // CRLF without whitespace behind it
    testrun(!is_header_value((const uint8_t *)"a\r\nbc", 5));
    // CRLF at the end
    testrun(!is_header_value((const uint8_t *)"a\r\n", 3));
    testrun(!is_header_value((const uint8_t *)"a\r", 2));
    // LF alone
    testrun(!is_header_value((const uint8_t *)"a\nb", 3));
    // only the length given is checked
    testrun(is_header_value((const uint8_t *)"ab\r\nc", 2));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_message_set_startline(void) {

    ov_sip_message *msg = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg);

    const char *no_format = NULL;

    testrun(!message_set_startline(NULL, "%s", "x"));
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
    testrun(!message_set_startline(msg, no_format, "x"));
#pragma GCC diagnostic pop

    // a line of no bytes is no line
    testrun(!message_set_startline(msg, "%s", ""));
    testrun(0 == msg->buffer->length);

    ov_buffer *buffer = msg->buffer;
    msg->buffer = NULL;
    testrun(!message_set_startline(msg, "%s", "x"));
    msg->buffer = buffer;

    uint8_t *start = msg->buffer->start;
    msg->buffer->start = NULL;
    testrun(!message_set_startline(msg, "%s", "x"));
    msg->buffer->start = start;

    testrun(message_set_startline(msg, "%s %i\r\n", "abc", 12));
    testrun(ov_buffer_equals(msg->buffer, "abc 12\r\n"));

    // a second line replaces the first one
    testrun(message_set_startline(msg, "%s", "x"));
    testrun(ov_buffer_equals(msg->buffer, "x"));
    testrun(1 == msg->buffer->length);

    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_create_limits(void) {

    ov_sip_message_config config = {0};
    ov_sip_version version = {.major = 2, .minor = 0};

    /* status code is 3 digits */

    testrun(!ov_sip_create_status(config, version, 1000, "x"));
    testrun(!ov_sip_create_status(config, version, 0, "x"));

    ov_sip_message *msg = ov_sip_create_status(config, version, 999, "x");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "SIP/2.0 999 x\r\n"));
    msg = ov_sip_message_free(msg);

    msg = ov_sip_create_status(config, version, 100, "");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "SIP/2.0 100 \r\n"));
    msg = ov_sip_message_free(msg);

    version = (ov_sip_version){.major = 3, .minor = 1};
    msg = ov_sip_create_status(config, version, 200, "OK");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "SIP/3.1 200 OK\r\n"));
    msg = ov_sip_message_free(msg);
    version = (ov_sip_version){.major = 2, .minor = 0};

    /* method name is limited by the config */

    char method[IMPL_DEFAULT_MAX_METHOD_NAME + 2] = {0};
    memset(method, 'M', IMPL_DEFAULT_MAX_METHOD_NAME + 1);

    testrun(!ov_sip_create_request(config, version, method, "sip:a@b"));

    method[IMPL_DEFAULT_MAX_METHOD_NAME] = 0;
    msg = ov_sip_create_request(config, version, method, "sip:a@b");
    testrun(msg);
    testrun(msg->buffer->length ==
            IMPL_DEFAULT_MAX_METHOD_NAME + strlen(" sip:a@b SIP/2.0\r\n"));
    msg = ov_sip_message_free(msg);

    config.header.max_bytes_method_name = 3;
    testrun(!ov_sip_create_request(config, version, "INVITE", "sip:a@b"));
    msg = ov_sip_create_request(config, version, "BYE", "sip:a@b");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "BYE sip:a@b SIP/2.0\r\n"));
    testrun(3 == msg->config.header.max_bytes_method_name);
    msg = ov_sip_message_free(msg);
    config = (ov_sip_message_config){0};

    /* uri is limited to PATH_MAX */

    char *uri = calloc(1, PATH_MAX + 2);
    testrun(uri);
    memset(uri, 'u', PATH_MAX + 1);
    memcpy(uri, "sip:", 4);

    testrun(!ov_sip_create_request(config, version, "INVITE", uri));

    uri[PATH_MAX] = 0;
    msg = ov_sip_create_request(config, version, "INVITE", uri);
    testrun(msg);
    testrun(msg->buffer->length ==
            strlen("INVITE  SIP/2.0\r\n") + (size_t)PATH_MAX);
    msg = ov_sip_message_free(msg);

    free(uri);

    /* templates */

    testrun(!sip_request(NULL, "a@b"));
    testrun(!sip_request("INFO", NULL));
    testrun(!sip_request("IN\r\nFO", "a@b"));
    testrun(!sip_request("INFO", "a@b\n"));

    msg = sip_request("INFO", "a@b");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "INFO sip:a@b SIP/2.0\r\n"));
    msg = ov_sip_message_free(msg);

    testrun(!ov_sip_message_response(99, "x"));
    testrun(!ov_sip_message_response(1000, "x"));
    testrun(!ov_sip_message_response(0, "x"));

    msg = ov_sip_message_response(100, "Trying");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "SIP/2.0 100 Trying\r\n"));
    msg = ov_sip_message_free(msg);

    msg = ov_sip_message_response(999, "x");
    testrun(msg);
    testrun(ov_buffer_equals(msg->buffer, "SIP/2.0 999 x\r\n"));
    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_add_header_input(void) {

    ov_memory_pointer x = {.start = (const uint8_t *)"x", .length = 1};
    ov_memory_pointer none = {0};
    ov_sip_header header = {.name = x, .value = x};

    /* a message without start line gets no header */

    ov_sip_message *msg = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg);

    testrun(!ov_sip_message_add_header(msg, "Via", "x"));
    testrun(!ov_sip_message_add_ptr_header(msg, "Via", &x));
    testrun(!ov_sip_message_add_header_copy(msg, &header));
    testrun(!ov_sip_message_add_content_type(msg, "text/plain", NULL));
    testrun(!ov_sip_message_add_content_type(msg, "text/plain", "utf-8"));
    testrun(0 == msg->buffer->length);

    testrun(set_buffer(msg, "some nonsense\r\n"));
    size_t length = msg->buffer->length;

    testrun(!ov_sip_message_add_header(msg, "Via", "x"));
    testrun(!ov_sip_message_add_ptr_header(msg, "Via", &x));
    testrun(!ov_sip_message_add_header_copy(msg, &header));
    testrun(length == msg->buffer->length);

    // start line not complete
    testrun(set_buffer(msg, "SIP/2.0 200 OK"));
    testrun(!ov_sip_message_add_header(msg, "Via", "x"));
    testrun(!ov_sip_message_add_ptr_header(msg, "Via", &x));
    testrun(!ov_sip_message_add_header_copy(msg, &header));

    msg = ov_sip_message_free(msg);

    /* parameter */

    msg = ov_sip_message_response(200, "OK");
    testrun(msg);
    length = msg->buffer->length;

    testrun(!ov_sip_message_add_header(NULL, "Via", "x"));
    testrun(!ov_sip_message_add_header(msg, NULL, "x"));
    testrun(!ov_sip_message_add_header(msg, "Via", NULL));

    testrun(!ov_sip_message_add_ptr_header(NULL, "Via", &x));
    testrun(!ov_sip_message_add_ptr_header(msg, NULL, &x));
    testrun(!ov_sip_message_add_ptr_header(msg, "Via", NULL));
    testrun(!ov_sip_message_add_ptr_header(msg, "Via", &none));

    ov_memory_pointer huge = {.start = (const uint8_t *)"x",
                              .length = (size_t)INT_MAX + 1};
    testrun(!ov_sip_message_add_ptr_header(msg, "Via", &huge));

    testrun(!ov_sip_message_add_header_copy(NULL, &header));
    testrun(!ov_sip_message_add_header_copy(msg, NULL));

    header = (ov_sip_header){.name = none, .value = x};
    testrun(!ov_sip_message_add_header_copy(msg, &header));
    header = (ov_sip_header){.name = x, .value = none};
    testrun(!ov_sip_message_add_header_copy(msg, &header));
    header = (ov_sip_header){.name = huge, .value = x};
    testrun(!ov_sip_message_add_header_copy(msg, &header));
    header = (ov_sip_header){.name = x, .value = huge};
    testrun(!ov_sip_message_add_header_copy(msg, &header));
    header = (ov_sip_header){.name = x, .value = x};

    testrun(length == msg->buffer->length);

    /* buffer of the message missing or out of bounds */

    ov_buffer *buffer = msg->buffer;
    msg->buffer = NULL;

    testrun(!ov_sip_message_add_header(msg, "Via", "x"));
    testrun(!ov_sip_message_add_ptr_header(msg, "Via", &x));
    testrun(!ov_sip_message_add_header_copy(msg, &header));
    testrun(!ov_sip_message_close_header(msg));
    testrun(!ov_sip_message_add_body(msg, x));
    testrun(!ov_sip_message_add_body_string(msg, "x"));
    testrun(!ov_sip_is_request(msg, "INVITE"));
    testrun(!ov_sip_message_copy(msg));
    testrun(!ov_sip_message_copy_header(msg));

    msg->buffer = buffer;

    uint8_t *start = msg->buffer->start;
    msg->buffer->start = NULL;

    testrun(!ov_sip_message_add_header(msg, "Via", "x"));
    testrun(!ov_sip_message_add_ptr_header(msg, "Via", &x));
    testrun(!ov_sip_message_add_header_copy(msg, &header));
    testrun(!ov_sip_message_close_header(msg));
    testrun(!ov_sip_message_add_body(msg, x));
    testrun(!ov_sip_message_add_body_string(msg, "x"));
    testrun(!ov_sip_is_request(msg, "INVITE"));
    testrun(!ov_sip_message_copy(msg));
    testrun(!ov_sip_message_copy_header(msg));

    msg->buffer->start = start;

    msg->buffer->length = msg->buffer->capacity + 1;

    testrun(!ov_sip_message_add_header(msg, "Via", "x"));
    testrun(!ov_sip_message_add_ptr_header(msg, "Via", &x));
    testrun(!ov_sip_message_add_header_copy(msg, &header));
    testrun(!ov_sip_message_close_header(msg));
    testrun(!ov_sip_message_add_body(msg, x));
    testrun(!ov_sip_message_add_body_string(msg, "x"));

    msg->buffer->length = length;

    /* all three kinds, with a status line and a request line */

    testrun(ov_sip_message_add_header(msg, "A", "1"));
    testrun(ov_sip_message_add_ptr_header(msg, "B", &x));
    header = (ov_sip_header){
        .name = {.start = (const uint8_t *)"Cxx", .length = 1},
        .value = {.start = (const uint8_t *)"3yy", .length = 1}};
    testrun(ov_sip_message_add_header_copy(msg, &header));

    ov_memory_pointer folded = {.start = (const uint8_t *)"a\r\n\tb???",
                                .length = 5};
    testrun(ov_sip_message_add_ptr_header(msg, "D", &folded));

    testrun(ov_buffer_equals(msg->buffer, "SIP/2.0 200 OK\r\n"
                                          "A:1\r\n"
                                          "B:x\r\n"
                                          "C:3\r\n"
                                          "D:a\r\n\tb\r\n"));
    msg = ov_sip_message_free(msg);

    msg = ov_sip_message_bye("a@b");
    testrun(msg);
    testrun(ov_sip_message_add_ptr_header(msg, "B", &x));
    testrun(ov_sip_message_add_header_copy(msg, &header));
    testrun(ov_buffer_equals(msg->buffer, "BYE sip:a@b SIP/2.0\r\n"
                                          "B:x\r\n"
                                          "C:3\r\n"));
    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_add_header_limits(void) {

    ov_sip_message_config config = {.header.max_bytes_line = 16,
                                    .buffer.default_size = 32};
    ov_sip_version version = {.major = 2, .minor = 0};

    /* A line of more than max_bytes_line is refused, 16 is "K:" the value
     * and CRLF */

    ov_sip_message *msg = ov_sip_create_request(config, version, "BYE", "sip:a@b");
    testrun(msg);

    size_t length = msg->buffer->length;

    ov_memory_pointer val13 = {.start = (const uint8_t *)"0123456789abc",
                               .length = 13};
    ov_memory_pointer val12 = {.start = val13.start, .length = 12};
    ov_sip_header header = {
        .name = {.start = (const uint8_t *)"K", .length = 1}, .value = val13};

    testrun(!ov_sip_message_add_header(msg, "K", "0123456789abc"));
    testrun(length == msg->buffer->length);
    testrun(!ov_sip_message_add_ptr_header(msg, "K", &val13));
    testrun(length == msg->buffer->length);
    testrun(!ov_sip_message_add_header_copy(msg, &header));
    testrun(length == msg->buffer->length);

    // nothing of the line which was refused is left behind the length
    testrun(0 == msg->buffer->start[msg->buffer->length]);

    header.value = val12;

    testrun(ov_sip_message_add_header(msg, "K", "0123456789ab"));
    testrun(ov_sip_message_add_ptr_header(msg, "K", &val12));
    testrun(ov_sip_message_add_header_copy(msg, &header));

    testrun(ov_buffer_equals(msg->buffer, "BYE sip:a@b SIP/2.0\r\n"
                                          "K:0123456789ab\r\n"
                                          "K:0123456789ab\r\n"
                                          "K:0123456789ab\r\n"));
    testrun(msg->buffer->length < msg->buffer->capacity);

    msg = ov_sip_message_free(msg);

    /* The buffer grows with the headers: some small buffer and lines of
     * several times its size */

    config = (ov_sip_message_config){.buffer.default_size = 32};

    char value[301] = {0};
    memset(value, 'v', 300);

    ov_memory_pointer val300 = {.start = (const uint8_t *)value, .length = 300};
    header = (ov_sip_header){
        .name = {.start = (const uint8_t *)"Third", .length = 5},
        .value = val300};

    msg = ov_sip_create_request(config, version, "BYE", "sip:a@b");
    testrun(msg);
    length = msg->buffer->length;
    testrun(msg->buffer->capacity < 300);

    testrun(ov_sip_message_add_ptr_header(msg, "First", &val300));
    testrun(length + 308 == msg->buffer->length);
    testrun(msg->buffer->length < msg->buffer->capacity);

    testrun(ov_sip_message_add_header(msg, "Second", value));
    testrun(length + 308 + 309 == msg->buffer->length);
    testrun(msg->buffer->length < msg->buffer->capacity);

    testrun(ov_sip_message_add_header_copy(msg, &header));
    testrun(length + 308 + 309 + 308 == msg->buffer->length);
    testrun(msg->buffer->length < msg->buffer->capacity);

    testrun(ov_sip_message_close_header(msg));
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun(ov_sip_is_request(msg, "BYE"));

    const char *names[] = {"First", "Second", "Third"};

    for (size_t i = 0; i < 3; i++) {

        const ov_sip_header *h = ov_sip_header_get_unique(
            msg->header, msg->config.header.capacity, names[i]);
        testrun(h);
        testrun(300 == h->value.length);
        testrun(0 == memcmp(h->value.start, value, 300));
    }

    msg = ov_sip_message_free(msg);

    /* The same with a header copied first */

    msg = ov_sip_create_request(config, version, "BYE", "sip:a@b");
    testrun(msg);
    testrun(ov_sip_message_add_header_copy(msg, &header));
    testrun(length + 308 == msg->buffer->length);
    testrun(0 == memcmp(msg->buffer->start + length, "Third:vvv", 9));
    testrun(0 == memcmp(msg->buffer->start + msg->buffer->length - 4, "vv\r\n",
                        4));
    msg = ov_sip_message_free(msg);

    /* close header with a buffer which is full */

    config = (ov_sip_message_config){.buffer.default_size = 25};

    msg = ov_sip_create_request(config, version, "INVITE", "sip:a@b");
    testrun(msg);
    testrun(24 == msg->buffer->length);

    // whatever the buffer was created with: no room for the empty line
    msg->buffer->capacity = msg->buffer->length + 1;

    testrun(ov_sip_message_close_header(msg));
    testrun(26 == msg->buffer->length);
    testrun(msg->buffer->length < msg->buffer->capacity);
    testrun(ov_buffer_equals(msg->buffer, "INVITE sip:a@b SIP/2.0\r\n\r\n"));
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun(ov_sip_is_request(msg, "INVITE"));

    msg = ov_sip_message_free(msg);

    testrun(!ov_sip_message_close_header(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_add_body(void) {

    ov_memory_pointer body = {.start = (const uint8_t *)"xyz???", .length = 3};

    ov_sip_message *msg = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg);

    testrun(!ov_sip_message_add_body(NULL, body));
    testrun(!ov_sip_message_add_body_string(NULL, "xyz"));

    /* A body is added behind the empty line of some header only */

    const char *bad[] = {"",
                         "\r\n\r\n",       // less than a start line
                         "abcde",          // no line end at all
                         "abc\r\n\r\nX",   // last byte
                         "abcd\r\nX\n",    // CR of the empty line
                         "abcd\rX\r\n",    // LF of the last header
                         "abcdX\n\r\n",    // CR of the last header
                         "abcd\n\n\n\n",
                         "BYE sip:a@b SIP/2.0\r\n"};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        if (0 == bad[i][0]) {
            ov_buffer_clear(msg->buffer);
        } else {
            testrun(set_buffer(msg, bad[i]));
        }

        size_t length = msg->buffer->length;
        testrun(length == strlen(bad[i]));

        testrun(!ov_sip_message_add_body(msg, body));
        testrun(!ov_sip_message_add_body_string(msg, "xyz"));
        testrun(length == msg->buffer->length);
    }

    /* no body */

    testrun(set_buffer(msg, "BYE sip:a@b SIP/2.0\r\n\r\n"));

    testrun(!ov_sip_message_add_body(msg, (ov_memory_pointer){0}));
    testrun(!ov_sip_message_add_body(
        msg, (ov_memory_pointer){.start = body.start, .length = 0}));
    testrun(!ov_sip_message_add_body(
        msg, (ov_memory_pointer){.start = NULL, .length = 3}));
    testrun(!ov_sip_message_add_body_string(msg, NULL));
    testrun(!ov_sip_message_add_body_string(msg, ""));
    testrun(ov_buffer_equals(msg->buffer, "BYE sip:a@b SIP/2.0\r\n\r\n"));

    /* body */

    testrun(ov_sip_message_add_body(msg, body));
    testrun(ov_buffer_equals(msg->buffer, "BYE sip:a@b SIP/2.0\r\n\r\nxyz"));
    testrun(26 == msg->buffer->length);

    // some body is no empty line, nothing is added behind it
    testrun(!ov_sip_message_add_body(msg, body));
    testrun(!ov_sip_message_add_body_string(msg, "xyz"));
    testrun(26 == msg->buffer->length);

    testrun(set_buffer(msg, "BYE sip:a@b SIP/2.0\r\n\r\n"));
    testrun(ov_sip_message_add_body_string(msg, "abcd"));
    testrun(ov_buffer_equals(msg->buffer, "BYE sip:a@b SIP/2.0\r\n\r\nabcd"));
    testrun(27 == msg->buffer->length);
    testrun(0 == msg->buffer->start[27]);

    msg = ov_sip_message_free(msg);

    /* a body of more than the buffer */

    ov_sip_message_config config = {.buffer.default_size = 32};
    ov_sip_version version = {.major = 2, .minor = 0};

    char big[501] = {0};
    memset(big, 'b', 500);

    msg = ov_sip_create_request(config, version, "BYE", "sip:a@b");
    testrun(msg);
    testrun(ov_sip_message_add_header(msg, "l", "500"));
    testrun(ov_sip_message_close_header(msg));
    size_t length = msg->buffer->length;
    testrun(ov_sip_message_add_body(
        msg, (ov_memory_pointer){.start = (const uint8_t *)big, .length = 500}));
    testrun(length + 500 == msg->buffer->length);
    testrun(msg->buffer->length <= msg->buffer->capacity);
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun(500 == msg->body.length);
    testrun(0 == memcmp(msg->body.start, big, 500));
    msg = ov_sip_message_free(msg);

    msg = ov_sip_create_request(config, version, "BYE", "sip:a@b");
    testrun(msg);
    testrun(ov_sip_message_add_header(msg, "l", "500"));
    testrun(ov_sip_message_close_header(msg));
    testrun(ov_sip_message_add_body_string(msg, big));
    testrun(length + 500 == msg->buffer->length);
    testrun(msg->buffer->length < msg->buffer->capacity);
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun(500 == msg->body.length);
    testrun(0 == memcmp(msg->body.start, big, 500));
    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_start_line_and_names(void) {

    ov_sip_status status = {0};
    ov_sip_request request = {0};

    ov_sip_message *msg = ov_sip_message_bye("a@b");
    testrun(msg);

    testrun(!current_start_line(NULL, &status, &request));
    testrun(!current_start_line(msg, NULL, &request));
    testrun(!current_start_line(msg, &status, NULL));

    testrun(current_start_line(msg, &status, &request));
    testrun(0 == status.code);
    testrun(NULL == status.phrase.start);
    testrun(3 == request.method.length);
    testrun(0 == memcmp("BYE", request.method.start, 3));
    testrun(7 == request.uri.length);
    testrun(0 == memcmp("sip:a@b", request.uri.start, 7));

    /* the method is compared as a whole, case-sensitive (RFC 3261 7.1) */

    testrun(ov_sip_is_request(msg, "BYE"));
    testrun(!ov_sip_is_request(msg, "bye"));
    testrun(!ov_sip_is_request(msg, "ACK"));
    testrun(!ov_sip_is_request(msg, "BYX"));
    testrun(!ov_sip_is_request(msg, "BY"));

    msg = ov_sip_message_free(msg);

    msg = ov_sip_message_response(486, "Busy Here");
    testrun(msg);

    testrun(current_start_line(msg, &status, &request));
    testrun(486 == status.code);
    testrun(9 == status.phrase.length);
    testrun(0 == memcmp("Busy Here", status.phrase.start, 9));
    testrun(NULL == request.method.start);
    testrun(NULL == request.uri.start);
    testrun(!ov_sip_is_request(msg, "SIP/2.0"));

    // no start line at all
    testrun(set_buffer(msg, "nonsense\r\n"));
    status.code = 1;
    testrun(!current_start_line(msg, &status, &request));
    testrun(0 == status.code);
    testrun(!ov_sip_is_request(msg, "nonsense"));
    testrun(!ov_sip_message_copy_header(msg));
    testrun(!ov_sip_message_copy(msg));

    msg = ov_sip_message_free(msg);

    /* header names */

    ov_sip_header header = {
        .name = {.start = (const uint8_t *)"Via: x", .length = 3}};

    testrun(header_name_is(&header, "Via"));
    testrun(header_name_is(&header, "VIA"));
    testrun(header_name_is(&header, "via"));
    testrun(!header_name_is(&header, "Vi"));
    testrun(!header_name_is(&header, "Via:"));
    testrun(!header_name_is(&header, "Vib"));
    testrun(!header_name_is(&header, ""));
    testrun(!header_name_is(&header, NULL));
    testrun(!header_name_is(NULL, "Via"));

    header.name.start = NULL;
    testrun(!header_name_is(&header, "Via"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_copy_limits(void) {

    ov_sip_message *in = NULL;
    ov_sip_message *out = NULL;

    /* a copy of a message which is not complete is no message */

    in = ov_sip_message_bye("a@b");
    testrun(in);
    testrun(!ov_sip_message_copy(in));

    // but its start line is one
    out = ov_sip_message_copy_header(in);
    testrun(out);
    testrun(ov_buffer_equals(out->buffer, "BYE sip:a@b SIP/2.0\r\n"));
    out = ov_sip_message_free(out);

    testrun(ov_sip_message_add_header(in, "Via", "v1"));
    testrun(ov_sip_message_close_header(in));

    out = ov_sip_message_copy(in);
    testrun(out);
    testrun(out != in);
    testrun(out->buffer != in->buffer);
    testrun(ov_buffer_equals(out->buffer, "BYE sip:a@b SIP/2.0\r\nVia:v1\r\n\r\n"));
    testrun(ov_sip_is_request(out, "BYE"));
    testrun(1 == count_header(out, "Via"));
    out = ov_sip_message_free(out);
    in = ov_sip_message_free(in);

    /* a datagram without Content-Length: the rest of it is the body */

    const char *datagram = "MESSAGE sip:a@b SIP/2.0\r\nVia: v\r\n\r\nbody";
    in = ov_sip_parse_datagram((const uint8_t *)datagram, strlen(datagram),
                               (ov_sip_message_config){0});
    testrun(in);
    testrun(4 == in->body.length);
    out = ov_sip_message_copy(in);
    testrun(out);
    testrun(4 == out->body.length);
    testrun(0 == memcmp(out->body.start, "body", 4));
    testrun(out->body.start != in->body.start);
    out = ov_sip_message_free(out);
    in = ov_sip_message_free(in);

    /* the config of the message is used for the copy */

    char data[IMPL_DEFAULT_MAX_HEADER_LINE + 600] = {0};
    char value[IMPL_DEFAULT_MAX_HEADER_LINE + 501] = {0};
    memset(value, 'v', sizeof(value) - 1);

    snprintf(data, sizeof(data),
             "INVITE sip:a@b SIP/2.0\r\nCSeq: 7 INVITE\r\nX-Long: %s\r\n\r\n",
             value);

    ov_sip_message_config config = {.header.max_bytes_line = 10000};

    testrun(OV_SIP_PARSER_ERROR ==
            parse_config(data, (ov_sip_message_config){0}, &in));
    testrun(!in);

    testrun(OV_SIP_PARSER_SUCCESS == parse_config(data, config, &in));
    testrun(in);

    out = ov_sip_message_copy(in);
    testrun(out);
    testrun(out->buffer->length == strlen(data));
    testrun(0 == memcmp(out->buffer->start, data, strlen(data)));
    testrun(10000 == out->config.header.max_bytes_line);
    out = ov_sip_message_free(out);

    /* the copy of the header is done with the default config: a line of
     * more than the default is not copied, neither to some ACK */

    testrun(!ov_sip_message_copy_header(in));
    testrun(!ov_sip_message_ack_from_msg(in, "v2"));

    in = ov_sip_message_free(in);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *request_with_headers(size_t count) {

    /* INVITE with CSeq and count headers "X" */

    ov_sip_message *in = NULL;

    size_t size = 100 + count * 10;
    char *data = calloc(1, size);
    if (!data)
        return NULL;

    size_t used = (size_t)snprintf(data, size,
                                   "INVITE sip:a@b SIP/2.0\r\n"
                                   "CSeq: 4 INVITE\r\n");

    for (size_t i = 0; i < count; i++)
        used += (size_t)snprintf(data + used, size - used, "X: 1\r\n");

    snprintf(data + used, size - used, "\r\n");

    ov_sip_message_config config = {.header.capacity = 2 * count + 10};
    parse_config(data, config, &in);

    free(data);
    return in;
}

/*----------------------------------------------------------------------------*/

int test_ack_from_msg_limits(void) {

    ov_sip_message *in = NULL;
    ov_sip_message *ack = NULL;
    uint64_t cseq = 0;

    /* CSeq = 1*DIGIT LWS Method */

    const char *bad[] = {"INVITE sip:a@b SIP/2.0\r\nCSeq: 7x INVITE\r\n\r\n",
                         "INVITE sip:a@b SIP/2.0\r\nCSeq: 7-INVITE\r\n\r\n",
                         "INVITE sip:a@b SIP/2.0\r\nCSeq: x7 INVITE\r\n\r\n",
                         "INVITE sip:a@b SIP/2.0\r\nCSeq:\r\n\r\n"};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        testrun(OV_SIP_PARSER_SUCCESS == parse_string(bad[i], &in, NULL));
        testrun(in);
        cseq = 99;
        testrun(!process_cseq(in, &cseq));
        testrun(99 == cseq);
        testrun(!ov_sip_message_ack_from_msg(in, "v2"));
        in = ov_sip_message_free(in);
    }

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\n"
                         "Via: v1\r\n"
                         "cseq: 0042\tINVITE\r\n"
                         "l: 3\r\n"
                         "To: t\r\n"
                         "\r\n"
                         "xyz",
                         &in, NULL));
    testrun(in);

    testrun(process_cseq(in, &cseq));
    testrun(42 == cseq);

    /* the Via of the ACK is some header value */

    testrun(!ov_sip_message_ack_from_msg(in, "v2\r\nEvil: 1"));
    testrun(!ov_sip_message_ack_from_msg(in, "v2\n"));

    /* neither form of Content-Length is copied */

    ack = ov_sip_message_ack_from_msg(in, "v2");
    testrun(ack);
    testrun(ov_buffer_equals(ack->buffer, "ACK sip:a@b SIP/2.0\r\n"
                                          "To:t\r\n"
                                          "CSeq:42 ACK\r\n"
                                          "Via:v2\r\n"
                                          "\r\n"));
    testrun(0 == count_header(ack, "l"));
    testrun(0 == count_header(ack, "Content-Length"));
    testrun(1 == count_header(ack, "To"));
    testrun(NULL == ack->body.start);
    ack = ov_sip_message_free(ack);

    /* a request uri without bytes */

    size_t length = in->request.uri.length;
    in->request.uri.length = 0;
    testrun(!ov_sip_message_ack_from_msg(in, "v2"));
    in->request.uri.length = length;

    /* a CSeq without value */

    ov_sip_header *header = (ov_sip_header *)ov_sip_header_get_unique(
        in->header, in->config.header.capacity, "CSeq");
    testrun(header);

    const uint8_t *start = header->value.start;
    header->value.start = NULL;
    testrun(!process_cseq(in, &cseq));
    testrun(!ov_sip_message_ack_from_msg(in, "v2"));
    header->value.start = start;

    ack = ov_sip_message_ack_from_msg(in, "v2");
    testrun(ack);
    ack = ov_sip_message_free(ack);

    in = ov_sip_message_free(in);

    /* The ACK is created with the default config: CSeq and Via are added
     * to the headers copied, all of them MUST fit its header capacity */

    in = request_with_headers(IMPL_DEFAULT_HEADER_CAPACITY - 2);
    testrun(in);
    testrun(IMPL_DEFAULT_HEADER_CAPACITY - 2 == count_header(in, "X"));

    ack = ov_sip_message_ack_from_msg(in, "v2");
    testrun(ack);
    testrun(IMPL_DEFAULT_HEADER_CAPACITY - 2 == count_header(ack, "X"));
    testrun(1 == count_header(ack, "CSeq"));
    testrun(1 == count_header(ack, "Via"));
    testrun(ov_sip_is_request(ack, "ACK"));
    ack = ov_sip_message_free(ack);
    in = ov_sip_message_free(in);

    in = request_with_headers(IMPL_DEFAULT_HEADER_CAPACITY - 1);
    testrun(in);
    testrun(IMPL_DEFAULT_HEADER_CAPACITY - 1 == count_header(in, "X"));
    testrun(!ov_sip_message_ack_from_msg(in, "v2"));
    in = ov_sip_message_free(in);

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

    testrun_test(test_regression_create_startline);
    testrun_test(test_regression_message_templates);
    testrun_test(test_regression_is_request);
    testrun_test(test_regression_ack_from_msg);
    testrun_test(test_regression_copy);
    testrun_test(test_regression_add_content_type);
    testrun_test(test_regression_line_ends);
    testrun_test(test_line_end_and_header_value);
    testrun_test(test_message_set_startline);
    testrun_test(test_create_limits);
    testrun_test(test_add_header_input);
    testrun_test(test_add_header_limits);
    testrun_test(test_add_body);
    testrun_test(test_start_line_and_names);
    testrun_test(test_copy_limits);
    testrun_test(test_ack_from_msg_limits);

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
