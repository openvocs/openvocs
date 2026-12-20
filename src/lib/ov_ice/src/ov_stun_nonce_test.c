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
        @file           ov_stun_nonce_test.c
        @author         Markus Toepfer

        @date           2018-10-22

        @ingroup        ov_stun

        @brief          Unit tests of RFC 5389 attribute "nonce"


        ------------------------------------------------------------------------
*/

#include "ov_stun_nonce.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_stun_attribute_frame_is_nonce(void) {

    size_t size = 1000;
    uint8_t buf[size];
    uint8_t *buffer = buf;

    memset(buf, 'a', size);

    // prepare valid frame
    testrun(ov_stun_attribute_set_type(buffer, size, STUN_NONCE));
    testrun(ov_stun_attribute_set_length(buffer, size, 1));

    testrun(ov_stun_attribute_frame_is_nonce(buffer, size));

    testrun(!ov_stun_attribute_frame_is_nonce(NULL, size));
    testrun(!ov_stun_attribute_frame_is_nonce(buffer, 0));
    testrun(!ov_stun_attribute_frame_is_nonce(buffer, 4));

    // min buffer min valid
    testrun(ov_stun_attribute_frame_is_nonce(buffer, 8));

    // length < size
    testrun(ov_stun_attribute_set_length(buffer, size, 2));
    testrun(!ov_stun_attribute_frame_is_nonce(buffer, 7));
    testrun(ov_stun_attribute_frame_is_nonce(buffer, 8));

    // type not nonce
    testrun(ov_stun_attribute_set_type(buffer, size, 0));
    testrun(!ov_stun_attribute_frame_is_nonce(buffer, size));
    testrun(ov_stun_attribute_set_type(buffer, size, STUN_NONCE));
    testrun(ov_stun_attribute_frame_is_nonce(buffer, size));

    // check length
    for (size_t i = 1; i < size; i++) {

        testrun(ov_stun_attribute_set_type(buffer, size, STUN_NONCE));
        testrun(ov_stun_attribute_set_length(buffer, size, i));
        if (i <= 763) {
            testrun(ov_stun_attribute_frame_is_nonce(buffer, size));
        } else {
            testrun(!ov_stun_attribute_frame_is_nonce(buffer, size));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_nonce_encoding_length(void) {

    uint8_t *name = (uint8_t *)"name";

    testrun(0 == ov_stun_nonce_encoding_length(NULL, 0));
    testrun(0 == ov_stun_nonce_encoding_length(name, 0));
    testrun(0 == ov_stun_nonce_encoding_length(NULL, 10));

    size_t pad = 0;

    for (size_t i = 1; i < 1000; i++) {

        pad = i % 4;
        if (pad != 0)
            pad = 4 - pad;

        if (i <= 763) {
            testrun(4 + i + pad == ov_stun_nonce_encoding_length(name, i));
        } else {
            testrun(0 == ov_stun_nonce_encoding_length(name, i));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_nonce_validate(void) {

    size_t size = 1000;
    uint8_t buf[size];
    uint8_t *buffer = buf;

    memset(buf, 'a', size);

    for (size_t i = 1; i < size; i++) {

        if (i <= 763) {
            testrun(ov_stun_nonce_validate(buffer, i));
        } else {
            testrun(!ov_stun_nonce_validate(buffer, i));
        }
    }

    // on UTF8 content
    buf[10] = 0xff;
    testrun(ov_stun_nonce_validate(buffer, 10));
    testrun(!ov_stun_nonce_validate(buffer, 11));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_nonce_encode(void) {

    size_t size = 100;
    uint8_t buf[size];
    uint8_t *buffer = buf;
    uint8_t *next = NULL;

    uint8_t *nonce = (uint8_t *)"test1234";

    testrun(!ov_stun_nonce_encode(NULL, 0, NULL, NULL, 0));
    testrun(!ov_stun_nonce_encode(NULL, size, NULL, nonce, 8));
    testrun(!ov_stun_nonce_encode(buffer, 0, NULL, nonce, 8));
    testrun(!ov_stun_nonce_encode(buffer, size, NULL, NULL, 8));
    testrun(!ov_stun_nonce_encode(buffer, size, NULL, nonce, 0));

    memset(buf, 0, size);
    testrun(ov_stun_nonce_encode(buffer, size, NULL, nonce, 8));
    testrun(STUN_NONCE == ov_stun_attribute_get_type(buffer, size));
    testrun(8 == ov_stun_attribute_get_length(buffer, size));
    testrun(0 == strncmp((char *)buffer + 4, (char *)nonce, 8));

    memset(buf, 0, size);
    testrun(ov_stun_nonce_encode(buffer, size, NULL, nonce, 2));
    testrun(STUN_NONCE == ov_stun_attribute_get_type(buffer, size));
    testrun(2 == ov_stun_attribute_get_length(buffer, size));
    testrun(0 == strncmp((char *)buffer + 4, (char *)nonce, 2));

    // size to small
    memset(buf, 0, size);
    testrun(!ov_stun_nonce_encode(buffer, 7, NULL, nonce, 2));
    testrun(ov_stun_nonce_encode(buffer, 8, &next, nonce, 2));
    testrun(STUN_NONCE == ov_stun_attribute_get_type(buffer, size));
    testrun(2 == ov_stun_attribute_get_length(buffer, size));
    testrun(0 == strncmp((char *)buffer + 4, (char *)nonce, 2));
    testrun(next == buffer + 4 + 4);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_nonce_decode(void) {

    size_t size = 100;
    uint8_t buf[size];
    uint8_t *buffer = buf;

    uint8_t *name = NULL;
    size_t length = 0;
    memset(buf, 0, size);

    testrun(memcpy(buffer, "1234ABCDEFGH", 12));
    testrun(ov_stun_attribute_set_type(buffer, size, STUN_NONCE));
    testrun(ov_stun_attribute_set_length(buffer, size, 2));

    testrun(!ov_stun_nonce_decode(NULL, size, NULL, NULL));
    testrun(!ov_stun_nonce_decode(NULL, size, &name, &length));
    testrun(!ov_stun_nonce_decode(buffer, 0, &name, &length));
    testrun(!ov_stun_nonce_decode(buffer, size, NULL, &length));
    testrun(!ov_stun_nonce_decode(buffer, size, &name, NULL));

    testrun(ov_stun_nonce_decode(buffer, size, &name, &length));
    testrun(name == buffer + 4);
    testrun(length == 2);

    // frame invalid
    testrun(ov_stun_attribute_set_length(buffer, size, 0));
    testrun(!ov_stun_nonce_decode(buffer, size, &name, &length));
    testrun(ov_stun_attribute_set_length(buffer, size, 1));
    testrun(ov_stun_nonce_decode(buffer, size, &name, &length));
    testrun(name == buffer + 4);
    testrun(length == 1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_nonce_fill(void) {

    uint8_t buffer[800] = {0};
    uint8_t *start = buffer;

    testrun(!ov_stun_nonce_fill(NULL, 0));
    testrun(!ov_stun_nonce_fill(start, 0));

    testrun(ov_stun_nonce_fill(start, 1));
    testrun(ov_stun_grammar_is_quoted_string_content(start, 1));
    testrun(strlen((char *)buffer) == 1);

    testrun(ov_stun_nonce_fill(start, 10));
    testrun(ov_stun_grammar_is_quoted_string_content(start, 10));
    testrun(strlen((char *)buffer) == 10);

    memset(buffer, 0, 800);

    for (size_t i = 1; i < 800; i++) {

        if (i < 764) {

            testrun(ov_stun_nonce_fill(start, i));
            testrun(ov_stun_grammar_is_quoted_string_content(start, i));
            testrun(strlen((char *)start) == i);

        } else {

            testrun(!ov_stun_nonce_fill(start, i));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int compare_nonces(const void *a, const void *b) {

    return memcmp(a, b, 32);
}

/*----------------------------------------------------------------------------*/

int check_nonces_filled_back_to_back(void) {

    /* The generator reseeded random() with the current time in microseconds
     * on every call, so nonces filled within the same microsecond were
     * identical. Fill many nonces without any delay in between. */

    const size_t nonces = 20000;
    const size_t length = 32;

    uint8_t *buffer = calloc(nonces, length);
    testrun(buffer);

    for (size_t i = 0; i < nonces; i++) {
        testrun(ov_stun_nonce_fill(buffer + i * length, length));
        testrun(ov_stun_nonce_validate(buffer + i * length, length));
    }

    qsort(buffer, nonces, length, compare_nonces);

    for (size_t i = 1; i < nonces; i++)
        testrun(0 !=
                memcmp(buffer + (i - 1) * length, buffer + i * length, length));

    free(buffer);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_nonce_fill_rfc8489(void) {

    uint8_t buffer[800] = {0};
    uint8_t *start = buffer;

    testrun(!ov_stun_nonce_fill_rfc8489(NULL, 0, 0));
    testrun(!ov_stun_nonce_fill_rfc8489(start, 0, 0));
    testrun(!ov_stun_nonce_fill_rfc8489(start, 10, 0));

    testrun(ov_stun_nonce_fill_rfc8489(start, 9 + 4 + 1, 0x01));

    testrun(ov_stun_grammar_is_quoted_string_content(start, 1));
    testrun(strlen((char *)buffer) == 14);

    char *pre = "obMatJos2AAAB";

    for (size_t i = 1; i < 800; i++) {

        if (i < 14) {

            testrun(!ov_stun_nonce_fill_rfc8489(start, i, 0x01));

        } else if (i < 764) {

            testrun(ov_stun_nonce_fill_rfc8489(start, i, 0x01));
            testrun(ov_stun_grammar_is_quoted_string_content(start, i));
            testrun(strlen((char *)start) == i);
            testrun(0 == memcmp(start, pre, strlen(pre)));

        } else {

            testrun(!ov_stun_nonce_fill_rfc8489(start, i, 0x01));
        }
    }

    memset(start, 0, 800);

    pre = "obMatJos2AAAC";
    testrun(ov_stun_nonce_fill_rfc8489(start, 15, 0x02));
    testrun(0 == memcmp(start, pre, strlen(pre)));
    testrun(strlen((char *)buffer) == 15);

    pre = "obMatJos2AAAD";
    testrun(ov_stun_nonce_fill_rfc8489(start, 15, 0x03));
    testrun(0 == memcmp(start, pre, strlen(pre)));
    testrun(strlen((char *)buffer) == 15);

    pre = "obMatJos2AAIB";
    testrun(ov_stun_nonce_fill_rfc8489(start, 15, 0x0201));
    testrun(0 == memcmp(start, pre, strlen(pre)));
    testrun(strlen((char *)buffer) == 15);

    pre = "obMatJos2AwIB";
    testrun(ov_stun_nonce_fill_rfc8489(start, 15, 0x030201));
    testrun(0 == memcmp(start, pre, strlen(pre)));
    testrun(strlen((char *)buffer) == 15);

    pre = "obMatJos2AAAA";
    testrun(ov_stun_nonce_fill_rfc8489(start, 15, 0x00));
    testrun(0 == memcmp(start, pre, strlen(pre)));
    testrun(strlen((char *)buffer) == 15);

    return testrun_log_success();
}

int test_ov_stun_nonce_rfc8489_input(void) {

    uint8_t buffer[100] = {0};
    uint8_t *next = NULL;
    uint8_t *nonce = NULL;
    size_t size = 0;

    /* ov_stun_nonce_is_rfc8489: an attribute NONCE with the cookie */

    testrun(ov_stun_nonce_encode(buffer, 100, &next,
                                 (uint8_t *)"obMatJos2AAABxyz", 16));
    testrun(next == buffer + 20);

    testrun(ov_stun_nonce_is_rfc8489(buffer, 20));
    testrun(!ov_stun_nonce_is_rfc8489(NULL, 20));
    testrun(!ov_stun_nonce_is_rfc8489(buffer, 4));
    // attribute longer than the buffer
    testrun(!ov_stun_nonce_is_rfc8489(buffer, 19));

    // some other attribute
    testrun(ov_stun_attribute_set_type(buffer, 100, 0x0014));
    testrun(!ov_stun_nonce_is_rfc8489(buffer, 20));
    testrun(ov_stun_attribute_set_type(buffer, 100, STUN_NONCE));
    testrun(ov_stun_nonce_is_rfc8489(buffer, 20));

    // content which is no nonce
    buffer[10] = '"';
    testrun(!ov_stun_nonce_is_rfc8489(buffer, 20));
    buffer[10] = 'o';
    testrun(ov_stun_nonce_is_rfc8489(buffer, 20));

    // cookie differs
    buffer[4] = 'O';
    testrun(!ov_stun_nonce_is_rfc8489(buffer, 20));

    // a nonce shorter than the cookie
    memset(buffer, 0, sizeof(buffer));
    testrun(ov_stun_nonce_encode(buffer, 100, &next, (uint8_t *)"obMatJos",
                                 8));
    testrun(next == buffer + 12);
    testrun(!ov_stun_nonce_is_rfc8489(buffer, 12));

    /* The features of something which has none */

    const uint8_t *valid = (uint8_t *)"obMatJos2wAAArest";

    testrun(ov_stun_nonce_decode_rfc8489_password_algorithm_set(valid, 17));
    testrun(!ov_stun_nonce_decode_rfc8489_password_algorithm_set(NULL, 17));
    testrun(!ov_stun_nonce_decode_rfc8489_username_anonymity_set(NULL, 17));
    // cookie and 4 characters only
    testrun(!ov_stun_nonce_decode_rfc8489_password_algorithm_set(valid, 13));
    testrun(!ov_stun_nonce_decode_rfc8489_username_anonymity_set(valid, 13));
    testrun(ov_stun_nonce_decode_rfc8489_password_algorithm_set(valid, 14));
    testrun(ov_stun_nonce_decode_rfc8489_username_anonymity_set(valid, 14));

    // no cookie
    testrun(!ov_stun_nonce_decode_rfc8489_password_algorithm_set(
        (uint8_t *)"obMatJoS2wAAArest", 17));
    testrun(!ov_stun_nonce_decode_rfc8489_username_anonymity_set(
        (uint8_t *)"obMatJoS2wAAArest", 17));

    // no base64 behind the cookie
    testrun(!ov_stun_nonce_decode_rfc8489_password_algorithm_set(
        (uint8_t *)"obMatJos2w!!Arest", 17));
    testrun(!ov_stun_nonce_decode_rfc8489_username_anonymity_set(
        (uint8_t *)"obMatJos2w!!Arest", 17));

    // base64 of less than 3 bytes
    testrun(!ov_stun_nonce_decode_rfc8489_password_algorithm_set(
        (uint8_t *)"obMatJos2wA==rest", 17));
    testrun(!ov_stun_nonce_decode_rfc8489_username_anonymity_set(
        (uint8_t *)"obMatJos2wA==rest", 17));

    /* More features than 24 bit */

    memset(buffer, 0, sizeof(buffer));
    testrun(!ov_stun_nonce_fill_rfc8489(buffer, 40, 0x1000000));
    testrun(0 == buffer[0]);
    testrun(ov_stun_nonce_fill_rfc8489(buffer, 40, 0xffffff));
    testrun(0 == memcmp(buffer, "obMatJos2////", 13));
    testrun(40 == strlen((char *)buffer));

    /* Encode and decode of what is no nonce */

    memset(buffer, 0, sizeof(buffer));
    next = NULL;
    testrun(!ov_stun_nonce_encode(buffer, 100, &next, (uint8_t *)"no\"nce", 6));
    testrun(NULL == next);
    testrun(0 == buffer[0]);
    // buffer too small for the padded attribute
    testrun(!ov_stun_nonce_encode(buffer, 11, &next, (uint8_t *)"nonce", 5));
    testrun(ov_stun_nonce_encode(buffer, 12, &next, (uint8_t *)"nonce", 5));
    testrun(next == buffer + 12);

    testrun(ov_stun_nonce_decode(buffer, 12, &nonce, &size));
    testrun(nonce == buffer + 4);
    testrun(5 == size);

    buffer[5] = '"';
    testrun(!ov_stun_nonce_decode(buffer, 12, &nonce, &size));
    testrun(NULL == nonce);
    testrun(0 == size);
    buffer[5] = 'o';

    // empty
    testrun(ov_stun_attribute_set_length(buffer, 100, 0));
    testrun(!ov_stun_nonce_decode(buffer, 12, &nonce, &size));
    testrun(NULL == nonce);
    testrun(0 == size);

    testrun(!ov_stun_nonce_fill(NULL, 10));
    testrun(!ov_stun_nonce_fill(buffer, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_nonce_features(void) {

    /* The security features of a nonce (RFC 8489 9.2, 18.1): 24 bit,
     * "with bit 0 as the most significant bit of the first byte". Bit 0
     * is "Password algorithms", bit 1 "Username anonymity". (The two
     * least significant bits had been read.) */

    uint8_t nonce[64] = {0};

    struct {
        uint32_t features;
        bool algorithms;
        bool anonymity;
    } cases[] = {{0x000000, false, false}, {0x800000, true, false},
                 {0x400000, false, true},  {0xC00000, true, true},
                 {0x000001, false, false}, {0x000002, false, false},
                 {0x3FFFFF, false, false}, {0xFFFFFF, true, true}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        memset(nonce, 0, sizeof(nonce));
        testrun(ov_stun_nonce_fill_rfc8489(nonce, 40, cases[i].features));

        testrun(0 == memcmp(nonce, "obMatJos2", 9));
        testrun(ov_stun_nonce_validate(nonce, 40));

        testrun(cases[i].algorithms ==
                ov_stun_nonce_decode_rfc8489_password_algorithm_set(nonce, 40));
        testrun(cases[i].anonymity ==
                ov_stun_nonce_decode_rfc8489_username_anonymity_set(nonce, 40));
    }

    // what a server sends for both features: base64 of c0 00 00
    testrun(ov_stun_nonce_decode_rfc8489_password_algorithm_set(
        (uint8_t *)"obMatJos2wAAArest", 17));
    testrun(ov_stun_nonce_decode_rfc8489_username_anonymity_set(
        (uint8_t *)"obMatJos2wAAArest", 17));
    testrun(!ov_stun_nonce_decode_rfc8489_password_algorithm_set(
        (uint8_t *)"obMatJos2AAADrest", 17));
    testrun(!ov_stun_nonce_decode_rfc8489_username_anonymity_set(
        (uint8_t *)"obMatJos2AAADrest", 17));

    /* A nonce which is made here has nothing a string is cut or split
     * at, and is one each time */

    for (size_t i = 0; i < 2000; i++) {

        size_t len = 1 + (i % 60);
        memset(nonce, 0, sizeof(nonce));

        testrun(ov_stun_nonce_fill(nonce, len));
        testrun(ov_stun_nonce_validate(nonce, len));

        for (size_t k = 0; k < len; k++)
            testrun(nonce[k] > 0x20);
    }

    // with a space, as some servers send it
    testrun(ov_stun_nonce_validate((uint8_t *)"a nonce", 7));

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
    testrun_test(test_ov_stun_attribute_frame_is_nonce);
    testrun_test(test_ov_stun_nonce_encoding_length);
    testrun_test(test_ov_stun_nonce_validate);
    testrun_test(test_ov_stun_nonce_encode);
    testrun_test(test_ov_stun_nonce_decode);
    testrun_test(test_ov_stun_nonce_fill);
    testrun_test(check_nonces_filled_back_to_back);

    testrun_test(test_ov_stun_nonce_fill_rfc8489);

    testrun_test(check_nonce_features);
    testrun_test(test_ov_stun_nonce_rfc8489_input);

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
