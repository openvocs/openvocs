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
        @file           ov_turn_attr_lifetime_test.c
        @author         Markus Töpfer

        @date           2022-01-21


        ------------------------------------------------------------------------
*/
#include "ov_turn_attr_lifetime.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_turn_attr_is_lifetime(void) {

    uint8_t buffer[100] = {0};

    testrun(!ov_turn_attr_is_lifetime(NULL, 10));
    testrun(!ov_turn_attr_is_lifetime(buffer, 0));
    testrun(!ov_turn_attr_is_lifetime(buffer, 7));
    testrun(!ov_turn_attr_is_lifetime(buffer, 10));

    testrun(ov_stun_attribute_set_type(buffer, 4, TURN_LIFETIME));
    testrun(ov_stun_attribute_set_length(buffer, 4, 4));
    testrun(ov_turn_attr_is_lifetime(buffer, 100));
    testrun(ov_turn_attr_is_lifetime(buffer, 9));
    testrun(ov_turn_attr_is_lifetime(buffer, 8));
    testrun(!ov_turn_attr_is_lifetime(buffer, 7));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_attr_lifetime_encoding_length(void) {

    testrun(8 == ov_turn_attr_lifetime_encoding_length());
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_attr_lifetime_encode(void) {

    uint8_t buffer[100] = {0};
    uint8_t *next = NULL;
    uint32_t out = 0;

    testrun(ov_stun_attribute_set_type(buffer, 4, TURN_LIFETIME));
    testrun(ov_stun_attribute_set_length(buffer, 4, 4));

    testrun(ov_turn_attr_lifetime_encode(buffer, 100, &next, 1));
    testrun(next = buffer + 8);
    testrun(buffer[0] == 0x00);
    testrun(buffer[1] == 0x0D);
    testrun(buffer[2] == 0x00);
    testrun(buffer[3] == 0x04);
    testrun(buffer[4] == 0x00);
    testrun(buffer[5] == 0x00);
    testrun(buffer[6] == 0x00);
    testrun(buffer[7] == 0x01);
    testrun(buffer[8] == 0x00);
    testrun(ov_turn_attr_lifetime_decode(buffer, 100, &out));
    testrun(1 == out);

    testrun(ov_turn_attr_lifetime_encode(buffer, 100, &next, 0xff));
    testrun(next = buffer + 8);
    testrun(buffer[0] == 0x00);
    testrun(buffer[1] == 0x0D);
    testrun(buffer[2] == 0x00);
    testrun(buffer[3] == 0x04);
    testrun(buffer[4] == 0x00);
    testrun(buffer[5] == 0x00);
    testrun(buffer[6] == 0x00);
    testrun(buffer[7] == 0xff);
    testrun(buffer[8] == 0x00);
    testrun(ov_turn_attr_lifetime_decode(buffer, 100, &out));
    testrun(0xff == out);

    testrun(ov_turn_attr_lifetime_encode(buffer, 100, &next, 0x1ff));
    testrun(next = buffer + 8);
    testrun(buffer[0] == 0x00);
    testrun(buffer[1] == 0x0D);
    testrun(buffer[2] == 0x00);
    testrun(buffer[3] == 0x04);
    testrun(buffer[4] == 0x00);
    testrun(buffer[5] == 0x00);
    testrun(buffer[6] == 0x01);
    testrun(buffer[7] == 0xff);
    testrun(buffer[8] == 0x00);
    testrun(ov_turn_attr_lifetime_decode(buffer, 100, &out));
    testrun(0x1ff == out);

    testrun(ov_turn_attr_lifetime_encode(buffer, 100, &next, 0xff1));
    testrun(next = buffer + 8);
    testrun(buffer[0] == 0x00);
    testrun(buffer[1] == 0x0D);
    testrun(buffer[2] == 0x00);
    testrun(buffer[3] == 0x04);
    testrun(buffer[4] == 0x00);
    testrun(buffer[5] == 0x00);
    testrun(buffer[6] == 0x0f);
    testrun(buffer[7] == 0xf1);
    testrun(buffer[8] == 0x00);
    testrun(ov_turn_attr_lifetime_decode(buffer, 100, &out));
    testrun(0xff1 == out);

    testrun(ov_turn_attr_lifetime_encode(buffer, 100, &next, 0xabcdef10));
    testrun(next = buffer + 8);
    testrun(buffer[0] == 0x00);
    testrun(buffer[1] == 0x0D);
    testrun(buffer[2] == 0x00);
    testrun(buffer[3] == 0x04);
    testrun(buffer[4] == 0xab);
    testrun(buffer[5] == 0xcd);
    testrun(buffer[6] == 0xef);
    testrun(buffer[7] == 0x10);
    testrun(buffer[8] == 0x00);
    testrun(ov_turn_attr_lifetime_decode(buffer, 100, &out));
    testrun(0xabcdef10 == out);

    testrun(ov_turn_attr_is_lifetime(buffer, 100));
    testrun(ov_turn_attr_is_lifetime(buffer, 9));
    testrun(ov_turn_attr_is_lifetime(buffer, 8));
    testrun(!ov_turn_attr_is_lifetime(buffer, 7));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_attr_lifetime_decode(void) {

    uint8_t buffer[100] = {0};
    uint32_t out = 0;

    testrun(ov_stun_attribute_set_type(buffer, 4, TURN_LIFETIME));
    testrun(ov_stun_attribute_set_length(buffer, 4, 4));
    testrun(ov_turn_attr_lifetime_encode(buffer, 100, NULL, 0xff1));

    testrun(ov_turn_attr_lifetime_decode(buffer, 100, &out));
    testrun(out == 0xff1);

    testrun(!ov_turn_attr_lifetime_decode(buffer, 7, &out));
    testrun(ov_turn_attr_lifetime_decode(buffer, 8, &out));

    testrun(ov_stun_attribute_set_length(buffer, 4, 8));
    testrun(!ov_turn_attr_lifetime_decode(buffer, 100, &out));
    testrun(ov_stun_attribute_set_length(buffer, 4, 4));
    testrun(ov_turn_attr_lifetime_decode(buffer, 100, &out));

    testrun(ov_stun_attribute_set_type(buffer, 4, TURN_LIFETIME - 1));
    testrun(!ov_turn_attr_lifetime_decode(buffer, 100, &out));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_lifetime_range(void) {

    /* All 32 bit of a lifetime (the first byte had been shifted as
     * signed number, which is undefined from 0x80 on) */

    uint8_t buffer[8] = {0};
    uint32_t values[] = {0,          1,          600,       0x7FFFFFFF,
                         0x80000000, 0xABCDEF01, 0xFFFFFFFF};

    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {

        uint32_t out = 7;
        testrun(ov_turn_attr_lifetime_encode(buffer, 8, NULL, values[i]));
        testrun(ov_turn_attr_lifetime_decode(buffer, 8, &out));
        testrun(values[i] == out);
    }

    testrun(0xFF == buffer[4]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_attr_lifetime_input(void) {

    uint8_t buffer[16] = {0};
    uint8_t zero[16] = {0};
    uint8_t *next = NULL;
    uint32_t out = 0;

    /* Nothing is written without a buffer of the size of the attribute,
     * and next is left as it is */

    next = buffer + 1;
    testrun(!ov_turn_attr_lifetime_encode(NULL, 16, &next, 0x01020304));
    testrun(!ov_turn_attr_lifetime_encode(buffer, 0, &next, 0x01020304));
    testrun(!ov_turn_attr_lifetime_encode(buffer, 7, &next, 0x01020304));
    testrun(next == buffer + 1);
    testrun(0 == memcmp(buffer, zero, 16));

    /* Type, length 4, value: 8 bytes, with or without next */

    testrun(ov_turn_attr_lifetime_encode(buffer, 8, NULL, 0x01020304));
    testrun(TURN_LIFETIME == ov_stun_attribute_get_type(buffer, 8));
    testrun(4 == ov_stun_attribute_get_length(buffer, 8));
    testrun(1 == buffer[4]);
    testrun(2 == buffer[5]);
    testrun(3 == buffer[6]);
    testrun(4 == buffer[7]);
    testrun(0 == memcmp(buffer + 8, zero, 8));

    uint8_t second[16] = {0};
    testrun(ov_turn_attr_lifetime_encode(second, 16, &next, 0x01020304));
    testrun(next == second + 8);
    testrun(0 == memcmp(second, buffer, 16));

    /* Decoded if there is something to decode to, and all of it */

    testrun(!ov_turn_attr_lifetime_decode(NULL, 8, &out));
    testrun(!ov_turn_attr_lifetime_decode(buffer, 8, NULL));
    testrun(!ov_turn_attr_lifetime_decode(buffer, 7, &out));
    testrun(0 == out);

    testrun(ov_turn_attr_lifetime_decode(buffer, 8, &out));
    testrun(0x01020304 == out);

    // some other attribute, some other length
    out = 0;
    testrun(ov_stun_attribute_set_type(buffer, 8, TURN_LIFETIME + 1));
    testrun(!ov_turn_attr_lifetime_decode(buffer, 8, &out));
    testrun(ov_stun_attribute_set_type(buffer, 8, TURN_LIFETIME));
    testrun(ov_stun_attribute_set_length(buffer, 8, 3));
    testrun(!ov_turn_attr_lifetime_decode(buffer, 16, &out));
    testrun(ov_stun_attribute_set_length(buffer, 8, 8));
    testrun(!ov_turn_attr_lifetime_decode(buffer, 16, &out));
    testrun(0 == out);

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
    testrun_test(test_ov_turn_attr_is_lifetime);

    testrun_test(test_ov_turn_attr_lifetime_encoding_length);
    testrun_test(test_ov_turn_attr_lifetime_encode);
    testrun_test(test_ov_turn_attr_lifetime_decode);
    testrun_test(test_ov_turn_attr_lifetime_input);

    testrun_test(check_lifetime_range);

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
