/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_stun_error_code_test.c
        @author         Markus Toepfer

        @date           2018-10-22

        @ingroup        ov_stun

        @brief          Unit tests of RFC 5389 attribute "error code"


        ------------------------------------------------------------------------
*/

#include "ov_stun_error_code.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_stun_attribute_frame_is_error_code(void) {

    size_t size = 1000;
    uint8_t buf[size];
    uint8_t *buffer = buf;

    memset(buf, 'a', size);

    // prepare valid frame: class and number, no phrase
    testrun(ov_stun_attribute_set_type(buffer, size, STUN_ERROR_CODE));
    testrun(ov_stun_attribute_set_length(buffer, size, 4));

    testrun(ov_stun_attribute_frame_is_error_code(buffer, size));

    testrun(!ov_stun_attribute_frame_is_error_code(NULL, size));
    testrun(!ov_stun_attribute_frame_is_error_code(buffer, 0));
    testrun(!ov_stun_attribute_frame_is_error_code(buffer, 7));

    /* All of the attribute, and no more: 4 bytes behind it had been
     * required, the last attribute of a frame was none */

    testrun(ov_stun_attribute_frame_is_error_code(buffer, 8));

    testrun(ov_stun_attribute_set_length(buffer, size, 5));
    testrun(!ov_stun_attribute_frame_is_error_code(buffer, 8));
    testrun(ov_stun_attribute_frame_is_error_code(buffer, 9));

    // type not error_code
    testrun(ov_stun_attribute_set_type(buffer, size, 0));
    testrun(!ov_stun_attribute_frame_is_error_code(buffer, size));
    testrun(ov_stun_attribute_set_type(buffer, size, STUN_ERROR_CODE));
    testrun(ov_stun_attribute_frame_is_error_code(buffer, size));

    /* The length: class and number are 4 bytes, the phrase up to 763.
     * (Lengths below 4 had been accepted, and the code read from what
     * follows the attribute.) */

    for (size_t i = 0; i < size - 4; i++) {

        testrun(ov_stun_attribute_set_type(buffer, size, STUN_ERROR_CODE));
        testrun(ov_stun_attribute_set_length(buffer, size, i));

        if ((i >= 4) && (i <= 763 + 4)) {
            testrun(ov_stun_attribute_frame_is_error_code(buffer, size));
        } else {
            testrun(!ov_stun_attribute_frame_is_error_code(buffer, size));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_error_code_encoding_length(void) {

    uint8_t *name = (uint8_t *)"name";

    testrun(0 == ov_stun_error_code_encoding_length(NULL, 0));
    testrun(0 == ov_stun_error_code_encoding_length(name, 0));
    testrun(0 == ov_stun_error_code_encoding_length(NULL, 10));

    size_t pad = 0;

    for (size_t i = 1; i < 1000; i++) {

        pad = i % 4;
        if (pad != 0)
            pad = 4 - pad;

        if (i <= 763) {
            testrun(8 + i + pad == ov_stun_error_code_encoding_length(name, i));
        } else {
            testrun(0 == ov_stun_error_code_encoding_length(name, i));
        }
    }

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

int test_ov_stun_error_code_decode_code(void) {

    uint8_t buffer[100] = {0};
    uint8_t *attribute = buffer;

    testrun(0 == ov_stun_error_code_decode_code(NULL, 0));
    testrun(0 == ov_stun_error_code_decode_code(attribute, 0));
    testrun(0 == ov_stun_error_code_decode_code(NULL, 100));

    testrun(ov_stun_attribute_set_type(buffer, 100, STUN_ERROR_CODE));
    testrun(ov_stun_attribute_set_length(buffer, 100, 4));

    /* Class 3 to 6 in the 3 bit of the class, number 0 to 99: 300 to 699.
     * Everything else is no error code. (Class 0 to 15 and numbers up to
     * 255 had been decoded, of whatever attribute.) */

    for (size_t class = 0; class <= 0xff; class ++) {

        for (size_t number = 0; number <= 0xff; number++) {

            buffer[6] = class;
            buffer[7] = number;

            uint16_t code = ov_stun_error_code_decode_code(attribute, 100);
            size_t c = class & 0x07;

            if ((c >= 3) && (c <= 6) && (number <= 99)) {
                testrun(c * 100 + number == code);
            } else {
                testrun(0 == code);
            }
        }
    }

    buffer[6] = 4;
    buffer[7] = 1;
    testrun(401 == ov_stun_error_code_decode_code(attribute, 100));
    testrun(401 == ov_stun_error_code_decode_code(attribute, 8));
    testrun(0 == ov_stun_error_code_decode_code(attribute, 7));

    // some other attribute
    testrun(ov_stun_attribute_set_type(buffer, 100, 0x0014));
    testrun(0 == ov_stun_error_code_decode_code(attribute, 100));
    testrun(ov_stun_attribute_set_type(buffer, 100, STUN_ERROR_CODE));

    // an attribute without class and number: what follows is not read
    testrun(ov_stun_attribute_set_length(buffer, 100, 0));
    testrun(0 == ov_stun_error_code_decode_code(attribute, 100));
    testrun(ov_stun_attribute_set_length(buffer, 100, 3));
    testrun(0 == ov_stun_error_code_decode_code(attribute, 100));

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

int test_ov_stun_error_code_decode_phrase(void) {

    uint8_t buffer[100] = {0};
    uint8_t *attribute = buffer;

    uint8_t *phrase = NULL;
    size_t plength = 0;
    size_t length = 10;

    testrun(ov_stun_attribute_set_type(attribute, 100, STUN_ERROR_CODE));
    testrun(ov_stun_attribute_set_length(attribute, 100, length));

    testrun(!ov_stun_error_code_decode_phrase(NULL, 0, NULL, 0));
    testrun(!ov_stun_error_code_decode_phrase(NULL, 100, &phrase, &plength));
    testrun(!ov_stun_error_code_decode_phrase(attribute, 0, &phrase, &plength));
    testrun(!ov_stun_error_code_decode_phrase(attribute, 100, NULL, &plength));
    testrun(!ov_stun_error_code_decode_phrase(attribute, 100, &phrase, 0));

    testrun(
        ov_stun_error_code_decode_phrase(attribute, 100, &phrase, &plength));
    testrun(phrase == attribute + 8);
    testrun(plength == length - 4);

    length = 33;
    testrun(ov_stun_attribute_set_length(attribute, 100, length));
    testrun(
        ov_stun_error_code_decode_phrase(attribute, 100, &phrase, &plength));
    testrun(phrase == attribute + 8);
    testrun(plength == length - 4);

    // type not correct
    testrun(ov_stun_attribute_set_type(attribute, 100, 0));
    testrun(
        !ov_stun_error_code_decode_phrase(attribute, 100, &phrase, &plength));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_error_code_encode(void) {

    size_t size = 100;
    uint8_t buffer[size];
    memset(buffer, 0, size);

    uint8_t *next = NULL;
    uint8_t *attribute = buffer;
    uint8_t *phrase = (uint8_t *)"test";
    size_t plength = 4;

    testrun(!ov_stun_error_code_encode(NULL, 0, NULL, 0, NULL, 0));

    testrun(!ov_stun_error_code_encode(NULL, size, NULL, 0, phrase, plength));
    testrun(!ov_stun_error_code_encode(attribute, 0, NULL, 0, phrase, plength));
    testrun(
        !ov_stun_error_code_encode(attribute, size, NULL, 0, NULL, plength));
    testrun(!ov_stun_error_code_encode(attribute, size, NULL, 0, phrase, 0));
    testrun(
        !ov_stun_error_code_encode(attribute, size, NULL, 0, phrase, plength));
    testrun(!ov_stun_error_code_encode(attribute, size, NULL, 299, phrase,
                                       plength));
    testrun(!ov_stun_error_code_encode(attribute, size, NULL, 700, phrase,
                                       plength));

    testrun(
        ov_stun_error_code_encode(attribute, size, NULL, 300, phrase, plength));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun((int64_t)plength + 4 ==
            ov_stun_attribute_get_length(attribute, size));
    testrun(300 == ov_stun_error_code_decode_code(attribute, size));

    memset(buffer, 0, size);
    plength = 3;
    testrun(ov_stun_error_code_encode(attribute, size, &next, 699, phrase,
                                      plength));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(next == attribute + 4 + 8); // padded to 4 byte border
    testrun(699 == ov_stun_error_code_decode_code(attribute, size));
    testrun((int64_t)plength + 4 ==
            ov_stun_attribute_get_length(attribute, size));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_error_code_set_try_alternate(void) {

    size_t size = 100;
    uint8_t buffer[size];
    memset(buffer, 0, size);

    uint8_t *next = NULL;
    char *expect = "try alternate";
    uint8_t *attribute = buffer;

    size_t pad = 0;
    pad = strlen(expect) % 4;
    if (pad != 0)
        pad = 4 - pad;

    testrun(!ov_stun_error_code_set_try_alternate(NULL, 0, NULL));
    testrun(!ov_stun_error_code_set_try_alternate(attribute, 0, NULL));
    testrun(!ov_stun_error_code_set_try_alternate(NULL, size, NULL));

    // size to small
    testrun(
        !ov_stun_error_code_set_try_alternate(attribute, strlen(expect), NULL));

    testrun(ov_stun_error_code_set_try_alternate(attribute, size, NULL));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(300 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));

    // override
    testrun(ov_stun_error_code_set_try_alternate(attribute, size, &next));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(300 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));
    testrun(next == attribute + strlen(expect) + 8 + pad);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_error_code_set_bad_request(void) {

    size_t size = 100;
    uint8_t buffer[size];
    memset(buffer, 0, size);

    uint8_t *next = NULL;
    char *expect = "bad request";
    uint8_t *attribute = buffer;

    size_t pad = 0;
    pad = strlen(expect) % 4;
    if (pad != 0)
        pad = 4 - pad;

    testrun(!ov_stun_error_code_set_bad_request(NULL, 0, NULL));
    testrun(!ov_stun_error_code_set_bad_request(attribute, 0, NULL));
    testrun(!ov_stun_error_code_set_bad_request(NULL, size, NULL));

    // size to small
    testrun(
        !ov_stun_error_code_set_bad_request(attribute, strlen(expect), NULL));

    testrun(ov_stun_error_code_set_bad_request(attribute, size, NULL));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(400 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));

    // override
    testrun(ov_stun_error_code_set_bad_request(attribute, size, &next));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(400 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));
    testrun(next == attribute + strlen(expect) + 8 + pad);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_error_code_set_unauthorized(void) {

    size_t size = 100;
    uint8_t buffer[size];
    memset(buffer, 0, size);

    uint8_t *next = NULL;
    char *expect = "unauthorized";
    uint8_t *attribute = buffer;

    size_t pad = 0;
    pad = strlen(expect) % 4;
    if (pad != 0)
        pad = 4 - pad;

    testrun(!ov_stun_error_code_set_unauthorized(NULL, 0, NULL));
    testrun(!ov_stun_error_code_set_unauthorized(attribute, 0, NULL));
    testrun(!ov_stun_error_code_set_unauthorized(NULL, size, NULL));

    // size to small
    testrun(
        !ov_stun_error_code_set_unauthorized(attribute, strlen(expect), NULL));

    testrun(ov_stun_error_code_set_unauthorized(attribute, size, NULL));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(401 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));

    // override
    testrun(ov_stun_error_code_set_unauthorized(attribute, size, &next));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(401 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));
    testrun(next == attribute + strlen(expect) + 8 + pad);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_error_code_set_unknown_attribute(void) {

    size_t size = 100;
    uint8_t buffer[size];
    memset(buffer, 0, size);

    uint8_t *next = NULL;
    char *expect = "unknown attribute";
    uint8_t *attribute = buffer;

    size_t pad = 0;
    pad = strlen(expect) % 4;
    if (pad != 0)
        pad = 4 - pad;

    testrun(!ov_stun_error_code_set_unknown_attribute(NULL, 0, NULL));
    testrun(!ov_stun_error_code_set_unknown_attribute(attribute, 0, NULL));
    testrun(!ov_stun_error_code_set_unknown_attribute(NULL, size, NULL));

    // size to small
    testrun(!ov_stun_error_code_set_unknown_attribute(attribute, strlen(expect),
                                                      NULL));

    testrun(ov_stun_error_code_set_unknown_attribute(attribute, size, NULL));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(420 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));

    // override
    testrun(ov_stun_error_code_set_unknown_attribute(attribute, size, &next));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(420 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));
    testrun(next == attribute + strlen(expect) + 8 + pad);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_error_code_set_stale_nonce(void) {

    size_t size = 100;
    uint8_t buffer[size];
    memset(buffer, 0, size);

    uint8_t *next = NULL;
    char *expect = "stale nonce";
    uint8_t *attribute = buffer;

    size_t pad = 0;
    pad = strlen(expect) % 4;
    if (pad != 0)
        pad = 4 - pad;

    testrun(!ov_stun_error_code_set_stale_nonce(NULL, 0, NULL));
    testrun(!ov_stun_error_code_set_stale_nonce(attribute, 0, NULL));
    testrun(!ov_stun_error_code_set_stale_nonce(NULL, size, NULL));

    // size to small
    testrun(
        !ov_stun_error_code_set_stale_nonce(attribute, strlen(expect), NULL));

    testrun(ov_stun_error_code_set_stale_nonce(attribute, size, NULL));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(438 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));

    // override
    testrun(ov_stun_error_code_set_stale_nonce(attribute, size, &next));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(438 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));
    testrun(next == attribute + strlen(expect) + 8 + pad);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_error_code_set_server_error(void) {

    size_t size = 100;
    uint8_t buffer[size];
    memset(buffer, 0, size);

    uint8_t *next = NULL;
    char *expect = "server error";
    uint8_t *attribute = buffer;

    size_t pad = 0;
    pad = strlen(expect) % 4;
    if (pad != 0)
        pad = 4 - pad;

    testrun(!ov_stun_error_code_set_server_error(NULL, 0, NULL));
    testrun(!ov_stun_error_code_set_server_error(attribute, 0, NULL));
    testrun(!ov_stun_error_code_set_server_error(NULL, size, NULL));

    // size to small
    testrun(
        !ov_stun_error_code_set_server_error(attribute, strlen(expect), NULL));

    testrun(ov_stun_error_code_set_server_error(attribute, size, NULL));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(500 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));

    // override
    testrun(ov_stun_error_code_set_server_error(attribute, size, &next));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(attribute, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(attribute, size));
    testrun(500 == ov_stun_error_code_decode_code(attribute, size));
    testrun(0 == strncmp((char *)attribute + 8, expect, strlen(expect)));
    testrun(next == attribute + strlen(expect) + 8 + pad);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_error_code_generate_response(void) {

    size_t size = 100;
    uint8_t frame[size];
    memset(frame, 0, size);

    uint8_t response[size];
    memset(response, 0, size);

    uint8_t transaction_id[12] = {0};
    uint8_t *id = transaction_id;

    char *expect = "server error";
    size_t pad = 0;
    pad = strlen(expect) % 4;
    if (pad != 0)
        pad = 4 - pad;
    size_t len = strlen(expect) + pad + 4 + 4;

    // prepare frame
    testrun(ov_stun_frame_generate_transaction_id(transaction_id));
    testrun(ov_stun_frame_set_transaction_id(frame, size, id));
    testrun(ov_stun_frame_set_magic_cookie(frame, size));
    testrun(ov_stun_frame_set_method(frame, size, 100));
    testrun(ov_stun_frame_set_length(frame, size, 4));
    testrun(ov_stun_frame_set_request(frame, size));

    testrun(!ov_stun_error_code_generate_response(NULL, 0, NULL, 0, NULL));
    testrun(!ov_stun_error_code_generate_response(
        NULL, 20, response, 20, ov_stun_error_code_set_server_error));
    testrun(!ov_stun_error_code_generate_response(
        frame, 0, NULL, 20, ov_stun_error_code_set_server_error));
    testrun(!ov_stun_error_code_generate_response(
        frame, 20, response, 0, ov_stun_error_code_set_server_error));
    testrun(
        !ov_stun_error_code_generate_response(frame, 20, response, 20, NULL));

    memset(response, 0, size);
    testrun(ov_stun_error_code_generate_response(
        frame, 20, response, size, ov_stun_error_code_set_server_error));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(response + 20, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(response + 20, size));
    testrun(ov_stun_frame_is_valid(response, len + 20));
    testrun(ov_stun_frame_has_magic_cookie(response, len + 20));
    testrun(100 == ov_stun_frame_get_method(response, len + 20));
    testrun(len == (size_t)ov_stun_frame_get_length(response, len + 20));
    testrun(ov_stun_frame_class_is_error_response(response, len + 20));
    testrun(0 == memcmp(id,
                        ov_stun_frame_get_transaction_id(response, len + 20),
                        12));

    memset(response, 0, size);
    expect = "stale nonce";
    pad = strlen(expect) % 4;
    if (pad != 0)
        pad = 4 - pad;
    len = strlen(expect) + pad + 4 + 4;
    testrun(ov_stun_error_code_generate_response(
        frame, 20, response, size, ov_stun_error_code_set_stale_nonce));
    testrun(STUN_ERROR_CODE == ov_stun_attribute_get_type(response + 20, size));
    testrun(strlen(expect) + 4 ==
            (size_t)ov_stun_attribute_get_length(response + 20, size));
    testrun(ov_stun_frame_is_valid(response, len + 20));
    testrun(ov_stun_frame_has_magic_cookie(response, len + 20));
    testrun(100 == ov_stun_frame_get_method(response, len + 20));
    testrun(len == (size_t)ov_stun_frame_get_length(response, len + 20));
    testrun(ov_stun_frame_class_is_error_response(response, len + 20));
    testrun(0 == memcmp(id,
                        ov_stun_frame_get_transaction_id(response, len + 20),
                        12));

    // response size to small
    memset(response, 0, size);
    testrun(!ov_stun_error_code_generate_response(
        frame, 20, response, len + 19, ov_stun_error_code_set_stale_nonce));
    // response length min
    testrun(ov_stun_error_code_generate_response(
        frame, 20, response, len + 20, ov_stun_error_code_set_stale_nonce));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_error_code_bounds(void) {

    uint8_t buffer[1000] = {0};
    uint8_t *next = NULL;
    uint8_t *phrase = NULL;
    size_t size = 0;

    testrun(ov_stun_error_code_encode(buffer, 1000, &next, 438,
                                      (uint8_t *)"stale nonce", 11));
    testrun(next == buffer + 20);

    /* The last attribute of a frame, in a buffer of its size */

    uint8_t *exact = malloc(19);
    testrun(exact);
    memcpy(exact, buffer, 19);

    testrun(438 == ov_stun_error_code_decode_code(exact, 19));
    testrun(ov_stun_error_code_decode_phrase(exact, 19, &phrase, &size));
    testrun(11 == size);
    testrun(phrase == exact + 8);
    testrun(0 == memcmp(phrase, "stale nonce", 11));

    // not all of it
    testrun(0 == ov_stun_error_code_decode_code(exact, 18));
    testrun(!ov_stun_error_code_decode_phrase(exact, 18, &phrase, &size));
    testrun(NULL == phrase);
    testrun(0 == size);

    /* An attribute which is shorter than class and number: the length of
     * the phrase had been the length - 4, as unsigned number */

    testrun(ov_stun_attribute_set_length(exact, 19, 3));
    testrun(!ov_stun_error_code_decode_phrase(exact, 19, &phrase, &size));
    testrun(0 == size);
    testrun(ov_stun_attribute_set_length(exact, 19, 0));
    testrun(!ov_stun_error_code_decode_phrase(exact, 19, &phrase, &size));
    testrun(0 == size);

    // no phrase
    testrun(ov_stun_attribute_set_length(exact, 19, 4));
    testrun(ov_stun_error_code_decode_phrase(exact, 8, &phrase, &size));
    testrun(0 == size);
    testrun(NULL == phrase);

    free(exact);

    /* A phrase of any length is refused before something is done with
     * it (the buffer on the stack had the length of the phrase) */

    testrun(!ov_stun_error_code_encode(buffer, 1000, &next, 438, (uint8_t *)"x",
                                       764));
    testrun(!ov_stun_error_code_encode(buffer, 1000, &next, 438, (uint8_t *)"x",
                                       SIZE_MAX - 3));
    testrun(!ov_stun_error_code_encode(buffer, 1000, &next, 438, (uint8_t *)"x",
                                       SIZE_MAX));

    uint8_t longest[763];
    memset(longest, 'a', sizeof(longest));
    testrun(ov_stun_error_code_encode(buffer, 1000, &next, 699, longest, 763));
    testrun(699 == ov_stun_error_code_decode_code(buffer, 1000));
    testrun(ov_stun_error_code_decode_phrase(buffer, 1000, &phrase, &size));
    testrun(763 == size);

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
    testrun_test(test_ov_stun_attribute_frame_is_error_code);
    testrun_test(test_ov_stun_error_code_encoding_length);

    testrun_test(test_ov_stun_error_code_decode_code);
    testrun_test(test_ov_stun_error_code_decode_phrase);
    testrun_test(test_ov_stun_error_code_encode);

    testrun_test(test_ov_stun_error_code_set_try_alternate);
    testrun_test(test_ov_stun_error_code_set_bad_request);
    testrun_test(test_ov_stun_error_code_set_unauthorized);
    testrun_test(test_ov_stun_error_code_set_unknown_attribute);
    testrun_test(test_ov_stun_error_code_set_stale_nonce);
    testrun_test(test_ov_stun_error_code_set_server_error);

    testrun_test(test_ov_stun_error_code_generate_response);

    testrun_test(check_error_code_bounds);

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
