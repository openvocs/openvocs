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
        @file           ov_turn_refresh_test.c
        @author         Markus Töpfer

        @date           2022-01-21


        ------------------------------------------------------------------------
*/
#include "ov_turn_refresh.c"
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

#include "../include/ov_turn_attr_requested_transport.h"

static const uint8_t tid[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

int test_ov_turn_refresh_generate_request_long_term(void) {

    uint8_t buffer[300] = {0};
    uint8_t *next = NULL;

    testrun(!ov_turn_refresh_generate_request_long_term(
        NULL, 300, &next, tid, NULL, 0, (uint8_t *)"user", 4,
        (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5, (uint8_t *)"key", 3,
        true));
    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, NULL, NULL, 0, (uint8_t *)"user", 4,
        (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5, (uint8_t *)"key", 3,
        true));

    testrun(ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, tid, (uint8_t *)"software", 8, (uint8_t *)"user", 4,
        (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5, (uint8_t *)"key", 3,
        true));

    size_t length = next - buffer;

    testrun(ov_stun_frame_is_valid(buffer, length));
    testrun(ov_stun_frame_class_is_request(buffer, length));
    testrun(ov_turn_method_is_refresh(buffer, length));

    /* A Refresh has no REQUESTED-TRANSPORT: that is of the Allocate, and
     * had been part of each Refresh. Without LIFETIME the server keeps
     * its default. */

    testrun(0 == count_type(buffer, length, TURN_REQUESTED_TRANSPORT));
    testrun(0 == count_type(buffer, length, TURN_LIFETIME));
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

    for (size_t i = 20; i <= length; i++) {

        uint8_t *exact = malloc(i);
        testrun(exact);

        bool r = ov_turn_refresh_generate_request_long_term(
            exact, i, &next, tid, (uint8_t *)"software", 8, (uint8_t *)"user",
            4, (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5,
            (uint8_t *)"key", 3, true);

        testrun(r == (i == length));
        free(exact);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_refresh_generate_request_lifetime(void) {

    uint8_t buffer[300] = {0};
    uint8_t *next = NULL;

    uint32_t values[] = {0, 600, 0xFFFFFFFF};

    for (size_t v = 0; v < 3; v++) {

        testrun(ov_turn_refresh_generate_request_lifetime(
            buffer, 300, &next, tid, NULL, 0, (uint8_t *)"user", 4,
            (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5,
            (uint8_t *)"key", 3, true, values[v]));

        size_t length = next - buffer;

        testrun(ov_turn_method_is_refresh(buffer, length));
        testrun(0 == count_type(buffer, length, TURN_REQUESTED_TRANSPORT));
        testrun(1 == count_type(buffer, length, TURN_LIFETIME));

        // the lifetime asked for, 0 to delete the allocation
        uint32_t lifetime = 7;
        bool found = false;

        for (size_t i = 0; test_attr[i]; i++) {

            if (TURN_LIFETIME != ov_stun_attribute_get_type(test_attr[i], 4))
                continue;

            testrun(ov_turn_attr_lifetime_decode(
                test_attr[i], length - (test_attr[i] - buffer), &lifetime));
            found = true;
        }

        testrun(found);
        testrun(values[v] == lifetime);

        testrun(ov_stun_check_fingerprint(
            buffer, length, test_attr, STUN_FRAME_ATTRIBUTE_ARRAY_SIZE, true));
        testrun(ov_stun_check_message_integrity(buffer, length, test_attr,
                                                STUN_FRAME_ATTRIBUTE_ARRAY_SIZE,
                                                (uint8_t *)"key", 3, true));

        for (size_t i = 20; i <= length; i++) {

            uint8_t *exact = malloc(i);
            testrun(exact);

            bool r = ov_turn_refresh_generate_request_lifetime(
                exact, i, &next, tid, NULL, 0, (uint8_t *)"user", 4,
                (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5,
                (uint8_t *)"key", 3, true, values[v]);

            testrun(r == (i == length));
            free(exact);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_refresh_generate_request_input(void) {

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

    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 19, &next, tid, sw, 8, user, 4, realm, 10, nonce, 5, key, 3,
        true));
    testrun(NULL == next);
    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 300, NULL, NULL, sw, 8, user, 4, realm, 10, nonce, 5, key, 3,
        true));

    /* attributes without length */

    next = buffer;
    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, tid, sw, 0, user, 4, realm, 10, nonce, 5, key, 3,
        true));
    testrun(NULL == next);
    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 0, realm, 10, nonce, 5, key, 3,
        true));
    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 0, nonce, 5, key, 3,
        true));
    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 10, nonce, 0, key, 3,
        true));

    /* attributes with invalid content */

    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, tid, invalid_utf8, 4, user, 4, realm, 10, nonce, 5,
        key, 3, true));
    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, invalid_utf8, 4, realm, 10, nonce, 5,
        key, 3, true));
    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, (uint8_t *)"realm\\", 6,
        nonce, 5, key, 3, true));
    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 10,
        (uint8_t *)"nonce\\", 6, key, 3, true));
    testrun(NULL == next);

    /* no key for the MESSAGE-INTEGRITY */

    testrun(!ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 10, nonce, 5, NULL, 3,
        true));
    testrun(!ov_turn_refresh_generate_request_lifetime(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 10, nonce, 5, key, 0,
        true, 600));
    testrun(NULL == next);

    /* minimal frame: MESSAGE-INTEGRITY only */

    testrun(ov_turn_refresh_generate_request_long_term(
        buffer, 300, &next, tid, NULL, 0, NULL, 0, NULL, 0, NULL, 0, key, 3,
        false));
    testrun(next == buffer + 20 + 24);

    size_t length = (size_t)(next - buffer);
    testrun(ov_turn_method_is_refresh(buffer, length));
    testrun(0 == count_type(buffer, length, TURN_LIFETIME));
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

    testrun(ov_turn_refresh_generate_request_long_term(
        expect, 300, NULL, tid, NULL, 0, NULL, 0, NULL, 0, NULL, 0, key, 3,
        false));
    testrun(0 == memcmp(buffer, expect, length));

    /* with LIFETIME and all attributes, in the order LIFETIME, USERNAME,
     * REALM, NONCE, SOFTWARE, MESSAGE-INTEGRITY */

    testrun(ov_turn_refresh_generate_request_lifetime(
        buffer, 300, &next, tid, sw, 8, user, 4, realm, 10, nonce, 5, key, 3,
        false, 0x01020304));
    length = (size_t)(next - buffer);
    testrun(length == 20 + 8 + 8 + 16 + 12 + 12 + 24);
    testrun(ov_stun_frame_slice(buffer, length, test_attr,
                                STUN_FRAME_ATTRIBUTE_ARRAY_SIZE));
    testrun(TURN_LIFETIME == ov_stun_attribute_get_type(test_attr[0], 4));
    testrun(STUN_USERNAME == ov_stun_attribute_get_type(test_attr[1], 4));
    testrun(STUN_REALM == ov_stun_attribute_get_type(test_attr[2], 4));
    testrun(STUN_NONCE == ov_stun_attribute_get_type(test_attr[3], 4));
    testrun(STUN_SOFTWARE == ov_stun_attribute_get_type(test_attr[4], 4));
    testrun(STUN_MESSAGE_INTEGRITY ==
            ov_stun_attribute_get_type(test_attr[5], 4));
    testrun(NULL == test_attr[6]);

    // LIFETIME in network byte order
    uint8_t lifetime[4] = {0x01, 0x02, 0x03, 0x04};
    testrun(0 == memcmp(test_attr[0] + 4, lifetime, 4));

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

    testrun_test(test_ov_turn_refresh_generate_request_long_term);
    testrun_test(test_ov_turn_refresh_generate_request_lifetime);
    testrun_test(test_ov_turn_refresh_generate_request_input);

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
