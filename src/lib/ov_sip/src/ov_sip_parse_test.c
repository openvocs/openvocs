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
        @file           ov_sip_parse_test.c
        @author         Markus Töpfer

        @date           2022-03-04

        Unit tests for ov_sip_parse.c.

        ------------------------------------------------------------------------
*/
#include "ov_sip_parse.c"
#include <ov_test/testrun.h>

int test_ov_sip_parse_message_buffer(void) {

    ov_sip_message *out = NULL;

    char * start =  "INVITE sip:+14155552222@example.pstn.twilio.com SIP/2.0\r\n"
                    "Via: SIP/2.0/UDP 192.168.10.10:5060;branch=z9hG4bK776asdhds\r\n"
                    "Max-Forwards: 70\r\n"
                    "To: \"Bob\" <sip:+14155552222@example.pstn.twilio.com>\r\n"
                    "From: \"Alice\" <sip:+14155551111@example.pstn.twilio.com>;tag=1\r\n"
                    "Call-ID: a84b4c76e66710\r\n"
                    "CSeq: 1 INVITE\r\n"
                    "Contact: \"Alice\" <sip:+14155551111@192.168.10.10:5060>\r\n"
                    "Diversion: \"Sales\" <sip:+14155550000@example.pstn.twilio.com>\r\n"
                    "P-Asserted-Identity: \"Alice\" <sip:+14155551111@example.pstn.twilio.com>\r\n"
                    "Content-Length: 0\r\n"
                    "\r\n"
                    "NEXT";

    size_t len = strlen(start);
    uint8_t *next = NULL;

    ov_sip_parser_state state = ov_sip_parse_message_buffer(
        (uint8_t*) start, len, &next, &out);

    testrun(state == OV_SIP_PARSER_SUCCESS);
    testrun(out);
    testrun(next[0] == 'N');
    testrun(next == (uint8_t*) start + out->buffer->length);

    out = ov_sip_message_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *exact_message(ov_sip_message_config config,
                                     const char *data, size_t len,
                                     size_t alloc) {

    ov_sip_message *msg = ov_sip_message_create(config);
    if (!msg)
        return NULL;

    free(msg->buffer->start);
    msg->buffer->start = malloc(alloc);
    memcpy(msg->buffer->start, data, alloc);
    msg->buffer->capacity = alloc;
    msg->buffer->length = len;

    return msg;
}

/*----------------------------------------------------------------------------*/

static ov_sip_parser_state parse_exact(const char *data) {

    size_t len = strlen(data);

    ov_sip_message *msg =
        exact_message((ov_sip_message_config){0}, data, len, len);

    ov_sip_parser_state state = ov_sip_parse_message(msg, NULL);
    ov_sip_message_free_uncached(msg);

    return state;
}

/*----------------------------------------------------------------------------*/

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

int test_regression_content_length(void) {

    ov_sip_message *out = NULL;
    size_t consumed = 0;

    /* valid */

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nContent-Length: 3\r\n\r\n"
                         "xyzNEXT",
                         &out, &consumed));
    testrun(out);
    testrun(3 == out->body.length);
    testrun(0 == memcmp(out->body.start, "xyz", 3));
    testrun(consumed == strlen("INVITE sip:a@b SIP/2.0\r\nContent-Length: 3"
                               "\r\n\r\nxyz"));
    out = ov_sip_message_free(out);

    /* body not complete */

    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nContent-Length: 3\r\n\r\n"
                         "xy",
                         &out, &consumed));
    testrun(!out);
    testrun(0 == consumed);

    /* compact form */

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nl: 3\r\n\r\nxyzNEXT", &out,
                         &consumed));
    testrun(out);
    testrun(3 == out->body.length);
    testrun(consumed == strlen("INVITE sip:a@b SIP/2.0\r\nl: 3\r\n\r\nxyz"));
    out = ov_sip_message_free(out);

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nL:3  \r\n\r\nxyz", &out,
                         &consumed));
    testrun(out);
    testrun(3 == out->body.length);
    out = ov_sip_message_free(out);

    /* long and compact form, or one of them twice */

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nl: 3\r\n"
                         "Content-Length: 3\r\n\r\nxyz",
                         &out, &consumed));
    testrun(!out);

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nl: 3\r\nl: 3\r\n\r\nxyz",
                         &out, &consumed));

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nContent-Length: 3\r\n"
                         "content-length: 3\r\n\r\nxyz",
                         &out, &consumed));

    /* sign */

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nContent-Length: -1\r\n\r\n",
                         &out, &consumed));
    testrun(!out);
    testrun(0 == consumed);

    // minus the size of the header: a message of 0 bytes
    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nContent-Length: -47\r\n"
                         "\r\n",
                         &out, &consumed));
    testrun(!out);

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nContent-Length: +3\r\n\r\n"
                         "xyz",
                         &out, &consumed));

    /* empty value: the length MUST NOT be read out of the body */

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nContent-Length:\r\n\r\n"
                         "3\r\nxyz",
                         &out, &consumed));
    testrun(!out);

    /* no number */

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nContent-Length: 3 4\r\n"
                         "\r\nxyz",
                         &out, &consumed));

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nContent-Length: 0x3\r\n"
                         "\r\nxyz",
                         &out, &consumed));

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nContent-Length: abc\r\n"
                         "\r\nxyz",
                         &out, &consumed));

    /* range: never to be completed within the max message size */

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\n"
                         "Content-Length: 9223372036854775807\r\n\r\nxyz",
                         &out, &consumed));

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\n"
                         "Content-Length: 99999999999999999999999999\r\n\r\n",
                         &out, &consumed));

    testrun(OV_SIP_PARSER_ERROR ==
            parse_string("INVITE sip:a@b SIP/2.0\r\n"
                         "Content-Length: 1048577\r\n\r\n",
                         &out, &consumed));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_status_line(void) {

    /* CR is the last byte received, LF is behind the length of the buffer:
     * the line is NOT complete. */

    const char *data = "SIP/2.0 200 OK\r\n";

    ov_sip_message *msg =
        exact_message((ov_sip_message_config){0}, data, 15, 16);
    testrun(msg);

    testrun(OV_SIP_PARSER_PROGRESS == ov_sip_parse_message(msg, NULL));

    msg->buffer->length = 16;
    testrun(OV_SIP_PARSER_PROGRESS == ov_sip_parse_message(msg, NULL));
    testrun(NULL == ov_sip_message_free_uncached(msg));

    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("SIP/2.0 200 OK"));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("SIP/2.0 200 O"));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("SIP/2.0 200 "));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("SIP/2.0 200"));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("SIP/2.0 "));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("SIP/2.0"));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("SIP/"));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("S"));
    testrun(OV_SIP_PARSER_SUCCESS == parse_exact("SIP/2.0 200 OK\r\n\r\n"));

    ov_sip_message *out = NULL;
    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("SIP/2.0 200 OK\r\n\r\n", &out, NULL));
    testrun(out);
    testrun(200 == out->status.code);
    testrun(2 == out->status.phrase.length);
    out = ov_sip_message_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_no_read_behind_length(void) {

    /* Buffers of exactly the size of the content, nothing MUST be read
     * behind them (checked by the sanitizer build). */

    testrun(OV_SIP_PARSER_PROGRESS == parse_exact(" "));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("    "));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("\t \t"));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("INVITE"));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("INVITE "));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("INVITE sip:a@b"));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("INVITE sip:a@b "));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("INVITE sip:a@b  "));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("INVITE sip:a@b   SIP/"));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("INVITE sip:a@b  SIP"));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("INVITE sip:a@b SIP/2."));
    testrun(OV_SIP_PARSER_PROGRESS == parse_exact("INVITE sip:a@b SIP/2.0"));
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r"));
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\n"));
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\nVia"));
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\nVia:"));
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\nVia:   "));
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\nVia: x"));
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\nVia: x\r"));
    // the byte behind CRLF decides about folding and is not there yet
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\nVia: x\r\n"));
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\nVia: xxxxxxxxxxxxxxxx\r\n "));
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\nVia: xxxxxxxxxxxxxxxx\r\n "
                        "y\r\n"));
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\nVia: x\r\n\r"));
    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\nVia: x\r\n\r\n"));
    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_exact("INVITE sip:a@b SIP/2.0\r\nVia: xxxxxxxxxxxxxxxx\r\n "
                        "y\r\n\r\n"));

    /* Folded header: the bytes behind length are NOT part of the value */

    const char *data = "INVITE sip:a@b SIP/2.0\r\nVia: xxxxxxxxxxxxxxxx\r\n "
                       "y\r\n\r\n";

    size_t len = strlen("INVITE sip:a@b SIP/2.0\r\nVia: xxxxxxxxxxxxxxxx\r\n ");

    ov_sip_message *msg =
        exact_message((ov_sip_message_config){0}, data, len, strlen(data));
    testrun(msg);

    testrun(OV_SIP_PARSER_PROGRESS == ov_sip_parse_message(msg, NULL));
    msg->buffer->length = strlen(data);
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun(msg->header[0].value.length == strlen("xxxxxxxxxxxxxxxx\r\n y"));
    testrun(NULL == ov_sip_message_free_uncached(msg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_empty_header_value(void) {

    ov_sip_message *out = NULL;

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nSubject: \r\nVia: x\r\n"
                         "\r\n",
                         &out, NULL));
    testrun(out);
    testrun(0 == strncmp("Subject", (char *)out->header[0].name.start,
                         out->header[0].name.length));
    testrun(0 == out->header[0].value.length);
    testrun(0 == strncmp("Via", (char *)out->header[1].name.start,
                         out->header[1].name.length));
    testrun(1 == out->header[1].value.length);
    testrun('x' == out->header[1].value.start[0]);
    out = ov_sip_message_free(out);

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nSubject: \t  \r\nVia: x\r\n"
                         "\r\n",
                         &out, NULL));
    testrun(out);
    testrun(0 == out->header[0].value.length);
    testrun(1 == out->header[1].value.length);
    out = ov_sip_message_free(out);

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nSubject:\r\nVia: x\r\n"
                         "\r\n",
                         &out, NULL));
    testrun(out);
    testrun(0 == out->header[0].value.length);
    out = ov_sip_message_free(out);

    /* whitespace around some value is not part of the value */

    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_string("INVITE sip:a@b SIP/2.0\r\nSubject:   a b \t \r\n\r\n",
                         &out, NULL));
    testrun(out);
    testrun(3 == out->header[0].value.length);
    testrun(0 == strncmp("a b", (char *)out->header[0].value.start, 3));
    out = ov_sip_message_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_header_capacity(void) {

    ov_sip_message_config config = {.header.capacity = 3};

    const char *three = "INVITE sip:a@b SIP/2.0\r\na: 1\r\nb: 2\r\nc: 3\r\n\r\n";
    const char *four =
        "INVITE sip:a@b SIP/2.0\r\na: 1\r\nb: 2\r\nc: 3\r\nd: 4\r\n\r\n";

    ov_sip_message *msg = ov_sip_message_create(config);
    testrun(msg);
    testrun(3 == msg->config.header.capacity);

    /* exactly as many header as the capacity */

    testrun(ov_buffer_set(msg->buffer, three, strlen(three)));
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun('c' == msg->header[2].name.start[0]);

    testrun(ov_buffer_set(msg->buffer, three, strlen(three) - 2));
    testrun(OV_SIP_PARSER_PROGRESS == ov_sip_parse_message(msg, NULL));

    testrun(ov_buffer_set(msg->buffer, four, strlen(four)));
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, NULL));

    /* no header of an earlier parsing is left */

    const char *one = "INVITE sip:a@b SIP/2.0\r\na: 1\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, one, strlen(one)));
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun(NULL != msg->header[0].name.start);
    testrun(NULL == msg->header[1].name.start);
    testrun(NULL == msg->header[2].name.start);

    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_max_message_size(void) {

    ov_sip_message_config config =
        ov_sip_message_config_init((ov_sip_message_config){0});

    testrun(IMPL_DEFAULT_MAX_MESSAGE_SIZE == config.buffer.max_size);

    config = (ov_sip_message_config){.buffer.max_size = 64};

    char data[200] = {0};
    memset(data, 'A', 199);
    memcpy(data, "SIP/2.0 200 ", 12);

    ov_sip_message *msg = ov_sip_message_create(config);
    testrun(msg);
    testrun(64 == msg->config.buffer.max_size);

    /* some line without end */

    testrun(ov_buffer_set(msg->buffer, data, 63));
    testrun(OV_SIP_PARSER_PROGRESS == ov_sip_parse_message(msg, NULL));

    testrun(ov_buffer_set(msg->buffer, data, 64));
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, NULL));

    testrun(ov_buffer_set(msg->buffer, data, 199));
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, NULL));

    /* some body bigger than allowed */

    const char *body = "SIP/2.0 200 OK\r\nl: 40\r\n\r\n";
    testrun(25 == strlen(body));
    testrun(ov_buffer_set(msg->buffer, body, strlen(body)));
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, NULL));

    body = "SIP/2.0 200 OK\r\nl: 39\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, body, strlen(body)));
    testrun(OV_SIP_PARSER_PROGRESS == ov_sip_parse_message(msg, NULL));

    /* complete at once, but bigger than allowed */

    const char *big = "SIP/2.0 200 OK\r\n"
                      "a: 0123456789012345678901234567890123456789\r\n"
                      "b: 0123456789012345678901234567890123456789\r\n\r\n";
    testrun(ov_buffer_set(msg->buffer, big, strlen(big)));
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, NULL));

    msg = ov_sip_message_free(msg);

    /* default limit */

    size_t size = IMPL_DEFAULT_MAX_MESSAGE_SIZE + 10;
    char *huge = calloc(1, size);
    testrun(huge);
    memset(huge, 'A', size);
    memcpy(huge, "SIP/2.0 200 ", 12);

    ov_sip_message *out = NULL;
    uint8_t *next = NULL;

    testrun(OV_SIP_PARSER_PROGRESS ==
            ov_sip_parse_message_buffer((uint8_t *)huge, 5000, &next, &out));
    testrun(!out);

    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_parse_message_buffer((uint8_t *)huge, size, &next, &out));
    testrun(!out);

    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_parse_message_buffer_config((uint8_t *)huge, 5000, config,
                                               &next, &out));
    testrun(!out);

    free(huge);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


int test_regression_message_pop(void) {

    ov_sip_message_config config = {0};
    ov_sip_parser_state state = OV_SIP_PARSER_SUCCESS;

    testrun(!ov_sip_message_pop(NULL, &config, &state));
    testrun(OV_SIP_PARSER_ERROR == state);

    ov_buffer *buffer = ov_buffer_create(100);
    ov_buffer *input = buffer;

    testrun(!ov_sip_message_pop(&input, NULL, &state));
    testrun(!ov_sip_message_pop(&input, &config, NULL));
    testrun(input == buffer);

    /* empty */

    state = OV_SIP_PARSER_ERROR;
    testrun(!ov_sip_message_pop(&input, &config, &state));
    testrun(OV_SIP_PARSER_PROGRESS == state);
    testrun(input == buffer);

    /* PROGRESS: nothing returned, the buffer stays with the caller */

    const char *part = "INVITE sip:a@b SIP/2.0\r\nVia: x\r\n";
    testrun(ov_buffer_set(buffer, part, strlen(part)));

    state = OV_SIP_PARSER_ERROR;
    testrun(!ov_sip_message_pop(&input, &config, &state));
    testrun(OV_SIP_PARSER_PROGRESS == state);
    testrun(input == buffer);
    testrun(buffer->length == strlen(part));
    testrun(0 == memcmp(buffer->start, part, strlen(part)));

    /* ERROR: nothing returned, the buffer stays with the caller */

    const char *bad = "INVITE sip:a@b SIP/2.0\r\nContent-Length: -1\r\n\r\n";
    testrun(ov_buffer_set(buffer, bad, strlen(bad)));

    state = OV_SIP_PARSER_SUCCESS;
    testrun(!ov_sip_message_pop(&input, &config, &state));
    testrun(OV_SIP_PARSER_ERROR == state);
    testrun(input == buffer);
    testrun(buffer->length == strlen(bad));
    testrun(0 == memcmp(buffer->start, bad, strlen(bad)));

    /* SUCCESS with some bytes behind the message, config of zeros */

    const char *two = "INVITE sip:a@b SIP/2.0\r\nVia: x\r\n\r\nBYE sip";
    testrun(ov_buffer_set(buffer, two, strlen(two)));

    ov_sip_message *msg = ov_sip_message_pop(&input, &config, &state);
    testrun(msg);
    testrun(OV_SIP_PARSER_SUCCESS == state);
    testrun(msg->buffer == buffer);
    testrun(msg->buffer->length ==
            strlen("INVITE sip:a@b SIP/2.0\r\nVia: x\r\n\r\n"));
    testrun(ov_sip_is_request(msg, "INVITE"));
    testrun(input);
    testrun(input != buffer);
    testrun(ov_buffer_equals(input, "BYE sip"));
    // all of its header slots are known: usable again from the cache
    testrun(msg->header_allocated == msg->config.header.capacity);
    testrun(0 < msg->header_allocated);
    msg = ov_sip_message_free(msg);

    /* SUCCESS without anything left */

    buffer = input;
    const char *one = "BYE sip:a@b SIP/2.0\r\n\r\n";
    testrun(ov_buffer_set(buffer, one, strlen(one)));

    msg = ov_sip_message_pop(&input, &config, &state);
    testrun(msg);
    testrun(OV_SIP_PARSER_SUCCESS == state);
    testrun(msg->buffer == buffer);
    testrun(NULL == input);
    msg = ov_sip_message_free(msg);

    /* buffer without data */

    buffer = ov_buffer_create(10);
    testrun(buffer);
    free(buffer->start);
    buffer->start = NULL;
    buffer->capacity = 0;

    input = buffer;
    state = OV_SIP_PARSER_ERROR;
    testrun(!ov_sip_message_pop(&input, &config, &state));
    testrun(OV_SIP_PARSER_PROGRESS == state);
    testrun(input == buffer);
    testrun(NULL == ov_buffer_free(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_parse_message_buffer_input(void) {

    ov_sip_message *out = (ov_sip_message *)0x1;
    uint8_t *next = NULL;
    const char *data = "INVITE sip:a@b SIP/2.0\r\nVia: x\r\n\r\n";

    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_parse_message_buffer(NULL, 10, &next, &out));
    testrun(NULL == out);

    out = (ov_sip_message *)0x1;
    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_parse_message_buffer((uint8_t *)data, 0, &next, &out));
    testrun(NULL == out);
    testrun(next == (uint8_t *)data);

    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_parse_message_buffer((uint8_t *)data, strlen(data), NULL,
                                        &out));
    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_parse_message_buffer((uint8_t *)data, strlen(data), &next,
                                        NULL));

    /* PROGRESS and ERROR: next is the start, nothing is consumed */

    next = NULL;
    out = (ov_sip_message *)0x1;
    testrun(OV_SIP_PARSER_PROGRESS ==
            ov_sip_parse_message_buffer((uint8_t *)data, 10, &next, &out));
    testrun(NULL == out);
    testrun(next == (uint8_t *)data);

    next = NULL;
    out = (ov_sip_message *)0x1;
    /* empty lines only: no message yet (RFC 3261 7.5) */
    testrun(OV_SIP_PARSER_PROGRESS ==
            ov_sip_parse_message_buffer((uint8_t *)"\r\n\r\n", 4, &next, &out));
    testrun(NULL == out);

    testrun(OV_SIP_PARSER_SUCCESS ==
            ov_sip_parse_message_buffer((uint8_t *)data, strlen(data), &next,
                                        &out));
    testrun(out);
    testrun(next == (uint8_t *)data + strlen(data));
    out = ov_sip_message_free(out);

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

static ov_sip_parser_state version_of(const char *data, ov_sip_version *out) {

    return parse_version((const uint8_t *)data, strlen(data), out);
}

/*----------------------------------------------------------------------------*/

int test_parse_version(void) {

    ov_sip_version version = {0};

    testrun(OV_SIP_PARSER_ERROR == parse_version(NULL, 7, &version));
    testrun(OV_SIP_PARSER_ERROR ==
            parse_version((const uint8_t *)"SIP/2.0", 7, NULL));
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_version((const uint8_t *)"SIP/2.0", 0, &version));

    testrun(OV_SIP_PARSER_PROGRESS == version_of("   ", &version));
    testrun(OV_SIP_PARSER_PROGRESS == version_of("S", &version));
    testrun(OV_SIP_PARSER_PROGRESS == version_of("SIP", &version));
    testrun(OV_SIP_PARSER_PROGRESS == version_of("SIP/", &version));
    testrun(OV_SIP_PARSER_PROGRESS == version_of("SIP/2", &version));
    testrun(OV_SIP_PARSER_PROGRESS == version_of("SIP/2.", &version));

    testrun(OV_SIP_PARSER_ERROR == version_of("X", &version));
    testrun(OV_SIP_PARSER_ERROR == version_of("SIX/2.0", &version));
    testrun(OV_SIP_PARSER_ERROR == version_of("SIP-2.0", &version));
    testrun(OV_SIP_PARSER_ERROR == version_of("SIP/x", &version));
    testrun(OV_SIP_PARSER_ERROR == version_of("SIP/x.0", &version));
    testrun(OV_SIP_PARSER_ERROR == version_of("SIP/2x", &version));
    testrun(OV_SIP_PARSER_ERROR == version_of("SIP/2,0", &version));
    testrun(OV_SIP_PARSER_ERROR == version_of("SIP/2.x", &version));
    testrun(OV_SIP_PARSER_ERROR == version_of("HTTP/1.1", &version));

    testrun(0 == version.major);
    testrun(0 == version.minor);

    testrun(OV_SIP_PARSER_SUCCESS == version_of("SIP/2.0", &version));
    testrun(2 == version.major);
    testrun(0 == version.minor);

    testrun(OV_SIP_PARSER_SUCCESS == version_of(" \tsip/3.1 rest", &version));
    testrun(3 == version.major);
    testrun(1 == version.minor);

    // only the length given is read
    testrun(OV_SIP_PARSER_PROGRESS ==
            parse_version((const uint8_t *)"SIP/2.0", 6, &version));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_parser_state status_of(const char *data, ov_sip_status *status,
                                     uint8_t **next) {

    ov_sip_version version = {0};
    *status = (ov_sip_status){0};

    return ov_sip_i_parse_status_line((const uint8_t *)data, strlen(data),
                                      status, &version, next);
}

/*----------------------------------------------------------------------------*/

int test_parse_status_line(void) {

    ov_sip_status status = {0};
    ov_sip_version version = {0};
    uint8_t *next = NULL;

    const char *data = "SIP/2.0 404 Not Found\r\nrest";
    const uint8_t *buf = (const uint8_t *)data;

    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_i_parse_status_line(NULL, 10, &status, &version, &next));
    testrun(OV_SIP_PARSER_ERROR == ov_sip_i_parse_status_line(
                                       buf, strlen(data), NULL, &version, &next));
    testrun(OV_SIP_PARSER_ERROR == ov_sip_i_parse_status_line(
                                       buf, strlen(data), &status, NULL, &next));
    testrun(NULL == next);

    testrun(OV_SIP_PARSER_SUCCESS ==
            ov_sip_i_parse_status_line(buf, strlen(data), &status, &version,
                                       &next));
    testrun(404 == status.code);
    testrun(9 == status.phrase.length);
    testrun(0 == memcmp("Not Found", status.phrase.start, 9));
    testrun(2 == version.major);
    testrun(0 == version.minor);
    testrun(next == buf + strlen("SIP/2.0 404 Not Found\r\n"));

    // next is optional
    status = (ov_sip_status){0};
    testrun(OV_SIP_PARSER_SUCCESS ==
            ov_sip_i_parse_status_line(buf, strlen(data), &status, &version,
                                       NULL));
    testrun(404 == status.code);

    /* leading whitespace is ignored, the phrase may be empty or contain
     * whitespace */

    data = " \tSIP/2.0 180 \r\n";
    testrun(OV_SIP_PARSER_SUCCESS == status_of(data, &status, &next));
    testrun(180 == status.code);
    testrun(0 == status.phrase.length);
    testrun(next == (const uint8_t *)data + strlen(data));

    testrun(OV_SIP_PARSER_SUCCESS ==
            status_of("SIP/2.0 699 a\tb c\r\n", &status, &next));
    testrun(699 == status.code);
    testrun(5 == status.phrase.length);

    /* 7xx .. 9xx are parsed (the validation refuses them) */
    testrun(OV_SIP_PARSER_SUCCESS ==
            status_of("SIP/2.0 700 OK\r\n", &status, &next));
    testrun(700 == status.code);
    testrun(OV_SIP_PARSER_SUCCESS ==
            status_of("SIP/2.0 999 OK\r\n", &status, &next));
    testrun(999 == status.code);

    testrun(OV_SIP_PARSER_SUCCESS ==
            status_of("SIP/2.0 100 Trying\r\n", &status, &next));
    testrun(100 == status.code);

    /* not complete */

    testrun(OV_SIP_PARSER_PROGRESS == status_of("", &status, &next));
    testrun(OV_SIP_PARSER_PROGRESS == status_of("SIP/2.0", &status, &next));
    testrun(OV_SIP_PARSER_PROGRESS == status_of("SIP/2.0 ", &status, &next));
    testrun(OV_SIP_PARSER_PROGRESS == status_of("SIP/2.0 2", &status, &next));
    testrun(OV_SIP_PARSER_PROGRESS == status_of("SIP/2.0 20", &status, &next));
    testrun(OV_SIP_PARSER_PROGRESS == status_of("SIP/2.0 200", &status, &next));
    testrun(OV_SIP_PARSER_PROGRESS ==
            status_of("SIP/2.0 200 ", &status, &next));
    testrun(OV_SIP_PARSER_PROGRESS ==
            status_of("SIP/2.0 200 OK", &status, &next));
    testrun(OV_SIP_PARSER_PROGRESS ==
            status_of("SIP/2.0 200 OK\r", &status, &next));

    /* no status line */

    const char *bad[] = {"HTTP/1.1 200 OK\r\n",
                         "INVITE sip:a@b SIP/2.0\r\n",
                         "SIP/2.0\t200 OK\r\n",
                         "SIP/2.0200 OK\r\n",
                         "SIP/2.0 x",
                         "SIP/2.0 2x",
                         "SIP/2.0 20x OK\r\n",
                         "SIP/2.0 -20 OK\r\n",
                         "SIP/2.0 +20 OK\r\n",
                         "SIP/2.0  20 OK\r\n",
                         "SIP/2.0 2000 OK\r\n",
                         /* codes below 100 (000 would be taken for a
                          * request) */
                         "SIP/2.0 000 OK\r\n",
                         "SIP/2.0 099 OK\r\n",
                         "SIP/2.0 200\r\n\r\n",
                         "SIP/2.0 200\tOK\r\n",
                         "SIP/2.0 200 O\x01K\r\n",
                         "SIP/2.0 200 O\x7fK\r\n",
                         "SIP/2.0 200 O\nK\r\n"};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        testrun(OV_SIP_PARSER_ERROR == status_of(bad[i], &status, &next));
        testrun(NULL == status.phrase.start);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_parser_state request_of(const char *data, uint32_t max,
                                      ov_sip_request *request,
                                      uint8_t **next) {

    ov_sip_version version = {0};
    *request = (ov_sip_request){0};

    return ov_sip_i_parse_request_line((const uint8_t *)data, strlen(data),
                                       request, &version, max, next);
}

/*----------------------------------------------------------------------------*/

int test_parse_request_line(void) {

    ov_sip_request request = {0};
    ov_sip_version version = {0};
    uint8_t *next = NULL;

    const char *data = "INVITE sip:a@b SIP/2.0\r\nrest";
    const uint8_t *buf = (const uint8_t *)data;

    testrun(OV_SIP_PARSER_ERROR == ov_sip_i_parse_request_line(
                                       NULL, 10, &request, &version, 20, &next));
    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_i_parse_request_line(buf, strlen(data), NULL, &version, 20,
                                        &next));
    testrun(NULL == next);

    testrun(OV_SIP_PARSER_SUCCESS ==
            ov_sip_i_parse_request_line(buf, strlen(data), &request, &version,
                                        20, &next));
    testrun(6 == request.method.length);
    testrun(buf == request.method.start);
    testrun(7 == request.uri.length);
    testrun(buf + 7 == request.uri.start);
    testrun(2 == version.major);
    testrun(0 == version.minor);
    testrun(next == buf + strlen("INVITE sip:a@b SIP/2.0\r\n"));

    // next is optional
    testrun(OV_SIP_PARSER_SUCCESS ==
            ov_sip_i_parse_request_line(buf, strlen(data), &request, &version,
                                        20, NULL));

    /* The length of the method name: 0 is no limit, the limit itself is
     * some valid length */

    testrun(OV_SIP_PARSER_SUCCESS == request_of(data, 0, &request, &next));
    testrun(6 == request.method.length);
    testrun(OV_SIP_PARSER_SUCCESS == request_of(data, 6, &request, &next));
    testrun(OV_SIP_PARSER_ERROR == request_of(data, 5, &request, &next));
    testrun(NULL == request.method.start);

    testrun(OV_SIP_PARSER_PROGRESS == request_of("INVITE", 0, &request, &next));
    testrun(OV_SIP_PARSER_PROGRESS == request_of("INVITE", 6, &request, &next));
    testrun(OV_SIP_PARSER_ERROR == request_of("INVITE", 5, &request, &next));

    // leading whitespace is no part of the method
    testrun(OV_SIP_PARSER_SUCCESS ==
            request_of("  BYE sip:a@b SIP/2.0\r\n", 3, &request, &next));
    testrun(3 == request.method.length);
    testrun(0 == memcmp("BYE", request.method.start, 3));

    /* not complete */

    testrun(OV_SIP_PARSER_PROGRESS == request_of("", 20, &request, &next));
    testrun(OV_SIP_PARSER_PROGRESS ==
            request_of("INVITE ", 20, &request, &next));
    testrun(OV_SIP_PARSER_PROGRESS ==
            request_of("INVITE sip:a@b", 20, &request, &next));
    testrun(OV_SIP_PARSER_PROGRESS ==
            request_of("INVITE sip:a@b ", 20, &request, &next));
    testrun(OV_SIP_PARSER_PROGRESS ==
            request_of("INVITE sip:a@b SIP/2", 20, &request, &next));
    testrun(OV_SIP_PARSER_PROGRESS ==
            request_of("INVITE sip:a@b SIP/2.0", 20, &request, &next));
    testrun(OV_SIP_PARSER_PROGRESS ==
            request_of("INVITE sip:a@b SIP/2.0\r", 20, &request, &next));

    /* no request line */

    const char *bad[] = {"INVITE\r\n",
                         "INVITE\r\n sip:a@b SIP/2.0\r\n",
                         "IN(VITE sip:a@b SIP/2.0\r\n",
                         "IN:VITE sip:a@b SIP/2.0\r\n",
                         " sip:a@b SIP/2.0\r\n",
                         "INVITE sip:a@b\r\n",
                         "INVITE sip:a@b\r\n SIP/2.0\r\n",
                         "INVITE  SIP/2.0\r\n",
                         "INVITE sip:a@b HTTP/1.1\r\n",
                         "INVITE sip:a@b SIP/x.0\r\n",
                         "INVITE sip:a@b SIP/2.0XY",
                         "INVITE sip:a@b SIP/2.0 \r\n",
                         "INVITE sip:a@b SIP/2.0\rX",
                         "INVITE sip:a@b SIP/2.0\n\r"};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        testrun(OV_SIP_PARSER_ERROR == request_of(bad[i], 20, &request, &next));
    }

    /* The uri is limited to PATH_MAX, with and without its end received */

    size_t size = PATH_MAX + 100;
    char *line = calloc(1, size);
    testrun(line);

    memset(line, 'u', PATH_MAX + 12);
    memcpy(line, "INVITE sip:", 11);

    // "INVITE " and PATH_MAX + 5 bytes of uri
    testrun(OV_SIP_PARSER_ERROR == request_of(line, 20, &request, &next));

    memcpy(line + PATH_MAX + 12, " SIP/2.0\r\n", 10);
    testrun(OV_SIP_PARSER_ERROR == request_of(line, 20, &request, &next));

    // exactly PATH_MAX is some uri
    memset(line, 0, size);
    memset(line, 'u', PATH_MAX + 7);
    memcpy(line, "INVITE sip:", 11);

    testrun(OV_SIP_PARSER_PROGRESS == request_of(line, 20, &request, &next));

    // a (long) user at host b
    memcpy(line + PATH_MAX + 5, "@b SIP/2.0\r\n", 12);
    testrun(OV_SIP_PARSER_SUCCESS == request_of(line, 20, &request, &next));
    testrun(PATH_MAX == request.uri.length);
    testrun(next == (uint8_t *)line + strlen(line));

    free(line);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_parser_state line_of(const char *data, uint32_t max,
                                   ov_sip_header *line, uint8_t **next) {

    *line = (ov_sip_header){0};

    return parse_header_line((const uint8_t *)data, strlen(data), line, max,
                             next);
}

/*----------------------------------------------------------------------------*/

static bool line_is(const ov_sip_header *line, const char *name,
                    const char *value) {

    if (!line->name.start || !line->value.start)
        return false;

    if ((strlen(name) != line->name.length) ||
        (strlen(value) != line->value.length))
        return false;

    return (0 == memcmp(name, line->name.start, line->name.length)) &&
           (0 == memcmp(value, line->value.start, line->value.length));
}

/*----------------------------------------------------------------------------*/

int test_parse_header_line(void) {

    ov_sip_header line = {0};
    uint8_t *next = NULL;

    const char *data = "Name: value\r\nX";
    const uint8_t *buf = (const uint8_t *)data;

    testrun(OV_SIP_PARSER_ERROR == parse_header_line(NULL, 5, &line, 0, &next));
    testrun(NULL == next);
    testrun(OV_SIP_PARSER_ERROR ==
            parse_header_line(buf, strlen(data), NULL, 0, &next));
    testrun(buf == next);
    testrun(OV_SIP_PARSER_ERROR ==
            parse_header_line(buf, strlen(data), NULL, 0, NULL));

    /* some line, with and without limit */

    next = NULL;
    testrun(OV_SIP_PARSER_SUCCESS == line_of(data, 0, &line, &next));
    testrun(line_is(&line, "Name", "value"));
    testrun(next == buf + 13);

    testrun(OV_SIP_PARSER_SUCCESS == line_of(data, 0, &line, NULL));
    testrun(line_is(&line, "Name", "value"));

    // the CR is byte 11 of the line
    testrun(OV_SIP_PARSER_SUCCESS == line_of(data, 11, &line, &next));
    testrun(line_is(&line, "Name", "value"));

    next = NULL;
    testrun(OV_SIP_PARSER_ERROR == line_of(data, 10, &line, &next));
    testrun(next == buf);
    testrun(OV_SIP_PARSER_ERROR == line_of(data, 10, &line, NULL));

    /* whitespace around the colon and behind the value */

    testrun(OV_SIP_PARSER_SUCCESS ==
            line_of(" Name \t:  \tva lue \t\r\nX", 0, &line, &next));
    testrun(line_is(&line, "Name", "va lue"));

    testrun(OV_SIP_PARSER_SUCCESS == line_of("N:\r\nX", 0, &line, &next));
    testrun(line_is(&line, "N", ""));

    testrun(OV_SIP_PARSER_SUCCESS == line_of("N:   \r\nX", 0, &line, &next));
    testrun(line_is(&line, "N", ""));

    /* folded value */

    data = "A: b\r\n c\r\n\td\r\nX";
    testrun(OV_SIP_PARSER_SUCCESS == line_of(data, 0, &line, &next));
    testrun(line_is(&line, "A", "b\r\n c\r\n\td"));
    testrun(next == (const uint8_t *)data + strlen(data) - 1);

    /* a fold of whitespace only at the end is cut (LWS), it was taken
     * as value and refused as no field content */
    data = "A: b\r\n \r\nX";
    testrun(OV_SIP_PARSER_SUCCESS == line_of(data, 0, &line, &next));
    testrun(line_is(&line, "A", "b"));
    testrun(next == (const uint8_t *)data + strlen(data) - 1);

    data = "A: b \r\n\t \r\n  \r\nX";
    testrun(OV_SIP_PARSER_SUCCESS == line_of(data, 0, &line, &next));
    testrun(line_is(&line, "A", "b"));

    data = "A: b\r\n c\r\n\t\r\nX";
    testrun(OV_SIP_PARSER_SUCCESS == line_of(data, 0, &line, &next));
    testrun(line_is(&line, "A", "b\r\n c"));

    // nothing but folds: empty
    data = "A:\r\n \r\nX";
    testrun(OV_SIP_PARSER_SUCCESS == line_of(data, 0, &line, &next));
    testrun(line_is(&line, "A", ""));

    // the last CR is byte 12
    data = "A: b\r\n c\r\n\td\r\nX";
    testrun(OV_SIP_PARSER_SUCCESS == line_of(data, 12, &line, &next));
    testrun(OV_SIP_PARSER_ERROR == line_of(data, 11, &line, &next));
    testrun(OV_SIP_PARSER_ERROR == line_of(data, 5, &line, &next));

    /* not complete: without limit, within the limit, over the limit */

    testrun(OV_SIP_PARSER_PROGRESS == line_of("", 0, &line, &next));

    testrun(OV_SIP_PARSER_PROGRESS == line_of("Name", 0, &line, &next));
    testrun(OV_SIP_PARSER_PROGRESS == line_of("Name", 4, &line, &next));
    next = NULL;
    testrun(OV_SIP_PARSER_ERROR == line_of("Name", 3, &line, &next));
    testrun(NULL != next);

    testrun(OV_SIP_PARSER_PROGRESS == line_of("Name: value", 0, &line, &next));
    testrun(OV_SIP_PARSER_PROGRESS == line_of("Name: value", 11, &line, &next));
    testrun(OV_SIP_PARSER_ERROR == line_of("Name: value", 10, &line, &next));

    testrun(OV_SIP_PARSER_PROGRESS ==
            line_of("Name: value\r", 0, &line, &next));
    testrun(OV_SIP_PARSER_PROGRESS ==
            line_of("Name: value\r\n", 0, &line, &next));

    testrun(OV_SIP_PARSER_PROGRESS == line_of("A: b\r\n c", 0, &line, &next));
    testrun(OV_SIP_PARSER_PROGRESS == line_of("A: b\r\n c", 8, &line, &next));
    testrun(OV_SIP_PARSER_ERROR == line_of("A: b\r\n c", 7, &line, &next));
    testrun(OV_SIP_PARSER_PROGRESS ==
            line_of("A: b\r\n c\r\n", 0, &line, &next));

    /* no header line */

    const char *bad[] = {"Name\r\n",
                         "Name\r\n: value\r\nX",
                         "\r\nName: value\r\nX",
                         ": value\r\nX",
                         "  : value\r\nX",
                         "Na me: value\r\nX",
                         "Na(me: value\r\nX",
                         "Name: va\x01lue\r\nX",
                         "Name: va\x7flue\r\nX",
                         "Name: va\nlue\r\nX",
                         "Name: va\rlue\r\nX"};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        next = NULL;
        testrun(OV_SIP_PARSER_ERROR == line_of(bad[i], 0, &line, &next));
        testrun(next == (const uint8_t *)bad[i]);
        testrun(OV_SIP_PARSER_ERROR == line_of(bad[i], 100, &line, NULL));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_parser_state header_of(const char *data, ov_sip_header *array,
                                     size_t size, uint8_t **next) {

    return parse_header((const uint8_t *)data, strlen(data), array, size, 0,
                        next);
}

/*----------------------------------------------------------------------------*/

int test_parse_header(void) {

    ov_sip_header array[3] = {0};
    uint8_t *next = NULL;

    const char *data = "A: 1\r\nB: 2\r\n\r\nbody";
    const uint8_t *buf = (const uint8_t *)data;

    testrun(OV_SIP_PARSER_ERROR == parse_header(NULL, 5, array, 3, 0, &next));
    testrun(NULL == next);
    testrun(OV_SIP_PARSER_ERROR ==
            parse_header(buf, strlen(data), NULL, 3, 0, &next));
    testrun(buf == next);
    testrun(OV_SIP_PARSER_ERROR ==
            parse_header(buf, strlen(data), NULL, 3, 0, NULL));

    /* less headers than the array has */

    next = NULL;
    testrun(OV_SIP_PARSER_SUCCESS == header_of(data, array, 3, &next));
    testrun(line_is(&array[0], "A", "1"));
    testrun(line_is(&array[1], "B", "2"));
    testrun(next == buf + 14);

    memset(array, 0, sizeof(array));
    testrun(OV_SIP_PARSER_SUCCESS == header_of(data, array, 3, NULL));
    testrun(line_is(&array[1], "B", "2"));

    /* as many headers as the array has */

    next = NULL;
    memset(array, 0, sizeof(array));
    testrun(OV_SIP_PARSER_SUCCESS == header_of(data, array, 2, &next));
    testrun(line_is(&array[0], "A", "1"));
    testrun(line_is(&array[1], "B", "2"));
    testrun(NULL == array[2].name.start);
    testrun(next == buf + 14);

    testrun(OV_SIP_PARSER_SUCCESS == header_of(data, array, 2, NULL));

    testrun(OV_SIP_PARSER_PROGRESS ==
            header_of("A: 1\r\nB: 2\r\n\r", array, 2, &next));

    next = NULL;
    data = "A: 1\r\nB: 2\r\n\rX";
    testrun(OV_SIP_PARSER_ERROR == header_of(data, array, 2, &next));
    testrun(next == (const uint8_t *)data);
    testrun(OV_SIP_PARSER_ERROR == header_of(data, array, 2, NULL));

    /* more headers than the array has */

    data = "A: 1\r\nB: 2\r\n\r\nbody";
    testrun(OV_SIP_PARSER_OOB == header_of(data, array, 1, &next));
    testrun(OV_SIP_PARSER_OOB == header_of(data, array, 0, &next));

    /* no array: the empty line is all which may follow */

    testrun(OV_SIP_PARSER_PROGRESS == header_of("", array, 0, &next));
    testrun(OV_SIP_PARSER_PROGRESS == header_of("\r", array, 0, &next));
    data = "\r\nbody";
    testrun(OV_SIP_PARSER_SUCCESS == header_of(data, array, 0, &next));
    testrun(next == (const uint8_t *)data + 2);

    /* not complete, or no header */

    testrun(OV_SIP_PARSER_PROGRESS == header_of("", array, 3, &next));
    testrun(OV_SIP_PARSER_PROGRESS == header_of("A: 1\r\nB", array, 3, &next));
    testrun(OV_SIP_PARSER_PROGRESS == header_of("A: 1\r\n", array, 3, &next));
    testrun(OV_SIP_PARSER_PROGRESS == header_of("A: 1\r\n\r", array, 3, &next));

    next = NULL;
    data = "A: 1\r\n\rX";
    testrun(OV_SIP_PARSER_ERROR == header_of(data, array, 3, &next));
    testrun(next == (const uint8_t *)data);

    data = "A: 1\r\nnonsense\r\n\r\n";
    testrun(OV_SIP_PARSER_ERROR == header_of(data, array, 3, &next));
    testrun(next == (const uint8_t *)data);
    testrun(OV_SIP_PARSER_ERROR == header_of(data, array, 3, NULL));

    /* the limit of a line is the limit of each line */

    data = "A: 1\r\nB: 0123456789\r\n\r\n";
    testrun(OV_SIP_PARSER_SUCCESS ==
            parse_header((const uint8_t *)data, strlen(data), array, 3, 13,
                         &next));
    testrun(line_is(&array[1], "B", "0123456789"));
    testrun(OV_SIP_PARSER_ERROR ==
            parse_header((const uint8_t *)data, strlen(data), array, 3, 12,
                         &next));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool content_length_of(const char *value, size_t max, size_t *out) {

    ov_sip_header header = {
        .name = {.start = (const uint8_t *)"l", .length = 1},
        .value = {.start = (const uint8_t *)value, .length = strlen(value)}};

    return parse_content_length(&header, max, out);
}

/*----------------------------------------------------------------------------*/

int test_parse_content_length(void) {

    size_t out = 77;
    ov_sip_header header = {0};

    testrun(!parse_content_length(NULL, 100, &out));
    testrun(!parse_content_length(&header, 100, NULL));

    // no value
    testrun(!parse_content_length(&header, 100, &out));
    header.value.start = (const uint8_t *)"12";
    testrun(!parse_content_length(&header, 100, &out));
    testrun(77 == out);

    header.value.length = 2;
    testrun(parse_content_length(&header, 100, &out));
    testrun(12 == out);

    // only the length of the value is read
    header.value.length = 1;
    testrun(parse_content_length(&header, 100, &out));
    testrun(1 == out);

    testrun(content_length_of("0", 0, &out));
    testrun(0 == out);
    testrun(content_length_of("000100", 100, &out));
    testrun(100 == out);

    out = 77;
    testrun(!content_length_of("1", 0, &out));
    testrun(!content_length_of("101", 100, &out));
    testrun(!content_length_of("1000", 100, &out));
    testrun(!content_length_of("-1", 100, &out));
    testrun(!content_length_of("+1", 100, &out));
    testrun(!content_length_of(" 1", 100, &out));
    testrun(!content_length_of("1 ", 100, &out));
    testrun(!content_length_of("1a", 100, &out));
    testrun(!content_length_of("/", 100, &out));
    testrun(!content_length_of(":", 100, &out));
    testrun(77 == out);

    /* The range of size_t, without any limit of the message */

    char string[40] = {0};
    snprintf(string, sizeof(string), "%zu", SIZE_MAX);

    testrun(content_length_of(string, SIZE_MAX, &out));
    testrun(SIZE_MAX == out);

    out = 77;
    snprintf(string, sizeof(string), "%zu0", SIZE_MAX);
    testrun(!content_length_of(string, SIZE_MAX, &out));

    // the last digit of SIZE_MAX is 5
    snprintf(string, sizeof(string), "%zu", SIZE_MAX);
    testrun('5' == string[strlen(string) - 1]);
    string[strlen(string) - 1] = '6';
    testrun(!content_length_of(string, SIZE_MAX, &out));
    testrun(!content_length_of("99999999999999999999999999", SIZE_MAX, &out));
    testrun(77 == out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *message_of(ov_sip_message_config config,
                                  const char *data) {

    ov_sip_message *msg = ov_sip_message_create(config);
    if (!msg)
        return NULL;

    if (!ov_buffer_set(msg->buffer, data, strlen(data)))
        return ov_sip_message_free(msg);

    return msg;
}

/*----------------------------------------------------------------------------*/

int test_parse_message_input(void) {

    uint8_t *next = NULL;
    ov_sip_message_config config = {0};

    /* no message, no buffer, no bytes */

    testrun(OV_SIP_PARSER_ERROR == parse_message(NULL, &next));
    testrun(NULL == next);
    testrun(OV_SIP_PARSER_ERROR == parse_message(NULL, NULL));
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(NULL, &next));
    testrun(NULL == next);
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(NULL, NULL));

    testrun(OV_SIP_PARSER_ERROR == parse_body(NULL, &next));

    ov_sip_message *msg = ov_sip_message_create(config);
    testrun(msg);
    testrun(0 == msg->buffer->length);

    testrun(OV_SIP_PARSER_ERROR == parse_body(msg, NULL));
    next = NULL;
    testrun(OV_SIP_PARSER_ERROR == parse_body(msg, &next));

    testrun(OV_SIP_PARSER_ERROR == parse_message(msg, &next));
    testrun(next == msg->buffer->start);
    next = NULL;
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, &next));
    testrun(next == msg->buffer->start);
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, NULL));

    uint8_t *start = msg->buffer->start;
    msg->buffer->start = NULL;
    msg->buffer->length = 10;
    testrun(OV_SIP_PARSER_ERROR == parse_message(msg, NULL));
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, NULL));
    msg->buffer->start = start;
    msg->buffer->length = 0;

    ov_buffer *buffer = msg->buffer;
    msg->buffer = NULL;
    next = (uint8_t *)1;
    testrun(OV_SIP_PARSER_ERROR == parse_message(msg, &next));
    testrun((uint8_t *)1 == next);
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, &next));
    testrun((uint8_t *)1 == next);
    msg->buffer = buffer;

    msg = ov_sip_message_free(msg);

    /* next is optional */

    const char *data = "BYE sip:a@b SIP/2.0\r\nl: 2\r\n\r\nxyNEXT";

    msg = message_of(config, data);
    testrun(msg);

    testrun(OV_SIP_PARSER_SUCCESS == parse_message(msg, NULL));
    testrun(2 == msg->body.length);

    next = NULL;
    testrun(OV_SIP_PARSER_SUCCESS == parse_message(msg, &next));
    testrun(next == msg->buffer->start + strlen(data) - 4);
    testrun(0 == memcmp(next, "NEXT", 4));
    testrun(msg->body.start == next - 2);

    /* max_size 0 within the config of some message is the default */

    msg->config.buffer.max_size = 0;
    testrun(IMPL_DEFAULT_MAX_MESSAGE_SIZE == max_message_size(msg));
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, &next));
    msg->config.buffer.max_size = 77;
    testrun(77 == max_message_size(msg));

    msg = ov_sip_message_free(msg);

    /* empty lines in front of the message */

    msg = message_of(config, "\r\n\r\nBYE sip:a@b SIP/2.0\r\n\r\n");
    testrun(msg);
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, &next));
    testrun(next == msg->buffer->start + msg->buffer->length);
    testrun(3 == msg->request.method.length);
    testrun(msg->request.method.start == msg->buffer->start + 4);
    testrun(0 == msg->status.code);
    msg = ov_sip_message_free(msg);

    const char *empty[] = {"\r\n", "\r\n\r", "\r\n\r\n", "\r"};

    for (size_t i = 0; i < sizeof(empty) / sizeof(empty[0]); i++) {

        msg = message_of(config, empty[i]);
        testrun(msg);
        next = NULL;
        testrun(OV_SIP_PARSER_PROGRESS == ov_sip_parse_message(msg, &next));
        testrun(next == msg->buffer->start);
        msg = ov_sip_message_free(msg);
    }

    msg = message_of(config, "\r\n\rX");
    testrun(msg);
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, &next));
    msg = ov_sip_message_free(msg);

    /* headers of an earlier parsing are not left in the message */

    msg = message_of(config, "BYE sip:a@b SIP/2.0\r\nA: 1\r\nB: 2\r\n\r\n");
    testrun(msg);
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun(line_is(&msg->header[1], "B", "2"));
    testrun(ov_buffer_set(msg->buffer, "SIP/2.0 200 OK\r\nC: 3\r\n\r\n", 24));
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, NULL));
    testrun(line_is(&msg->header[0], "C", "3"));
    testrun(NULL == msg->header[1].name.start);
    testrun(200 == msg->status.code);
    msg = ov_sip_message_free(msg);

    /* The header ends behind the max size of the message: with a body
     * announced and without */

    config.buffer.max_size = 20;

    msg = message_of(config, "BYE sip:a@b SIP/2.0\r\nl: 0\r\n\r\n");
    testrun(msg);
    next = NULL;
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, &next));
    testrun(next == msg->buffer->start);
    msg = ov_sip_message_free(msg);

    msg = message_of(config, "BYE sip:a@b SIP/2.0\r\n\r\n");
    testrun(msg);
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, &next));
    msg = ov_sip_message_free(msg);

    // 23 bytes of header, 3 bytes of body
    config.buffer.max_size = 31;

    msg = message_of(config, "BYE sip:a@b SIP/2.0\r\nl: 3\r\n\r\nxyz");
    testrun(msg);
    testrun(32 == msg->buffer->length);
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, &next));
    msg = ov_sip_message_free(msg);

    config.buffer.max_size = 32;

    msg = message_of(config, "BYE sip:a@b SIP/2.0\r\nl: 3\r\n\r\nxyz");
    testrun(msg);
    testrun(OV_SIP_PARSER_SUCCESS == ov_sip_parse_message(msg, &next));
    testrun(3 == msg->body.length);
    testrun(next == msg->buffer->start + 32);
    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_message_pop_input(void) {

    ov_sip_message_config config = {0};
    ov_sip_parser_state state = OV_SIP_PARSER_SUCCESS;

    const char *data = "BYE sip:a@b SIP/2.0\r\n\r\nACK";

    ov_buffer *buffer = ov_buffer_create(100);
    testrun(buffer);
    testrun(ov_buffer_set(buffer, data, strlen(data)));

    ov_buffer *input = buffer;

    testrun(!ov_sip_message_pop(NULL, &config, &state));
    testrun(OV_SIP_PARSER_ERROR == state);

    testrun(!ov_sip_message_pop(&input, &config, NULL));
    testrun(input == buffer);

    state = OV_SIP_PARSER_SUCCESS;
    testrun(!ov_sip_message_pop(&input, NULL, &state));
    testrun(OV_SIP_PARSER_ERROR == state);
    testrun(input == buffer);

    // no buffer
    input = NULL;
    state = OV_SIP_PARSER_SUCCESS;
    testrun(!ov_sip_message_pop(&input, &config, &state));
    testrun(OV_SIP_PARSER_ERROR == state);
    input = buffer;

    /* some header capacity which is no size of memory */

    config.header.capacity = SIZE_MAX;
    state = OV_SIP_PARSER_SUCCESS;
    testrun(!ov_sip_message_pop(&input, &config, &state));
    testrun(OV_SIP_PARSER_ERROR == state);
    testrun(input == buffer);
    testrun(strlen(data) == buffer->length);
    testrun(0 == memcmp(buffer->start, data, strlen(data)));

    config.header.capacity = SIZE_MAX / sizeof(ov_sip_header);
    state = OV_SIP_PARSER_SUCCESS;
    testrun(!ov_sip_message_pop(&input, &config, &state));
    testrun(OV_SIP_PARSER_ERROR == state);
    testrun(input == buffer);

    config = (ov_sip_message_config){0};

    /* no bytes */

    buffer->length = 0;
    state = OV_SIP_PARSER_ERROR;
    testrun(!ov_sip_message_pop(&input, &config, &state));
    testrun(OV_SIP_PARSER_PROGRESS == state);
    testrun(input == buffer);
    buffer->length = strlen(data);

    /* the message, and the bytes behind it */

    ov_sip_message *msg = ov_sip_message_pop(&input, &config, &state);
    testrun(msg);
    testrun(OV_SIP_PARSER_SUCCESS == state);
    testrun(msg->buffer == buffer);
    testrun(strlen(data) - 3 == msg->buffer->length);
    testrun(input);
    testrun(input != buffer);
    testrun(3 == input->length);
    testrun(0 == memcmp(input->start, "ACK", 3));

    msg = ov_sip_message_free(msg);
    input = ov_buffer_free(input);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_parse_datagram(void) {

    ov_sip_message_config config = {0};

    const char *data = "BYE sip:a@b SIP/2.0\r\nVia: x\r\n\r\n";
    const uint8_t *buf = (const uint8_t *)data;

    testrun(!ov_sip_parse_datagram(NULL, 10, config));
    testrun(!ov_sip_parse_datagram(buf, 0, config));

    ov_sip_message *msg = ov_sip_parse_datagram(buf, strlen(data), config);
    testrun(msg);
    testrun(msg->buffer->start != buf);
    testrun(strlen(data) == msg->buffer->length);
    testrun(3 == msg->request.method.length);
    testrun(line_is(&msg->header[0], "Via", "x"));
    testrun(NULL == msg->body.start);
    testrun(0 == msg->body.length);
    msg = ov_sip_message_free(msg);

    /* a datagram is the whole message */

    testrun(!ov_sip_parse_datagram(buf, strlen(data) - 1, config));
    testrun(!ov_sip_parse_datagram(buf, 10, config));
    testrun(!ov_sip_parse_datagram((const uint8_t *)"nonsense\r\n\r\n", 12,
                                   config));

    data = "BYE sip:a@b SIP/2.0\r\nContent-Length: 4\r\n\r\nxyz";
    testrun(!ov_sip_parse_datagram((const uint8_t *)data, strlen(data), config));

    /* the max size of a message is the max size of a datagram */

    data = "BYE sip:a@b SIP/2.0\r\nVia: x\r\n\r\n";
    config.buffer.max_size = strlen(data) - 1;
    testrun(!ov_sip_parse_datagram(buf, strlen(data), config));
    config.buffer.max_size = strlen(data);
    msg = ov_sip_parse_datagram(buf, strlen(data), config);
    testrun(msg);
    testrun(strlen(data) == msg->buffer->length);
    msg = ov_sip_message_free(msg);
    config = (ov_sip_message_config){0};

    /* bytes behind the body are discarded */

    data = "BYE sip:a@b SIP/2.0\r\nContent-Length: 3\r\n\r\nxyzJUNK";
    msg = ov_sip_parse_datagram((const uint8_t *)data, strlen(data), config);
    testrun(msg);
    testrun(strlen(data) - 4 == msg->buffer->length);
    testrun(3 == msg->body.length);
    testrun(0 == memcmp(msg->body.start, "xyz", 3));
    testrun(msg->body.start + 3 == msg->buffer->start + msg->buffer->length);
    testrun(0 == msg->body.start[3]);
    msg = ov_sip_message_free(msg);

    data = "BYE sip:a@b SIP/2.0\r\nContent-Length: 0\r\n\r\nJUNK";
    msg = ov_sip_parse_datagram((const uint8_t *)data, strlen(data), config);
    testrun(msg);
    testrun(strlen(data) - 4 == msg->buffer->length);
    testrun(0 == msg->body.length);
    msg = ov_sip_message_free(msg);

    /* without Content-Length the body ends with the datagram */

    data = "BYE sip:a@b SIP/2.0\r\nVia: x\r\n\r\nbody";
    msg = ov_sip_parse_datagram((const uint8_t *)data, strlen(data), config);
    testrun(msg);
    testrun(strlen(data) == msg->buffer->length);
    testrun(4 == msg->body.length);
    testrun(0 == memcmp(msg->body.start, "body", 4));
    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_parse_message_buffer_config(void) {

    ov_sip_message_config config = {0};
    ov_sip_message *out = NULL;
    uint8_t *next = NULL;

    const char *data = "BYE sip:a@b SIP/2.0\r\nVia: x\r\n\r\nNEXT";
    const uint8_t *buf = (const uint8_t *)data;
    size_t len = strlen(data);

    /* more bytes than a message may have are not even copied */

    config.buffer.max_size = len - 1;
    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_parse_message_buffer_config(buf, len, config, &next, &out));
    testrun(!out);
    testrun(next == buf);

    config.buffer.max_size = len;
    testrun(OV_SIP_PARSER_SUCCESS ==
            ov_sip_parse_message_buffer_config(buf, len, config, &next, &out));
    testrun(out);
    testrun(next == buf + len - 4);
    testrun(len - 4 == out->buffer->length);
    testrun(len == out->config.buffer.max_size);
    testrun(line_is(&out->header[0], "Via", "x"));
    out = ov_sip_message_free(out);

    /* the config of the header is used */

    config = (ov_sip_message_config){.header.capacity = 1};
    testrun(OV_SIP_PARSER_SUCCESS ==
            ov_sip_parse_message_buffer_config(buf, len, config, &next, &out));
    testrun(out);
    testrun(1 == out->config.header.capacity);
    out = ov_sip_message_free(out);

    data = "BYE sip:a@b SIP/2.0\r\nVia: x\r\nTo: y\r\n\r\n";
    next = NULL;
    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_parse_message_buffer_config((const uint8_t *)data,
                                               strlen(data), config, &next,
                                               &out));
    testrun(!out);
    testrun(next == (const uint8_t *)data);

    config = (ov_sip_message_config){.header.max_bytes_method_name = 2};
    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_parse_message_buffer_config((const uint8_t *)data,
                                               strlen(data), config, &next,
                                               &out));
    testrun(!out);

    config = (ov_sip_message_config){.header.max_bytes_line = 5};
    testrun(OV_SIP_PARSER_ERROR ==
            ov_sip_parse_message_buffer_config((const uint8_t *)data,
                                               strlen(data), config, &next,
                                               &out));
    testrun(!out);

    config = (ov_sip_message_config){.header.max_bytes_line = 6};
    testrun(OV_SIP_PARSER_SUCCESS ==
            ov_sip_parse_message_buffer_config((const uint8_t *)data,
                                               strlen(data), config, &next,
                                               &out));
    testrun(out);
    testrun(line_is(&out->header[1], "To", "y"));
    out = ov_sip_message_free(out);

    /* not complete: nothing consumed, no message */

    next = NULL;
    testrun(OV_SIP_PARSER_PROGRESS ==
            ov_sip_parse_message_buffer_config((const uint8_t *)data, 10,
                                               config, &next, &out));
    testrun(!out);
    testrun(next == (const uint8_t *)data);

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

int test_regression_obs_fold_max_line(void) {

    /* Cumulative folded SIP header length MUST respect max_bytes_line */
    const char *raw =
        "INVITE sip:bob@biloxi.com SIP/2.0\r\n"
        "Subject: part1\r\n"
        " part2_continuation_that_exceeds_small_limit\r\n"
        " part3_more_continuation\r\n"
        "Content-Length: 0\r\n"
        "\r\n";

    ov_sip_message_config cfg =
        ov_sip_message_config_init((ov_sip_message_config){0});
    cfg.header.max_bytes_line = 32;

    ov_sip_message *msg = ov_sip_message_create(cfg);
    testrun(msg);
    testrun(ov_buffer_set(msg->buffer, (const uint8_t *)raw, strlen(raw)));

    uint8_t *next = NULL;
    testrun(OV_SIP_PARSER_ERROR == ov_sip_parse_message(msg, &next));
    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_whitespace_fold_at_end(void) {

    /* A continuation line of whitespace only at the end of a value is LWS,
     * the message is no error */
    const char *raw[] = {
        "OPTIONS sip:a@1.2.3.4 SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1;branch=z9hG4bKb\r\n"
        "From: <sip:x@y>;tag=1\r\nTo: <sip:a@b>\r\nCall-ID: c1\r\n"
        "CSeq: 1 OPTIONS\r\n"
        "Subject: a\r\n \r\n"
        "Content-Length: 0\r\n\r\n",
        "OPTIONS sip:a@1.2.3.4 SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1;branch=z9hG4bKb\r\n"
        "From: <sip:x@y>;tag=1\r\nTo: <sip:a@b>\r\nCall-ID: c1\r\n"
        "CSeq: 1 OPTIONS\r\n"
        "Subject: a\r\n\t\r\n"
        "Content-Length: 0\r\n\r\n",
    };

    for (size_t i = 0; i < sizeof(raw) / sizeof(raw[0]); ++i) {

        ov_sip_message *msg = ov_sip_parse_datagram(
            (const uint8_t *)raw[i], strlen(raw[i]), (ov_sip_message_config){0});
        testrun(msg);

        const ov_sip_header *subject = ov_sip_message_header(msg, "Subject");
        testrun(subject);
        testrun(1 == subject->value.length);
        testrun('a' == subject->value.start[0]);
        testrun(ov_sip_message_validate(msg, NULL));

        msg = ov_sip_message_free(msg);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_sip_parse_message_buffer);
    testrun_test(test_regression_content_length);
    testrun_test(test_regression_status_line);
    testrun_test(test_regression_no_read_behind_length);
    testrun_test(test_regression_empty_header_value);
    testrun_test(test_regression_header_capacity);
    testrun_test(test_regression_max_message_size);
    testrun_test(test_regression_message_pop);
    testrun_test(test_regression_parse_message_buffer_input);
    testrun_test(test_regression_obs_fold_max_line);
    testrun_test(test_regression_whitespace_fold_at_end);
    testrun_test(test_parse_version);
    testrun_test(test_parse_status_line);
    testrun_test(test_parse_request_line);
    testrun_test(test_parse_header_line);
    testrun_test(test_parse_header);
    testrun_test(test_parse_content_length);
    testrun_test(test_parse_message_input);
    testrun_test(test_message_pop_input);
    testrun_test(test_parse_datagram);
    testrun_test(test_parse_message_buffer_config);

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
