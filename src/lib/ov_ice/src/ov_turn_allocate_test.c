/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_turn_allocate_test.c
        @author         Markus Töpfer

        @date           2022-01-21


        ------------------------------------------------------------------------
*/
#include "ov_turn_allocate.c"
#include <ov_test/testrun.h>

#include "../include/ov_stun_attribute.h"
#include "../include/ov_stun_fingerprint.h"
#include "../include/ov_stun_frame.h"
#include "../include/ov_stun_message_integrity.h"

static uint8_t *test_attr[STUN_FRAME_ATTRIBUTE_ARRAY_SIZE];

/* Slice a frame out of a buffer of exactly its size, count the attributes
 * of some type */
static int count_type(const uint8_t *frame, size_t length, uint16_t type) {

    int count = 0;

    if (!ov_stun_frame_is_valid(frame, length))
        return -1;

    if (!ov_stun_frame_slice(frame, length, test_attr,
                             STUN_FRAME_ATTRIBUTE_ARRAY_SIZE))
        return -1;

    for (size_t i = 0; i < STUN_FRAME_ATTRIBUTE_ARRAY_SIZE; i++) {

        if (!test_attr[i])
            break;

        if (type == ov_stun_attribute_get_type(test_attr[i], 4))
            count++;
    }

    return count;
}

static const uint8_t tid[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

int test_ov_turn_method_is_allocate(void) {

    uint8_t frame[20] = {0};

    testrun(!ov_turn_method_is_allocate(NULL, 20));
    testrun(!ov_turn_method_is_allocate(frame, 20));
    testrun(ov_stun_frame_set_method(frame, 20, TURN_ALLOCATE));
    testrun(ov_turn_method_is_allocate(frame, 20));
    testrun(ov_stun_frame_set_method(frame, 20, 0x001));
    testrun(!ov_turn_method_is_allocate(frame, 20));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_allocate_generate_request(void) {

    uint8_t buffer[200] = {0};
    uint8_t *next = NULL;
    uint8_t *software = (uint8_t *)"software";

    testrun(!ov_turn_allocate_generate_request(NULL, 200, &next, (uint8_t *)tid,
                                               NULL, 0, false));
    testrun(!ov_turn_allocate_generate_request(buffer, 200, &next, NULL, NULL,
                                               0, false));
    testrun(!ov_turn_allocate_generate_request(buffer, 19, &next,
                                               (uint8_t *)tid, NULL, 0, false));

    testrun(ov_turn_allocate_generate_request(
        buffer, 200, &next, (uint8_t *)tid, software, 8, true));

    size_t length = next - buffer;
    testrun(length == 20 + 12 + 8 + 8);

    testrun(ov_stun_frame_is_valid(buffer, length));
    testrun(ov_stun_frame_class_is_request(buffer, length));
    testrun(ov_turn_method_is_allocate(buffer, length));
    testrun(0 ==
            memcmp(tid, ov_stun_frame_get_transaction_id(buffer, length), 12));
    testrun(1 == count_type(buffer, length, TURN_REQUESTED_TRANSPORT));
    testrun(1 == count_type(buffer, length, STUN_SOFTWARE));
    testrun(1 == count_type(buffer, length, STUN_FINGERPRINT));
    testrun(ov_stun_check_fingerprint(buffer, length, test_attr,
                                      STUN_FRAME_ATTRIBUTE_ARRAY_SIZE, true));

    /* A buffer of exactly the size of the frame is enough, each one
     * smaller is refused. (The size had not been checked: the frame was
     * written behind the buffer.) */

    for (size_t i = 20; i <= length; i++) {

        uint8_t *exact = malloc(i);
        testrun(exact);

        bool r = ov_turn_allocate_generate_request(
            exact, i, &next, (uint8_t *)tid, software, 8, true);

        if (i < length) {
            testrun(!r);
        } else {
            testrun(r);
            testrun(next == exact + length);
            testrun(0 == memcmp(exact, buffer, length));
        }

        free(exact);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_allocate_generate_request_long_term(void) {

    uint8_t buffer[300] = {0};
    uint8_t *next = NULL;

    testrun(ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, (uint8_t *)"software", 8, (uint8_t *)"user", 4,
        (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5, (uint8_t *)"key", 3,
        true));

    size_t length = next - buffer;

    testrun(ov_stun_frame_is_valid(buffer, length));
    testrun(ov_turn_method_is_allocate(buffer, length));
    testrun(1 == count_type(buffer, length, TURN_REQUESTED_TRANSPORT));
    testrun(1 == count_type(buffer, length, STUN_USERNAME));
    testrun(1 == count_type(buffer, length, STUN_REALM));
    testrun(1 == count_type(buffer, length, STUN_NONCE));
    testrun(1 == count_type(buffer, length, STUN_MESSAGE_INTEGRITY));
    testrun(1 == count_type(buffer, length, STUN_FINGERPRINT));

    testrun(ov_stun_check_fingerprint(buffer, length, test_attr,
                                      STUN_FRAME_ATTRIBUTE_ARRAY_SIZE, true));
    testrun(ov_stun_check_message_integrity(buffer, length, test_attr,
                                            STUN_FRAME_ATTRIBUTE_ARRAY_SIZE,
                                            (uint8_t *)"key", 3, true));
    testrun(!ov_stun_check_message_integrity(buffer, length, test_attr,
                                             STUN_FRAME_ATTRIBUTE_ARRAY_SIZE,
                                             (uint8_t *)"kex", 3, true));

    for (size_t i = 20; i <= length; i++) {

        uint8_t *exact = malloc(i);
        testrun(exact);

        bool r = ov_turn_allocate_generate_request_long_term(
            exact, i, &next, tid, (uint8_t *)"software", 8, (uint8_t *)"user",
            4, (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5,
            (uint8_t *)"key", 3, true);

        testrun(r == (i == length));
        free(exact);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_allocate_generate_request_input(void) {

    uint8_t buffer[200] = {0};
    uint8_t expect[200] = {0};
    uint8_t *next = buffer;
    uint8_t invalid_utf8[] = {'a', 0xFF, 'b', 'c'};

    /* each failure resets next */

    testrun(!ov_turn_allocate_generate_request(buffer, 200, &next, NULL, NULL,
                                               0, false));
    testrun(NULL == next);

    /* failure without next */

    testrun(!ov_turn_allocate_generate_request(NULL, 200, NULL, (uint8_t *)tid,
                                               NULL, 0, false));

    /* SOFTWARE without length, not UTF-8, too long */

    next = buffer;
    testrun(!ov_turn_allocate_generate_request(
        buffer, 200, &next, (uint8_t *)tid, (uint8_t *)"software", 0, false));
    testrun(NULL == next);

    testrun(!ov_turn_allocate_generate_request(
        buffer, 200, &next, (uint8_t *)tid, invalid_utf8, 4, false));

    uint8_t big[1000] = {0};
    uint8_t out[1000] = {0};
    memset(big, 'a', sizeof(big));
    testrun(!ov_turn_allocate_generate_request(out, 1000, &next,
                                               (uint8_t *)tid, big, 764, false));

    /* minimal frame: header + REQUESTED-TRANSPORT (UDP) only */

    memset(buffer, 0xAA, sizeof(buffer));
    testrun(ov_turn_allocate_generate_request(buffer, 200, &next,
                                              (uint8_t *)tid, NULL, 0, false));
    testrun(next == buffer + 28);
    testrun(ov_stun_frame_is_valid(buffer, 28));
    testrun(ov_stun_frame_class_is_request(buffer, 28));
    testrun(ov_turn_method_is_allocate(buffer, 28));
    testrun(1 == count_type(buffer, 28, TURN_REQUESTED_TRANSPORT));
    testrun(0 == count_type(buffer, 28, STUN_SOFTWARE));
    testrun(0 == count_type(buffer, 28, STUN_FINGERPRINT));

    // REQUESTED-TRANSPORT: type 0x0019, length 4, protocol 17, 3 x RFFU
    uint8_t transport[8] = {0x00, 0x19, 0x00, 0x04, 17, 0, 0, 0};
    testrun(0 == memcmp(buffer + 20, transport, 8));

    // nothing is written behind the frame
    testrun(0xAA == buffer[28]);

    /* the same frame is written without next */

    testrun(ov_turn_allocate_generate_request(expect, 200, NULL,
                                              (uint8_t *)tid, NULL, 0, false));
    testrun(0 == memcmp(buffer, expect, 28));

    /* exactly 28 bytes are enough, 27 are not */

    testrun(!ov_turn_allocate_generate_request(expect, 27, &next,
                                               (uint8_t *)tid, NULL, 0, false));
    testrun(NULL == next);
    testrun(ov_turn_allocate_generate_request(expect, 28, &next,
                                              (uint8_t *)tid, NULL, 0, false));
    testrun(next == expect + 28);

    /* SOFTWARE with padding, without FINGERPRINT */

    testrun(ov_turn_allocate_generate_request(
        buffer, 200, &next, (uint8_t *)tid, (uint8_t *)"soft", 4, false));
    testrun(next == buffer + 28 + 8);
    testrun(1 == count_type(buffer, 36, STUN_SOFTWARE));
    testrun(0 == count_type(buffer, 36, STUN_FINGERPRINT));

    testrun(ov_turn_allocate_generate_request(
        buffer, 200, &next, (uint8_t *)tid, (uint8_t *)"softw", 5, false));
    testrun(next == buffer + 28 + 12);
    testrun(1 == count_type(buffer, 40, STUN_SOFTWARE));

    /* FINGERPRINT without SOFTWARE */

    testrun(ov_turn_allocate_generate_request(buffer, 200, &next,
                                              (uint8_t *)tid, NULL, 0, true));
    testrun(next == buffer + 36);
    testrun(1 == count_type(buffer, 36, STUN_FINGERPRINT));
    testrun(ov_stun_check_fingerprint(buffer, 36, test_attr,
                                      STUN_FRAME_ATTRIBUTE_ARRAY_SIZE, true));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_allocate_generate_request_long_term_input(void) {

    uint8_t buffer[300] = {0};
    uint8_t expect[300] = {0};
    uint8_t *next = buffer;
    uint8_t invalid_utf8[] = {'a', 0xFF, 'b', 'c'};

    const uint8_t *sw = (uint8_t *)"software";
    const uint8_t *user = (uint8_t *)"user";
    const uint8_t *realm = (uint8_t *)"some realm";
    const uint8_t *nonce = (uint8_t *)"nonce";
    const uint8_t *key = (uint8_t *)"key";

    /* missing input, each failure resets next */

    testrun(!ov_turn_allocate_generate_request_long_term(
        NULL, 300, &next, tid, sw, 8, user, 4, realm, 10, nonce, 5, key, 3,
        true));
    testrun(NULL == next);
    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 19, &next, tid, sw, 8, user, 4, realm, 10, nonce, 5, key, 3,
        true));
    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, NULL, sw, 8, user, 4, realm, 10, nonce, 5, key, 3,
        true));
    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, NULL, NULL, sw, 8, user, 4, realm, 10, nonce, 5, key, 3,
        true));

    /* attributes without length */

    next = buffer;
    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, sw, 0, user, 4, realm, 10, nonce, 5, key, 3,
        true));
    testrun(NULL == next);
    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 0, realm, 10, nonce, 5, key, 3,
        true));
    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 0, nonce, 5, key, 3,
        true));
    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 10, nonce, 0, key, 3,
        true));

    /* attributes with invalid content */

    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, invalid_utf8, 4, user, 4, realm, 10, nonce, 5,
        key, 3, true));
    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, invalid_utf8, 4, realm, 10, nonce, 5,
        key, 3, true));
    // a realm and a nonce are quoted string content: no open quoted pair
    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, (uint8_t *)"realm\\", 6,
        nonce, 5, key, 3, true));
    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 10,
        (uint8_t *)"nonce\\", 6, key, 3, true));
    testrun(NULL == next);

    /* no key for the MESSAGE-INTEGRITY */

    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 10, nonce, 5, NULL, 3,
        true));
    testrun(!ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 10, nonce, 5, key, 0,
        true));
    testrun(NULL == next);

    /* minimal frame: REQUESTED-TRANSPORT and MESSAGE-INTEGRITY only */

    testrun(ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, NULL, 0, NULL, 0, NULL, 0, NULL, 0, key, 3,
        false));
    testrun(next == buffer + 20 + 8 + 24);

    size_t length = (size_t)(next - buffer);
    testrun(ov_turn_method_is_allocate(buffer, length));
    testrun(1 == count_type(buffer, length, TURN_REQUESTED_TRANSPORT));
    testrun(0 == count_type(buffer, length, STUN_USERNAME));
    testrun(0 == count_type(buffer, length, STUN_REALM));
    testrun(0 == count_type(buffer, length, STUN_NONCE));
    testrun(0 == count_type(buffer, length, STUN_SOFTWARE));
    testrun(1 == count_type(buffer, length, STUN_MESSAGE_INTEGRITY));
    testrun(0 == count_type(buffer, length, STUN_FINGERPRINT));
    testrun(ov_stun_check_message_integrity(buffer, length, test_attr,
                                            STUN_FRAME_ATTRIBUTE_ARRAY_SIZE,
                                            (uint8_t *)key, 3, true));

    /* the same frame without next */

    testrun(ov_turn_allocate_generate_request_long_term(
        expect, 300, NULL, tid, NULL, 0, NULL, 0, NULL, 0, NULL, 0, key, 3,
        false));
    testrun(0 == memcmp(buffer, expect, length));

    /* order of the attributes: REQUESTED-TRANSPORT, USERNAME, REALM, NONCE,
     * SOFTWARE, MESSAGE-INTEGRITY */

    testrun(ov_turn_allocate_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 10, nonce, 5, key, 3,
        false));
    length = (size_t)(next - buffer);
    testrun(length == 20 + 8 + 8 + 16 + 12 + 12 + 24);
    testrun(ov_stun_frame_slice(buffer, length, test_attr,
                                STUN_FRAME_ATTRIBUTE_ARRAY_SIZE));
    testrun(TURN_REQUESTED_TRANSPORT ==
            ov_stun_attribute_get_type(test_attr[0], 4));
    testrun(STUN_USERNAME == ov_stun_attribute_get_type(test_attr[1], 4));
    testrun(STUN_REALM == ov_stun_attribute_get_type(test_attr[2], 4));
    testrun(STUN_NONCE == ov_stun_attribute_get_type(test_attr[3], 4));
    testrun(STUN_SOFTWARE == ov_stun_attribute_get_type(test_attr[4], 4));
    testrun(STUN_MESSAGE_INTEGRITY ==
            ov_stun_attribute_get_type(test_attr[5], 4));
    testrun(NULL == test_attr[6]);
    testrun(0 == memcmp(test_attr[1] + 4, "user", 4));
    testrun(0 == memcmp(test_attr[2] + 4, "some realm", 10));
    testrun(0 == memcmp(test_attr[3] + 4, "nonce", 5));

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

    testrun_test(test_ov_turn_method_is_allocate);
    testrun_test(test_ov_turn_allocate_generate_request);
    testrun_test(test_ov_turn_allocate_generate_request_long_term);
    testrun_test(test_ov_turn_allocate_generate_request_input);
    testrun_test(test_ov_turn_allocate_generate_request_long_term_input);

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
