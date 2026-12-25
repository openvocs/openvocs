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
        @file           ov_turn_send_test.c
        @author         Markus Töpfer

        @date           2022-01-21


        ------------------------------------------------------------------------
*/
#include "ov_turn_send.c"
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

int test_ov_turn_create_send(void) {

    uint8_t buffer[300] = {0};
    uint8_t *next = NULL;
    uint8_t *payload = (uint8_t *)"payload";

    struct sockaddr_storage sa = {0};
    struct sockaddr_in6 *in = (struct sockaddr_in6 *)&sa;
    in->sin6_family = AF_INET6;
    in->sin6_port = htons(12345);
    testrun(1 == inet_pton(AF_INET6, "2001:db8::1", &in->sin6_addr));

    testrun(!ov_turn_method_is_send(buffer, 20));

    testrun(!ov_turn_create_send(NULL, 300, &next, tid, &sa, payload, 7, true));
    testrun(
        !ov_turn_create_send(buffer, 300, &next, NULL, &sa, payload, 7, true));

    testrun(
        ov_turn_create_send(buffer, 300, &next, tid, &sa, payload, 7, true));

    size_t length = next - buffer;
    testrun(length == 20 + 24 + 12 + 8);

    testrun(ov_stun_frame_is_valid(buffer, length));
    testrun(ov_stun_frame_class_is_indication(buffer, length));
    testrun(ov_turn_method_is_send(buffer, length));
    testrun(1 == count_type(buffer, length, TURN_XOR_PEER_ADDRESS));
    testrun(1 == count_type(buffer, length, TURN_ATTR_DATA));
    testrun(1 == count_type(buffer, length, STUN_FINGERPRINT));
    testrun(ov_stun_check_fingerprint(buffer, length, test_attr,
                                      STUN_FRAME_ATTRIBUTE_ARRAY_SIZE, true));

    struct sockaddr_storage *peer = NULL;
    const uint8_t *data = NULL;
    size_t size = 0;

    for (size_t i = 0; test_attr[i]; i++) {

        size_t rest = length - (test_attr[i] - buffer);

        switch (ov_stun_attribute_get_type(test_attr[i], 4)) {

        case TURN_XOR_PEER_ADDRESS:
            testrun(ov_turn_attr_xor_peer_address_decode(test_attr[i], rest,
                                                         buffer, &peer));
            break;

        case TURN_ATTR_DATA:
            testrun(ov_turn_attr_data_decode(test_attr[i], rest, &data, &size));
            break;
        }
    }

    testrun(peer);
    testrun(AF_INET6 == peer->ss_family);
    testrun(((struct sockaddr_in6 *)peer)->sin6_port == in->sin6_port);
    testrun(0 == memcmp(&((struct sockaddr_in6 *)peer)->sin6_addr,
                        &in->sin6_addr, 16));
    free(peer);

    testrun(7 == size);
    testrun(0 == memcmp(data, payload, 7));

    /* A buffer of the size of the frame, and each one smaller: nothing
     * is written behind it, and next is no pointer into a frame which
     * was not written */

    for (size_t i = 20; i <= length; i++) {

        uint8_t *exact = malloc(i);
        testrun(exact);

        next = buffer;
        bool r =
            ov_turn_create_send(exact, i, &next, tid, &sa, payload, 7, true);

        if (i < length) {
            testrun(!r);
            testrun(NULL == next);
        } else {
            testrun(r);
            testrun(next == exact + length);
        }

        free(exact);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_create_send_input(void) {

    uint8_t buffer[300] = {0};
    uint8_t zero[300] = {0};
    uint8_t *next = NULL;
    uint8_t *payload = (uint8_t *)"payload!";

    struct sockaddr_storage sa = {0};
    struct sockaddr_in *in = (struct sockaddr_in *)&sa;
    in->sin_family = AF_INET;
    in->sin_port = htons(4444);
    testrun(1 == inet_pton(AF_INET, "192.0.2.7", &in->sin_addr));

    /* The length of the header has 16 bit: a frame longer than 65535 + 20
     * bytes is refused, its length was cut */

    size_t big_size = 70000;
    uint8_t *big = calloc(1, big_size + 100);
    uint8_t *big_data = calloc(1, big_size);
    testrun(big && big_data);
    next = big;
    testrun(!ov_turn_create_send(big, big_size + 100, &next, tid, &sa, big_data,
                                 big_size, false));
    // 12 of the peer, 4 of the header of the data, 65520
    testrun(!ov_turn_create_send(big, big_size + 100, &next, tid, &sa, big_data,
                                 65520, false));
    // the largest one which fits
    testrun(ov_turn_create_send(big, big_size + 100, &next, tid, &sa, big_data,
                                65516, false));
    testrun(65532 == ((big[2] << 8) | big[3]));
    free(big);
    free(big_data);

    /* No frame without a header of 20 bytes, a peer or data */

    next = buffer;
    testrun(!ov_turn_create_send(buffer, 19, &next, tid, &sa, payload, 8, false));
    testrun(NULL == next);

    next = buffer;
    testrun(
        !ov_turn_create_send(buffer, 300, &next, tid, NULL, payload, 8, false));
    testrun(NULL == next);

    next = buffer;
    testrun(!ov_turn_create_send(buffer, 300, &next, tid, &sa, NULL, 8, false));
    testrun(NULL == next);

    // a peer which is neither IPv4 nor IPv6
    struct sockaddr_storage unknown = {0};
    unknown.ss_family = AF_UNIX;
    next = buffer;
    testrun(!ov_turn_create_send(buffer, 300, &next, tid, &unknown, payload, 8,
                                 false));
    testrun(NULL == next);

    // nothing is reported without next
    testrun(!ov_turn_create_send(buffer, 19, NULL, tid, &sa, payload, 8, false));
    testrun(!ov_turn_create_send(NULL, 300, NULL, tid, &sa, payload, 8, false));

    /* IPv4, without fingerprint: header, peer (12), data (4 + 8) */

    memset(buffer, 0, sizeof(buffer));
    testrun(ov_turn_create_send(buffer, 300, &next, tid, &sa, payload, 8, false));
    testrun(next == buffer + 20 + 12 + 12);

    size_t length = next - buffer;
    testrun(ov_stun_frame_is_valid(buffer, length));
    testrun(ov_stun_frame_class_is_indication(buffer, length));
    testrun(TURN_SEND == ov_stun_frame_get_method(buffer, length));
    testrun(24 == ov_stun_frame_get_length(buffer, length));
    testrun(0 == memcmp(tid, ov_stun_frame_get_transaction_id(buffer, length),
                        12));
    testrun(1 == count_type(buffer, length, TURN_XOR_PEER_ADDRESS));
    testrun(1 == count_type(buffer, length, TURN_ATTR_DATA));
    testrun(0 == count_type(buffer, length, STUN_FINGERPRINT));

    // peer first, data behind it, nothing written behind the frame
    testrun(TURN_XOR_PEER_ADDRESS == ov_stun_attribute_get_type(buffer + 20, 12));
    testrun(TURN_ATTR_DATA == ov_stun_attribute_get_type(buffer + 32, 12));
    testrun(8 == ov_stun_attribute_get_length(buffer + 32, 12));
    testrun(0 == memcmp(buffer + 36, payload, 8));
    testrun(0 == memcmp(buffer + length, zero, 300 - length));

    struct sockaddr_storage *peer = NULL;
    testrun(
        ov_turn_attr_xor_peer_address_decode(buffer + 20, 12, buffer, &peer));
    testrun(peer);
    testrun(AF_INET == peer->ss_family);
    testrun(in->sin_port == ((struct sockaddr_in *)peer)->sin_port);
    testrun(in->sin_addr.s_addr == ((struct sockaddr_in *)peer)->sin_addr.s_addr);
    free(peer);

    /* The same without next, and in a buffer of that size exactly */

    uint8_t second[300] = {0};
    testrun(ov_turn_create_send(second, length, NULL, tid, &sa, payload, 8, false));
    testrun(0 == memcmp(second, buffer, 300));

    next = buffer;
    testrun(!ov_turn_create_send(second, length - 1, &next, tid, &sa, payload, 8,
                                 false));
    testrun(NULL == next);

    /* With fingerprint: 8 bytes more, which are the last ones */

    memset(second, 0, sizeof(second));
    testrun(ov_turn_create_send(second, 300, &next, tid, &sa, payload, 8, true));
    testrun(next == second + length + 8);
    testrun(32 == ov_stun_frame_get_length(second, length + 8));
    testrun(STUN_FINGERPRINT ==
            ov_stun_attribute_get_type(second + length, 8));
    testrun(0 == memcmp(second + 20, buffer + 20, length - 20));
    testrun(ov_stun_frame_slice(second, length + 8, test_attr,
                                STUN_FRAME_ATTRIBUTE_ARRAY_SIZE));
    testrun(ov_stun_check_fingerprint(second, length + 8, test_attr,
                                      STUN_FRAME_ATTRIBUTE_ARRAY_SIZE, true));

    // room for the frame, none for the fingerprint
    next = buffer;
    testrun(!ov_turn_create_send(second, length + 7, &next, tid, &sa, payload, 8,
                                 true));
    testrun(NULL == next);

    /* Data which is padded */

    memset(buffer, 0xff, sizeof(buffer));
    testrun(ov_turn_create_send(buffer, 300, &next, tid, &sa, payload, 5, false));
    testrun(next == buffer + 20 + 12 + 12);
    testrun(5 == ov_stun_attribute_get_length(buffer + 32, 12));
    testrun(0 == memcmp(buffer + 36, payload, 5));
    testrun(0 == buffer[41]);
    testrun(0 == buffer[42]);
    testrun(0 == buffer[43]);
    testrun(0xff == buffer[44]);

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

    testrun_test(test_ov_turn_create_send);
    testrun_test(test_ov_turn_create_send_input);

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
