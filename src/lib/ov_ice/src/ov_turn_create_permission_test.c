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
        @file           ov_turn_create_permission_test.c
        @author         Markus Töpfer

        @date           2022-01-21


        ------------------------------------------------------------------------
*/
#include "ov_turn_create_permission.c"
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

#include <arpa/inet.h>

static const uint8_t tid[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

int test_ov_turn_create_permission(void) {

    uint8_t buffer[300] = {0};
    uint8_t *next = NULL;

    struct sockaddr_storage sa = {0};
    struct sockaddr_in *in = (struct sockaddr_in *)&sa;
    in->sin_family = AF_INET;
    in->sin_port = htons(12345);
    testrun(1 == inet_pton(AF_INET, "192.0.2.1", &in->sin_addr));

    testrun(!ov_turn_method_is_create_permission(buffer, 20));

    testrun(!ov_turn_create_permission(
        NULL, 300, &next, tid, NULL, 0, (uint8_t *)"user", 4,
        (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5, (uint8_t *)"key", 3,
        &sa, true));
    testrun(!ov_turn_create_permission(
        buffer, 300, &next, NULL, NULL, 0, (uint8_t *)"user", 4,
        (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5, (uint8_t *)"key", 3,
        &sa, true));

    testrun(ov_turn_create_permission(
        buffer, 300, &next, tid, NULL, 0, (uint8_t *)"user", 4,
        (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5, (uint8_t *)"key", 3,
        &sa, true));

    size_t length = next - buffer;

    testrun(ov_stun_frame_is_valid(buffer, length));
    testrun(ov_stun_frame_class_is_request(buffer, length));
    testrun(ov_turn_method_is_create_permission(buffer, length));
    testrun(1 == count_type(buffer, length, TURN_XOR_PEER_ADDRESS));
    testrun(1 == count_type(buffer, length, STUN_MESSAGE_INTEGRITY));
    testrun(1 == count_type(buffer, length, STUN_FINGERPRINT));

    // the peer the permission is for
    struct sockaddr_storage *peer = NULL;

    for (size_t i = 0; test_attr[i]; i++) {

        if (TURN_XOR_PEER_ADDRESS !=
            ov_stun_attribute_get_type(test_attr[i], 4))
            continue;

        testrun(ov_turn_attr_xor_peer_address_decode(
            test_attr[i], length - (test_attr[i] - buffer), buffer, &peer));
    }

    testrun(peer);
    testrun(AF_INET == peer->ss_family);
    testrun(((struct sockaddr_in *)peer)->sin_port == in->sin_port);
    testrun(((struct sockaddr_in *)peer)->sin_addr.s_addr ==
            in->sin_addr.s_addr);
    free(peer);

    testrun(ov_stun_check_fingerprint(buffer, length, test_attr,
                                      STUN_FRAME_ATTRIBUTE_ARRAY_SIZE, true));
    testrun(ov_stun_check_message_integrity(buffer, length, test_attr,
                                            STUN_FRAME_ATTRIBUTE_ARRAY_SIZE,
                                            (uint8_t *)"key", 3, true));

    for (size_t i = 20; i <= length; i++) {

        uint8_t *exact = malloc(i);
        testrun(exact);

        bool r = ov_turn_create_permission(
            exact, i, &next, tid, NULL, 0, (uint8_t *)"user", 4,
            (uint8_t *)"some realm", 10, (uint8_t *)"nonce", 5,
            (uint8_t *)"key", 3, &sa, true);

        testrun(r == (i == length));
        free(exact);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_create_permission_input(void) {

    uint8_t buffer[300] = {0};
    uint8_t expect[300] = {0};
    uint8_t *next = buffer;
    uint8_t invalid_utf8[] = {'a', 0xFF, 'b', 'c'};

    const uint8_t *sw = (uint8_t *)"software";
    const uint8_t *user = (uint8_t *)"user";
    const uint8_t *realm = (uint8_t *)"some realm";
    const uint8_t *nonce = (uint8_t *)"nonce";
    const uint8_t *key = (uint8_t *)"key";

    struct sockaddr_storage sa = {0};
    struct sockaddr_in *in = (struct sockaddr_in *)&sa;
    in->sin_family = AF_INET;
    in->sin_port = htons(12345);
    testrun(1 == inet_pton(AF_INET, "192.0.2.1", &in->sin_addr));

    struct sockaddr_storage sa6 = {0};
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&sa6;
    in6->sin6_family = AF_INET6;
    in6->sin6_port = htons(4242);
    testrun(1 == inet_pton(AF_INET6, "2001:db8::1", &in6->sin6_addr));

    /* missing input, each failure resets next */

    testrun(!ov_turn_create_permission(buffer, 19, &next, tid, sw, 8, user, 4,
                                       realm, 10, nonce, 5, key, 3, &sa, true));
    testrun(NULL == next);
    testrun(!ov_turn_create_permission(buffer, 300, NULL, NULL, sw, 8, user, 4,
                                       realm, 10, nonce, 5, key, 3, &sa, true));

    /* attributes without length */

    next = buffer;
    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, sw, 0, user, 4,
                                       realm, 10, nonce, 5, key, 3, &sa, true));
    testrun(NULL == next);
    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, sw, 8, user, 0,
                                       realm, 10, nonce, 5, key, 3, &sa, true));
    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, sw, 8, user, 4,
                                       realm, 0, nonce, 5, key, 3, &sa, true));
    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, sw, 8, user, 4,
                                       realm, 10, nonce, 0, key, 3, &sa, true));

    /* attributes with invalid content */

    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, invalid_utf8,
                                       4, user, 4, realm, 10, nonce, 5, key, 3,
                                       &sa, true));
    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, sw, 8,
                                       invalid_utf8, 4, realm, 10, nonce, 5,
                                       key, 3, &sa, true));
    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, sw, 8, user, 4,
                                       (uint8_t *)"realm\\", 6, nonce, 5, key,
                                       3, &sa, true));
    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, sw, 8, user, 4,
                                       realm, 10, (uint8_t *)"nonce\\", 6, key,
                                       3, &sa, true));
    testrun(NULL == next);

    /* no peer, a peer of no address family */

    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, sw, 8, user, 4,
                                       realm, 10, nonce, 5, key, 3, NULL,
                                       true));
    struct sockaddr_storage none = {0};
    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, sw, 8, user, 4,
                                       realm, 10, nonce, 5, key, 3, &none,
                                       true));
    testrun(NULL == next);

    /* no key for the MESSAGE-INTEGRITY */

    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, sw, 8, user, 4,
                                       realm, 10, nonce, 5, NULL, 3, &sa,
                                       true));
    testrun(!ov_turn_create_permission(buffer, 300, &next, tid, sw, 8, user, 4,
                                       realm, 10, nonce, 5, key, 0, &sa, true));
    testrun(NULL == next);

    /* minimal frame: XOR-PEER-ADDRESS and MESSAGE-INTEGRITY only */

    testrun(ov_turn_create_permission(buffer, 300, &next, tid, NULL, 0, NULL, 0,
                                      NULL, 0, NULL, 0, key, 3, &sa, false));
    testrun(next == buffer + 20 + 12 + 24);

    size_t length = (size_t)(next - buffer);
    testrun(ov_turn_method_is_create_permission(buffer, length));
    testrun(1 == count_type(buffer, length, TURN_XOR_PEER_ADDRESS));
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

    testrun(ov_turn_create_permission(expect, 300, NULL, tid, NULL, 0, NULL, 0,
                                      NULL, 0, NULL, 0, key, 3, &sa, false));
    testrun(0 == memcmp(buffer, expect, length));

    /* IPv6 peer with all attributes, in the order XOR-PEER-ADDRESS,
     * USERNAME, REALM, NONCE, SOFTWARE, MESSAGE-INTEGRITY */

    testrun(ov_turn_create_permission(buffer, 300, &next, tid, sw, 8, user, 4,
                                      realm, 10, nonce, 5, key, 3, &sa6,
                                      false));
    length = (size_t)(next - buffer);
    testrun(length == 20 + 24 + 8 + 16 + 12 + 12 + 24);
    testrun(ov_stun_frame_slice(buffer, length, test_attr,
                                STUN_FRAME_ATTRIBUTE_ARRAY_SIZE));
    testrun(TURN_XOR_PEER_ADDRESS ==
            ov_stun_attribute_get_type(test_attr[0], 4));
    testrun(STUN_USERNAME == ov_stun_attribute_get_type(test_attr[1], 4));
    testrun(STUN_REALM == ov_stun_attribute_get_type(test_attr[2], 4));
    testrun(STUN_NONCE == ov_stun_attribute_get_type(test_attr[3], 4));
    testrun(STUN_SOFTWARE == ov_stun_attribute_get_type(test_attr[4], 4));
    testrun(STUN_MESSAGE_INTEGRITY ==
            ov_stun_attribute_get_type(test_attr[5], 4));
    testrun(NULL == test_attr[6]);

    struct sockaddr_storage *peer = NULL;
    testrun(ov_turn_attr_xor_peer_address_decode(test_attr[0], length - 20,
                                                 buffer, &peer));
    testrun(peer);
    testrun(AF_INET6 == peer->ss_family);
    testrun(((struct sockaddr_in6 *)peer)->sin6_port == in6->sin6_port);
    testrun(0 == memcmp(&((struct sockaddr_in6 *)peer)->sin6_addr,
                        &in6->sin6_addr, sizeof(struct in6_addr)));
    free(peer);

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

    testrun_test(test_ov_turn_create_permission);
    testrun_test(test_ov_turn_create_permission_input);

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
