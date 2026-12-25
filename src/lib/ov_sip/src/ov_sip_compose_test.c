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
        @file           ov_sip_compose_test.c
        @author         Markus Töpfer

        @date           2026-12-11

        Unit tests for ov_sip_compose.c: reason phrases, formatted
        header, responses (RFC 3261 8.2.6) and the completion of a
        message.

        ------------------------------------------------------------------------
*/
#include "ov_sip_compose.c"
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static const char *REQUEST =
    "INVITE sip:bob@biloxi.com SIP/2.0\r\n"
    "Via: SIP/2.0/UDP proxy.atlanta.com;branch=z9hG4bK77ef4c2312983.1\r\n"
    "Via: SIP/2.0/UDP pc33.atlanta.com;branch=z9hG4bK776asdhds\r\n"
    "Max-Forwards: 69\r\n"
    "To: Bob <sip:bob@biloxi.com>\r\n"
    "From: Alice <sip:alice@atlanta.com>;tag=1928301774\r\n"
    "Call-ID: a84b4c76e66710@pc33.atlanta.com\r\n"
    "CSeq: 314159 INVITE\r\n"
    "Contact: <sip:alice@pc33.atlanta.com>\r\n"
    "Timestamp: 54\r\n"
    "Subject: not copied\r\n"
    "Content-Length: 0\r\n"
    "\r\n";

/*----------------------------------------------------------------------------*/

static ov_sip_message *parse(const char *string) {

    return ov_sip_parse_datagram((const uint8_t *)string, strlen(string),
                                 (ov_sip_message_config){0});
}

/*----------------------------------------------------------------------------*/

static bool value_is(const ov_sip_message *msg, const char *name,
                     const char *value) {

    const ov_sip_header *header = ov_sip_message_header(msg, name);

    return header && ov_sip_pointer_equals(header->value, value);
}

/*----------------------------------------------------------------------------*/

static ov_memory_pointer mp(const char *string) {

    return ov_sip_pointer_from_string(string);
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_reason_phrase(void) {

    /* the phrases of RFC 3261 21 */

    testrun(0 == strcmp("Trying", ov_sip_reason_phrase(100)));
    testrun(0 == strcmp("Ringing", ov_sip_reason_phrase(180)));
    testrun(0 == strcmp("Session Progress", ov_sip_reason_phrase(183)));
    testrun(0 == strcmp("OK", ov_sip_reason_phrase(200)));
    testrun(0 == strcmp("Moved Temporarily", ov_sip_reason_phrase(302)));
    testrun(0 == strcmp("Bad Request", ov_sip_reason_phrase(400)));
    testrun(0 == strcmp("Unauthorized", ov_sip_reason_phrase(401)));
    testrun(0 == strcmp("Method Not Allowed", ov_sip_reason_phrase(405)));
    testrun(0 == strcmp("Proxy Authentication Required",
                        ov_sip_reason_phrase(407)));
    testrun(0 == strcmp("Request Timeout", ov_sip_reason_phrase(408)));
    testrun(0 == strcmp("Unsupported URI Scheme", ov_sip_reason_phrase(416)));
    testrun(0 == strcmp("Bad Extension", ov_sip_reason_phrase(420)));
    testrun(0 == strcmp("Interval Too Brief", ov_sip_reason_phrase(423)));
    testrun(0 == strcmp("Temporarily Unavailable", ov_sip_reason_phrase(480)));
    testrun(0 == strcmp("Call/Transaction Does Not Exist",
                        ov_sip_reason_phrase(481)));
    testrun(0 == strcmp("Loop Detected", ov_sip_reason_phrase(482)));
    testrun(0 == strcmp("Busy Here", ov_sip_reason_phrase(486)));
    testrun(0 == strcmp("Request Terminated", ov_sip_reason_phrase(487)));
    testrun(0 == strcmp("Not Acceptable Here", ov_sip_reason_phrase(488)));
    testrun(0 == strcmp("Request Pending", ov_sip_reason_phrase(491)));
    testrun(0 == strcmp("Server Internal Error", ov_sip_reason_phrase(500)));
    testrun(0 == strcmp("Service Unavailable", ov_sip_reason_phrase(503)));
    testrun(0 == strcmp("Version Not Supported", ov_sip_reason_phrase(505)));
    testrun(0 == strcmp("Busy Everywhere", ov_sip_reason_phrase(600)));
    testrun(0 == strcmp("Decline", ov_sip_reason_phrase(603)));
    testrun(0 == strcmp("Not Acceptable", ov_sip_reason_phrase(606)));
    testrun(0 == strcmp("Not Acceptable", ov_sip_reason_phrase(406)));

    /* a code without phrase of its own: the one of its class (8.1.3.2) */

    testrun(0 == strcmp("Trying", ov_sip_reason_phrase(199)));
    testrun(0 == strcmp("OK", ov_sip_reason_phrase(299)));
    testrun(0 == strcmp("Multiple Choices", ov_sip_reason_phrase(399)));
    testrun(0 == strcmp("Bad Request", ov_sip_reason_phrase(499)));
    testrun(0 == strcmp("Server Internal Error", ov_sip_reason_phrase(599)));
    testrun(0 == strcmp("Busy Everywhere", ov_sip_reason_phrase(699)));

    /* no status code at all */

    testrun(0 == strcmp("Unknown", ov_sip_reason_phrase(0)));
    testrun(0 == strcmp("Unknown", ov_sip_reason_phrase(99)));
    testrun(0 == strcmp("Unknown", ov_sip_reason_phrase(700)));
    testrun(0 == strcmp("Unknown", ov_sip_reason_phrase(UINT16_MAX)));

    /* never NULL, never empty, and each one a valid phrase */

    for (uint32_t code = 0; code <= UINT16_MAX; code++) {

        const char *phrase = ov_sip_reason_phrase((uint16_t)code);
        testrun(phrase);
        testrun(0 != phrase[0]);

        for (const char *c = phrase; *c; c++)
            testrun((*c >= 0x20) && (*c < 0x7f));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_message_add_header_format(void) {

    ov_sip_message *msg = ov_sip_create_request(
        (ov_sip_message_config){0}, OV_SIP_VERSION, "OPTIONS", "sip:b@b");
    testrun(msg);

    testrun(!ov_sip_message_add_header_format(NULL, "CSeq", "%u %s", 1, "X"));
    testrun(!ov_sip_message_add_header_format(msg, NULL, "%u %s", 1, "X"));
    testrun(!ov_sip_message_add_header_format(msg, "CSeq", NULL));

    testrun(ov_sip_message_add_header_format(
        msg, "Via", "SIP/2.0/%s %s:%u;branch=%s", "UDP", "host", 5060,
        "z9hG4bK1"));
    testrun(ov_sip_message_add_header_format(msg, "To", "<%s>", "sip:b@b"));
    testrun(ov_sip_message_add_header_format(msg, "From", "<sip:a@a>;tag=%d",
                                             -7));
    testrun(ov_sip_message_add_header_format(msg, "Call-ID", "%.*s", 3,
                                             "abcdef"));
    testrun(ov_sip_message_add_header_format(msg, "CSeq", "%u %s", 4711,
                                             "OPTIONS"));

    // a format without arguments, percent as it is
    testrun(ov_sip_message_add_header_format(msg, "Subject", "100%%"));

    /* A value which is longer than a line may be is refused, and the
     * message is as it was */

    size_t max = msg->config.header.max_bytes_line;
    testrun(0 < max);

    char *big = calloc(1, max + 2);
    testrun(big);
    memset(big, 'x', max + 1);

    testrun(!ov_sip_message_add_header_format(msg, "X-Big", "%s", big));

    free(big);

    msg = ov_sip_message_finish(msg, NULL, (ov_memory_pointer){0});
    testrun(msg);

    testrun(value_is(msg, "Via", "SIP/2.0/UDP host:5060;branch=z9hG4bK1"));
    testrun(value_is(msg, "To", "<sip:b@b>"));
    testrun(value_is(msg, "From", "<sip:a@a>;tag=-7"));
    testrun(value_is(msg, "Call-ID", "abc"));
    testrun(value_is(msg, "CSeq", "4711 OPTIONS"));
    testrun(value_is(msg, "Subject", "100%"));
    testrun(!ov_sip_message_header(msg, "X-Big"));

    testrun(ov_sip_message_validate(msg, NULL));

    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_message_create_response(void) {

    ov_sip_message *request = parse(REQUEST);
    testrun(request);

    testrun(!ov_sip_message_create_response(NULL, 200, NULL, NULL));
    testrun(!ov_sip_message_create_response(request, 99, NULL, NULL));
    testrun(!ov_sip_message_create_response(request, 700, NULL, NULL));
    testrun(!ov_sip_message_create_response(request, 0, NULL, NULL));

    /* Nothing without a method: a message which is neither request nor
     * response is not answered */
    ov_memory_pointer method = request->request.method;
    request->request.method = (ov_memory_pointer){0};
    testrun(!ov_sip_message_is_response(request));
    testrun(!ov_sip_message_create_response(request, 400, NULL, NULL));
    request->request.method = method;

    /* 200 with a tag: Via (all of them, in order), From, To, Call-ID and
     * CSeq of the request (8.2.6.2), and nothing else */

    ov_sip_message *response =
        ov_sip_message_create_response(request, 200, NULL, "a6c85cf");

    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);

    testrun(ov_sip_message_is_response(response));
    testrun(200 == response->status.code);
    testrun(ov_sip_pointer_equals(response->status.phrase, "OK"));
    testrun(2 == response->version.major);
    testrun(0 == response->version.minor);

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};

    testrun(ov_sip_message_value_next(response, "Via", &iter, &item));
    testrun(ov_sip_pointer_equals(
        item, "SIP/2.0/UDP proxy.atlanta.com;branch=z9hG4bK77ef4c2312983.1"));
    testrun(ov_sip_message_value_next(response, "Via", &iter, &item));
    testrun(ov_sip_pointer_equals(
        item, "SIP/2.0/UDP pc33.atlanta.com;branch=z9hG4bK776asdhds"));
    testrun(!ov_sip_message_value_next(response, "Via", &iter, &item));

    testrun(value_is(response, "From",
                     "Alice <sip:alice@atlanta.com>;tag=1928301774"));
    testrun(value_is(response, "To", "Bob <sip:bob@biloxi.com>;tag=a6c85cf"));
    testrun(value_is(response, "Call-ID", "a84b4c76e66710@pc33.atlanta.com"));
    testrun(value_is(response, "CSeq", "314159 INVITE"));
    testrun(value_is(response, "Content-Length", "0"));

    testrun(!ov_sip_message_header(response, "Contact"));
    testrun(!ov_sip_message_header(response, "Subject"));
    testrun(!ov_sip_message_header(response, "Max-Forwards"));
    testrun(!ov_sip_message_header(response, "Timestamp"));
    testrun(!ov_sip_message_header(response, "Content-Type"));
    testrun(0 == response->body.length);

    testrun(ov_sip_message_validate(response, NULL));

    response = ov_sip_message_free(response);

    /* 100: no tag is added, the Timestamp is copied (8.2.6.1) */

    response = ov_sip_message_create_response(request, 100, NULL, "a6c85cf");
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);

    testrun(100 == response->status.code);
    testrun(ov_sip_pointer_equals(response->status.phrase, "Trying"));
    testrun(value_is(response, "To", "Bob <sip:bob@biloxi.com>"));
    testrun(value_is(response, "Timestamp", "54"));
    testrun(ov_sip_message_validate(response, NULL));

    response = ov_sip_message_free(response);

    /* No tag given, or an empty one: To as it is. A phrase of the
     * caller. */

    response = ov_sip_message_create_response(request, 486, "Besetzt", NULL);
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);
    testrun(486 == response->status.code);
    testrun(ov_sip_pointer_equals(response->status.phrase, "Besetzt"));
    testrun(value_is(response, "To", "Bob <sip:bob@biloxi.com>"));
    response = ov_sip_message_free(response);

    response = ov_sip_message_create_response(request, 180, NULL, "");
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);
    testrun(ov_sip_pointer_equals(response->status.phrase, "Ringing"));
    testrun(value_is(response, "To", "Bob <sip:bob@biloxi.com>"));
    response = ov_sip_message_free(response);

    // the limits of the status code
    response = ov_sip_message_create_response(request, 699, NULL, NULL);
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);
    testrun(699 == response->status.code);
    response = ov_sip_message_free(response);

    /* a response is no request to answer */

    response = ov_sip_message_create_response(request, 200, NULL, "tag");
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);
    testrun(!ov_sip_message_create_response(response, 200, NULL, NULL));
    response = ov_sip_message_free(response);

    request = ov_sip_message_free(request);

    /* A To which has a tag keeps it (a request within a dialog) */

    request = parse("BYE sip:alice@pc33.atlanta.com SIP/2.0\r\n"
                    "v: SIP/2.0/UDP 192.0.2.4;branch=z9hG4bKnashds10\r\n"
                    "t: Alice <sip:alice@atlanta.com>;tag=1928301774\r\n"
                    "f: Bob <sip:bob@biloxi.com>;tag=a6c85cf\r\n"
                    "i: a84b4c76e66710@pc33.atlanta.com\r\n"
                    "CSeq: 231 BYE\r\n"
                    "l: 0\r\n\r\n");
    testrun(request);

    response = ov_sip_message_create_response(request, 200, NULL, "other");
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);

    // the compact forms of the request are found by their names
    testrun(value_is(response, "To",
                     "Alice <sip:alice@atlanta.com>;tag=1928301774"));
    testrun(value_is(response, "From", "Bob <sip:bob@biloxi.com>;tag=a6c85cf"));
    testrun(value_is(response, "Via",
                     "SIP/2.0/UDP 192.0.2.4;branch=z9hG4bKnashds10"));
    testrun(value_is(response, "CSeq", "231 BYE"));
    testrun(ov_sip_message_validate(response, NULL));

    response = ov_sip_message_free(response);
    request = ov_sip_message_free(request);

    /* Requests which cannot be answered: no Via, no To, a To which is
     * no address */

    request = parse("OPTIONS sip:b@b SIP/2.0\r\n"
                    "To: <sip:b@b>\r\n"
                    "From: <sip:a@a>;tag=1\r\n"
                    "Call-ID: 1\r\n"
                    "CSeq: 1 OPTIONS\r\n\r\n");
    testrun(request);
    testrun(!ov_sip_message_create_response(request, 400, NULL, "tag"));
    request = ov_sip_message_free(request);

    request = parse("OPTIONS sip:b@b SIP/2.0\r\n"
                    "Via: SIP/2.0/UDP host;branch=z9hG4bK1\r\n"
                    "From: <sip:a@a>;tag=1\r\n"
                    "Call-ID: 1\r\n"
                    "CSeq: 1 OPTIONS\r\n\r\n");
    testrun(request);
    testrun(!ov_sip_message_create_response(request, 400, NULL, "tag"));
    request = ov_sip_message_free(request);

    request = parse("OPTIONS sip:b@b SIP/2.0\r\n"
                    "Via: SIP/2.0/UDP host;branch=z9hG4bK1\r\n"
                    "To: <sip:b@b\r\n"
                    "From: <sip:a@a>;tag=1\r\n"
                    "Call-ID: 1\r\n"
                    "CSeq: 1 OPTIONS\r\n\r\n");
    testrun(request);
    testrun(!ov_sip_message_create_response(request, 400, NULL, "tag"));
    request = ov_sip_message_free(request);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *open_request(void) {

    ov_sip_message *msg = ov_sip_create_request(
        (ov_sip_message_config){0}, OV_SIP_VERSION, "INVITE", "sip:b@b");

    if (!msg)
        return NULL;

    if (!ov_sip_message_add_header(msg, "Via",
                                   "SIP/2.0/UDP host;branch=z9hG4bK1") ||
        !ov_sip_message_add_header(msg, "To", "<sip:b@b>") ||
        !ov_sip_message_add_header(msg, "From", "<sip:a@a>;tag=1") ||
        !ov_sip_message_add_header(msg, "Call-ID", "1@a") ||
        !ov_sip_message_add_header(msg, "CSeq", "1 INVITE"))
        return ov_sip_message_free(msg);

    return msg;
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_message_finish(void) {

    testrun(NULL == ov_sip_message_finish(NULL, NULL, (ov_memory_pointer){0}));
    testrun(NULL == ov_sip_message_finish(NULL, "application/sdp", mp("x")));

    /* without body: Content-Length 0, no Content-Type, and the message
     * can be read */

    ov_sip_message *msg = open_request();
    testrun(msg);

    msg = ov_sip_message_finish(msg, NULL, (ov_memory_pointer){0});
    testrun(msg);

    testrun(ov_sip_message_method_is(msg, "INVITE"));
    testrun(ov_sip_pointer_equals(msg->request.uri, "sip:b@b"));
    testrun(value_is(msg, "Content-Length", "0"));
    testrun(1 == ov_sip_message_header_count(msg, "Content-Length"));
    testrun(!ov_sip_message_header(msg, "Content-Type"));
    testrun(0 == msg->body.length);
    testrun(ov_sip_message_validate(msg, NULL));

    // what is sent ends with the empty line
    testrun(msg->buffer);
    testrun(4 < msg->buffer->length);
    testrun(0 == memcmp(msg->buffer->start + msg->buffer->length - 4,
                        "\r\n\r\n", 4));

    /* ... and is the message when it is parsed again */

    ov_sip_message *again = ov_sip_parse_datagram(
        msg->buffer->start, msg->buffer->length, (ov_sip_message_config){0});
    testrun(again);
    testrun(ov_sip_message_method_is(again, "INVITE"));
    testrun(value_is(again, "Call-ID", "1@a"));
    again = ov_sip_message_free(again);

    msg = ov_sip_message_free(msg);

    /* a type without body is not sent */

    msg = open_request();
    msg = ov_sip_message_finish(msg, "application/sdp", (ov_memory_pointer){0});
    testrun(msg);
    testrun(!ov_sip_message_header(msg, "Content-Type"));
    testrun(value_is(msg, "Content-Length", "0"));
    msg = ov_sip_message_free(msg);

    // a body without bytes is no body
    msg = open_request();
    msg = ov_sip_message_finish(
        msg, "application/sdp",
        (ov_memory_pointer){.start = (const uint8_t *)"v=0", .length = 0});
    testrun(msg);
    testrun(!ov_sip_message_header(msg, "Content-Type"));
    testrun(value_is(msg, "Content-Length", "0"));
    msg = ov_sip_message_free(msg);

    /* with body: type, length and the bytes, binary ones too */

    const char *sdp = "v=0\r\no=- 1 1 IN IP4 192.0.2.1\r\ns=-\r\n";

    msg = open_request();
    msg = ov_sip_message_finish(msg, "application/sdp", mp(sdp));
    testrun(msg);

    char length[32] = {0};
    snprintf(length, sizeof(length), "%zu", strlen(sdp));

    testrun(value_is(msg, "Content-Type", "application/sdp"));
    testrun(value_is(msg, "Content-Length", length));
    testrun(strlen(sdp) == msg->body.length);
    testrun(0 == memcmp(msg->body.start, sdp, strlen(sdp)));
    testrun(ov_sip_message_validate(msg, NULL));

    again = ov_sip_parse_datagram(msg->buffer->start, msg->buffer->length,
                                  (ov_sip_message_config){0});
    testrun(again);
    testrun(strlen(sdp) == again->body.length);
    testrun(0 == memcmp(again->body.start, sdp, strlen(sdp)));
    again = ov_sip_message_free(again);

    msg = ov_sip_message_free(msg);

    const uint8_t binary[] = {0x00, 0xff, '\r', '\n', '\r', '\n', 0x00, 0x01};

    msg = open_request();
    msg = ov_sip_message_finish(
        msg, "application/octet-stream",
        (ov_memory_pointer){.start = binary, .length = sizeof(binary)});
    testrun(msg);
    testrun(value_is(msg, "Content-Length", "8"));
    testrun(sizeof(binary) == msg->body.length);
    testrun(0 == memcmp(msg->body.start, binary, sizeof(binary)));
    msg = ov_sip_message_free(msg);

    /* a body without type is an error, the message is freed with it
     * (checked by the leak check of the test run) */

    msg = open_request();
    testrun(msg);
    testrun(NULL == ov_sip_message_finish(msg, NULL, mp(sdp)));

    /* a response */

    msg = ov_sip_create_status((ov_sip_message_config){0}, OV_SIP_VERSION, 200,
                               "OK");
    testrun(msg);
    testrun(ov_sip_message_add_header(msg, "Via",
                                      "SIP/2.0/UDP host;branch=z9hG4bK1"));
    testrun(ov_sip_message_add_header(msg, "To", "<sip:b@b>;tag=2"));
    testrun(ov_sip_message_add_header(msg, "From", "<sip:a@a>;tag=1"));
    testrun(ov_sip_message_add_header(msg, "Call-ID", "1@a"));
    testrun(ov_sip_message_add_header(msg, "CSeq", "1 INVITE"));

    msg = ov_sip_message_finish(msg, "application/sdp", mp(sdp));
    testrun(msg);
    testrun(ov_sip_message_is_response(msg));
    testrun(200 == msg->status.code);
    testrun(strlen(sdp) == msg->body.length);
    testrun(ov_sip_message_validate(msg, NULL));
    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *padded_request(size_t padded) {

    /* Some request with one header of more than 200 bytes: 0 Via, 1 From,
     * 2 To, 3 Call-ID, 4 CSeq, 5 Timestamp, anything else none of them */

    char pad[201] = {0};
    memset(pad, '1', 200);

    char data[1000] = {0};

    snprintf(data, sizeof(data),
             "INVITE sip:b@b SIP/2.0\r\n"
             "Via: SIP/2.0/UDP host;branch=z9hG4bK1%s\r\n"
             "From: <sip:a@a>;tag=1%s\r\n"
             "To: <sip:b@b>;x=1%s\r\n"
             "Call-ID: 1%s@a\r\n"
             "CSeq: 1%s INVITE\r\n"
             "Timestamp: 1%s\r\n"
             "\r\n",
             (0 == padded) ? pad : "", (1 == padded) ? pad : "",
             (2 == padded) ? pad : "", (3 == padded) ? pad : "",
             (4 == padded) ? pad : "", (5 == padded) ? pad : "");

    return parse(data);
}

/*----------------------------------------------------------------------------*/

int test_create_response_line_limit(void) {

    /* The response is created with the config of the request: a header
     * of the request which is longer than a line of that config may be
     * is not copied, and there is no response without it. */

    ov_sip_message *request = padded_request(99);
    testrun(request);
    request->config.header.max_bytes_line = 100;

    ov_sip_message *response =
        ov_sip_message_create_response(request, 200, NULL, "tag");
    testrun(response);
    testrun(ov_buffer_equals(response->buffer,
                             "SIP/2.0 200 OK\r\n"
                             "Via:SIP/2.0/UDP host;branch=z9hG4bK1\r\n"
                             "From:<sip:a@a>;tag=1\r\n"
                             "To:<sip:b@b>;x=1;tag=tag\r\n"
                             "Call-ID:1@a\r\n"
                             "CSeq:1 INVITE\r\n"));
    response = ov_sip_message_free(response);

    response = ov_sip_message_create_response(request, 100, NULL, "tag");
    testrun(response);
    testrun(ov_buffer_equals(response->buffer,
                             "SIP/2.0 100 Trying\r\n"
                             "Via:SIP/2.0/UDP host;branch=z9hG4bK1\r\n"
                             "From:<sip:a@a>;tag=1\r\n"
                             "To:<sip:b@b>;x=1\r\n"
                             "Call-ID:1@a\r\n"
                             "CSeq:1 INVITE\r\n"
                             "Timestamp:1\r\n"));
    response = ov_sip_message_free(response);

    request = ov_sip_message_free(request);

    for (size_t i = 0; i < 5; i++) {

        request = padded_request(i);
        testrun(request);

        // with the default config it is some line as any other
        response = ov_sip_message_create_response(request, 200, NULL, "tag");
        testrun(response);
        testrun(response->buffer->length > 200);
        response = ov_sip_message_free(response);

        request->config.header.max_bytes_line = 100;

        testrun(!ov_sip_message_create_response(request, 200, NULL, "tag"));
        testrun(!ov_sip_message_create_response(request, 200, NULL, NULL));
        testrun(!ov_sip_message_create_response(request, 100, NULL, "tag"));
        testrun(!ov_sip_message_create_response(request, 486, "Busy", ""));

        request = ov_sip_message_free(request);
    }

    /* Timestamp is copied to the 100 only */

    request = padded_request(5);
    testrun(request);
    request->config.header.max_bytes_line = 100;

    testrun(!ov_sip_message_create_response(request, 100, NULL, NULL));

    response = ov_sip_message_create_response(request, 180, NULL, "tag");
    testrun(response);
    testrun(NULL != strstr((char *)response->buffer->start,
                           "To:<sip:b@b>;x=1;tag=tag\r\n"));
    testrun(NULL == strstr((char *)response->buffer->start, "Timestamp"));
    response = ov_sip_message_free(response);

    request = ov_sip_message_free(request);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_finish_failures(void) {

    /* Whatever fails: the message is freed, nothing is returned */

    // Content-Type with a line end
    ov_sip_message *msg = open_request();
    testrun(msg);
    testrun(NULL == ov_sip_message_finish(msg, "application/sdp\r\nEvil: 1",
                                          mp("v=0")));

    // a body without Content-Type
    msg = open_request();
    testrun(msg);
    testrun(NULL == ov_sip_message_finish(msg, NULL, mp("v=0")));

    // a line limit Content-Length does not fit into
    msg = ov_sip_create_request(
        (ov_sip_message_config){.header.max_bytes_line = 10}, OV_SIP_VERSION,
        "INVITE", "sip:b@b");
    testrun(msg);
    testrun(ov_sip_message_add_header(msg, "To", "<b@b>"));
    testrun(NULL == ov_sip_message_finish(msg, NULL, (ov_memory_pointer){0}));

    // more headers than the message can hold: Content-Length is the third
    msg = ov_sip_create_request((ov_sip_message_config){.header.capacity = 2},
                                OV_SIP_VERSION, "INVITE", "sip:b@b");
    testrun(msg);
    testrun(ov_sip_message_add_header(msg, "To", "<sip:b@b>"));
    testrun(ov_sip_message_add_header(msg, "From", "<sip:a@a>;tag=1"));
    testrun(NULL == ov_sip_message_finish(msg, NULL, (ov_memory_pointer){0}));

    // ... and with one header less it is the second one
    msg = ov_sip_create_request((ov_sip_message_config){.header.capacity = 2},
                                OV_SIP_VERSION, "INVITE", "sip:b@b");
    testrun(msg);
    testrun(ov_sip_message_add_header(msg, "To", "<sip:b@b>"));
    msg = ov_sip_message_finish(msg, NULL, (ov_memory_pointer){0});
    testrun(msg);
    testrun(value_is(msg, "To", "<sip:b@b>"));
    testrun(value_is(msg, "Content-Length", "0"));
    testrun(ov_buffer_equals(msg->buffer, "INVITE sip:b@b SIP/2.0\r\n"
                                          "To:<sip:b@b>\r\n"
                                          "Content-Length:0\r\n"
                                          "\r\n"));
    msg = ov_sip_message_free(msg);

    // no start line
    msg = ov_sip_message_create((ov_sip_message_config){0});
    testrun(msg);
    testrun(NULL == ov_sip_message_finish(msg, NULL, (ov_memory_pointer){0}));

    // a pointer without bytes is no body
    msg = open_request();
    testrun(msg);
    msg = ov_sip_message_finish(
        msg, NULL, (ov_memory_pointer){.start = (const uint8_t *)"x"});
    testrun(msg);
    testrun(value_is(msg, "Content-Length", "0"));
    testrun(!ov_sip_message_header(msg, "Content-Type"));
    testrun(0 == msg->body.length);
    msg = ov_sip_message_free(msg);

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

    testrun_test(test_ov_sip_reason_phrase);
    testrun_test(test_ov_sip_message_add_header_format);
    testrun_test(test_ov_sip_message_create_response);
    testrun_test(test_ov_sip_message_finish);
    testrun_test(test_create_response_line_limit);
    testrun_test(test_finish_failures);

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
