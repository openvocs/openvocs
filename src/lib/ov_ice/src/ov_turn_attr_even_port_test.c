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
        @file           ov_turn_attr_even_port_test.c
        @author         Markus Töpfer

        @date           2022-01-21


        ------------------------------------------------------------------------
*/
#include "ov_turn_attr_even_port.c"
#include <ov_test/testrun.h>

int test_ov_turn_attr_is_even_port(void) {

    uint8_t buffer[100] = {0};

    testrun(!ov_turn_attr_is_even_port(NULL, 10));
    testrun(!ov_turn_attr_is_even_port(buffer, 0));
    testrun(!ov_turn_attr_is_even_port(buffer, 7));
    testrun(!ov_turn_attr_is_even_port(buffer, 10));

    testrun(ov_stun_attribute_set_type(buffer, 4, TURN_EVEN_PORT));
    testrun(ov_stun_attribute_set_length(buffer, 4, 1));
    testrun(ov_turn_attr_is_even_port(buffer, 100));
    testrun(ov_turn_attr_is_even_port(buffer, 9));
    testrun(ov_turn_attr_is_even_port(buffer, 8));
    testrun(!ov_turn_attr_is_even_port(buffer, 7));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_attr_even_port_encoding_length(void) {

    testrun(8 == ov_turn_attr_even_port_encoding_length());
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_attr_even_port_encode(void) {

    uint8_t buffer[100] = {0};
    uint8_t *next = NULL;
    bool out = false;

    testrun(ov_stun_attribute_set_type(buffer, 4, TURN_EVEN_PORT));
    testrun(ov_stun_attribute_set_length(buffer, 4, 1));

    testrun(ov_turn_attr_even_port_encode(buffer, 100, &next, true));
    testrun(next = buffer + 8);
    testrun(buffer[0] == 0x00);
    testrun(buffer[1] == 0x18);
    testrun(buffer[2] == 0x00);
    testrun(buffer[3] == 0x01);
    testrun(buffer[4] == 0x80);
    testrun(buffer[5] == 0x00);
    testrun(buffer[6] == 0x00);
    testrun(buffer[7] == 0x00);
    testrun(buffer[8] == 0x00);
    testrun(ov_turn_attr_even_port_decode(buffer, 100, &out));
    testrun(true == out);

    testrun(ov_turn_attr_even_port_encode(buffer, 100, &next, false));
    testrun(next = buffer + 8);
    testrun(buffer[0] == 0x00);
    testrun(buffer[1] == 0x18);
    testrun(buffer[2] == 0x00);
    testrun(buffer[3] == 0x01);
    testrun(buffer[4] == 0x00);
    testrun(buffer[5] == 0x00);
    testrun(buffer[6] == 0x00);
    testrun(buffer[7] == 0x00);
    testrun(buffer[8] == 0x00);
    testrun(ov_turn_attr_even_port_decode(buffer, 100, &out));
    testrun(false == out);

    testrun(ov_turn_attr_is_even_port(buffer, 100));
    testrun(ov_turn_attr_is_even_port(buffer, 9));
    testrun(ov_turn_attr_is_even_port(buffer, 8));
    testrun(!ov_turn_attr_is_even_port(buffer, 7));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_attr_even_port_decode(void) {

    uint8_t buffer[100] = {0};
    bool out = 0;

    testrun(ov_stun_attribute_set_type(buffer, 4, TURN_EVEN_PORT));
    testrun(ov_stun_attribute_set_length(buffer, 4, 1));
    testrun(ov_turn_attr_even_port_encode(buffer, 100, NULL, true));

    testrun(ov_turn_attr_even_port_decode(buffer, 100, &out));
    testrun(out == true);

    testrun(!ov_turn_attr_even_port_decode(buffer, 7, &out));
    testrun(ov_turn_attr_even_port_decode(buffer, 8, &out));

    testrun(ov_stun_attribute_set_length(buffer, 4, 8));
    testrun(!ov_turn_attr_even_port_decode(buffer, 100, &out));
    testrun(ov_stun_attribute_set_length(buffer, 4, 1));
    testrun(ov_turn_attr_even_port_decode(buffer, 100, &out));

    testrun(ov_stun_attribute_set_type(buffer, 4, TURN_EVEN_PORT - 1));
    testrun(!ov_turn_attr_even_port_decode(buffer, 100, &out));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_attr_even_port_input(void) {

    uint8_t buffer[16] = {0};
    uint8_t zero[16] = {0};
    uint8_t *next = NULL;
    bool out = false;

    /* Nothing is written without a buffer of the size of the attribute,
     * and next is left as it is */

    next = buffer + 1;
    testrun(!ov_turn_attr_even_port_encode(NULL, 16, &next, true));
    testrun(!ov_turn_attr_even_port_encode(buffer, 0, &next, true));
    testrun(!ov_turn_attr_even_port_encode(buffer, 7, &next, true));
    testrun(next == buffer + 1);
    testrun(0 == memcmp(buffer, zero, 16));

    /* Type, length 1, value, padding: 8 bytes, with or without next */

    testrun(ov_turn_attr_even_port_encode(buffer, 8, NULL, true));
    testrun(TURN_EVEN_PORT == ov_stun_attribute_get_type(buffer, 8));
    testrun(1 == ov_stun_attribute_get_length(buffer, 8));
    testrun(0x80 == buffer[4]);
    testrun(0 == buffer[5]);
    testrun(0 == buffer[6]);
    testrun(0 == buffer[7]);
    testrun(0 == memcmp(buffer + 8, zero, 8));

    uint8_t second[16] = {0};
    testrun(ov_turn_attr_even_port_encode(second, 16, &next, true));
    testrun(next == second + 8);
    testrun(0 == memcmp(second, buffer, 16));

    /* Decoded if there is something to decode to, and all of it */

    testrun(!ov_turn_attr_even_port_decode(NULL, 8, &out));
    testrun(!ov_turn_attr_even_port_decode(buffer, 8, NULL));
    testrun(!ov_turn_attr_even_port_decode(buffer, 7, &out));
    testrun(false == out);

    testrun(ov_turn_attr_even_port_decode(buffer, 8, &out));
    testrun(true == out);

    // some other attribute, some other length
    out = false;
    testrun(ov_stun_attribute_set_type(buffer, 8, TURN_EVEN_PORT + 1));
    testrun(!ov_turn_attr_even_port_decode(buffer, 8, &out));
    testrun(ov_stun_attribute_set_type(buffer, 8, TURN_EVEN_PORT));
    testrun(ov_stun_attribute_set_length(buffer, 8, 4));
    testrun(!ov_turn_attr_even_port_decode(buffer, 16, &out));
    testrun(ov_stun_attribute_set_length(buffer, 8, 8));
    testrun(!ov_turn_attr_even_port_decode(buffer, 16, &out));
    testrun(false == out);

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
    testrun_test(test_ov_turn_attr_is_even_port);

    testrun_test(test_ov_turn_attr_even_port_encoding_length);
    testrun_test(test_ov_turn_attr_even_port_encode);
    testrun_test(test_ov_turn_attr_even_port_decode);
    testrun_test(test_ov_turn_attr_even_port_input);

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
