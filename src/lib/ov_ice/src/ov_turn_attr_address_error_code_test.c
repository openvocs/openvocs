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
        @file           ov_turn_attr_address_error_code_test.c
        @author         Markus Töpfer

        @date           2022-01-21


        ------------------------------------------------------------------------
*/
#include "ov_turn_attr_address_error_code.c"
#include <ov_test/testrun.h>

int test_ov_turn_attr_is_address_error_code(void) {

    uint8_t buffer[100] = {0};

    testrun(!ov_turn_attr_is_address_error_code(NULL, 10));
    testrun(!ov_turn_attr_is_address_error_code(buffer, 0));
    testrun(!ov_turn_attr_is_address_error_code(buffer, 7));
    testrun(!ov_turn_attr_is_address_error_code(buffer, 10));

    testrun(ov_stun_attribute_set_type(buffer, 4, TURN_ADDRESS_ERROR_CODE));
    testrun(ov_stun_attribute_set_length(buffer, 4, 4));
    testrun(!ov_turn_attr_is_address_error_code(buffer, 100));
    buffer[4] = 0x01;
    testrun(!ov_turn_attr_is_address_error_code(buffer, 100));

    /* The class is the third byte of the content, 3 to 6, the number the
     * fourth, up to 99. (The number had been taken for the class.) */

    buffer[7] = 0x01;
    testrun(!ov_turn_attr_is_address_error_code(buffer, 100));
    buffer[6] = 0x04;
    testrun(ov_turn_attr_is_address_error_code(buffer, 100));
    buffer[7] = 0;
    testrun(ov_turn_attr_is_address_error_code(buffer, 100));
    buffer[7] = 99;
    testrun(ov_turn_attr_is_address_error_code(buffer, 100));
    buffer[7] = 100;
    testrun(!ov_turn_attr_is_address_error_code(buffer, 100));
    buffer[7] = 40;
    buffer[6] = 0x02;
    testrun(!ov_turn_attr_is_address_error_code(buffer, 100));
    buffer[6] = 0x07;
    testrun(!ov_turn_attr_is_address_error_code(buffer, 100));
    buffer[6] = 0x04;

    testrun(ov_turn_attr_is_address_error_code(buffer, 12));
    testrun(!ov_turn_attr_is_address_error_code(buffer, 11));

    // an attribute which is too short for class and number
    testrun(ov_stun_attribute_set_length(buffer, 4, 3));
    testrun(!ov_turn_attr_is_address_error_code(buffer, 100));
    testrun(ov_stun_attribute_set_length(buffer, 4, 4));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_attr_address_error_code_encoding_length(void) {

    testrun(12 == ov_turn_attr_address_error_code_encoding_length(4));
    // padded
    testrun(8 == ov_turn_attr_address_error_code_encoding_length(0));
    testrun(12 == ov_turn_attr_address_error_code_encoding_length(1));
    testrun(12 == ov_turn_attr_address_error_code_encoding_length(3));
    testrun(8 + 12 == ov_turn_attr_address_error_code_encoding_length(10));

    // what is written is as long, and does not fit a buffer without padding
    uint8_t buffer[20] = {0};
    uint8_t *next = NULL;
    const uint8_t *phrase = (const uint8_t *)"0123456789";
    testrun(ov_turn_attr_address_error_code_encode(buffer, 20, &next, 1, 440,
                                                   phrase, 10));
    testrun(next == buffer + 20);
    testrun(!ov_turn_attr_address_error_code_encode(buffer, 18, &next, 1, 440,
                                                    phrase, 10));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_attr_address_error_code_encode(void) {

    uint8_t buffer[100] = {0};
    uint8_t *next = NULL;

    testrun(ov_stun_attribute_set_type(buffer, 4, TURN_ADDRESS_ERROR_CODE));
    testrun(ov_stun_attribute_set_length(buffer, 4, 4));

    testrun(ov_turn_attr_address_error_code_encode(buffer, 100, &next, 1, 402,
                                                   (uint8_t *)"test", 4));
    testrun(next = buffer + 13);
    testrun(buffer[0] == 0x80);
    testrun(buffer[1] == 0x01);
    testrun(buffer[2] == 0x00);
    testrun(buffer[3] == 0x08);
    testrun(buffer[4] == 0x01);
    testrun(buffer[5] == 0x00);
    testrun(buffer[6] == 0x04);
    testrun(buffer[7] == 0x02);
    testrun(buffer[8] == 't');
    testrun(buffer[9] == 'e');
    testrun(buffer[10] == 's');
    testrun(buffer[11] == 't');
    testrun(buffer[12] == 0);
    testrun(buffer[13] == 0);

    testrun(ov_turn_attr_address_error_code_encode(buffer, 100, &next, 0x02,
                                                   699, (uint8_t *)"testa", 5));
    testrun(next = buffer + 8);
    testrun(buffer[0] == 0x80);
    testrun(buffer[1] == 0x01);
    testrun(buffer[2] == 0x00);
    testrun(buffer[3] == 0x09);
    testrun(buffer[4] == 0x02);
    testrun(buffer[5] == 0x00);
    testrun(buffer[6] == 0x06);
    testrun(buffer[7] == 0x63);

    // an error code is one of 300 to 699
    testrun(!ov_turn_attr_address_error_code_encode(
        buffer, 100, &next, 0x02, 299, (uint8_t *)"testa", 5));
    testrun(!ov_turn_attr_address_error_code_encode(
        buffer, 100, &next, 0x02, 700, (uint8_t *)"testa", 5));
    testrun(buffer[8] == 't');
    testrun(buffer[9] == 'e');
    testrun(buffer[10] == 's');
    testrun(buffer[11] == 't');
    testrun(buffer[12] == 'a');
    testrun(buffer[13] == 0);
    testrun(next = buffer + 13);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_turn_attr_address_error_code_decode(void) {

    uint8_t buffer[100] = {0};

    uint8_t family = 0;
    uint16_t code = 0;
    const uint8_t *phrase = NULL;
    size_t len = 0;

    testrun(ov_turn_attr_address_error_code_encode(buffer, 100, NULL, 0x02, 699,
                                                   (uint8_t *)"testa", 5));

    testrun(!ov_turn_attr_address_error_code_decode(NULL, 0, NULL, NULL, NULL,
                                                    NULL));

    testrun(!ov_turn_attr_address_error_code_decode(NULL, 100, &family, &code,
                                                    &phrase, &len));

    testrun(!ov_turn_attr_address_error_code_decode(buffer, 100, NULL, &code,
                                                    &phrase, &len));

    testrun(!ov_turn_attr_address_error_code_decode(buffer, 100, &family, NULL,
                                                    &phrase, &len));

    testrun(!ov_turn_attr_address_error_code_decode(buffer, 100, &family, &code,
                                                    NULL, &len));

    testrun(!ov_turn_attr_address_error_code_decode(buffer, 100, &family, &code,
                                                    &phrase, NULL));

    testrun(ov_turn_attr_address_error_code_decode(buffer, 100, &family, &code,
                                                   &phrase, &len));

    testrun(2 == family);
    testrun(699 == code);
    testrun(5 == len);
    testrun(0 == memcmp("testa", phrase, len));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_address_error_bounds(void) {

    uint8_t *exact = malloc(12);
    testrun(exact);

    uint8_t family = 0;
    uint16_t code = 0;
    const uint8_t *phrase = NULL;
    size_t len = 0;

    testrun(ov_turn_attr_address_error_code_encode(exact, 12, NULL, 0x01, 440,
                                                   (uint8_t *)"test", 4));
    testrun(ov_turn_attr_address_error_code_decode(exact, 12, &family, &code,
                                                   &phrase, &len));
    testrun(1 == family);
    testrun(440 == code);
    testrun(4 == len);
    testrun(phrase == exact + 8);

    /* The phrase is part of the buffer. An attribute shorter than class
     * and number had a phrase of the length - 4, as unsigned number. */

    testrun(ov_stun_attribute_set_length(exact, 12, 9));
    testrun(!ov_turn_attr_address_error_code_decode(exact, 12, &family, &code,
                                                    &phrase, &len));
    testrun(ov_stun_attribute_set_length(exact, 12, 3));
    testrun(!ov_turn_attr_address_error_code_decode(exact, 12, &family, &code,
                                                    &phrase, &len));
    testrun(ov_stun_attribute_set_length(exact, 12, 0));
    testrun(!ov_turn_attr_address_error_code_decode(exact, 12, &family, &code,
                                                    &phrase, &len));

    // the class has 3 bit
    testrun(ov_stun_attribute_set_length(exact, 12, 8));
    exact[6] = 0xF4;
    testrun(ov_turn_attr_address_error_code_decode(exact, 12, &family, &code,
                                                   &phrase, &len));
    testrun(440 == code);

    free(exact);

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
    testrun_test(test_ov_turn_attr_is_address_error_code);

    testrun_test(test_ov_turn_attr_address_error_code_encoding_length);
    testrun_test(test_ov_turn_attr_address_error_code_encode);
    testrun_test(test_ov_turn_attr_address_error_code_decode);

    testrun_test(check_address_error_bounds);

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
