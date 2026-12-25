/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_websocket_pointer_test.c
        @author         Markus Töpfer

        @date           2020-12-26


        ------------------------------------------------------------------------
*/
#include "ov_websocket_pointer.c"

#include <ov_test/testrun.h>
#include <time.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_websocket_generate_secure_websocket_key(void) {

    size_t amount = 100;
    uint8_t *buffer[amount];

    for (size_t i = 0; i < amount; i++) {

        buffer[i] = calloc(OV_WEBSOCKET_SECURE_KEY_SIZE + 1, sizeof(uint8_t));
        testrun(buffer[i]);
        testrun(ov_websocket_generate_secure_websocket_key(
            buffer[i], OV_WEBSOCKET_SECURE_KEY_SIZE));

        for (size_t k = 0; k < i; k++) {

            testrun(0 !=
                    memcmp(buffer[k], buffer[i], OV_WEBSOCKET_SECURE_KEY_SIZE));
        }
    }

    testrun(!ov_websocket_generate_secure_websocket_key(NULL, 0));
    testrun(!ov_websocket_generate_secure_websocket_key(buffer[0], 0));
    testrun(!ov_websocket_generate_secure_websocket_key(
        NULL, OV_WEBSOCKET_SECURE_KEY_SIZE));

    testrun(!ov_websocket_generate_secure_websocket_key(
        buffer[0], OV_WEBSOCKET_SECURE_KEY_SIZE - 1));

    testrun(ov_websocket_generate_secure_websocket_key(
        buffer[0], OV_WEBSOCKET_SECURE_KEY_SIZE));

    for (size_t i = 0; i < amount; i++) {
        free(buffer[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_generate_secure_accept_key(void) {

    size_t size = OV_WEBSOCKET_SECURE_KEY_SIZE;
    uint8_t buffer[size];
    memset(buffer, 0, size);

    size_t hash_size = OV_SHA1_SIZE;
    uint8_t hashed[hash_size];
    memset(hashed, 0, hash_size);

    size_t base_size = OV_SHA1_SIZE;
    uint8_t base[base_size];
    memset(base, 0, base_size);

    size_t length = OV_WEBSOCKET_SECURE_KEY_SIZE + GUID_LEN;
    uint8_t expect[length];
    memset(expect, 0, length);

    testrun(ov_websocket_generate_secure_websocket_key(
        buffer, OV_WEBSOCKET_SECURE_KEY_SIZE));

    testrun(memcpy(expect, buffer, OV_WEBSOCKET_SECURE_KEY_SIZE));
    testrun(memcpy(expect + OV_WEBSOCKET_SECURE_KEY_SIZE, GUID, GUID_LEN));

    uint8_t *ptr = hashed;
    testrun(ov_hash_string(OV_HASH_SHA1, expect, length, &ptr, &hash_size));

    uint8_t *key = NULL;
    size_t len = 0;

    testrun(!ov_websocket_generate_secure_accept_key(NULL, 0, NULL, NULL));

    testrun(ov_websocket_generate_secure_accept_key(
        buffer, OV_WEBSOCKET_SECURE_KEY_SIZE, &key, &len));

    testrun(key);
    testrun(len == 28);

    ptr = base;
    testrun(ov_base64_decode((uint8_t *)key, len, &ptr, &base_size));
    testrun(base_size == OV_SHA1_SIZE);

    testrun(0 == memcmp(hashed, base, OV_SHA1_SIZE));

    free(key);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_process_handshake_request(void) {

    uint8_t key[OV_WEBSOCKET_SECURE_KEY_SIZE + 1];
    memset(key, 0, OV_WEBSOCKET_SECURE_KEY_SIZE + 1);

    uint8_t *accept_key = NULL;
    size_t accept_key_length = 0;

    testrun(ov_websocket_generate_secure_websocket_key(
        key, OV_WEBSOCKET_SECURE_KEY_SIZE));

    testrun(ov_websocket_generate_secure_accept_key(
        key, OV_WEBSOCKET_SECURE_KEY_SIZE, &accept_key, &accept_key_length));

    ov_http_message_config config = (ov_http_message_config){0};
    ov_http_version version = (ov_http_version){.major = 1, .minor = 1};

    bool is_handshake = false;
    const ov_http_header *header = NULL;

    ov_http_message *out = NULL;
    ov_http_message *in =
        ov_http_create_request_string(config, version, "GET", "/");
    testrun(in);
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host"));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE,
                                              OV_WEBSOCKET_KEY));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                              OV_HTTP_KEY_UPGRADE));
    testrun(ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                              (char *)key));
    testrun(ov_http_message_add_header_string(
        in, OV_WEBSOCKET_KEY_SECURE_VERSION, "13"));
    testrun(ov_http_message_close_header(in));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));

    testrun(!ov_websocket_process_handshake_request(NULL, NULL, NULL));
    testrun(!ov_websocket_process_handshake_request(in, NULL, &is_handshake));
    testrun(!ov_websocket_process_handshake_request(NULL, &out, &is_handshake));

    testrun(ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(out);
    testrun(is_handshake == true);
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(out, NULL));
    // check out
    testrun(out->status.code == 101);
    testrun(0 == strncmp(OV_HTTP_SWITCH_PROTOCOLS,
                         (char *)out->status.phrase.start,
                         out->status.phrase.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_HTTP_KEY_UPGRADE);
    testrun(0 == strncmp(OV_WEBSOCKET_KEY, (char *)header->value.start,
                         header->value.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_HTTP_KEY_CONNECTION);
    testrun(0 == strncmp(OV_HTTP_KEY_UPGRADE, (char *)header->value.start,
                         header->value.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_WEBSOCKET_KEY_SECURE_ACCEPT);

    testrun(0 == memcmp(accept_key, header->value.start, header->value.length));

    out = ov_http_message_free(out);
    is_handshake = false;

    testrun(ov_websocket_process_handshake_request(in, &out, NULL));
    testrun(out);
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(out, NULL));
    // check out
    testrun(out->status.code == 101);
    testrun(0 == strncmp(OV_HTTP_SWITCH_PROTOCOLS,
                         (char *)out->status.phrase.start,
                         out->status.phrase.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_HTTP_KEY_UPGRADE);
    testrun(0 == strncmp(OV_WEBSOCKET_KEY, (char *)header->value.start,
                         header->value.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_HTTP_KEY_CONNECTION);
    testrun(0 == strncmp(OV_HTTP_KEY_UPGRADE, (char *)header->value.start,
                         header->value.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_WEBSOCKET_KEY_SECURE_ACCEPT);
    testrun(0 == memcmp(accept_key, header->value.start, header->value.length));

    out = ov_http_message_free(out);
    is_handshake = false;

    // METHOD not GET
    is_handshake = false;
    in = ov_http_message_free(in);
    in = ov_http_create_request_string(config, version, "PUT", "/");
    testrun(in);
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host"));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE,
                                              OV_WEBSOCKET_KEY));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                              OV_HTTP_KEY_UPGRADE));
    testrun(ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                              (char *)key));
    testrun(ov_http_message_add_header_string(
        in, OV_WEBSOCKET_KEY_SECURE_VERSION, "13"));
    testrun(ov_http_message_close_header(in));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake == false);
    testrun(NULL == out);

    // NOT upgrade request (carries Sec-WebSocket-* headers -> malformed
    // handshake)
    is_handshake = false;
    in = ov_http_message_free(in);
    in = ov_http_create_request_string(config, version, "GET", "/");
    testrun(in);
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host"));
    testrun(
        ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE, "somthing"));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                              OV_HTTP_KEY_UPGRADE));
    testrun(ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                              (char *)key));
    testrun(ov_http_message_add_header_string(
        in, OV_WEBSOCKET_KEY_SECURE_VERSION, "13"));
    testrun(ov_http_message_close_header(in));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake == true);
    testrun(NULL == out);

    // Plain non-WS GET (no Upgrade: websocket, no Sec-WebSocket-*): not a
    // handshake
    is_handshake = true;
    in = ov_http_message_free(in);
    in = ov_http_create_request_string(config, version, "GET", "/");
    testrun(in);
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host"));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE, "h2c"));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                              OV_HTTP_KEY_UPGRADE));
    testrun(ov_http_message_close_header(in));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake == false);
    testrun(NULL == out);

    // No connection upgrade
    is_handshake = false;
    in = ov_http_message_free(in);
    in = ov_http_create_request_string(config, version, "GET", "/");
    testrun(in);
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host"));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE,
                                              OV_WEBSOCKET_KEY));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                              "something"));
    testrun(ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                              (char *)key));
    testrun(ov_http_message_add_header_string(
        in, OV_WEBSOCKET_KEY_SECURE_VERSION, "13"));
    testrun(ov_http_message_close_header(in));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake == true);
    testrun(NULL == out);

    // No host
    is_handshake = false;
    in = ov_http_message_free(in);
    in = ov_http_create_request_string(config, version, "GET", "/");
    testrun(in);
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE,
                                              OV_WEBSOCKET_KEY));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                              OV_HTTP_KEY_UPGRADE));
    testrun(ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                              (char *)key));
    testrun(ov_http_message_add_header_string(
        in, OV_WEBSOCKET_KEY_SECURE_VERSION, "13"));
    testrun(ov_http_message_close_header(in));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake == true);
    testrun(NULL == out);

    // No sec_key
    is_handshake = false;
    in = ov_http_message_free(in);
    in = ov_http_create_request_string(config, version, "GET", "/");
    testrun(in);
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host"));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE,
                                              OV_WEBSOCKET_KEY));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                              OV_HTTP_KEY_UPGRADE));
    testrun(ov_http_message_add_header_string(
        in, OV_WEBSOCKET_KEY_SECURE_VERSION, "13"));
    testrun(ov_http_message_close_header(in));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake == true);
    testrun(NULL == out);

    // No sec_ver
    is_handshake = false;
    in = ov_http_message_free(in);
    in = ov_http_create_request_string(config, version, "GET", "/");
    testrun(in);
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host"));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE,
                                              OV_WEBSOCKET_KEY));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                              OV_HTTP_KEY_UPGRADE));
    testrun(ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                              (char *)key));
    testrun(ov_http_message_close_header(in));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake == true);
    testrun(NULL == out);

    // Wrong secure version
    is_handshake = false;
    in = ov_http_message_free(in);
    in = ov_http_create_request_string(config, version, "GET", "/");
    testrun(in);
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host"));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE,
                                              OV_WEBSOCKET_KEY));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                              OV_HTTP_KEY_UPGRADE));
    testrun(ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                              (char *)key));
    testrun(ov_http_message_add_header_string(
        in, OV_WEBSOCKET_KEY_SECURE_VERSION, "12"));
    testrun(ov_http_message_close_header(in));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake == true);
    testrun(NULL != out);
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(out, NULL));
    // check out
    testrun(out->status.code == 426);
    testrun(0 == strncmp(OV_HTTP_UPGRADE_REQUIRED,
                         (char *)out->status.phrase.start,
                         out->status.phrase.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_WEBSOCKET_KEY_SECURE_VERSION);
    testrun(0 ==
            strncmp("13", (char *)header->value.start, header->value.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_HTTP_KEY_CONTENT_LENGTH);
    testrun(header && (1 == header->value.length) &&
            ('0' == header->value.start[0]));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_HTTP_KEY_CONNECTION);
    testrun(header && (5 == header->value.length) &&
            (0 == strncasecmp("close", (const char *)header->value.start, 5)));
    out = ov_http_message_free(out);

    // secure key not 24 bytes
    char *wrong_key = "key";
    is_handshake = false;
    in = ov_http_message_free(in);
    in = ov_http_create_request_string(config, version, "GET", "/");
    testrun(in);
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host"));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE,
                                              OV_WEBSOCKET_KEY));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                              OV_HTTP_KEY_UPGRADE));
    testrun(ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                              wrong_key));
    testrun(ov_http_message_add_header_string(
        in, OV_WEBSOCKET_KEY_SECURE_VERSION, "13"));
    testrun(ov_http_message_close_header(in));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake == true);
    testrun(NULL == out);

    // upgrade in comma list
    is_handshake = false;
    in = ov_http_message_free(in);
    in = ov_http_create_request_string(config, version, "GET", "/");
    testrun(in);
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host"));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE,
                                              OV_WEBSOCKET_KEY));
    testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                              "x, y, z,  upgrade , whatever "));
    testrun(ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                              (char *)key));
    testrun(ov_http_message_add_header_string(
        in, OV_WEBSOCKET_KEY_SECURE_VERSION, "13"));
    testrun(ov_http_message_close_header(in));
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));
    testrun(ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake == true);
    testrun(NULL != out);
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(out, NULL));
    // check out
    testrun(out->status.code == 101);
    testrun(0 == strncmp(OV_HTTP_SWITCH_PROTOCOLS,
                         (char *)out->status.phrase.start,
                         out->status.phrase.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_HTTP_KEY_UPGRADE);
    testrun(0 == strncmp(OV_WEBSOCKET_KEY, (char *)header->value.start,
                         header->value.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_HTTP_KEY_CONNECTION);
    testrun(0 == strncmp(OV_HTTP_KEY_UPGRADE, (char *)header->value.start,
                         header->value.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_WEBSOCKET_KEY_SECURE_ACCEPT);
    testrun(0 == memcmp(accept_key, header->value.start, header->value.length));

    out = ov_http_message_free(out);

    testrun(NULL == ov_http_message_free(in));
    testrun(NULL == ov_http_message_free(out));

    accept_key = ov_data_pointer_free(accept_key);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_fragmentation_state(void) {

    uint8_t buffer = 0;

    bool fin = false;
    bool opcode = false;

    ov_websocket_fragmentation_state state;

    for (size_t i = 0; i < 0xff; i++) {

        buffer = i;

        fin = false;
        opcode = false;

        if (buffer & 0x80)
            fin = true;

        if (buffer & 0x0F)
            opcode = true;

        state = fragmentation_state(buffer);

        if (fin && opcode) {
            testrun(state == OV_WEBSOCKET_FRAGMENTATION_NONE);
        } else if (fin) {
            testrun(state == OV_WEBSOCKET_FRAGMENTATION_LAST);
        } else if (opcode) {
            testrun(state == OV_WEBSOCKET_FRAGMENTATION_START);
        } else {
            testrun(state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
        }
    }

    testrun(OV_WEBSOCKET_FRAGMENTATION_CONTINUE == fragmentation_state(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parse_payload_length(void) {

    uint8_t *next = NULL;

    ov_websocket_frame *frame = ov_websocket_frame_create(
        (ov_websocket_frame_config){.buffer.default_size = 0xFffff});

    testrun(frame);
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 0xFffff);

    // set min valid for OK
    frame->buffer->start[1] = 0;
    frame->buffer->length = 2;

    testrun(OV_WEBSOCKET_PARSER_ERROR == parse_payload_length(NULL, NULL));
    testrun(OV_WEBSOCKET_PARSER_ERROR == parse_payload_length(NULL, &next));

    // parse without next
    testrun(OV_WEBSOCKET_PARSER_SUCCESS == parse_payload_length(frame, NULL));
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);
    // parse with next
    testrun(OV_WEBSOCKET_PARSER_SUCCESS == parse_payload_length(frame, &next));
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);
    testrun(next == frame->buffer->start + frame->buffer->length);

    // reset
    memset(frame->buffer->start, 0, frame->buffer->capacity);
    frame->buffer->length = 0;

    memset(frame->buffer->start, 'A', 150);

    // check length < 126 without masking
    for (size_t i = 0; i < 126; i++) {

        frame->buffer->start[1] = i;
        for (size_t x = 0; x < i + 1; x++) {

            frame->buffer->length = x;
            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    parse_payload_length(frame, NULL));
        }

        frame->buffer->length = i + 2;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                parse_payload_length(frame, NULL));
    }

    // check length < 126 with masking
    for (size_t i = 0; i < 126; i++) {

        frame->buffer->start[1] = i | 0x80;

        for (size_t x = 0; x < i + 6; x++) {

            frame->buffer->length = x;

            // the masking key belongs to the frame, also without content
            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    parse_payload_length(frame, NULL));
        }

        // Zero content with masking set is a valid frame (RFC 6455 5.2),
        // e.g. the empty close or ping of some browser
        frame->buffer->length = i + 6;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                parse_payload_length(frame, NULL));

        if (i == 0) {
            testrun(frame->mask == frame->buffer->start + 2);
            testrun(frame->content.start == NULL);
            testrun(frame->content.length == 0);
        }
    }

    // check next we start at 1 to avoid testing for 0 with mask (tested above)
    for (size_t i = 1; i < 126; i++) {

        frame->buffer->start[1] = i;
        next = NULL;

        for (size_t x = 0; x < i + 1; x++) {

            frame->buffer->length = x;
            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    parse_payload_length(frame, &next));
            testrun(next == NULL);
        }

        frame->buffer->length = i + 2;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                parse_payload_length(frame, &next));
        testrun(next == frame->buffer->start + i + 2);

        // check with masking
        frame->buffer->start[1] = i | 0x80;

        next = NULL;

        for (size_t x = 0; x < i + 6; x++) {

            frame->buffer->length = x;

            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    parse_payload_length(frame, &next));
            testrun(next == NULL);
        }

        frame->buffer->length = i + 6;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                parse_payload_length(frame, &next));
        testrun(next == frame->buffer->start + i + 6);
    }

    // check 1byte length max
    next = NULL;
    frame->buffer->start[127] = 'B';
    frame->buffer->length = 135;
    frame->buffer->start[1] = 125;
    frame->buffer->length = 127;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS == parse_payload_length(frame, &next));
    testrun(next = frame->buffer->start + 127);
    testrun(*next == 'B');
    testrun(*(next - 1) == 'A');
    testrun(*(next + 1) == 'A');

    // check max 1byte length with mask
    next = NULL;
    frame->buffer->start[127] = 'A';
    frame->buffer->start[131] = 'B';
    frame->buffer->start[132] = 'C';
    frame->buffer->start[1] = 125 | 0x80;
    frame->buffer->length = 131;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS == parse_payload_length(frame, &next));
    testrun(next = frame->buffer->start + 131);
    testrun(*next == 'B');
    testrun(*(next - 1) == 'A');
    testrun(*(next + 1) == 'C');

    // reset
    memset(frame->buffer->start, 'A', frame->buffer->capacity);
    frame->buffer->length = 0;

    // check with length byte 126 (masking and non masking)
    for (size_t i = 126; i < 0xffff; i++) {

        frame->buffer->start[1] = 126;
        frame->buffer->start[2] = i >> 8;
        frame->buffer->start[3] = i;

        next = NULL;

        // we test from i to limit the runtime of the test
        for (size_t x = i; x < i + 3; x++) {

            frame->buffer->length = x;
            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    parse_payload_length(frame, &next));
            testrun(next == NULL);
        }

        frame->buffer->length = i + 4;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                parse_payload_length(frame, &next));
        testrun(next == frame->buffer->start + i + 4);

        // check with masking
        next = NULL;

        frame->buffer->start[1] = 126 | 0x80;

        // we test from i to limit the runtime of the test
        for (size_t x = i; x < i + 7; x++) {

            frame->buffer->length = x;
            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    parse_payload_length(frame, &next));
            testrun(next == NULL);
        }

        frame->buffer->length = i + 8;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                parse_payload_length(frame, &next));
        testrun(next == frame->buffer->start + i + 8);
    }

    // check with length byte 127 (masking and non masking)

    // NOTE limited size due to linux create error for buffer of uin64_t
    for (size_t i = 0xF000; i < 0xFffff; i += 0x10001) {

        frame->buffer->start[1] = 127;
        frame->buffer->start[2] = i >> 56;
        frame->buffer->start[3] = i >> 48;
        frame->buffer->start[4] = i >> 40;
        frame->buffer->start[5] = i >> 32;
        frame->buffer->start[6] = i >> 24;
        frame->buffer->start[7] = i >> 16;
        frame->buffer->start[8] = i >> 8;
        frame->buffer->start[9] = i;

        if (i < 0x10000) {
            testrun(OV_WEBSOCKET_PARSER_ERROR ==
                    parse_payload_length(frame, &next));
            continue;
        }

        if (frame->buffer->start[2] & 0x80) {
            testrun(OV_WEBSOCKET_PARSER_ERROR ==
                    parse_payload_length(frame, &next));
            continue;
        }

        next = NULL;

        // we test from i to limit the runtime of the test
        for (size_t x = i; x < i + 10; x++) {

            frame->buffer->length = x;
            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    parse_payload_length(frame, &next));
            testrun(next == NULL);
        }

        frame->buffer->length = i + 10;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                parse_payload_length(frame, &next));
        testrun(next == frame->buffer->start + i + 10);

        // check with masking
        next = NULL;

        frame->buffer->start[1] = 127 | 0x80;

        // we test from i to limit the runtime of the test
        for (size_t x = i; x < i + 14; x++) {

            frame->buffer->length = x;
            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    parse_payload_length(frame, &next));
            testrun(next == NULL);
        }

        frame->buffer->length = i + 14;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                parse_payload_length(frame, &next));
        testrun(next == frame->buffer->start + i + 14);
    }

    // check edge case with length byte 127 (masking and non masking)

    // NOTE this test increases the test runtime quite significiant,
    for (size_t i = 0xF0000; i < 0xFffff; i += 0x10001) {

        frame->buffer->start[1] = 127;
        frame->buffer->start[2] = i >> 56;
        frame->buffer->start[3] = i >> 48;
        frame->buffer->start[4] = i >> 40;
        frame->buffer->start[5] = i >> 32;
        frame->buffer->start[6] = i >> 24;
        frame->buffer->start[7] = i >> 16;
        frame->buffer->start[8] = i >> 8;
        frame->buffer->start[9] = i;

        // 64-bit unsigned integer (the most significant bit MUST be 0)
        if (frame->buffer->start[2] & 0x80) {
            testrun(OV_WEBSOCKET_PARSER_ERROR ==
                    parse_payload_length(frame, &next));
            continue;
        }

        next = NULL;

        // we test from i to limit the runtime of the test
        for (size_t x = i; x < i + 10; x++) {

            frame->buffer->length = x;
            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    parse_payload_length(frame, &next));
            testrun(next == NULL);
        }

        frame->buffer->length = i + 10;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                parse_payload_length(frame, &next));
        testrun(next == frame->buffer->start + i + 10);

        // check with masking
        next = NULL;

        frame->buffer->start[1] = 127 | 0x80;

        // we test from i to limit the runtime of the test
        for (size_t x = i; x < i + 14; x++) {

            frame->buffer->length = x;
            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    parse_payload_length(frame, &next));
            testrun(next == NULL);
        }

        frame->buffer->length = i + 14;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                parse_payload_length(frame, &next));
        testrun(next == frame->buffer->start + i + 14);
    }

    testrun(NULL == ov_websocket_frame_free(frame));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool handshake_with_upgrade(const char *upgrade, bool *is_handshake) {

    uint8_t key[OV_WEBSOCKET_SECURE_KEY_SIZE + 1] = {0};
    if (!ov_websocket_generate_secure_websocket_key(
            key, OV_WEBSOCKET_SECURE_KEY_SIZE))
        return false;

    ov_http_message *out = NULL;
    ov_http_message *in = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    bool ok =
        in && ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host") &&
        ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE, upgrade) &&
        ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                          OV_HTTP_KEY_UPGRADE) &&
        ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                          (char *)key) &&
        ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE_VERSION,
                                          "13") &&
        ov_http_message_close_header(in) &&
        (OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));

    ok = ok && ov_websocket_process_handshake_request(in, &out, is_handshake) &&
         (NULL != out) &&
         (OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(out, NULL)) &&
         (101 == out->status.code);

    out = ov_http_message_free(out);
    in = ov_http_message_free(in);
    return ok;
}

/*----------------------------------------------------------------------------*/

int test_handshake_upgrade_token_list(void) {

    bool is_handshake = false;

    testrun(handshake_with_upgrade("websocket", &is_handshake));
    testrun(is_handshake);
    testrun(handshake_with_upgrade("WebSocket", &is_handshake));
    testrun(handshake_with_upgrade("h2c, websocket", &is_handshake));
    testrun(handshake_with_upgrade("WEBSOCKET ,foo", &is_handshake));
    testrun(handshake_with_upgrade("foo,websocket,bar", &is_handshake));

    is_handshake = false;
    testrun(!handshake_with_upgrade("websockets", &is_handshake));
    testrun(!handshake_with_upgrade("h2c, foo", &is_handshake));
    testrun(!handshake_with_upgrade("websocket/2x", &is_handshake));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Upgrade and Connection, each as one or two header lines (NULL: none) */
static bool handshake_with_lines(const char *upgrade1, const char *upgrade2,
                                 const char *connection1,
                                 const char *connection2) {

    uint8_t key[OV_WEBSOCKET_SECURE_KEY_SIZE + 1] = {0};
    if (!ov_websocket_generate_secure_websocket_key(
            key, OV_WEBSOCKET_SECURE_KEY_SIZE))
        return false;

    ov_http_message *out = NULL;
    ov_http_message *in = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    bool ok =
        in && ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host");

    const char *lines[][2] = {{OV_HTTP_KEY_UPGRADE, upgrade1},
                              {OV_HTTP_KEY_CONNECTION, connection1},
                              {OV_HTTP_KEY_UPGRADE, upgrade2},
                              {OV_HTTP_KEY_CONNECTION, connection2}};

    for (size_t i = 0; ok && (i < 4); i++) {
        if (lines[i][1])
            ok = ov_http_message_add_header_string(in, lines[i][0],
                                                   lines[i][1]);
    }

    ok = ok &&
         ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                           (char *)key) &&
         ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE_VERSION,
                                           "13") &&
         ov_http_message_close_header(in) &&
         (OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(in, NULL));

    bool is_handshake = false;
    ok = ok && ov_websocket_process_handshake_request(in, &out, &is_handshake) &&
         (NULL != out) &&
         (OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(out, NULL)) &&
         (101 == out->status.code);

    out = ov_http_message_free(out);
    in = ov_http_message_free(in);
    return ok;
}

/*----------------------------------------------------------------------------*/

int test_handshake_upgrade_header_lines(void) {

    // one line each
    testrun(handshake_with_lines("websocket", NULL, "Upgrade", NULL));

    // a list sent as several lines (RFC 9110 5.3)
    testrun(handshake_with_lines("websocket", NULL, "keep-alive", "Upgrade"));
    testrun(handshake_with_lines("websocket", NULL, "Upgrade", "keep-alive"));
    testrun(handshake_with_lines("h2c", "websocket", "Upgrade", NULL));
    testrun(handshake_with_lines("h2c", "websocket", "keep-alive",
                                 "upgrade"));

    // the token is in none of the lines
    testrun(!handshake_with_lines("h2c", "foo", "Upgrade", NULL));
    testrun(!handshake_with_lines("websocket", NULL, "keep-alive", "close"));
    testrun(!handshake_with_lines("websocket", NULL, NULL, NULL));
    testrun(!handshake_with_lines(NULL, NULL, "Upgrade", NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_frame_cast(void) {

    for (uint16_t i = 0; i < 0xFFFF; i++) {

        if (i == OV_WEBSOCKET_MAGIC_BYTE) {
            testrun(ov_websocket_frame_cast(&i));
            testrun(!ov_http_message_cast(&i));
        } else {
            testrun(!ov_websocket_frame_cast(&i));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_frame_create(void) {

    ov_websocket_frame_config config = {0};
    ov_websocket_frame *frame = ov_websocket_frame_create(config);
    testrun(frame);
    testrun(ov_websocket_frame_cast(frame));
    testrun(frame->buffer);
    testrun(frame->config.buffer.default_size ==
            OV_WEBSOCKET_FRAME_DEFAULT_BUFFER_SIZE);
    testrun(frame->buffer->capacity == OV_WEBSOCKET_FRAME_DEFAULT_BUFFER_SIZE);
    frame = ov_websocket_frame_free(frame);

    // check with caching
    ov_websocket_enable_caching(1);
    testrun(g_cache != NULL);

    ov_websocket_frame *frame1 = NULL;
    ov_websocket_frame *frame2 = NULL;
    ov_websocket_frame *frame3 = NULL;
    ov_websocket_frame *frame4 = NULL;

    frame = ov_websocket_frame_create(config);
    testrun(frame);
    testrun(ov_websocket_frame_cast(frame));

    frame2 = ov_websocket_frame_create(config);
    testrun(frame2);
    testrun(ov_websocket_frame_cast(frame2));

    ov_websocket_frame_free(frame);
    frame3 = ov_websocket_frame_create(config);
    testrun(frame3);
    testrun(ov_websocket_frame_cast(frame3));
    testrun(frame3 == frame);

    ov_websocket_frame_free(frame2);
    frame4 = ov_websocket_frame_create(config);
    testrun(frame4);
    testrun(ov_websocket_frame_cast(frame4));
    testrun(frame4 == frame2);

    ov_websocket_frame_free(frame3);
    ov_websocket_frame_free(frame4);

    // we check what we get from cache
    frame3 = ov_registered_cache_get(g_cache);
    testrun(frame3);
    testrun(frame3 == frame);
    frame4 = ov_registered_cache_get(g_cache);
    testrun(!frame4);

    frame3 = ov_websocket_frame_free_uncached(frame3);
    testrun(!ov_registered_cache_get(g_cache));

    frame = NULL;
    frame1 = NULL;
    frame2 = NULL;
    frame3 = NULL;

    config = (ov_websocket_frame_config){.buffer.default_size = 100};

    frame = ov_websocket_frame_create(config);
    testrun(frame);
    testrun(frame->buffer->capacity == 100);

    ov_websocket_frame_free(frame);

    // we request a bigger size
    config = (ov_websocket_frame_config){.buffer.default_size = 200};

    frame1 = ov_websocket_frame_create(config);
    testrun(frame1);
    testrun(frame1 == frame);
    testrun(frame->buffer == frame1->buffer);
    testrun(frame1->buffer->capacity == 200);

    ov_websocket_frame_free(frame1);

    // we request a smaller buffer size

    config = (ov_websocket_frame_config){.buffer.default_size = 50};

    frame1 = ov_websocket_frame_create(config);
    testrun(frame1);
    testrun(frame1 == frame);
    testrun(frame->buffer == frame1->buffer);
    testrun(frame1->buffer->capacity == 50);

    frame1->buffer = ov_buffer_free_uncached(frame1->buffer);
    ov_websocket_frame_free(frame1);
    frame2 = ov_websocket_frame_create(config);
    testrun(frame2);
    testrun(frame2 == frame1);
    testrun(frame2->buffer != NULL);
    testrun(frame2->buffer->capacity == 50);

    frame = ov_websocket_frame_free_uncached(frame);
    ov_registered_cache_free_all();
    g_cache = NULL;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_frame_clear(void) {

    ov_websocket_frame_config config = {0};
    ov_websocket_frame *frame = ov_websocket_frame_create(config);
    testrun(frame);
    testrun(ov_websocket_frame_cast(frame));
    testrun(frame->buffer);
    testrun(frame->config.buffer.default_size ==
            OV_WEBSOCKET_FRAME_DEFAULT_BUFFER_SIZE);
    testrun(frame->buffer->capacity == OV_WEBSOCKET_FRAME_DEFAULT_BUFFER_SIZE);

    testrun(!ov_websocket_frame_clear(NULL));
    testrun(ov_websocket_frame_clear(frame));

    testrun(frame->buffer->capacity == OV_WEBSOCKET_FRAME_DEFAULT_BUFFER_SIZE);
    testrun(frame->buffer->length == 0);
    testrun(frame->opcode == 0);
    testrun(frame->state == 0);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);

    char *content = "some content";
    testrun(ov_buffer_set(frame->buffer, content, strlen(content)));
    testrun(frame->buffer->start[0] != 0);
    testrun(frame->buffer->length != 0);
    frame->opcode = OV_WEBSOCKET_OPCODE_CLOSE;
    frame->mask = frame->buffer->start;
    frame->content.start = frame->buffer->start;
    frame->content.length = frame->buffer->length;

    testrun(ov_websocket_frame_clear(frame));

    testrun(frame->buffer->capacity == OV_WEBSOCKET_FRAME_DEFAULT_BUFFER_SIZE);
    testrun(frame->buffer->length == 0);
    testrun(frame->opcode == 0);
    testrun(frame->state == 0);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);

    // check with max_recache < buffer->capacity
    frame->config.buffer.max_bytes_recache =
        OV_WEBSOCKET_FRAME_DEFAULT_BUFFER_SIZE;

    testrun(ov_websocket_frame_clear(frame));

    testrun(frame->buffer->capacity == OV_WEBSOCKET_FRAME_DEFAULT_BUFFER_SIZE);
    testrun(frame->buffer->length == 0);
    testrun(frame->opcode == 0);
    testrun(frame->state == 0);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);

    // check with max_recache > buffer->capacity
    frame->config.buffer.max_bytes_recache =
        OV_WEBSOCKET_FRAME_DEFAULT_BUFFER_SIZE - 1;

    testrun(ov_websocket_frame_clear(frame));

    testrun(frame->buffer != NULL);
    testrun(frame->opcode == 0);
    testrun(frame->state == 0);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);

    testrun(NULL == ov_websocket_frame_free(frame));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_frame_free(void) {

    ov_websocket_frame_config config = {0};
    ov_websocket_frame *frame = ov_websocket_frame_create(config);
    testrun(frame);

    testrun(NULL == ov_websocket_frame_free(NULL));
    testrun(NULL == ov_websocket_frame_free(frame));

    // check with caching
    ov_websocket_enable_caching(1);
    testrun(g_cache != NULL);

    frame = ov_websocket_frame_create(config);
    testrun(frame);
    testrun(NULL == ov_websocket_frame_free(frame));

    void *data = ov_registered_cache_get(g_cache);
    testrun(data);
    testrun(data == frame);

    testrun(NULL == ov_websocket_frame_free_uncached(frame));
    testrun(!ov_registered_cache_get(g_cache));

    ov_registered_cache_free_all();
    g_cache = NULL;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_frame_free_uncached(void) {

    ov_websocket_frame_config config = {0};
    ov_websocket_frame *frame = ov_websocket_frame_create(config);
    testrun(frame);

    testrun(NULL == ov_websocket_frame_free_uncached(NULL));
    testrun(NULL == ov_websocket_frame_free_uncached(frame));

    // check with caching
    ov_websocket_enable_caching(1);
    testrun(g_cache != NULL);

    frame = ov_websocket_frame_create(config);
    testrun(frame);
    testrun(NULL == ov_websocket_frame_free_uncached(frame));

    testrun(!ov_registered_cache_get(g_cache));
    ov_registered_cache_free_all();
    g_cache = NULL;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_parse_frame(void) {

    uint8_t *next = NULL;
    ov_websocket_frame_config config = {.buffer.default_size = 0xffFFFF};
    ov_websocket_frame *frame = ov_websocket_frame_create(config);
    testrun(frame);

    testrun(OV_WEBSOCKET_PARSER_ERROR == ov_websocket_parse_frame(NULL, NULL));
    testrun(OV_WEBSOCKET_PARSER_ERROR == ov_websocket_parse_frame(NULL, &next));
    testrun(OV_WEBSOCKET_PARSER_ERROR == ov_websocket_parse_frame(frame, NULL));

    frame->buffer->length = 1;
    testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
            ov_websocket_parse_frame(frame, NULL));

    // check length of 0 with complete structure
    frame->buffer->length = 2;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, &next));
    testrun(next == frame->buffer->start + 2);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);
    testrun(frame->mask == NULL);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_CONTINUATION);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    for (size_t i = 1; i < 2; i++) {
        next = NULL;
        frame->buffer->length = i;
        testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                ov_websocket_parse_frame(frame, &next));
        testrun(next == NULL);
    }

    for (size_t i = 2; i < 10; i++) {
        frame->buffer->length = i;
        next = NULL;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                ov_websocket_parse_frame(frame, &next));
        testrun(next == frame->buffer->start + 2);
    }

    frame->buffer->length = 2;

    // fin no set opcode not set
    next = NULL;
    frame->buffer->start[0] = 0;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, &next));
    testrun(next == frame->buffer->start + 2);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);
    testrun(frame->mask == NULL);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_CONTINUATION);

    // fin set
    next = NULL;
    frame->buffer->start[0] = 0x80;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, &next));
    testrun(next == frame->buffer->start + 2);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);
    testrun(frame->mask == NULL);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_LAST);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_CONTINUATION);

    // fin set opcode set
    next = NULL;
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_TEXT;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, &next));
    testrun(next == frame->buffer->start + 2);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);
    testrun(frame->mask == NULL);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_TEXT);

    // fin set opcode set
    next = NULL;
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_BINARY;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, &next));
    testrun(next == frame->buffer->start + 2);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);
    testrun(frame->mask == NULL);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_BINARY);

    // fin set opcode set
    next = NULL;
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_PING;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, &next));
    testrun(next == frame->buffer->start + 2);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);
    testrun(frame->mask == NULL);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_PING);

    // fin no set opcode set: control frames MUST NOT be fragmented
    next = NULL;
    frame->buffer->start[0] = OV_WEBSOCKET_OPCODE_PONG;
    testrun(OV_WEBSOCKET_PARSER_ERROR ==
            ov_websocket_parse_frame(frame, &next));

    next = NULL;
    frame->buffer->start[0] = OV_WEBSOCKET_OPCODE_CLOSE;
    testrun(OV_WEBSOCKET_PARSER_ERROR ==
            ov_websocket_parse_frame(frame, &next));

    next = NULL;
    frame->buffer->start[0] = OV_WEBSOCKET_OPCODE_PING;
    testrun(OV_WEBSOCKET_PARSER_ERROR ==
            ov_websocket_parse_frame(frame, &next));

    // fin set opcode set
    next = NULL;
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_PONG;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, &next));
    testrun(next == frame->buffer->start + 2);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);
    testrun(frame->mask == NULL);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_PONG);

    next = NULL;
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_CLOSE;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, &next));
    testrun(next == frame->buffer->start + 2);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_CLOSE);

    // mask set no content: a valid frame with the 4 bytes of the masking key
    // (it was an error, so the empty close of some browser was refused)
    next = NULL;
    frame->buffer->start[0] = 0;
    frame->buffer->start[1] = 0x80;
    for (size_t i = 2; i < 6; i++) {
        frame->buffer->length = i;
        testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                ov_websocket_parse_frame(frame, &next));
    }
    frame->buffer->length = 6;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, &next));
    testrun(next == frame->buffer->start + 6);
    testrun(frame->mask == frame->buffer->start + 2);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);
    testrun(ov_websocket_frame_unmask(frame));

    // 88 80 + masking key: empty masked close
    next = NULL;
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_CLOSE;
    frame->buffer->start[1] = 0x80;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, &next));
    testrun(next == frame->buffer->start + 6);
    testrun(frame->mask == frame->buffer->start + 2);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_CLOSE);
    testrun(ov_websocket_frame_unmask(frame));

    frame->buffer->length = 2;

    // check RSV ignore (FIN set OPCODE wrong)
    next = NULL;
    frame->buffer->start[0] = 0xFF;
    frame->buffer->start[1] = 0x00;
    testrun(OV_WEBSOCKET_PARSER_ERROR ==
            ov_websocket_parse_frame(frame, &next));

    // check first byte all
    for (int i = 0; i <= 0xff; i++) {

        next = NULL;
        frame->buffer->start[0] = i;

        // RSV1, RSV2, RSV3 MUST be 0 (no extension is negotiated)
        if (i & 0x70) {
            testrun(OV_WEBSOCKET_PARSER_ERROR ==
                    ov_websocket_parse_frame(frame, &next));
            testrun(next == frame->buffer->start);
            continue;
        }

        switch (0x0F & i) {

        case OV_WEBSOCKET_OPCODE_CONTINUATION:
        case OV_WEBSOCKET_OPCODE_TEXT:
        case OV_WEBSOCKET_OPCODE_BINARY:
            testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                    ov_websocket_parse_frame(frame, &next));
            break;
        case OV_WEBSOCKET_OPCODE_CLOSE:
        case OV_WEBSOCKET_OPCODE_PING:
        case OV_WEBSOCKET_OPCODE_PONG:
            // control frames with FIN only
            if (i & 0x80) {
                testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                        ov_websocket_parse_frame(frame, &next));
            } else {
                testrun(OV_WEBSOCKET_PARSER_ERROR ==
                        ov_websocket_parse_frame(frame, &next));
            }
            break;
        default:
            testrun(OV_WEBSOCKET_PARSER_ERROR ==
                    ov_websocket_parse_frame(frame, &next));
        }
    }

    // check size

    // valid 1st byte length < 125
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_TEXT;

    for (size_t i = 1; i < 126; i++) {

        frame->buffer->start[1] = i;

        for (size_t x = i; x < 10; x++) {

            frame->buffer->length = x;
            next = NULL;

            if (x < (i + 2)) {
                testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                        ov_websocket_parse_frame(frame, &next));
            } else {
                testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                        ov_websocket_parse_frame(frame, &next));
                testrun(next == frame->buffer->start + i + 2);
                testrun(frame->content.start == frame->buffer->start + 2);
                testrun(frame->content.length == i);
                testrun(frame->mask == NULL);
                testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
                testrun(frame->opcode == OV_WEBSOCKET_OPCODE_TEXT);
            }
        }
    }

    // valid 1st byte length > 125
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_TEXT;

    for (size_t i = 126; i < 0xffff; i += 100) {

        frame->buffer->start[1] = 126;
        frame->buffer->start[2] = i >> 8;
        frame->buffer->start[3] = i;

        for (size_t x = i; x < 10; x++) {

            frame->buffer->length = x;
            next = NULL;

            if (x < (i + 4)) {
                testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                        ov_websocket_parse_frame(frame, &next));
            } else {
                testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                        ov_websocket_parse_frame(frame, &next));
                testrun(next == frame->buffer->start + i + 4);
                testrun(frame->content.start == frame->buffer->start + 4);
                testrun(frame->content.length == i);
                testrun(frame->mask == NULL);
                testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
                testrun(frame->opcode == OV_WEBSOCKET_OPCODE_TEXT);
            }
        }

        // set masking
        frame->buffer->start[2] |= 0x80;

        for (size_t x = i; x < 10; x++) {

            frame->buffer->length = x;
            next = NULL;

            if (x < (i + 8)) {
                testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                        ov_websocket_parse_frame(frame, &next));
            } else {
                testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                        ov_websocket_parse_frame(frame, &next));
                testrun(next == frame->buffer->start + i + 8);
                testrun(frame->content.start == frame->buffer->start + 8);
                testrun(frame->content.length == i);
                testrun(frame->mask == frame->buffer->start + i + 4);
                testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
                testrun(frame->opcode == OV_WEBSOCKET_OPCODE_TEXT);
            }
        }
    }

    // valid 1st byte length > 125 (edge case)
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_TEXT;
    frame->buffer->start[1] = 126;
    frame->buffer->start[2] = 0xFF;
    frame->buffer->start[3] = 0XFF;

    for (size_t x = 0; x < 10; x++) {

        frame->buffer->length = 0xFFFF + x;
        next = NULL;

        if (x < 4) {
            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    ov_websocket_parse_frame(frame, &next));
        } else {
            testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                    ov_websocket_parse_frame(frame, &next));
            testrun(next == frame->buffer->start + 0xFFFF + 4);
            testrun(frame->content.start == frame->buffer->start + 4);
            testrun(frame->content.length == 0xFFFF);
            testrun(frame->mask == NULL);
            testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
            testrun(frame->opcode == OV_WEBSOCKET_OPCODE_TEXT);
        }
    }

    // set masking
    frame->buffer->start[1] |= 0x80;

    for (size_t x = 0; x < 10; x++) {

        frame->buffer->length = 0xFFFF + x;
        next = NULL;

        if (x < 8) {
            testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                    ov_websocket_parse_frame(frame, &next));
        } else {
            testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                    ov_websocket_parse_frame(frame, &next));
            testrun(next == frame->buffer->start + 0xFFFF + 8);
            testrun(frame->content.start == frame->buffer->start + 8);
            testrun(frame->content.length == 0xFFFF);
            testrun(frame->mask == frame->buffer->start + 4);
            testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
            testrun(frame->opcode == OV_WEBSOCKET_OPCODE_TEXT);
        }
    }

    // valid 1st byte length > 0xFFFF
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_TEXT;

    for (uint64_t i = 0xffff; i < 0xfFFFF; i += 0x10001) {

        frame->buffer->start[1] = 127;
        frame->buffer->start[2] = i >> 56;
        frame->buffer->start[3] = i >> 48;
        frame->buffer->start[4] = i >> 40;
        frame->buffer->start[5] = i >> 32;
        frame->buffer->start[6] = i >> 24;
        frame->buffer->start[7] = i >> 16;
        frame->buffer->start[8] = i >> 8;
        frame->buffer->start[9] = i;

        for (size_t x = i + 6; x < 12; x++) {

            frame->buffer->length = x;
            next = NULL;

            if (x < (i + 10)) {
                testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                        ov_websocket_parse_frame(frame, &next));
            } else {
                testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                        ov_websocket_parse_frame(frame, &next));
                testrun(next == frame->buffer->start + i + 10);
                testrun(frame->content.start == frame->buffer->start + 10);
                testrun(frame->content.length == i);
                testrun(frame->mask == NULL);
                testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
                testrun(frame->opcode == OV_WEBSOCKET_OPCODE_TEXT);
            }
        }

        // set masking
        frame->buffer->start[2] |= 0x80;

        for (size_t x = i + 6; x < 16; x++) {

            frame->buffer->length = x;
            next = NULL;

            if (x < (i + 14)) {
                testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                        ov_websocket_parse_frame(frame, &next));
            } else {
                testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                        ov_websocket_parse_frame(frame, &next));
                testrun(next == frame->buffer->start + i + 14);
                testrun(frame->content.start == frame->buffer->start + 14);
                testrun(frame->content.length == i);
                testrun(frame->mask == frame->buffer->start + i + 10);
                testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_NONE);
                testrun(frame->opcode == OV_WEBSOCKET_OPCODE_TEXT);
            }
        }
    }

    testrun(NULL == ov_websocket_frame_free(frame));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_generate_masking_key(void) {

    uint8_t empty[5] = {0};

    uint8_t *array[20] = {0};
    for (size_t i = 0; i < 20; i++) {
        array[i] = calloc(1, 5);
    }

    testrun(!generate_masking_key(NULL, 0));
    testrun(!generate_masking_key(array[0], 0));
    testrun(!generate_masking_key(array[0], 1));
    testrun(!generate_masking_key(array[0], 2));
    testrun(!generate_masking_key(array[0], 3));
    testrun(!generate_masking_key(NULL, 4));

    for (size_t i = 0; i < 20; i++) {
        testrun(generate_masking_key(array[i], 5));
        testrun(0 != memcmp(array[i], &empty, 5));
    }

    for (size_t i = 0; i < 20; i++) {

        for (size_t x = 0; x < 20; x++) {

            if (x == i)
                continue;

            testrun(0 != memcmp(array[i], array[x], 5));
        }
    }

    for (size_t i = 0; i < 20; i++) {
        array[i] = ov_data_pointer_free(array[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_mask_data(void) {

    uint8_t mask[5] = {0};
    uint8_t data[100] = {0};
    uint8_t source[100] = {0};

    testrun(generate_masking_key(mask, 5));
    testrun(ov_random_bytes(data, 100));
    memcpy(&source, &data, 100);

    testrun(0 == memcmp(&source, &data, 100));

    testrun(!mask_data(NULL, 0, NULL));
    testrun(!mask_data(NULL, 100, mask));
    testrun(!mask_data(data, 0, mask));
    testrun(!mask_data(data, 100, NULL));

    testrun(mask_data(data, 100, mask));

    uint8_t j = 0;

    for (size_t i = 0; i < 100; i++) {
        j = i % 4;
        data[i] = source[i] ^ mask[j];
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_set_data(void) {

    ov_websocket_frame_config config = {.buffer.default_size = 10};

    ov_websocket_frame *frame = ov_websocket_frame_create(config);
    testrun(frame);
    testrun(frame->buffer->capacity == 10);

    char *data = "test";
    testrun(!ov_websocket_set_data(NULL, NULL, 0, false));

    // basically some reset of the content
    testrun(ov_websocket_set_data(frame, NULL, 0, false));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 2);
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);

    // masking without content requested: a frame of the 2 bytes and the
    // masking key, as a client has to send it (it was refused)
    testrun(ov_websocket_set_data(frame, NULL, 0, true));
    testrun(frame->buffer->length == 6);
    testrun(frame->buffer->start[1] == 0x80);
    testrun(frame->mask == frame->buffer->start + 2);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);

    testrun(ov_websocket_set_data(frame, (uint8_t *)data, strlen(data), false));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 2 + strlen(data));
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == frame->buffer->start + 2);
    testrun(frame->content.length == strlen(data));
    testrun(0 == memcmp(data, frame->content.start, frame->content.length));

    testrun(ov_websocket_set_data(frame, (uint8_t *)data, strlen(data), true));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 6 + strlen(data));
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == frame->buffer->start + 2);
    testrun(frame->content.start == frame->buffer->start + 6);
    testrun(frame->content.length == strlen(data));
    testrun(0 != memcmp(data, frame->content.start, frame->content.length));

    // NOTE only content will be unmaked!
    testrun(ov_websocket_frame_unmask(frame));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 6 + strlen(data));
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == frame->buffer->start + 2);
    testrun(frame->content.start == frame->buffer->start + 6);
    testrun(frame->content.length == strlen(data));
    testrun(0 == memcmp(data, frame->content.start, frame->content.length));

    // check reset without data
    testrun(ov_websocket_set_data(frame, NULL, strlen(data), false));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 2);
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);

    data = "something longer as buffer capacity";
    testrun(ov_websocket_set_data(frame, (uint8_t *)data, strlen(data), true));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity > 10);
    testrun(frame->buffer->capacity == strlen(data) + 6);
    testrun(frame->buffer->length == 6 + strlen(data));
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == frame->buffer->start + 2);
    testrun(frame->content.start == frame->buffer->start + 6);
    testrun(frame->content.length == strlen(data));
    testrun(0 != memcmp(data, frame->content.start, frame->content.length));

    // check reset without data length
    testrun(ov_websocket_set_data(frame, (uint8_t *)data, 0, false));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == strlen(data) + 6);
    testrun(frame->buffer->length == 2);
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);

    // check with length > 125
    uint8_t buffer[200] = {0};
    memset(buffer, 'A', 200);

    testrun(ov_websocket_set_data(frame, buffer, 200, false));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 204);
    testrun(frame->buffer->length == 204);
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == frame->buffer->start + 4);
    testrun(frame->content.length == 200);
    testrun(0 == memcmp(buffer, frame->content.start, frame->content.length));

    // check with mask
    testrun(ov_websocket_set_data(frame, buffer, 200, true));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 208);
    testrun(frame->buffer->length == 208);
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == frame->buffer->start + 4);
    testrun(frame->content.start == frame->buffer->start + 8);
    testrun(frame->content.length == 200);
    testrun(0 != memcmp(buffer, frame->content.start, frame->content.length));
    // NOTE only content will be unmaked!
    testrun(ov_websocket_frame_unmask(frame));
    testrun(frame->buffer->capacity == 208);
    testrun(frame->buffer->length == 208);
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == frame->buffer->start + 4);
    testrun(frame->content.start == frame->buffer->start + 8);
    testrun(frame->content.length == 200);
    testrun(0 == memcmp(buffer, frame->content.start, frame->content.length));

    testrun(NULL == ov_websocket_frame_free(frame));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_frame_unmask(void) {

    ov_websocket_frame_config config = {.buffer.default_size = 10};

    ov_websocket_frame *frame = ov_websocket_frame_create(config);
    testrun(frame);
    testrun(frame->buffer->capacity == 10);

    char *data = "test";

    // create unmasked frame
    testrun(ov_websocket_set_data(frame, (uint8_t *)data, strlen(data), false));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 2 + strlen(data));
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == frame->buffer->start + 2);
    testrun(frame->content.length == strlen(data));
    testrun(0 == memcmp(data, frame->content.start, frame->content.length));

    testrun(!ov_websocket_frame_unmask(NULL));
    testrun(ov_websocket_frame_unmask(frame));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 2 + strlen(data));
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == frame->buffer->start + 2);
    testrun(frame->content.length == strlen(data));
    testrun(0 == memcmp(data, frame->content.start, frame->content.length));

    // created masked frame
    testrun(ov_websocket_set_data(frame, (uint8_t *)data, strlen(data), true));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 6 + strlen(data));
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == frame->buffer->start + 2);
    testrun(frame->content.start == frame->buffer->start + 6);
    testrun(frame->content.length == strlen(data));
    testrun(0 != memcmp(data, frame->content.start, frame->content.length));
    // unmask content
    testrun(ov_websocket_frame_unmask(frame));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 6 + strlen(data));
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == frame->buffer->start + 2);
    testrun(frame->content.start == frame->buffer->start + 6);
    testrun(frame->content.length == strlen(data));
    testrun(0 == memcmp(data, frame->content.start, frame->content.length));

    // reset frame
    testrun(ov_websocket_set_data(frame, NULL, 0, false));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 2);
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);

    testrun(ov_websocket_frame_unmask(frame));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 2);
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == NULL);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);

    // set mask, but no content: nothing to unmask, which is no error
    // (a masked frame without content is a valid frame)
    frame->mask = (uint8_t *)data;
    testrun(ov_websocket_frame_unmask(frame));
    testrun(frame->buffer);
    testrun(frame->buffer->capacity == 10);
    testrun(frame->buffer->length == 2);
    testrun(frame->opcode == 0);
    testrun(frame->state == OV_WEBSOCKET_FRAGMENTATION_CONTINUE);
    testrun(frame->mask == (uint8_t *)data);
    testrun(frame->content.start == NULL);
    testrun(frame->content.length == 0);

    testrun(NULL == ov_websocket_frame_free(frame));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_frame_shift_trailing_bytes(void) {

    ov_websocket_frame *frame =
        ov_websocket_frame_create((ov_websocket_frame_config){0});

    testrun(frame);

    for (size_t i = 0; i < 200; i++) {

        if (i < 100) {
            frame->buffer->start[i] = 'A';
        } else {
            frame->buffer->start[i] = 'B';
        }
    }

    frame->buffer->length = 200;

    ov_websocket_frame *dest = NULL;
    testrun(!ov_websocket_frame_shift_trailing_bytes(NULL, NULL, NULL));
    testrun(!ov_websocket_frame_shift_trailing_bytes(frame, NULL, &dest));
    testrun(!ov_websocket_frame_shift_trailing_bytes(
        frame, frame->buffer->start + 100, NULL));
    testrun(!ov_websocket_frame_shift_trailing_bytes(
        NULL, frame->buffer->start + 100, &dest));

    testrun(ov_websocket_frame_shift_trailing_bytes(
        frame, frame->buffer->start + 100, &dest));
    testrun(dest);

    for (size_t i = 0; i < 200; i++) {

        if (i < 100) {
            testrun(frame->buffer->start[i] == 'A');
            testrun(dest->buffer->start[i] == 'B');
        } else {
            testrun(frame->buffer->start[i] == 0);
            testrun(dest->buffer->start[i] == 0);
        }
    }

    dest = ov_websocket_frame_free(dest);

    testrun(ov_websocket_frame_shift_trailing_bytes(
        frame, frame->buffer->start + 100, &dest));
    testrun(dest);

    for (size_t i = 0; i < 200; i++) {

        if (i < 100) {
            testrun(frame->buffer->start[i] == 'A');
            testrun(dest->buffer->start[i] == 0);
        } else {
            testrun(frame->buffer->start[i] == 0);
            testrun(dest->buffer->start[i] == 0);
        }
    }

    dest = ov_websocket_frame_free(dest);
    frame = ov_websocket_frame_free(frame);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_frame_config_from_value(void) {

    ov_websocket_frame_config in = {0};
    ov_websocket_frame_config out = {0};
    ov_value *value = ov_websocket_frame_config_to_value(in);
    testrun(value);
    out = ov_websocket_frame_config_from_value(NULL);
    testrun(0 == out.buffer.default_size);
    testrun(0 == out.buffer.max_bytes_recache);
    out = ov_websocket_frame_config_from_value(value);
    testrun(0 == out.buffer.default_size);
    testrun(0 == out.buffer.max_bytes_recache);
    value = ov_value_free(value);

    in.buffer.default_size = 4;
    in.buffer.max_bytes_recache = 5;

    value = ov_websocket_frame_config_to_value(in);
    out = ov_websocket_frame_config_from_value(value);
    testrun(4 == out.buffer.default_size);
    testrun(5 == out.buffer.max_bytes_recache);

    ov_value *obj = ov_value_object();
    testrun(ov_value_object_set(obj, OV_KEY_WEBSOCKET, value));
    out = ov_websocket_frame_config_from_value(obj);
    testrun(4 == out.buffer.default_size);
    testrun(5 == out.buffer.max_bytes_recache);
    obj = ov_value_free(obj);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_frame_config_to_value(void) {

    ov_websocket_frame_config config = {0};
    ov_value *out = ov_websocket_frame_config_to_value(config);
    testrun(out);
    testrun(ov_value_pointer_get(out, "/" OV_KEY_BUFFER));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_BUFFER "/" OV_KEY_SIZE));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_BUFFER "/" OV_KEY_MAX_CACHE));

    testrun(0 == ov_value_get_number(ov_value_pointer_get(
                     out, "/" OV_KEY_BUFFER "/" OV_KEY_SIZE)));
    testrun(0 == ov_value_get_number(ov_value_pointer_get(
                     out, "/" OV_KEY_BUFFER "/" OV_KEY_MAX_CACHE)));
    out = ov_value_free(out);

    config.buffer.default_size = 4;
    config.buffer.max_bytes_recache = 5;

    out = ov_websocket_frame_config_to_value(config);
    testrun(out);
    testrun(4 == ov_value_get_number(ov_value_pointer_get(
                     out, "/" OV_KEY_BUFFER "/" OV_KEY_SIZE)));
    testrun(5 == ov_value_get_number(ov_value_pointer_get(
                     out, "/" OV_KEY_BUFFER "/" OV_KEY_MAX_CACHE)));
    out = ov_value_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      REGRESSION TESTS (input from outside)
 *
 *      ------------------------------------------------------------------------
 */

static ov_websocket_parser_state regression_parse_exact(const uint8_t *bytes,
                                                        size_t length,
                                                        size_t *offset_next) {

    /* Parse a copy of the bytes on the heap, which is of the length of the
     * bytes exactly: a read behind them is seen by the address sanitizer. */

    uint8_t *exact = malloc(length);
    if (!exact)
        return OV_WEBSOCKET_PARSER_ERROR;

    memcpy(exact, bytes, length);

    ov_buffer buffer = {.magic_byte = OV_BUFFER_MAGIC_BYTE,
                        .start = exact,
                        .length = length,
                        .capacity = length};

    ov_websocket_frame frame = {.magic_byte = OV_WEBSOCKET_MAGIC_BYTE,
                                .buffer = &buffer};

    uint8_t *next = NULL;

    ov_websocket_parser_state state = ov_websocket_parse_frame(&frame, &next);

    if (offset_next) {

        *offset_next = 0;
        if (next)
            *offset_next = (size_t)(next - exact);
    }

    free(exact);
    return state;
}

/*----------------------------------------------------------------------------*/

int test_regression_frame_length_bounds(void) {

    size_t next = 0;

    /* 64 bit of length: the first byte of it was read with 2 bytes
     * received */

    uint8_t frame64[] = {0x82, 0x7f, 0, 0, 0, 0, 0, 1, 0, 0};

    for (size_t i = 1; i <= sizeof(frame64); i++) {
        testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                regression_parse_exact(frame64, i, &next));
    }

    // most significant bit set is refused as soon as it is received
    uint8_t frame64_msb[] = {0x82, 0x7f, 0x80};
    testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
            regression_parse_exact(frame64_msb, 2, &next));
    testrun(OV_WEBSOCKET_PARSER_ERROR ==
            regression_parse_exact(frame64_msb, 3, &next));

    // 64 bit used for some length 16 bit hold
    uint8_t frame64_small[] = {0x82, 0x7f, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    testrun(OV_WEBSOCKET_PARSER_ERROR ==
            regression_parse_exact(frame64_small, 10, &next));

    // max length: nothing wraps, the content is waited for
    uint8_t frame64_max[] = {0x82, 0xff, 0x7f, 0xff, 0xff, 0xff, 0xff, 0xff,
                             0xff, 0xff, 1,    2,    3,    4,    5,    6};
    for (size_t i = 10; i <= sizeof(frame64_max); i++) {
        testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                regression_parse_exact(frame64_max, i, &next));
    }

    /* 16 bit of length */

    uint8_t frame16[] = {0x82, 0x7e, 0x00, 0x7e};
    for (size_t i = 1; i <= sizeof(frame16); i++) {
        testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                regression_parse_exact(frame16, i, &next));
    }

    // 16 bit used for some length 7 bit hold (125 was accepted)
    uint8_t frame16_small[] = {0x82, 0x7e, 0x00, 0x7d};
    testrun(OV_WEBSOCKET_PARSER_ERROR ==
            regression_parse_exact(frame16_small, 4, &next));

    /* masked frame without content: 2 bytes and the masking key
     * (88 80 is the empty close of some browser, it was an error) */

    uint8_t close[] = {0x88, 0x80, 1, 2, 3, 4, 0x81};

    for (size_t i = 1; i < 6; i++) {
        testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                regression_parse_exact(close, i, &next));
    }

    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            regression_parse_exact(close, 6, &next));
    testrun(6 == next);

    // the next frame starts behind the masking key
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            regression_parse_exact(close, 7, &next));
    testrun(6 == next);

    // masked frame with content, each length
    uint8_t text[] = {0x81, 0x83, 1, 2, 3, 4, 'a', 'b', 'c'};

    for (size_t i = 1; i < sizeof(text); i++) {
        testrun(OV_WEBSOCKET_PARSER_PROGRESS ==
                regression_parse_exact(text, i, &next));
    }

    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            regression_parse_exact(text, sizeof(text), &next));
    testrun(sizeof(text) == next);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_frame_rules(void) {

    size_t next = 0;
    uint8_t bytes[300] = {0};

    /* RSV1, RSV2, RSV3 MUST be 0 */

    uint8_t rsv[] = {0x40, 0x20, 0x10, 0x70};

    for (size_t i = 0; i < sizeof(rsv); i++) {

        bytes[0] = 0x80 | rsv[i] | OV_WEBSOCKET_OPCODE_TEXT;
        bytes[1] = 1;
        bytes[2] = 'a';

        testrun(OV_WEBSOCKET_PARSER_ERROR ==
                regression_parse_exact(bytes, 3, &next));

        // refused with the first byte
        testrun(OV_WEBSOCKET_PARSER_ERROR ==
                regression_parse_exact(bytes, 1, &next));
    }

    bytes[0] = 0x80 | OV_WEBSOCKET_OPCODE_TEXT;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            regression_parse_exact(bytes, 3, &next));

    /* Control frames: 125 bytes at most and not fragmented */

    uint8_t control[] = {OV_WEBSOCKET_OPCODE_CLOSE, OV_WEBSOCKET_OPCODE_PING,
                         OV_WEBSOCKET_OPCODE_PONG};

    for (size_t i = 0; i < sizeof(control); i++) {

        memset(bytes, 0, sizeof(bytes));

        // 125 bytes
        bytes[0] = 0x80 | control[i];
        bytes[1] = 125;
        testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                regression_parse_exact(bytes, 127, &next));
        testrun(127 == next);

        // 126 bytes (16 bit of length), refused with the second byte
        bytes[1] = 126;
        bytes[2] = 0;
        bytes[3] = 126;
        testrun(OV_WEBSOCKET_PARSER_ERROR ==
                regression_parse_exact(bytes, 130, &next));
        testrun(OV_WEBSOCKET_PARSER_ERROR ==
                regression_parse_exact(bytes, 2, &next));

        // 256 bytes
        bytes[2] = 1;
        bytes[3] = 0;
        testrun(OV_WEBSOCKET_PARSER_ERROR ==
                regression_parse_exact(bytes, 260, &next));

        // 64 bit of length
        bytes[1] = 127;
        testrun(OV_WEBSOCKET_PARSER_ERROR ==
                regression_parse_exact(bytes, 10, &next));

        // masked, 126 bytes
        bytes[1] = 0x80 | 126;
        testrun(OV_WEBSOCKET_PARSER_ERROR ==
                regression_parse_exact(bytes, 4, &next));

        // without FIN
        bytes[0] = control[i];
        bytes[1] = 0;
        testrun(OV_WEBSOCKET_PARSER_ERROR ==
                regression_parse_exact(bytes, 2, &next));
        testrun(OV_WEBSOCKET_PARSER_ERROR ==
                regression_parse_exact(bytes, 1, &next));
    }

    /* Data frames MAY be fragmented and MAY be longer */

    memset(bytes, 0, sizeof(bytes));
    bytes[0] = OV_WEBSOCKET_OPCODE_TEXT;
    bytes[1] = 126;
    bytes[2] = 1;
    bytes[3] = 0;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            regression_parse_exact(bytes, 260, &next));
    testrun(260 == next);

    bytes[0] = OV_WEBSOCKET_OPCODE_CONTINUATION;
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            regression_parse_exact(bytes, 260, &next));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_set_data_length(void) {

    /* Each length around the limits of the length encodings is written
     * and parsed again. 0xffff bytes were written with 64 bit of length,
     * which the parser refuses. */

    size_t lengths[] = {0, 1, 125, 126, 127, 0xfffe, 0xffff, 0x10000, 0x10001};

    uint8_t *data = calloc(1, 0x10001);
    testrun(data);
    memset(data, 'A', 0x10001);

    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {

        size_t len = lengths[i];
        size_t header = 2;

        if (len > 0xffff) {
            header = 10;
        } else if (len > 125) {
            header = 4;
        }

        for (size_t mask = 0; mask < 2; mask++) {

            ov_websocket_frame *frame =
                ov_websocket_frame_create((ov_websocket_frame_config){0});
            testrun(frame);

            frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_BINARY;

            testrun(ov_websocket_set_data(frame, data, len, (1 == mask)));
            testrun(frame->buffer->length == header + (mask * 4) + len);
            testrun(frame->content.length == len);
            testrun(frame->opcode == OV_WEBSOCKET_OPCODE_BINARY);

            if (len > 0xffff) {
                testrun((frame->buffer->start[1] & 0x7f) == 127);
            } else if (len > 125) {
                testrun((frame->buffer->start[1] & 0x7f) == 126);
                testrun(frame->buffer->start[2] == (len >> 8));
                testrun(frame->buffer->start[3] == (len & 0xff));
            } else {
                testrun((frame->buffer->start[1] & 0x7f) == len);
            }

            if (1 == mask) {
                testrun(frame->mask == frame->buffer->start + header);
                testrun(ov_websocket_frame_unmask(frame));
            } else {
                testrun(frame->mask == NULL);
            }

            if (0 == len) {
                testrun(NULL == frame->content.start);
            } else {
                testrun(frame->content.start ==
                        frame->buffer->start + header + (mask * 4));
                testrun(0 == memcmp(data, frame->content.start, len));
            }

            // parse the frame written
            uint8_t *next = NULL;
            testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
                    ov_websocket_parse_frame(frame, &next));
            testrun(next == frame->buffer->start + frame->buffer->length);

            testrun(NULL == ov_websocket_frame_free(frame));
        }
    }

    free(data);

    // some control frame is not written with more than 125 bytes
    ov_websocket_frame *frame =
        ov_websocket_frame_create((ov_websocket_frame_config){0});
    testrun(frame);

    uint8_t content[126] = {0};

    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_PING;
    testrun(ov_websocket_set_data(frame, content, 125, false));
    testrun(!ov_websocket_set_data(frame, content, 126, false));

    testrun(NULL == ov_websocket_frame_free(frame));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_frame_pop_at(void) {

    ov_websocket_frame_config config = {0};
    ov_websocket_parser_state state = OV_WEBSOCKET_PARSER_SUCCESS;
    size_t offset = 0;

    testrun(NULL == ov_websocket_frame_pop_at(NULL, &offset, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);

    /* masked empty ping, masked text, and some frame with RSV1 set */

    uint8_t bytes[] = {0x89, 0x80, 1, 2,   3,   4,   0x81, 0x83, 1,
                       2,    3,    4, 'a', 'b', 'c', 0xC1, 0x01, 'x'};

    ov_buffer *input = ov_buffer_create(100);
    testrun(input);
    testrun(ov_buffer_set(input, bytes, sizeof(bytes)));

    testrun(NULL == ov_websocket_frame_pop_at(input, NULL, &config, &state));
    testrun(NULL == ov_websocket_frame_pop_at(input, &offset, NULL, &state));
    testrun(NULL == ov_websocket_frame_pop_at(input, &offset, &config, NULL));

    ov_websocket_frame *frame =
        ov_websocket_frame_pop_at(input, &offset, &config, &state);
    testrun(OV_WEBSOCKET_PARSER_SUCCESS == state);
    testrun(frame);
    // a buffer of its own, the input is unchanged
    testrun(frame->buffer != input);
    testrun(frame->buffer->length == 6);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_PING);
    testrun(frame->mask == frame->buffer->start + 2);
    testrun(6 == offset);
    testrun(input->length == sizeof(bytes));
    testrun(0 == memcmp(input->start, bytes, sizeof(bytes)));
    testrun(NULL == ov_websocket_frame_free(frame));

    frame = ov_websocket_frame_pop_at(input, &offset, &config, &state);
    testrun(OV_WEBSOCKET_PARSER_SUCCESS == state);
    testrun(frame);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_TEXT);
    testrun(frame->content.length == 3);
    testrun(frame->content.start == frame->buffer->start + 6);
    testrun(ov_websocket_frame_unmask(frame));
    testrun(0 == memcmp(frame->content.start, "```", 3));
    testrun(15 == offset);
    testrun(NULL == ov_websocket_frame_free(frame));

    // error: offset unchanged
    testrun(NULL == ov_websocket_frame_pop_at(input, &offset, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);
    testrun(15 == offset);

    // nothing behind the offset, and a frame not complete
    offset = sizeof(bytes);
    testrun(NULL == ov_websocket_frame_pop_at(input, &offset, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_PROGRESS == state);

    offset = sizeof(bytes) + 1;
    testrun(NULL == ov_websocket_frame_pop_at(input, &offset, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);

    testrun(ov_buffer_set(input, bytes, 12));
    offset = 6;
    frame = ov_websocket_frame_pop_at(input, &offset, &config, &state);
    testrun(OV_WEBSOCKET_PARSER_PROGRESS == state);
    testrun(6 == offset);
    frame = ov_websocket_frame_free(frame);

    /* Many empty frames within one input: each is taken at its offset, the
     * input is never copied (each frame was a copy of the rest before) */

    size_t count = 20000;
    ov_buffer *many = ov_buffer_create(count * 6);
    testrun(many);
    for (size_t i = 0; i < count; i++)
        testrun(ov_buffer_push(many, (uint8_t[]){0x81, 0x80, 0, 0, 0, 0}, 6));

    offset = 0;
    clock_t start = clock();

    for (size_t i = 0; i < count; i++) {
        frame = ov_websocket_frame_pop_at(many, &offset, &config, &state);
        testrun(OV_WEBSOCKET_PARSER_SUCCESS == state);
        testrun(frame && (6 == frame->buffer->length));
        frame = ov_websocket_frame_free(frame);
    }

    testrun(count * 6 == offset);
    // linear: some ms (quadratic were 1.2 GB copied)
    testrun((clock() - start) < 2 * CLOCKS_PER_SEC);

    testrun(NULL == ov_buffer_free(many));
    testrun(NULL == ov_buffer_free(input));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_websocket_frame_pop(void) {

    ov_websocket_frame_config config = {0};
    ov_websocket_parser_state state = OV_WEBSOCKET_PARSER_SUCCESS;
    ov_buffer *input = NULL;

    testrun(NULL == ov_websocket_frame_pop(NULL, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);

    state = OV_WEBSOCKET_PARSER_SUCCESS;
    testrun(NULL == ov_websocket_frame_pop(&input, NULL, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);

    testrun(NULL == ov_websocket_frame_pop(&input, &config, NULL));

    // no buffer
    state = OV_WEBSOCKET_PARSER_SUCCESS;
    testrun(NULL == ov_websocket_frame_pop(&input, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);

    /* masked empty close, masked text, and some frame with RSV1 set */

    uint8_t bytes[] = {0x89, 0x80, 1, 2,   3,   4,   0x81, 0x83, 1,
                       2,    3,    4, 'a', 'b', 'c', 0xC1, 0x01, 'x'};

    input = ov_buffer_create(100);
    testrun(input);
    testrun(ov_buffer_set(input, bytes, sizeof(bytes)));

    ov_buffer *buffer = input;

    ov_websocket_frame *frame = ov_websocket_frame_pop(&input, &config, &state);
    testrun(OV_WEBSOCKET_PARSER_SUCCESS == state);
    testrun(frame);
    testrun(frame->buffer == buffer);
    testrun(frame->buffer->length == 6);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_PING);
    testrun(frame->mask == frame->buffer->start + 2);
    testrun(frame->content.start == NULL);
    testrun(ov_websocket_frame_unmask(frame));
    testrun(input);
    testrun(input != buffer);
    testrun(input->length == sizeof(bytes) - 6);
    testrun(NULL == ov_websocket_frame_free(frame));

    buffer = input;

    frame = ov_websocket_frame_pop(&input, &config, &state);
    testrun(OV_WEBSOCKET_PARSER_SUCCESS == state);
    testrun(frame);
    testrun(frame->buffer == buffer);
    testrun(frame->buffer->length == 9);
    testrun(frame->opcode == OV_WEBSOCKET_OPCODE_TEXT);
    testrun(frame->content.length == 3);
    testrun(input);
    testrun(input->length == 3);
    testrun(NULL == ov_websocket_frame_free(frame));

    buffer = input;

    // on error the buffer is unchanged and still the buffer of the caller
    frame = ov_websocket_frame_pop(&input, &config, &state);
    testrun(NULL == frame);
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);
    testrun(input == buffer);
    testrun(ov_buffer_cast(input));
    testrun(input->length == 3);
    testrun(input->start[0] == 0xC1);

    /* some frame not complete */

    testrun(ov_buffer_set(input, bytes + 6, 8));

    frame = ov_websocket_frame_pop(&input, &config, &state);
    testrun(OV_WEBSOCKET_PARSER_PROGRESS == state);
    testrun(input == buffer);
    testrun(input->length == 8);
    if (frame) {
        testrun(NULL == frame->buffer);
        frame = ov_websocket_frame_free(frame);
    }

    testrun(NULL == ov_buffer_free(input));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_frame_shift_trailing_bytes_bounds(void) {

    ov_websocket_frame *frame =
        ov_websocket_frame_create((ov_websocket_frame_config){0});
    testrun(frame);

    ov_websocket_frame *dest = NULL;

    uint8_t bytes[] = {0x81, 0x01, 'a', 0x81, 0x01, 'b'};
    testrun(ov_buffer_set(frame->buffer, bytes, sizeof(bytes)));

    /* next behind the content or in front of the buffer: the length to
     * shift was computed below 0 */

    testrun(!ov_websocket_frame_shift_trailing_bytes(
        frame, frame->buffer->start + sizeof(bytes) + 1, &dest));
    testrun(NULL == dest);

    testrun(!ov_websocket_frame_shift_trailing_bytes(
        frame, frame->buffer->start - 1, &dest));
    testrun(NULL == dest);

    testrun(frame->buffer->length == sizeof(bytes));

    testrun(ov_websocket_frame_shift_trailing_bytes(
        frame, frame->buffer->start + 3, &dest));
    testrun(dest);
    testrun(frame->buffer->length == 3);
    testrun(dest->buffer->length == 3);
    testrun(dest->buffer->start[2] == 'b');

    testrun(NULL == ov_websocket_frame_free(dest));
    testrun(NULL == ov_websocket_frame_free(frame));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_regression_handshake_version(void) {

    uint8_t key[OV_WEBSOCKET_SECURE_KEY_SIZE + 1];
    memset(key, 0, OV_WEBSOCKET_SECURE_KEY_SIZE + 1);

    testrun(ov_websocket_generate_secure_websocket_key(
        key, OV_WEBSOCKET_SECURE_KEY_SIZE));

    ov_http_message_config config = (ov_http_message_config){0};
    ov_http_version version = (ov_http_version){.major = 1, .minor = 1};

    /* The version MUST be 13 exactly: "1" was accepted, as the length of
     * the value was used for the compare. */

    const char *versions[] = {"1", "3", "130", "12", "14", "8", "13"};
    const char *methods[] = {"G", "GE", "GETT", "POST", "GET"};

    for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); i++) {

        for (size_t k = 0; k < sizeof(methods) / sizeof(methods[0]); k++) {

            bool is_handshake = false;
            ov_http_message *out = NULL;

            ov_http_message *in =
                ov_http_create_request_string(config, version, methods[k], "/");
            testrun(in);
            testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST,
                                                      "host"));
            testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE,
                                                      OV_WEBSOCKET_KEY));
            testrun(ov_http_message_add_header_string(
                in, OV_HTTP_KEY_CONNECTION, OV_HTTP_KEY_UPGRADE));
            testrun(ov_http_message_add_header_string(
                in, OV_WEBSOCKET_KEY_SECURE, (char *)key));
            testrun(ov_http_message_add_header_string(
                in, OV_WEBSOCKET_KEY_SECURE_VERSION, versions[i]));
            testrun(ov_http_message_close_header(in));
            testrun(OV_HTTP_PARSER_SUCCESS ==
                    ov_http_pointer_parse_message(in, NULL));

            bool valid_version = (0 == strcmp(versions[i], "13"));
            bool valid_method = (0 == strcmp(methods[k], "GET"));

            bool result =
                ov_websocket_process_handshake_request(in, &out, &is_handshake);

            if (valid_version && valid_method) {

                testrun(result);
                testrun(is_handshake);
                testrun(out);
                testrun(OV_HTTP_PARSER_SUCCESS ==
                        ov_http_pointer_parse_message(out, NULL));
                testrun(out->status.code == 101);

            } else if (valid_method) {

                // wrong version: upgrade required (still recognized as
                // handshake)
                testrun(!result);
                testrun(is_handshake);
                testrun(out);
                testrun(OV_HTTP_PARSER_SUCCESS ==
                        ov_http_pointer_parse_message(out, NULL));
                testrun(out->status.code == 426);

            } else {

                // no GET, no handshake
                testrun(!result);
                testrun(!is_handshake);
                testrun(NULL == out);
            }

            out = ov_http_message_free(out);
            in = ov_http_message_free(in);
        }
    }

    return testrun_log_success();
}

static int test_regression_max_payload_bytes(void) {

    /* Frames declaring a payload length exceeding
     * config.buffer.max_payload_bytes MUST be rejected immediately upon header
     * decode (before waiting for body). */
    ov_websocket_frame_config cfg = {.buffer.max_payload_bytes = 1024};

    // 16-bit extended length = 2048 > 1024 (only 4 header bytes present)
    uint8_t hdr16[4] = {0x81, 0x80 | 126, 0x08, 0x00};
    ov_buffer *buf = ov_buffer_create(sizeof(hdr16));
    testrun(ov_buffer_set(buf, hdr16, sizeof(hdr16)));
    ov_websocket_parser_state state = OV_WEBSOCKET_PARSER_PROGRESS;
    testrun(NULL == ov_websocket_frame_pop(&buf, &cfg, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);
    buf = ov_buffer_free(buf);

    // 64-bit extended length = 100 MiB > 1024 (only 10 header bytes present)
    uint8_t hdr64[10] = {0x81, 0x80 | 127, 0x00, 0x00, 0x00,
                         0x00, 0x06,       0x40, 0x00, 0x00};
    buf = ov_buffer_create(sizeof(hdr64));
    testrun(ov_buffer_set(buf, hdr64, sizeof(hdr64)));
    state = OV_WEBSOCKET_PARSER_PROGRESS;
    testrun(NULL == ov_websocket_frame_pop(&buf, &cfg, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);
    buf = ov_buffer_free(buf);

    // 16-bit extended length = 512 <= 1024 still returns PROGRESS while
    // incomplete
    uint8_t hdr_ok[4] = {0x81, 0x80 | 126, 0x02, 0x00};
    buf = ov_buffer_create(sizeof(hdr_ok));
    testrun(ov_buffer_set(buf, hdr_ok, sizeof(hdr_ok)));
    state = OV_WEBSOCKET_PARSER_ERROR;
    ov_websocket_frame *frame = ov_websocket_frame_pop(&buf, &cfg, &state);
    testrun(frame);
    testrun(OV_WEBSOCKET_PARSER_PROGRESS == state);
    frame = ov_websocket_frame_free(frame);
    buf = ov_buffer_free(buf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static ov_http_message *handshake_request(const char *upgrade,
                                          const char *connection,
                                          const char *key,
                                          const char *version) {

    ov_http_message *in = ov_http_create_request_string(
        (ov_http_message_config){0}, (ov_http_version){.major = 1, .minor = 1},
        "GET", "/");

    if (!in)
        return NULL;

    if (!ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host") ||
        !ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE, upgrade) ||
        !ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                           connection) ||
        !ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE, key) ||
        !ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE_VERSION,
                                           version) ||
        !ov_http_message_close_header(in) ||
        (OV_HTTP_PARSER_SUCCESS != ov_http_pointer_parse_message(in, NULL)))
        return ov_http_message_free(in);

    return in;
}

/*----------------------------------------------------------------------------*/

int check_handshake_request_details(void) {

    // key and accept key of RFC 6455 1.3
    const char *key = "dGhlIHNhbXBsZSBub25jZQ==";
    const char *accept = "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=";

    bool is_handshake = false;
    ov_http_message *out = NULL;
    ov_http_message *in = handshake_request("websocket", "Upgrade", key, "13");
    testrun(in);

    testrun(!ov_websocket_process_handshake_request(in, NULL, &is_handshake));
    testrun(!is_handshake);
    testrun(!ov_websocket_process_handshake_request(NULL, &out, &is_handshake));
    testrun(!is_handshake);
    testrun(NULL == out);
    testrun(!is_upgrade_request(NULL));

    // the result does not need to be asked for
    testrun(ov_websocket_process_handshake_request(in, &out, NULL));
    testrun(out);
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(out, NULL));
    testrun(101 == out->status.code);
    const ov_http_header *header =
        ov_http_header_get_unique(out->header, out->config.header.capacity,
                                  OV_WEBSOCKET_KEY_SECURE_ACCEPT);
    testrun(header);
    testrun(strlen(accept) == header->value.length);
    testrun(0 == memcmp(accept, header->value.start, header->value.length));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_HTTP_KEY_UPGRADE);
    testrun(header);
    testrun(0 == memcmp("websocket", header->value.start, 9));
    out = ov_http_message_free(out);

    /* HTTP in front of 1.1: a handshake, but refused */

    ov_http_version versions[] = {{.major = 1, .minor = 0},
                                  {.major = 0, .minor = 9},
                                  {.major = 0, .minor = 1}};

    for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); i++) {

        in->version = versions[i];
        is_handshake = false;
        testrun(
            !ov_websocket_process_handshake_request(in, &out, &is_handshake));
        testrun(is_handshake);
        testrun(NULL == out);
    }

    // version 2.0 is rejected (RFC 6455 HTTP/1.1 Upgrade requires HTTP/1.1)
    in->version = (ov_http_version){.major = 2, .minor = 0};
    is_handshake = false;
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake);
    testrun(NULL == out);
    in->version = (ov_http_version){.major = 1, .minor = 1};

    /* the response MUST fit the limits of the config of the request */

    // the Sec-WebSocket-Accept line does not fit
    in->config.header.max_bytes_line = 30;
    is_handshake = false;
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake);
    testrun(NULL == out);
    in->config.header.max_bytes_line = 0;

    // the status line does not fit the buffer
    in->config.buffer.default_size = 16;
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake);
    testrun(NULL == out);
    in = ov_http_message_free(in);

    // same for the 426 of some other version
    in = handshake_request("websocket", "Upgrade", key, "12");
    testrun(in);
    in->config.buffer.default_size = 16;
    testrun(!ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake);
    testrun(NULL == out);
    in->config.buffer.default_size = 0;
    testrun(!ov_websocket_process_handshake_request(in, &out, NULL));
    testrun(out);
    testrun(OV_HTTP_PARSER_SUCCESS == ov_http_pointer_parse_message(out, NULL));
    testrun(426 == out->status.code);
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_WEBSOCKET_KEY_SECURE_VERSION);
    testrun(header);
    testrun(2 == header->value.length);
    testrun(0 == memcmp("13", header->value.start, 2));
    header = ov_http_header_get_unique(out->header, out->config.header.capacity,
                                       OV_HTTP_KEY_CONNECTION);
    testrun(header);
    testrun(0 == memcmp("close", header->value.start, 5));
    out = ov_http_message_free(out);
    in = ov_http_message_free(in);

    /* keys which are no base64 of 16 bytes: handshake, refused, no response */

    const char *keys[] = {
        "dGhlIHNhbXBsZSBub25jZQ=",   // 23 bytes
        "dGhlIHNhbXBsZSBub25jZQ===", // 25 bytes
        "dGhlIHNhbXBsZSBub25jZQAA",  // 24 bytes, 18 decoded
        "dGhlIHNhbXBsZSBub25jZ!==",  // 24 bytes, no base64
        "x",
    };

    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {

        in = handshake_request("websocket", "keep-alive, Upgrade", keys[i],
                               "13");
        testrun(in);
        is_handshake = false;
        testrun(
            !ov_websocket_process_handshake_request(in, &out, &is_handshake));
        testrun(is_handshake);
        testrun(NULL == out);
        in = ov_http_message_free(in);
    }

    /* malformed upgrade with Sec-WebSocket-* or Upgrade: websocket:
     * flagged as handshake so caller returns 400 instead of falling through */

    const char *upgrades[][2] = {
        {"websockets", "Upgrade"},   {"websocke", "Upgrade"},
        {"websockez", "Upgrade"},    {"h2c", "Upgrade"},
        {"websocket", "keep-alive"}, {"websocket", "keep-alive, Upgrades"}};

    for (size_t i = 0; i < sizeof(upgrades) / sizeof(upgrades[0]); i++) {

        in = handshake_request(upgrades[i][0], upgrades[i][1], key, "13");
        testrun(in);
        is_handshake = false;
        testrun(
            !ov_websocket_process_handshake_request(in, &out, &is_handshake));
        testrun(is_handshake);
        testrun(NULL == out);
        in = ov_http_message_free(in);
    }

    /* WebSocket upgrade carrying Content-Length or Transfer-Encoding is
     * rejected with is_handshake = true (RFC 6455 GET has no body) */
    const char *body_headers[][2] = {
        {"Content-Length", "0"},
        {"Content-Length", "4"},
        {"Transfer-Encoding", "chunked"},
    };

    for (size_t i = 0; i < sizeof(body_headers) / sizeof(body_headers[0]);
         i++) {
        in = ov_http_create_request_string(
            (ov_http_message_config){0},
            (ov_http_version){.major = 1, .minor = 1}, "GET", "/");
        testrun(in);
        testrun(
            ov_http_message_add_header_string(in, OV_HTTP_KEY_HOST, "host"));
        testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_UPGRADE,
                                                  OV_WEBSOCKET_KEY));
        testrun(ov_http_message_add_header_string(in, OV_HTTP_KEY_CONNECTION,
                                                  OV_HTTP_KEY_UPGRADE));
        testrun(ov_http_message_add_header_string(in, OV_WEBSOCKET_KEY_SECURE,
                                                  key));
        testrun(ov_http_message_add_header_string(
            in, OV_WEBSOCKET_KEY_SECURE_VERSION, "13"));
        testrun(ov_http_message_add_header_string(in, body_headers[i][0],
                                                  body_headers[i][1]));
        testrun(ov_http_message_close_header(in));
        if (0 == strcmp(body_headers[i][1], "4")) {
            testrun(ov_http_message_add_body(
                in, (ov_memory_pointer){.start = (const uint8_t *)"body",
                                        .length = 4}));
        } else if (0 == strcmp(body_headers[i][0], "Transfer-Encoding")) {
            testrun(ov_http_message_add_body(
                in, (ov_memory_pointer){.start = (const uint8_t *)"0\r\n\r\n",
                                        .length = 5}));
        }
        testrun(OV_HTTP_PARSER_SUCCESS ==
                ov_http_pointer_parse_message(in, NULL));

        is_handshake = false;
        testrun(
            !ov_websocket_process_handshake_request(in, &out, &is_handshake));
        testrun(is_handshake);
        testrun(NULL == out);
        in = ov_http_message_free(in);
    }

    // upgrade without case
    in = handshake_request("WebSocket", "keep-alive, upgrade", key, "13");
    testrun(in);
    testrun(ov_websocket_process_handshake_request(in, &out, &is_handshake));
    testrun(is_handshake);
    testrun(out);
    out = ov_http_message_free(out);
    in = ov_http_message_free(in);

    /* keys */

    uint8_t buffer[OV_WEBSOCKET_SECURE_KEY_SIZE + 10] = {0};
    testrun(!ov_websocket_generate_secure_websocket_key(NULL, sizeof(buffer)));
    testrun(!ov_websocket_generate_secure_websocket_key(buffer, 0));
    testrun(!ov_websocket_generate_secure_websocket_key(
        buffer, OV_WEBSOCKET_SECURE_KEY_SIZE - 1));
    testrun(0 == buffer[0]);
    testrun(ov_websocket_generate_secure_websocket_key(buffer, sizeof(buffer)));
    testrun(OV_WEBSOCKET_SECURE_KEY_SIZE == strlen((char *)buffer));

    uint8_t result[40] = {0};
    uint8_t *ptr = result;
    size_t size = sizeof(result);

    testrun(!ov_websocket_generate_secure_accept_key(
        NULL, OV_WEBSOCKET_SECURE_KEY_SIZE, &ptr, &size));
    testrun(!ov_websocket_generate_secure_accept_key(
        (uint8_t *)key, OV_WEBSOCKET_SECURE_KEY_SIZE - 1, &ptr, &size));
    testrun(!ov_websocket_generate_secure_accept_key(
        (uint8_t *)key, OV_WEBSOCKET_SECURE_KEY_SIZE + 1, &ptr, &size));
    testrun(!ov_websocket_generate_secure_accept_key(
        (uint8_t *)key, OV_WEBSOCKET_SECURE_KEY_SIZE, NULL, &size));
    testrun(!ov_websocket_generate_secure_accept_key(
        (uint8_t *)key, OV_WEBSOCKET_SECURE_KEY_SIZE, &ptr, NULL));

    // result does not fit the buffer given
    size = 10;
    testrun(!ov_websocket_generate_secure_accept_key(
        (uint8_t *)key, OV_WEBSOCKET_SECURE_KEY_SIZE, &ptr, &size));

    size = sizeof(result);
    testrun(ov_websocket_generate_secure_accept_key(
        (uint8_t *)key, OV_WEBSOCKET_SECURE_KEY_SIZE, &ptr, &size));
    testrun(ptr == result);
    testrun(28 == size);
    testrun(0 == memcmp(accept, result, 28));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_frame_buffer_handling(void) {

    ov_websocket_frame *frame =
        ov_websocket_frame_create((ov_websocket_frame_config){
            .buffer.default_size = 8, .buffer.max_bytes_recache = 64});
    testrun(frame);
    testrun(frame->buffer);
    testrun(8 == frame->buffer->capacity);

    /* set data: the buffer grows, FIN and opcode are kept */

    uint8_t data[300] = {0};
    memset(data, 'a', sizeof(data));

    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_BINARY;
    testrun(ov_websocket_set_data(frame, data, 200, false));
    testrun(204 == frame->buffer->length);
    testrun(frame->buffer->capacity >= 204);
    testrun((0x80 | OV_WEBSOCKET_OPCODE_BINARY) == frame->buffer->start[0]);
    testrun(126 == frame->buffer->start[1]);
    testrun(0 == frame->buffer->start[2]);
    testrun(200 == frame->buffer->start[3]);
    testrun(frame->content.start == frame->buffer->start + 4);
    testrun(200 == frame->content.length);
    testrun(NULL == frame->mask);
    testrun(0 == memcmp(data, frame->content.start, 200));
    testrun(OV_WEBSOCKET_OPCODE_BINARY == frame->opcode);

    // nothing to unmask without a mask
    testrun(!ov_websocket_frame_unmask(NULL));
    testrun(ov_websocket_frame_unmask(frame));
    testrun(0 == memcmp(data, frame->content.start, 200));

    // length without data is no content
    testrun(ov_websocket_set_data(frame, NULL, 200, false));
    testrun(2 == frame->buffer->length);
    testrun(0 == frame->buffer->start[1]);
    testrun(0 == frame->content.length);
    testrun(NULL == frame->content.start);
    testrun(ov_websocket_frame_unmask(frame));

    // a length which is no length of a frame
    testrun(!ov_websocket_set_data(frame, data, (size_t)INT64_MAX - 13, false));
    testrun(!ov_websocket_set_data(NULL, data, 1, false));

    /* clear: a buffer above the max to recache is replaced */

    testrun(frame->buffer->capacity > 64);
    testrun(ov_websocket_frame_clear(frame));
    testrun(frame->buffer);
    testrun(8 == frame->buffer->capacity);
    testrun(0 == frame->buffer->length);
    testrun(0 == frame->opcode);
    testrun(NULL == frame->content.start);

    // one up to the max is kept
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_TEXT;
    testrun(ov_websocket_set_data(frame, data, 40, true));
    testrun(46 == frame->buffer->length);
    testrun(frame->mask == frame->buffer->start + 2);
    testrun((0x80 | 40) == frame->buffer->start[1]);
    size_t capacity = frame->buffer->capacity;
    testrun(capacity <= 64);
    ov_buffer *buffer = frame->buffer;
    testrun(ov_websocket_frame_clear(frame));
    testrun(buffer == frame->buffer);
    testrun(capacity == frame->buffer->capacity);
    testrun(0 == frame->buffer->length);
    testrun(NULL == frame->mask);

    // no max: kept whatever its size is
    frame->config.buffer.max_bytes_recache = 0;
    frame->buffer->start[0] = 0x80 | OV_WEBSOCKET_OPCODE_TEXT;
    testrun(ov_websocket_set_data(frame, data, 300, false));
    buffer = frame->buffer;
    testrun(ov_websocket_frame_clear(frame));
    testrun(buffer == frame->buffer);

    // a frame without buffer gets one
    frame->buffer = ov_buffer_free(frame->buffer);
    testrun(ov_websocket_frame_clear(frame));
    testrun(frame->buffer);
    testrun(!ov_websocket_frame_clear(NULL));

    /* set data without a buffer: created, FIN and opcode are 0 then, which
     * is a continuation frame */

    frame->buffer = ov_buffer_free(frame->buffer);
    testrun(ov_websocket_set_data(frame, (uint8_t *)"abc", 3, false));
    testrun(frame->buffer);
    testrun(5 == frame->buffer->length);
    testrun(0 == frame->buffer->start[0]);
    testrun(3 == frame->buffer->start[1]);
    testrun(0 == memcmp("abc", frame->buffer->start + 2, 3));
    testrun(OV_WEBSOCKET_FRAGMENTATION_CONTINUE == frame->state);

    /* parse */

    uint8_t *next = NULL;
    testrun(OV_WEBSOCKET_PARSER_ERROR == parse_payload_length(NULL, &next));
    // next is optional
    testrun(OV_WEBSOCKET_PARSER_SUCCESS == parse_payload_length(frame, NULL));
    testrun(3 == frame->content.length);
    testrun(OV_WEBSOCKET_PARSER_SUCCESS ==
            ov_websocket_parse_frame(frame, NULL));

    buffer = frame->buffer;
    frame->buffer = NULL;
    testrun(OV_WEBSOCKET_PARSER_ERROR == parse_payload_length(frame, &next));
    testrun(OV_WEBSOCKET_PARSER_ERROR ==
            ov_websocket_parse_frame(frame, &next));
    testrun(NULL == next);

    /* shift trailing bytes */

    ov_websocket_frame *dest = NULL;
    testrun(
        !ov_websocket_frame_shift_trailing_bytes(frame, buffer->start, &dest));
    frame->buffer = buffer;
    testrun(
        !ov_websocket_frame_shift_trailing_bytes(NULL, buffer->start, &dest));
    testrun(!ov_websocket_frame_shift_trailing_bytes(frame, NULL, &dest));
    testrun(
        !ov_websocket_frame_shift_trailing_bytes(frame, buffer->start, NULL));
    uint8_t *start = buffer->start;
    buffer->start = NULL;
    testrun(!ov_websocket_frame_shift_trailing_bytes(frame, start, &dest));
    testrun(OV_WEBSOCKET_PARSER_ERROR ==
            ov_websocket_parse_frame(frame, &next));
    buffer->start = start;
    testrun(NULL == dest);

    // nothing behind next: an empty frame
    testrun(ov_websocket_frame_shift_trailing_bytes(frame, start + 5, &dest));
    testrun(dest);
    testrun(0 == dest->buffer->length);
    testrun(5 == frame->buffer->length);
    dest = ov_websocket_frame_free(dest);

    testrun(ov_websocket_frame_shift_trailing_bytes(frame, start + 2, &dest));
    testrun(dest);
    testrun(3 == dest->buffer->length);
    testrun(0 == memcmp("abc", dest->buffer->start, 3));
    testrun(2 == frame->buffer->length);
    testrun(0 == start[2]);
    testrun(dest->config.buffer.default_size ==
            frame->config.buffer.default_size);
    dest = ov_websocket_frame_free(dest);

    frame = ov_websocket_frame_free(frame);

    /* pop */

    ov_websocket_frame_config config = {0};
    ov_websocket_parser_state state = OV_WEBSOCKET_PARSER_SUCCESS;

    ov_buffer *input = ov_buffer_create(100);
    ov_buffer *in = input;
    testrun(input);

    // nothing received
    testrun(NULL == ov_websocket_frame_pop(&in, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_PROGRESS == state);
    testrun(in == input);

    testrun(NULL == ov_websocket_frame_pop(NULL, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);
    testrun(NULL == ov_websocket_frame_pop(&in, NULL, &state));
    testrun(NULL == ov_websocket_frame_pop(&in, &config, NULL));

    char nobuffer[sizeof(ov_buffer)] = {0};
    in = (ov_buffer *)nobuffer;
    state = OV_WEBSOCKET_PARSER_SUCCESS;
    testrun(NULL == ov_websocket_frame_pop(&in, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);
    testrun(in == (ov_buffer *)nobuffer);

    /* pop at */

    size_t offset = 0;
    testrun(ov_buffer_set(input, "\x81\x01x\x81", 4));

    state = OV_WEBSOCKET_PARSER_SUCCESS;
    testrun(NULL == ov_websocket_frame_pop_at(NULL, &offset, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);
    testrun(NULL == ov_websocket_frame_pop_at(input, NULL, &config, &state));
    testrun(NULL == ov_websocket_frame_pop_at(input, &offset, NULL, &state));
    testrun(NULL == ov_websocket_frame_pop_at(input, &offset, &config, NULL));

    ov_buffer empty = {.magic_byte = OV_BUFFER_MAGIC_BYTE, .length = 4};
    testrun(NULL ==
            ov_websocket_frame_pop_at(&empty, &offset, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);

    offset = 5;
    state = OV_WEBSOCKET_PARSER_SUCCESS;
    testrun(NULL == ov_websocket_frame_pop_at(input, &offset, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);
    testrun(5 == offset);

    offset = 4;
    testrun(NULL == ov_websocket_frame_pop_at(input, &offset, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_PROGRESS == state);
    testrun(4 == offset);

    offset = 0;
    frame = ov_websocket_frame_pop_at(input, &offset, &config, &state);
    testrun(frame);
    testrun(OV_WEBSOCKET_PARSER_SUCCESS == state);
    testrun(3 == offset);
    testrun(3 == frame->buffer->length);
    testrun(frame->buffer != input);
    testrun(1 == frame->content.length);
    testrun('x' == frame->content.start[0]);
    frame = ov_websocket_frame_free(frame);

    // the start of a frame at the offset: a frame without buffer
    frame = ov_websocket_frame_pop_at(input, &offset, &config, &state);
    testrun(frame);
    testrun(OV_WEBSOCKET_PARSER_PROGRESS == state);
    testrun(NULL == frame->buffer);
    testrun(3 == offset);
    frame = ov_websocket_frame_free(frame);

    // no frame at the offset (RSV set)
    input->start[3] = 0xF1;
    state = OV_WEBSOCKET_PARSER_SUCCESS;
    testrun(NULL == ov_websocket_frame_pop_at(input, &offset, &config, &state));
    testrun(OV_WEBSOCKET_PARSER_ERROR == state);
    testrun(3 == offset);
    testrun(4 == input->length);

    testrun(NULL == ov_buffer_free(input));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_frame_config_values(void) {

    ov_websocket_frame_config config = {.buffer.default_size = 10,
                                        .buffer.max_bytes_recache = 20,
                                        .buffer.max_payload_bytes = 30};

    ov_value *value = ov_websocket_frame_config_to_value(config);
    testrun(value);
    testrun(30 == ov_value_get_number(ov_value_pointer_get(
                      value, "/" OV_KEY_BUFFER "/max_payload_bytes")));

    ov_websocket_frame_config out = ov_websocket_frame_config_from_value(value);
    testrun(10 == out.buffer.default_size);
    testrun(20 == out.buffer.max_bytes_recache);
    testrun(30 == out.buffer.max_payload_bytes);
    value = ov_value_free(value);

    // no max payload: not written
    config.buffer.max_payload_bytes = 0;
    value = ov_websocket_frame_config_to_value(config);
    testrun(value);
    testrun(NULL == ov_value_pointer_get(value, "/" OV_KEY_BUFFER
                                                "/max_payload_bytes"));
    value = ov_value_free(value);

    /* values which are no size are 0 */

    double numbers[] = {
        -1,          -0.5,  (double)INFINITY,    (double)-INFINITY,
        (double)NAN, 1e300, (double)SIZE_MAX * 2};

    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {

        ov_value *buffer = ov_value_object();
        value = ov_value_object();
        testrun(ov_value_object_set(buffer, OV_KEY_SIZE,
                                    ov_value_number(numbers[i])));
        testrun(ov_value_object_set(buffer, OV_KEY_MAX_CACHE,
                                    ov_value_number(numbers[i])));
        testrun(ov_value_object_set(buffer, "max_payload_bytes",
                                    ov_value_number(numbers[i])));
        testrun(ov_value_object_set(value, OV_KEY_BUFFER, buffer));

        out = ov_websocket_frame_config_from_value(value);
        testrun(0 == out.buffer.default_size);
        testrun(0 == out.buffer.max_bytes_recache);
        testrun(0 == out.buffer.max_payload_bytes);
        value = ov_value_free(value);
    }

    // no numbers
    ov_value *buffer = ov_value_object();
    value = ov_value_object();
    testrun(ov_value_object_set(buffer, OV_KEY_SIZE, ov_value_string("10")));
    testrun(ov_value_object_set(buffer, OV_KEY_MAX_CACHE, ov_value_true()));
    testrun(
        ov_value_object_set(buffer, "max_payload_bytes", ov_value_object()));
    testrun(ov_value_object_set(value, OV_KEY_BUFFER, buffer));
    out = ov_websocket_frame_config_from_value(value);
    testrun(0 == out.buffer.default_size);
    testrun(0 == out.buffer.max_bytes_recache);
    testrun(0 == out.buffer.max_payload_bytes);

    // fractions are cut
    testrun(ov_value_object_set(buffer, OV_KEY_SIZE, ov_value_number(10.9)));
    testrun(
        ov_value_object_set(buffer, "max_payload_bytes", ov_value_number(7)));
    out = ov_websocket_frame_config_from_value(value);
    testrun(10 == out.buffer.default_size);
    testrun(0 == out.buffer.max_bytes_recache);
    testrun(7 == out.buffer.max_payload_bytes);
    value = ov_value_free(value);

    // no buffer object at all
    value = ov_value_object();
    out = ov_websocket_frame_config_from_value(value);
    testrun(0 == out.buffer.default_size);
    testrun(0 == out.buffer.max_bytes_recache);
    testrun(0 == out.buffer.max_payload_bytes);
    value = ov_value_free(value);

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

    testrun_test(test_ov_websocket_generate_secure_websocket_key);
    testrun_test(test_ov_websocket_generate_secure_accept_key);

    testrun_test(test_ov_websocket_frame_cast);
    testrun_test(test_ov_websocket_frame_create);
    testrun_test(test_ov_websocket_frame_clear);
    testrun_test(test_ov_websocket_frame_free);
    testrun_test(test_ov_websocket_frame_free_uncached);

    testrun_test(test_ov_websocket_process_handshake_request);
    testrun_test(test_handshake_upgrade_token_list);
    testrun_test(test_handshake_upgrade_header_lines);
    testrun_test(check_fragmentation_state);
    testrun_test(check_parse_payload_length);
    testrun_test(test_ov_websocket_parse_frame);

    testrun_test(check_generate_masking_key);
    testrun_test(check_mask_data);

    testrun_test(test_ov_websocket_set_data);
    testrun_test(test_ov_websocket_frame_unmask);

    testrun_test(test_ov_websocket_frame_shift_trailing_bytes);

    testrun_test(test_ov_websocket_frame_config_from_value);
    testrun_test(test_ov_websocket_frame_config_to_value);

    testrun_test(test_regression_frame_length_bounds);
    testrun_test(test_regression_frame_rules);
    testrun_test(test_regression_set_data_length);
    testrun_test(test_ov_websocket_frame_pop);
    testrun_test(test_ov_websocket_frame_pop_at);
    testrun_test(test_regression_frame_shift_trailing_bytes_bounds);
    testrun_test(test_regression_handshake_version);
    testrun_test(test_regression_max_payload_bytes);
    testrun_test(check_handshake_request_details);
    testrun_test(check_frame_buffer_handling);
    testrun_test(check_frame_config_values);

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
