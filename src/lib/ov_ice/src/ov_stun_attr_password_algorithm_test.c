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
        @file           ov_stun_attr_password-algorithm_test.c
        @author         Markus Töpfer

        @date           2022-01-22


        ------------------------------------------------------------------------
*/
#include "ov_stun_attr_password_algorithm.c"
#include <ov_test/testrun.h>

int test_ov_stun_attr_is_password_algorithm(void) {

    size_t size = 1000;
    uint8_t buf[size];
    uint8_t *buffer = buf;

    memset(buf, 'a', size);

    // prepare valid frame
    testrun(
        ov_stun_attribute_set_type(buffer, size, STUN_ATTR_PASSWORD_ALGORITHM));
    testrun(ov_stun_attribute_set_length(buffer, size, 1));

    testrun(ov_stun_attr_is_password_algorithm(buffer, size));

    testrun(!ov_stun_attr_is_password_algorithm(NULL, size));
    testrun(!ov_stun_attr_is_password_algorithm(buffer, 0));
    testrun(!ov_stun_attr_is_password_algorithm(buffer, 4));

    // min buffer min valid
    testrun(ov_stun_attr_is_password_algorithm(buffer, 8));

    // length < size
    testrun(ov_stun_attribute_set_length(buffer, size, 2));
    testrun(!ov_stun_attr_is_password_algorithm(buffer, 7));
    testrun(ov_stun_attr_is_password_algorithm(buffer, 8));

    // type not nonce
    testrun(ov_stun_attribute_set_type(buffer, size, 0));
    testrun(!ov_stun_attr_is_password_algorithm(buffer, size));
    testrun(
        ov_stun_attribute_set_type(buffer, size, STUN_ATTR_PASSWORD_ALGORITHM));
    testrun(ov_stun_attr_is_password_algorithm(buffer, size));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_attr_password_algorithm_encoding_length(void) {

    testrun(8 == ov_stun_attr_password_algorithm_encoding_length(0));
    testrun(8 + 10 + 2 == ov_stun_attr_password_algorithm_encoding_length(10));

    size_t pad = 0;

    for (size_t i = 1; i < 1000; i++) {

        pad = i % 4;
        if (pad != 0)
            pad = 4 - pad;

        testrun(8 + i + pad ==
                ov_stun_attr_password_algorithm_encoding_length(i));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_attr_password_algorithm_encode_limit(void) {

    /* The parameters are copied into a buffer of fixed size: up to
     * OV_STUN_ATTR_PASSWORD_ALGORITHM_PARAMETERS_MAX, refused above (it was
     * a VLA of the stack, as long as the caller said) */

    uint8_t buffer[OV_STUN_ATTR_PASSWORD_ALGORITHM_PARAMETERS_MAX + 100] = {0};
    uint8_t params[OV_STUN_ATTR_PASSWORD_ALGORITHM_PARAMETERS_MAX + 1] = {0};

    for (size_t i = 0; i < sizeof(params); i++)
        params[i] = (uint8_t)i;

    const uint16_t max = OV_STUN_ATTR_PASSWORD_ALGORITHM_PARAMETERS_MAX;

    for (uint16_t len = max - 1; len <= max + 1; len++) {

        uint8_t *next = NULL;
        bool ok = ov_stun_attr_password_algorithm_encode(
            buffer, sizeof(buffer), &next, 1, len, params);

        if (len > max) {
            testrun(!ok);
            continue;
        }

        testrun(ok);
        testrun(next ==
                buffer + ov_stun_attr_password_algorithm_encoding_length(len));

        uint16_t algorithm = 0;
        uint16_t size = 0;
        const uint8_t *decoded = NULL;
        testrun(ov_stun_attr_password_algorithm_decode(
            buffer, sizeof(buffer), &algorithm, &size, &decoded));
        testrun(1 == algorithm);
        testrun(len == size);
        testrun(0 == memcmp(decoded, params, len));
    }

    // no parameters
    testrun(ov_stun_attr_password_algorithm_encode(buffer, sizeof(buffer), NULL,
                                                   1, 0, params));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stun_attr_password_algorithm_encode(void) {

    size_t size = 100;
    uint8_t buf[size];
    uint8_t *buffer = buf;
    uint8_t *next = NULL;

    uint8_t *nonce = (uint8_t *)"test1234";

    testrun(!ov_stun_attr_password_algorithm_encode(NULL, 0, NULL, 0, 0, NULL));
    testrun(
        !ov_stun_attr_password_algorithm_encode(NULL, size, NULL, 1, 8, nonce));
    testrun(
        !ov_stun_attr_password_algorithm_encode(buffer, 0, NULL, 1, 8, nonce));
    testrun(!ov_stun_attr_password_algorithm_encode(buffer, size, NULL, 1, 8,
                                                    NULL));

    memset(buf, 0, size);
    testrun(ov_stun_attr_password_algorithm_encode(buffer, size, &next, 1, 8,
                                                   nonce));
    testrun(STUN_ATTR_PASSWORD_ALGORITHM ==
            ov_stun_attribute_get_type(buffer, size));
    testrun(12 == ov_stun_attribute_get_length(buffer, size));
    testrun(0 == strncmp((char *)buffer + 8, (char *)nonce, 8));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ov_stun_attr_password_algorithm_decode(void) {

    size_t size = 100;
    uint8_t buf[size];
    uint8_t *buffer = buf;
    memset(buf, 0, size);

    const uint8_t *para = NULL;

    uint16_t algo = 0;
    uint16_t out = 0;

    uint8_t *nonce = (uint8_t *)"test1234";
    testrun(ov_stun_attr_password_algorithm_encode(buffer, size, NULL, 1, 8,
                                                   nonce));

    testrun(
        !ov_stun_attr_password_algorithm_decode(NULL, size, NULL, NULL, NULL));
    testrun(!ov_stun_attr_password_algorithm_decode(NULL, size, &algo, &out,
                                                    &para));
    testrun(
        !ov_stun_attr_password_algorithm_decode(buffer, 0, &algo, &out, &para));
    testrun(!ov_stun_attr_password_algorithm_decode(buffer, size, NULL, &out,
                                                    &para));
    testrun(!ov_stun_attr_password_algorithm_decode(buffer, size, &algo, NULL,
                                                    &para));
    testrun(!ov_stun_attr_password_algorithm_decode(buffer, size, &algo, &out,
                                                    NULL));

    testrun(ov_stun_attr_password_algorithm_decode(buffer, size, &algo, &out,
                                                   &para));
    testrun(algo == 1);
    testrun(out == 8);
    testrun(0 == memcmp(para, nonce, out));

    return testrun_log_success();
}

int check_algorithm_bounds(void) {

    uint8_t *exact = malloc(12);
    testrun(exact);

    uint16_t algorithm = 0;
    uint16_t size = 0;
    const uint8_t *params = NULL;

    testrun(ov_stun_attr_password_algorithm_encode(exact, 12, NULL, 2, 4,
                                                   (uint8_t *)"abcd"));
    testrun(ov_stun_attr_password_algorithm_decode(exact, 12, &algorithm, &size,
                                                   &params));
    testrun(2 == algorithm);
    testrun(4 == size);
    testrun(params == exact + 8);

    /* The parameters are part of the attribute, and the attribute of the
     * buffer: the length of the frame had been returned unchecked */

    testrun(!ov_stun_attr_password_algorithm_decode(exact, 11, &algorithm,
                                                    &size, &params));

    exact[7] = 5;
    testrun(!ov_stun_attr_password_algorithm_decode(exact, 12, &algorithm,
                                                    &size, &params));
    exact[6] = 0xFF;
    exact[7] = 0xFF;
    testrun(!ov_stun_attr_password_algorithm_decode(exact, 12, &algorithm,
                                                    &size, &params));

    // an attribute without algorithm and length
    exact[6] = 0;
    exact[7] = 0;
    testrun(ov_stun_attribute_set_length(exact, 12, 3));
    testrun(!ov_stun_attr_password_algorithm_decode(exact, 12, &algorithm,
                                                    &size, &params));

    // no parameters
    testrun(ov_stun_attribute_set_length(exact, 12, 4));
    testrun(ov_stun_attr_password_algorithm_decode(exact, 8, &algorithm, &size,
                                                   &params));
    testrun(0 == size);
    testrun(NULL == params);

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
    testrun_test(test_ov_stun_attr_is_password_algorithm);
    testrun_test(test_ov_stun_attr_password_algorithm_encoding_length);
    testrun_test(test_ov_stun_attr_password_algorithm_encode);
    testrun_test(test_ov_stun_attr_password_algorithm_encode_limit);
    testrun_test(test_ov_ov_stun_attr_password_algorithm_decode);

    testrun_test(check_algorithm_bounds);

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
