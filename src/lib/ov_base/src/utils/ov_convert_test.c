/***
        ------------------------------------------------------------------------

        Copyright 2018 German Aerospace Center DLR e.V. (GSOC)

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. http://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_convert_test.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-03-06

        @ingroup        ov_basics

        @brief          Testing of basic convertions.


        ------------------------------------------------------------------------
*/

#include "ov_convert.c"
#include <ov_test/testrun.h>

#include <float.h>
#include <math.h>
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

int test_ov_convert_msecs_to_samples(void) {

    // ov_convert_msecs_to_samples(msecs, samplerate_hz)                  ;

    testrun(0 == ov_convert_msecs_to_samples(5, 0));
    testrun(0 == ov_convert_msecs_to_samples(0, 10000));

    testrun(50 == ov_convert_msecs_to_samples(5, 10000));
    testrun(10 == ov_convert_msecs_to_samples(1, 10000));
    testrun(15 == ov_convert_msecs_to_samples(1, 15000));
    testrun(81 == ov_convert_msecs_to_samples(9, 9000));
    testrun(448 == ov_convert_msecs_to_samples(10, 44800));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_convert_samples_to_msecs(void) {

    testrun(0 == ov_convert_samples_to_msecs(5, 0));
    testrun(0 == ov_convert_samples_to_msecs(0, 18000));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STRING TO ...
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_convert_string_to_uint64(void) {

    uint64_t size = 100;
    char buffer[size];
    memset(buffer, '\0', size);

    memcpy(buffer, "123", 3);

    uint64_t number = 0;

    testrun(!ov_convert_string_to_uint64(NULL, 0, NULL));
    testrun(!ov_convert_string_to_uint64(buffer, 3, NULL));
    testrun(!ov_convert_string_to_uint64(buffer, 0, &number));
    testrun(!ov_convert_string_to_uint64(NULL, 3, &number));

    testrun(ov_convert_string_to_uint64(buffer, 3, &number));
    testrun(123 == number);

    testrun(ov_convert_string_to_uint64(buffer, 3, &number));
    testrun(123 == number);

    testrun(ov_convert_string_to_uint64(buffer, 2, &number));
    testrun(12 == number);

    testrun(ov_convert_string_to_uint64(buffer, 1, &number));
    testrun(1 == number);

    testrun(ov_convert_string_to_uint64(buffer, 30, &number));
    testrun(123 == number);

    memcpy(buffer, "-12345", 6);
    testrun(!ov_convert_string_to_uint64(buffer, 30, &number));

    memcpy(buffer, "012345", 7);
    testrun(ov_convert_string_to_uint64(buffer, 30, &number));
    testrun(12345 == number);

    memcpy(buffer, "123A45", 7);
    testrun(ov_convert_string_to_uint64(buffer, 3, &number));
    testrun(123 == number);

    testrun(!ov_convert_string_to_uint64(buffer, 4, &number));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_convert_string_to_int64(void) {

    uint64_t size = 100;
    char buffer[size];
    memset(buffer, '\0', size);

    memcpy(buffer, "123", 3);

    int64_t number = 0;

    testrun(ov_convert_string_to_int64(buffer, 3, &number));
    testrun(123 == number);

    testrun(ov_convert_string_to_int64(buffer, 3, &number));
    testrun(123 == number);

    testrun(ov_convert_string_to_int64(buffer, 2, &number));
    testrun(12 == number);

    testrun(ov_convert_string_to_int64(buffer, 1, &number));
    testrun(1 == number);

    testrun(ov_convert_string_to_int64(buffer, 30, &number));
    testrun(123 == number);

    memcpy(buffer, "-12345", 6);
    testrun(ov_convert_string_to_int64(buffer, 30, &number));
    testrun(-12345 == number);

    memcpy(buffer, "012345", 7);
    testrun(ov_convert_string_to_int64(buffer, 30, &number));
    testrun(12345 == number);

    memcpy(buffer, "123A45", 7);
    testrun(ov_convert_string_to_int64(buffer, 3, &number));
    testrun(123 == number);

    testrun(!ov_convert_string_to_int64(buffer, 4, &number));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_convert_string_to_double(void) {

    uint64_t size = 100;
    char buffer[size];
    memset(buffer, '\0', size);

    memcpy(buffer, "123", 3);

    double number = 0;

    testrun(ov_convert_string_to_double(buffer, 3, &number));
    testrun(123 == number);

    testrun(ov_convert_string_to_double(buffer, 3, &number));
    testrun(123 == number);

    testrun(ov_convert_string_to_double(buffer, 2, &number));
    testrun(12 == number);

    testrun(ov_convert_string_to_double(buffer, 1, &number));
    testrun(1 == number);

    testrun(ov_convert_string_to_double(buffer, 30, &number));
    testrun(123 == number);

    memcpy(buffer, "-12345", 6);
    testrun(ov_convert_string_to_double(buffer, 30, &number));
    testrun(-12345 == number);

    memcpy(buffer, "012345", 7);
    testrun(ov_convert_string_to_double(buffer, 30, &number));
    testrun(12345 == number);

    memcpy(buffer, "123A45", 7);
    testrun(ov_convert_string_to_double(buffer, 3, &number));
    testrun(123 == number);

    testrun(!ov_convert_string_to_double(buffer, 4, &number));

    memcpy(buffer, "-1.2345", strlen("-1.2345"));
    testrun(ov_convert_string_to_double(buffer, 30, &number));
    testrun(-1.2345 == number);

    memset(buffer, '\0', size);
    memcpy(buffer, "-1e5", strlen("-1e5"));
    testrun(ov_convert_string_to_double(buffer, 30, &number));
    testrun(-1.e5 == number);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_convert_double_to_string(void) {

    uint64_t size = 100;
    char buffer[size];
    memset(buffer, '\0', size);

    char *string = NULL;
    size_t length = 0;
    double number = 1.1;

    testrun(!ov_convert_double_to_string(0, NULL, NULL));
    testrun(!ov_convert_double_to_string(number, NULL, &length));
    testrun(!ov_convert_double_to_string(number, &string, NULL));

    // non allocated pointer
    testrun(ov_convert_double_to_string(number, &string, &length));
    testrun(string);
    testrun(length == 3);
    testrun(strncmp(string, "1.1", 3) == 0);
    free(string);
    string = NULL;

    // non allocated pointer
    testrun(ov_convert_double_to_string(1e-05, &string, &length));
    testrun(string);
    testrun(length == 5);
    testrun(strncmp(string, "1e-05", 5) == 0);
    free(string);
    string = NULL;

    // non allocated pointer
    testrun(ov_convert_double_to_string(DBL_MAX, &string, &length));
    testrun(string);
    testrun(strncmp(string, "1.7976931348623157e+308", length) == 0);
    testrun(length == 23);
    free(string);
    string = NULL;

    // non allocated pointer
    testrun(ov_convert_double_to_string(-DBL_MAX, &string, &length));
    testrun(string);
    testrun(strncmp(string, "-1.7976931348623157e+308", length) == 0);
    testrun(length == 24);
    free(string);
    string = NULL;

    // non allocated pointer
    testrun(ov_convert_double_to_string(DBL_MIN, &string, &length));
    testrun(string);
    testrun(strncmp(string, "2.2250738585072014e-308", length) == 0);
    testrun(length == 23);
    free(string);
    string = NULL;

    // preallocated allocated pointer
    length = size;
    string = buffer;
    testrun(ov_convert_double_to_string(1e-05, &string, &length));
    testrun(length == 5);
    testrun(strncmp(buffer, "1e-05", 5) == 0);

    // preallocated allocated pointer
    length = size;
    string = buffer;
    testrun(ov_convert_double_to_string(-1.123, &string, &length));
    testrun(length == 6);
    testrun(strncmp(buffer, "-1.123", 6) == 0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_convert_int64_to_string(void) {

    uint64_t size = 100;
    char buffer[size];
    memset(buffer, '\0', size);

    char *string = NULL;
    size_t length = 0;
    int64_t number = 1;

    testrun(!ov_convert_int64_to_string(0, NULL, NULL));
    testrun(!ov_convert_int64_to_string(number, NULL, &length));
    testrun(!ov_convert_int64_to_string(number, &string, NULL));

    // non allocated pointer
    testrun(ov_convert_int64_to_string(number, &string, &length));
    testrun(string);
    testrun(length == 1);
    testrun(strncmp(string, "1", 1) == 0);
    free(string);
    string = NULL;

    // non allocated pointer
    testrun(ov_convert_int64_to_string(-1, &string, &length));
    testrun(string);
    testrun(length == 2);
    testrun(strncmp(string, "-1", 2) == 0);
    free(string);
    string = NULL;

    // non allocated pointer
    testrun(ov_convert_int64_to_string(INT64_MAX, &string, &length));
    testrun(string);
    testrun(length == 19);
    testrun(strncmp(string, "9223372036854775807", 19) == 0);
    free(string);
    string = NULL;

    // non allocated pointer
    testrun(ov_convert_int64_to_string(INT64_MIN, &string, &length));
    testrun(string);
    testrun(length == 20);
    testrun(strncmp(string, "-9223372036854775808", 20) == 0);
    free(string);
    string = NULL;

    // preallocated allocated pointer
    length = size;
    string = buffer;
    testrun(ov_convert_int64_to_string(12345, &string, &length));
    testrun(length == 5);
    testrun(strncmp(buffer, "12345", 5) == 0);

    // preallocated allocated pointer
    length = size;
    string = buffer;
    testrun(ov_convert_int64_to_string(-12345, &string, &length));
    testrun(length == 6);
    testrun(strncmp(buffer, "-12345", 6) == 0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_convert_uint64_to_string(void) {

    uint64_t size = 100;
    char buffer[size];
    memset(buffer, '\0', size);

    char *string = NULL;
    size_t length = 0;
    uint64_t number = 123;

    testrun(!ov_convert_uint64_to_string(0, NULL, NULL));
    testrun(!ov_convert_uint64_to_string(number, NULL, &length));
    testrun(!ov_convert_uint64_to_string(number, &string, NULL));

    // non allocated pointer
    testrun(ov_convert_uint64_to_string(number, &string, &length));
    testrun(string);
    testrun(length == 3);
    testrun(strncmp(string, "123", 3) == 0);
    free(string);
    string = NULL;

    // non allocated pointer
    testrun(ov_convert_uint64_to_string(INT64_MAX, &string, &length));
    testrun(string);
    testrun(length == 19);
    testrun(strncmp(string, "9223372036854775807", 19) == 0);
    free(string);
    string = NULL;

    // non allocated pointer
    testrun(ov_convert_uint64_to_string(UINT64_MAX, &string, &length));
    testrun(string);
    testrun(length == 20);
    testrun(strncmp(string, "18446744073709551615", 20) == 0);
    free(string);
    string = NULL;

    // preallocated allocated pointer
    length = size;
    string = buffer;
    testrun(ov_convert_uint64_to_string(12345, &string, &length));
    testrun(length == 5);
    testrun(strncmp(buffer, "12345", 5) == 0);

    // preallocated allocated pointer
    length = size;
    string = buffer;
    testrun(ov_convert_uint64_to_string(-1, &string, &length));
    testrun(length == 20);
    testrun(strncmp(string, "18446744073709551615", 20) == 0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_convert_hex_string_to_uint64(void) {

    uint64_t size = 100;
    char buffer[size];
    memset(buffer, '\0', size);

    memcpy(buffer, "A", 1);

    uint64_t number = 0;

    testrun(!ov_convert_hex_string_to_uint64(NULL, 0, NULL));
    testrun(!ov_convert_hex_string_to_uint64(buffer, 1, NULL));
    testrun(!ov_convert_hex_string_to_uint64(buffer, 0, &number));
    testrun(!ov_convert_hex_string_to_uint64(NULL, 1, &number));

    testrun(ov_convert_hex_string_to_uint64(buffer, 1, &number));
    testrun(0xA == number);

    memset(buffer, '\0', size);
    buffer[0] = 'A';
    testrun(ov_convert_hex_string_to_uint64(buffer, 30, &number));
    testrun(10 == number);
    buffer[0] = 'B';
    testrun(ov_convert_hex_string_to_uint64(buffer, 30, &number));
    testrun(11 == number);
    buffer[0] = 'C';
    testrun(ov_convert_hex_string_to_uint64(buffer, 30, &number));
    testrun(12 == number);
    buffer[0] = 'D';
    testrun(ov_convert_hex_string_to_uint64(buffer, 30, &number));
    testrun(13 == number);
    buffer[0] = 'E';
    testrun(ov_convert_hex_string_to_uint64(buffer, 30, &number));
    testrun(14 == number);
    buffer[0] = 'F';
    testrun(ov_convert_hex_string_to_uint64(buffer, 30, &number));
    testrun(15 == number);

    memset(buffer, '\0', size);
    strcat(buffer, "0xabc12");
    testrun(ov_convert_hex_string_to_uint64(buffer, 30, &number));
    testrun(0xabc12 == number);

    memset(buffer, '\0', size);
    // 64 bit: UINT64_MAX, not INT64_MAX as strtoll would clamp it
    strcat(buffer, "FFFFFFFFFFFFFFFF");
    testrun(ov_convert_hex_string_to_uint64(buffer, 30, &number));
    testrun(UINT64_MAX == number);

    // more than 64 bit is no uint64
    memset(buffer, '\0', size);
    strcat(buffer, "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF");
    testrun(!ov_convert_hex_string_to_uint64(buffer, strlen(buffer), &number));
    testrun(0 == number);

    testrun(ov_convert_hex_string_to_uint64("00000000000000000ff", 19,
                                            &number));
    testrun(0xff == number);

    // no hex digits: refused (strtoll takes "zz" as 0, "-1" as all 1s)
    testrun(!ov_convert_hex_string_to_uint64("zz", 2, &number));
    testrun(!ov_convert_hex_string_to_uint64("-1", 2, &number));
    testrun(!ov_convert_hex_string_to_uint64(" 1", 2, &number));
    testrun(!ov_convert_hex_string_to_uint64("+1", 2, &number));
    testrun(!ov_convert_hex_string_to_uint64("0xz", 3, &number));

    // the digits at the start, and only size bytes
    testrun(ov_convert_hex_string_to_uint64("1fz", 3, &number));
    testrun(0x1f == number);
    testrun(ov_convert_hex_string_to_uint64("1ff", 2, &number));
    testrun(0x1f == number);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_convert_binary_to_hex(void) {

    size_t size = 100;
    uint8_t binary[size];
    memset(binary, '\0', size);

    uint8_t buffer[size * 2];
    memset(buffer, '\0', size * 2);
    size_t length = 0;

    uint8_t *out = NULL;
    size_t olen = 0;

    uint8_t *ptr = buffer;

    // check all different values

    for (size_t i = 0; i < 0xff; i++) {

        binary[0] = i;
        length = size;
        testrun(ov_convert_binary_to_hex(binary, 1, &ptr, &length));
        testrun(2 == length);
        testrun(buffer[0] == "0123456789ABCDEF"[i >> 4]);
        testrun(buffer[1] == "0123456789ABCDEF"[i & 0x0f]);
    }

    // check some string
    binary[0] = 250;
    binary[1] = 206;
    binary[2] = 1;
    binary[3] = 16;
    binary[4] = 222;
    binary[5] = 173;
    binary[6] = 66;
    length = size;
    testrun(ov_convert_binary_to_hex(binary, 7, &ptr, &length));
    testrun(length == 14);
    buffer[0] = 'F';
    buffer[1] = 'A';
    buffer[2] = 'C';
    buffer[3] = 'E';
    buffer[4] = '0';
    buffer[5] = '1';
    buffer[6] = '1';
    buffer[7] = '0';
    buffer[8] = 'D';
    buffer[9] = 'E';
    buffer[10] = 'A';
    buffer[11] = 'D';
    buffer[12] = '4';
    buffer[13] = '2';
    buffer[14] = 0;

    // check creation and length cut

    testrun(ov_convert_binary_to_hex(binary, 5, &out, &olen));
    testrun(olen == 10);
    out[0] = 'F';
    out[1] = 'A';
    out[2] = 'C';
    out[3] = 'E';
    out[4] = '0';
    out[5] = '1';
    out[6] = '1';
    out[7] = '0';
    out[8] = 'D';
    out[9] = 'E';
    out[10] = 0;
    free(out);

    // invalid input
    testrun(!ov_convert_binary_to_hex(NULL, 5, &out, &olen));
    testrun(!ov_convert_binary_to_hex(binary, 0, &out, &olen));
    testrun(!ov_convert_binary_to_hex(binary, 5, NULL, &olen));
    testrun(!ov_convert_binary_to_hex(binary, 5, &out, NULL));
    testrun(!ov_convert_binary_to_hex(NULL, 0, NULL, NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_convert_hex_to_binary(void) {

    char *hex = "0123456789ABCDEF";
    size_t len = strlen(hex);

    size_t size = 100;
    uint8_t buffer[size];
    memset(buffer, '\0', size);

    uint8_t *out = buffer;
    size_t olen = size;

    testrun(!ov_convert_hex_to_binary(NULL, 0, NULL, NULL));
    testrun(!ov_convert_hex_to_binary(NULL, len, &out, &olen));
    testrun(!ov_convert_hex_to_binary((uint8_t *)hex, 0, &out, &olen));
    testrun(!ov_convert_hex_to_binary((uint8_t *)hex, len, NULL, &olen));
    testrun(!ov_convert_hex_to_binary((uint8_t *)hex, len, &out, NULL));

    testrun(ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));
    testrun(buffer[0] == 0x01);
    testrun(buffer[1] == 0x23);
    testrun(buffer[2] == 0x45);
    testrun(buffer[3] == 0x67);
    testrun(buffer[4] == 0x89);
    testrun(buffer[5] == 0xAB);
    testrun(buffer[6] == 0xCD);
    testrun(buffer[7] == 0xEF);
    testrun(buffer[8] == 0x00);
    testrun(olen == 8);

    memset(buffer, 0, size);

    hex = "FACE0110DEAD";
    len = strlen(hex);
    olen = size;
    testrun(ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));
    testrun(buffer[0] == 0xFA);
    testrun(buffer[1] == 0xCE);
    testrun(buffer[2] == 0x01);
    testrun(buffer[3] == 0x10);
    testrun(buffer[4] == 0xDE);
    testrun(buffer[5] == 0xAD);
    testrun(buffer[6] == 0x00);
    testrun(buffer[7] == 0x00);
    testrun(buffer[8] == 0x00);
    testrun(olen == 6);

    // check created
    out = NULL;
    testrun(ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));
    testrun(buffer[0] == 0xFA);
    testrun(buffer[1] == 0xCE);
    testrun(buffer[2] == 0x01);
    testrun(buffer[3] == 0x10);
    testrun(buffer[4] == 0xDE);
    testrun(buffer[5] == 0xAD);
    testrun(buffer[6] == 0x00);
    testrun(buffer[7] == 0x00);
    testrun(buffer[8] == 0x00);
    testrun(olen == 6);
    free(out);

    // check case ignore
    out = buffer;
    memset(buffer, 0, size);
    hex = "face0110dead";
    len = strlen(hex);
    olen = size;
    testrun(ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));
    testrun(buffer[0] == 0xFA);
    testrun(buffer[1] == 0xCE);
    testrun(buffer[2] == 0x01);
    testrun(buffer[3] == 0x10);
    testrun(buffer[4] == 0xDE);
    testrun(buffer[5] == 0xAD);
    testrun(buffer[6] == 0x00);
    testrun(buffer[7] == 0x00);
    testrun(buffer[8] == 0x00);
    testrun(olen == 6);

    // check whitespace ignore
    out = buffer;
    memset(buffer, 0, size);
    hex = " f\na\tc\ve\n0\n1\n1 0 D e a   d\n\n";
    len = strlen(hex);
    olen = size;
    testrun(ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));
    testrun(buffer[0] == 0xFA);
    testrun(buffer[1] == 0xCE);
    testrun(buffer[2] == 0x01);
    testrun(buffer[3] == 0x10);
    testrun(buffer[4] == 0xDE);
    testrun(buffer[5] == 0xAD);
    testrun(buffer[6] == 0x00);
    testrun(buffer[7] == 0x00);
    testrun(buffer[8] == 0x00);
    testrun(olen == 6);

    // check 0x ignore
    out = buffer;
    memset(buffer, 0, size);
    hex = "0xfa0xce0x010x100xde0xad";
    len = strlen(hex);
    olen = size;
    testrun(ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));
    testrun(buffer[0] == 0xFA);
    testrun(buffer[1] == 0xCE);
    testrun(buffer[2] == 0x01);
    testrun(buffer[3] == 0x10);
    testrun(buffer[4] == 0xDE);
    testrun(buffer[5] == 0xAD);
    testrun(buffer[6] == 0x00);
    testrun(buffer[7] == 0x00);
    testrun(buffer[8] == 0x00);
    testrun(olen == 6);

    // check 0x + whitespace + case ignore
    out = buffer;
    memset(buffer, 0, size);
    hex = "0xFa 0xce 0x01 0x10 0xde 0xAD";
    len = strlen(hex);
    olen = size;
    testrun(ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));
    testrun(buffer[0] == 0xFA);
    testrun(buffer[1] == 0xCE);
    testrun(buffer[2] == 0x01);
    testrun(buffer[3] == 0x10);
    testrun(buffer[4] == 0xDE);
    testrun(buffer[5] == 0xAD);
    testrun(buffer[6] == 0x00);
    testrun(buffer[7] == 0x00);
    testrun(buffer[8] == 0x00);
    testrun(olen == 6);

    // check 0x errors
    out = buffer;
    memset(buffer, 0, size);
    hex = "0xFA0xCE";
    len = strlen(hex);
    olen = size;
    testrun(ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));
    testrun(buffer[0] == 0xFA);
    testrun(buffer[1] == 0xCE);
    testrun(buffer[2] == 0x00);
    testrun(olen == 2);

    hex = "0xFA0xC";
    len = strlen(hex);
    olen = size;
    testrun(!ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));

    hex = "0xFA0xc e";
    len = strlen(hex);
    olen = size;
    testrun(!ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));

    hex = "0xFA0x";
    len = strlen(hex);
    olen = size;
    testrun(!ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));

    hex = "0xFA0x0xce";
    len = strlen(hex);
    olen = size;
    testrun(!ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));

    hex = "0xFA0xXY";
    len = strlen(hex);
    olen = size;
    testrun(!ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));

    hex = "FAnohex";
    len = strlen(hex);
    olen = size;
    testrun(!ov_convert_hex_to_binary((uint8_t *)hex, len, &out, &olen));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool dequals(double a, double b, double sigma) {

    fprintf(stderr, "Expect %f    Got %f\n", a, b);

    return fabs(sigma) >= fabs(b - a);
}

int test_ov_convert_from_db(void) {

    testrun(dequals(1, ov_convert_from_db(0), 0.0001));
    testrun(dequals(2, ov_convert_from_db(3), 0.01));
    testrun(dequals(4, ov_convert_from_db(6), 0.1));
    testrun(dequals(10, ov_convert_from_db(10), 0.01));
    testrun(dequals(100, ov_convert_from_db(20), 0.01));
    testrun(dequals(1000, ov_convert_from_db(30), 0.01));
    testrun(dequals(1.0 / 10.0, ov_convert_from_db(-10), 0.01));
    testrun(dequals(1.0 / 100.0, ov_convert_from_db(-20), 0.01));
    testrun(dequals(1.0 / 1000.0, ov_convert_from_db(-30), 0.01));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_convert_from_vol_percent(void) {

    testrun(0 == ov_convert_from_vol_percent(0, 0));

    testrun(100 == ov_convert_from_vol_percent(100, 0));
    testrun(100 == ov_convert_from_vol_percent(200, 0));

    testrun(0 == ov_convert_from_vol_percent(0, 100));

    testrun(100 == ov_convert_from_vol_percent(100, 100));
    testrun(100 == ov_convert_from_vol_percent(200, 100));

    // the table, 5 percent in between, and the unused parameter
    const uint8_t expected[] = {0,  1,  1,  6,  11, 12, 14, 14, 15, 20, 26,
                                36, 46, 50, 55, 62, 70, 84, 99, 99, 100};

    for (uint8_t i = 0; i < sizeof(expected); i++) {
        testrun(expected[i] == ov_convert_from_vol_percent(5 * i, 3));
        testrun(expected[i] == ov_convert_from_vol_percent(5 * i, 0));
    }

    // only 0 is mute, more percent are never less loud
    for (uint8_t i = 1; i <= 100; i++) {
        testrun(0 < ov_convert_from_vol_percent(i, 3));
        testrun(ov_convert_from_vol_percent(i - 1, 3) <=
                ov_convert_from_vol_percent(i, 3));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_convert_to_vol_percent(void) {

    testrun(0 == ov_convert_to_vol_percent(0, 0));
    testrun(0 == ov_convert_to_vol_percent(0, 10));

    testrun(100 == ov_convert_to_vol_percent(100, 0));
    testrun(100 == ov_convert_to_vol_percent(200, 0));

    for (uint8_t i = 10; i <= 100; i += 10) {
        fprintf(
            stderr, "%" PRIu8 ": %" PRIu8 " => %" PRIu8 "\n", i,
            ov_convert_from_vol_percent(i, 0),
            ov_convert_to_vol_percent(ov_convert_from_vol_percent(i, 0), 0));

        testrun(i == ov_convert_to_vol_percent(
                         ov_convert_from_vol_percent(i, 0), 0));
    }

    // each multiplier in use survives the way back, for all percentages
    for (uint8_t i = 0; i <= 100; i++) {
        const uint8_t multiplier = ov_convert_from_vol_percent(i, 3);
        testrun(multiplier ==
                ov_convert_from_vol_percent(
                    ov_convert_to_vol_percent(multiplier, 3), 3));
    }

    // the lowest percentage which is as loud, for all multipliers
    for (uint8_t i = 1; i <= 100; i++) {
        const uint8_t percent = ov_convert_to_vol_percent(i, 3);
        testrun((10 <= percent) && (100 >= percent));
        testrun(i <= ov_convert_from_vol_percent(percent, 3));
        testrun((10 == percent) ||
                (i > ov_convert_from_vol_percent(percent - 1, 3)));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_convert_long_strings(void) {

    /* The size given is the size of some input for most callers: 64 MiB of
     * digits must not be copied to the stack (stack overflow). */

    const size_t size = 64 * 1024 * 1024;

    char *string = malloc(size);
    testrun(string);
    memset(string, '0', size);
    string[size - 1] = '7';

    uint64_t u64 = 0;
    uint32_t u32 = 0;
    uint16_t u16 = 0;
    int64_t i64 = 0;
    double dbl = 0;

    testrun(ov_convert_string_to_uint64(string, size, &u64));
    testrun(7 == u64);
    testrun(ov_convert_string_to_uint32(string, size, &u32));
    testrun(7 == u32);
    testrun(ov_convert_string_to_uint16(string, size, &u16));
    testrun(7 == u16);
    testrun(ov_convert_string_to_int64(string, size, &i64));
    testrun(7 == i64);
    testrun(ov_convert_string_to_double(string, size, &dbl));
    testrun(7 == dbl);
    testrun(ov_convert_hex_string_to_uint64(string, size, &u64));
    testrun(7 == u64);

    string[size / 2] = 'x';
    testrun(!ov_convert_string_to_uint64(string, size, &u64));
    testrun(!ov_convert_string_to_int64(string, size, &i64));
    testrun(!ov_convert_string_to_double(string, size, &dbl));
    string[size / 2] = '0';

    // around the size of the local buffer of the converters
    for (size_t len = 60; len < 70; len++) {

        string[len - 1] = '5';
        testrun(ov_convert_string_to_uint64(string, len, &u64));
        testrun(5 == u64);
        testrun(ov_convert_string_to_int64(string, len, &i64));
        testrun(5 == i64);
        testrun(ov_convert_string_to_double(string, len, &dbl));
        testrun(5 == dbl);
        string[len - 1] = '0';
    }

    // hex to binary kept the cleaned input on the stack
    uint8_t *out = NULL;
    size_t out_length = 0;

    testrun(ov_convert_hex_to_binary((uint8_t *)string, size, &out,
                                     &out_length));
    testrun(out);
    testrun(size / 2 == out_length);
    testrun(0x07 == out[out_length - 1]);
    testrun(0x00 == out[0]);
    free(out);
    free(string);

    /* ... and looked for 0x one byte behind the input: exact size, without
     * terminator */

    uint8_t *exact = malloc(3);
    testrun(exact);
    memcpy(exact, "aa0", 3);

    out = NULL;
    out_length = 0;
    testrun(!ov_convert_hex_to_binary(exact, 3, &out, &out_length));
    testrun(NULL == out);

    memcpy(exact, "a0", 2);
    testrun(ov_convert_hex_to_binary(exact, 2, &out, &out_length));
    testrun(1 == out_length);
    testrun(0xa0 == out[0]);
    free(out);
    free(exact);

    out = NULL;
    testrun(!ov_convert_hex_to_binary((uint8_t *)"aa", 0, &out, &out_length));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_strict_numbers(void) {

    uint64_t u64 = 0;
    uint32_t u32 = 0;
    uint16_t u16 = 0;
    int64_t i64 = 0;
    double dbl = 0;

    /* Values above INT64_MAX are read as they are, or refused: never
     * clamped to INT64_MAX with success. */

    testrun(ov_convert_string_to_uint64("18446744073709551615", 20, &u64));
    testrun(UINT64_MAX == u64);
    testrun(ov_convert_string_to_uint64("9223372036854775808", 19, &u64));
    testrun(9223372036854775808ULL == u64);
    testrun(!ov_convert_string_to_uint64("18446744073709551616", 20, &u64));
    testrun(0 == u64);
    testrun(!ov_convert_string_to_uint64("99999999999999999999999", 23, &u64));

    testrun(ov_convert_string_to_uint32("4294967295", 10, &u32));
    testrun(UINT32_MAX == u32);
    testrun(!ov_convert_string_to_uint32("4294967296", 10, &u32));
    testrun(ov_convert_string_to_uint16("65535", 5, &u16));
    testrun(UINT16_MAX == u16);
    testrun(!ov_convert_string_to_uint16("65536", 5, &u16));
    testrun(!ov_convert_string_to_uint16("99999", 5, &u16));

    // digits only
    const char *no_uint[] = {"-1",  "+1",  " 1", "1 ", "0x10",
                             "1e3", "1.0", "-",  "a"};

    for (size_t i = 0; i < sizeof(no_uint) / sizeof(no_uint[0]); i++) {

        u64 = 7;
        testrun(!ov_convert_string_to_uint64(no_uint[i], strlen(no_uint[i]),
                                             &u64));
        testrun(0 == u64);
        testrun(!ov_convert_string_to_uint32(no_uint[i], strlen(no_uint[i]),
                                             &u32));
    }

    // a 0 byte within the number: refused, not cut off at the 0
    const char split[] = {'1', '2', 0, '3', '4'};
    testrun(!ov_convert_string_to_uint64(split, sizeof(split), &u64));
    testrun(!ov_convert_string_to_int64(split, sizeof(split), &i64));
    testrun(!ov_convert_string_to_double(split, sizeof(split), &dbl));

    // the size of a buffer with a terminated string
    const char padded[] = {'1', '2', 0, 0, 0};
    testrun(ov_convert_string_to_uint64(padded, sizeof(padded), &u64));
    testrun(12 == u64);
    testrun(ov_convert_string_to_int64(padded, sizeof(padded), &i64));
    testrun(12 == i64);
    testrun(ov_convert_string_to_double(padded, sizeof(padded), &dbl));
    testrun(12 == dbl);

    const char empty[] = {0, 0};
    testrun(!ov_convert_string_to_uint64(empty, sizeof(empty), &u64));
    testrun(!ov_convert_string_to_int64(empty, sizeof(empty), &i64));
    testrun(!ov_convert_string_to_double(empty, sizeof(empty), &dbl));

    // only size bytes are read
    testrun(ov_convert_string_to_uint64("123x", 3, &u64));
    testrun(123 == u64);

    /* The check for an overflow compared the result with itself. */

    testrun(ov_convert_string_to_int64("9223372036854775807", 19, &i64));
    testrun(INT64_MAX == i64);
    testrun(ov_convert_string_to_int64("-9223372036854775808", 20, &i64));
    testrun(INT64_MIN == i64);
    testrun(!ov_convert_string_to_int64("9223372036854775808", 19, &i64));
    testrun(0 == i64);
    testrun(!ov_convert_string_to_int64("-9223372036854775809", 20, &i64));
    testrun(0 == i64);
    testrun(ov_convert_string_to_int64("-0", 2, &i64));
    testrun(0 == i64);
    testrun(ov_convert_string_to_int64("-17", 3, &i64));
    testrun(-17 == i64);

    const char *no_int[] = {"+1", " 1", "--1", "-", "1-", "0x10", "1.5", "- 1"};

    for (size_t i = 0; i < sizeof(no_int) / sizeof(no_int[0]); i++) {
        testrun(
            !ov_convert_string_to_int64(no_int[i], strlen(no_int[i]), &i64));
    }

    /* Decimal numbers only, not whatever strtod takes (inf, nan, hex). */

    testrun(ov_convert_string_to_double("1.5", 3, &dbl));
    testrun(1.5 == dbl);
    testrun(ov_convert_string_to_double("-2.5e3", 6, &dbl));
    testrun(-2500 == dbl);
    testrun(ov_convert_string_to_double("1E-2", 4, &dbl));
    testrun(0.01 == dbl);
    testrun(ov_convert_string_to_double("12", 2, &dbl));
    testrun(12 == dbl);

    const char *no_double[] = {"inf",   "-inf",  "nan",    "NAN", "infinity",
                               "0x10",  "0x1p3", "1e999",  "-1e999", " 1",
                               "1 ",    "1.5x",  "e",      ".",   "-",
                               "1e",    "1,5"};

    for (size_t i = 0; i < sizeof(no_double) / sizeof(no_double[0]); i++) {

        dbl = 7;
        testrun(!ov_convert_string_to_double(no_double[i],
                                             strlen(no_double[i]), &dbl));
        testrun(0 == dbl);
    }

    /* Numbers above INT32_MAX are printed as positive. */

    char *string = NULL;
    size_t size = 0;

    testrun(ov_convert_uint32_to_string(UINT32_MAX, &string, &size));
    testrun(0 == strcmp(string, "4294967295"));
    testrun(10 == size);
    free(string);
    string = NULL;

    testrun(ov_convert_uint32_to_string(2147483648U, &string, &size));
    testrun(0 == strcmp(string, "2147483648"));
    free(string);
    string = NULL;

    // the buffer of the caller is terminated if there is room for it
    char buffer[16];
    memset(buffer, 'x', sizeof(buffer));
    string = buffer;
    size = sizeof(buffer);
    testrun(ov_convert_uint64_to_string(123, &string, &size));
    testrun(3 == size);
    testrun(0 == strcmp(buffer, "123"));

    memset(buffer, 'x', sizeof(buffer));
    size = 3;
    testrun(ov_convert_int64_to_string(-12, &string, &size));
    testrun(0 == memcmp(buffer, "-12x", 4));

    size = 2;
    testrun(!ov_convert_int64_to_string(-12, &string, &size));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_sample_macros(void) {

    /* The arguments are expressions, and the product is above 32 bit. */

    uint32_t msecs = 100000;
    uint32_t rate = 48000;

    // 4,800,000,000 before the division
    testrun(4800000 == ov_convert_msecs_to_samples(msecs, rate));
    testrun(2 * 48 == ov_convert_msecs_to_samples(1 + 1, 40000 + 8000));

    uint32_t samples = 9600000;
    testrun(200000 == ov_convert_samples_to_msecs(samples, rate));
    testrun(1000 == ov_convert_samples_to_msecs(24000 + 24000, 40000 + 8000));
    uint32_t none = 0;
    testrun(0 == ov_convert_samples_to_msecs(samples, none));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_convert_regressions(void) {

    // 1. NULL out-param must not crash uint32/uint16 parsers
    testrun(!ov_convert_string_to_uint32("42", 2, NULL));
    testrun(!ov_convert_string_to_uint16("42", 2, NULL));

    // 2. "0x" / "0X" alone must fail
    uint64_t num = 99;
    testrun(!ov_convert_hex_string_to_uint64("0x", 2, &num));
    testrun(0 == num);
    testrun(!ov_convert_hex_string_to_uint64("0X", 2, &num));
    testrun(0 == num);

    // 3. hex_to_binary edge cases: whitespace-only, mid-byte 0x, 0X, high bytes
    uint8_t *out = NULL;
    size_t len = 0;
    testrun(!ov_convert_hex_to_binary((const uint8_t *)"   ", 3, &out, &len));
    testrun(NULL == out);

    testrun(!ov_convert_hex_to_binary((const uint8_t *)"A0x123", 6, &out, &len));
    testrun(NULL == out);

    uint8_t high_byte[2] = {0x80, 0xFF};
    testrun(!ov_convert_hex_to_binary(high_byte, 2, &out, &len));
    testrun(NULL == out);

    testrun(ov_convert_hex_to_binary((const uint8_t *)"0XAB", 4, &out, &len));
    testrun(1 == len && 0xAB == out[0]);
    free(out);
    out = NULL;

    // 4. binary_to_hex NUL-terminates caller buffer & rejects overflow
    uint8_t bin[2] = {0xDE, 0xAD};
    uint8_t hexbuf[8];
    memset(hexbuf, 'Z', sizeof(hexbuf));
    uint8_t *ptr = hexbuf;
    len = sizeof(hexbuf);
    testrun(ov_convert_binary_to_hex(bin, 2, &ptr, &len));
    testrun(4 == len);
    testrun(0 == memcmp(hexbuf, "DEAD", 4));
    testrun(0 == hexbuf[4]);

    testrun(!ov_convert_binary_to_hex(bin, SIZE_MAX, &out, &len));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_number_to_buffer(void) {

    /* Numbers written to a buffer of the caller: refused if the digits do
     * not fit, terminated if there is room behind them, *size becomes the
     * number of digits. A buffer which is too small is not touched. */

    char buffer[32] = {0};
    char *ptr = buffer;
    size_t size = 0;

    /* uint32 */

    testrun(!ov_convert_uint32_to_string(1, NULL, &size));
    testrun(!ov_convert_uint32_to_string(1, &ptr, NULL));

    memset(buffer, 'x', sizeof(buffer));
    size = 9;
    testrun(!ov_convert_uint32_to_string(UINT32_MAX, &ptr, &size));
    testrun(9 == size);
    testrun('x' == buffer[0]);

    size = 10;
    testrun(ov_convert_uint32_to_string(UINT32_MAX, &ptr, &size));
    testrun(10 == size);
    testrun(0 == memcmp(buffer, "4294967295", 10));
    // exactly filled: nothing is written behind the buffer
    testrun('x' == buffer[10]);

    memset(buffer, 'x', sizeof(buffer));
    size = 11;
    testrun(ov_convert_uint32_to_string(UINT32_MAX, &ptr, &size));
    testrun(10 == size);
    testrun(0 == strcmp(buffer, "4294967295"));
    testrun('x' == buffer[11]);

    char *created = NULL;
    size = 0;
    testrun(ov_convert_uint32_to_string(0, &created, &size));
    testrun(1 == size);
    testrun(0 == strcmp(created, "0"));
    free(created);
    created = NULL;
    testrun(ov_convert_uint32_to_string(2147483648, &created, &size));
    testrun(10 == size);
    testrun(0 == strcmp(created, "2147483648"));
    free(created);
    created = NULL;

    /* uint64 */

    testrun(!ov_convert_uint64_to_string(1, NULL, &size));
    testrun(!ov_convert_uint64_to_string(1, &ptr, NULL));

    memset(buffer, 'x', sizeof(buffer));
    size = 19;
    testrun(!ov_convert_uint64_to_string(UINT64_MAX, &ptr, &size));
    testrun(19 == size);
    testrun('x' == buffer[0]);

    size = 20;
    testrun(ov_convert_uint64_to_string(UINT64_MAX, &ptr, &size));
    testrun(20 == size);
    testrun(0 == memcmp(buffer, "18446744073709551615", 20));
    testrun('x' == buffer[20]);

    memset(buffer, 'x', sizeof(buffer));
    size = sizeof(buffer);
    testrun(ov_convert_uint64_to_string(42, &ptr, &size));
    testrun(2 == size);
    testrun(0 == strcmp(buffer, "42"));

    testrun(ov_convert_uint64_to_string(UINT64_MAX, &created, &size));
    testrun(20 == size);
    testrun(0 == strcmp(created, "18446744073709551615"));
    free(created);
    created = NULL;

    /* int64 */

    testrun(!ov_convert_int64_to_string(1, NULL, &size));
    testrun(!ov_convert_int64_to_string(1, &ptr, NULL));

    memset(buffer, 'x', sizeof(buffer));
    size = 19;
    testrun(!ov_convert_int64_to_string(INT64_MIN, &ptr, &size));
    testrun(19 == size);
    testrun('x' == buffer[0]);

    size = 20;
    testrun(ov_convert_int64_to_string(INT64_MIN, &ptr, &size));
    testrun(20 == size);
    testrun(0 == memcmp(buffer, "-9223372036854775808", 20));
    testrun('x' == buffer[20]);

    memset(buffer, 'x', sizeof(buffer));
    size = sizeof(buffer);
    testrun(ov_convert_int64_to_string(-7, &ptr, &size));
    testrun(2 == size);
    testrun(0 == strcmp(buffer, "-7"));

    testrun(ov_convert_int64_to_string(INT64_MAX, &created, &size));
    testrun(19 == size);
    testrun(0 == strcmp(created, "9223372036854775807"));
    free(created);
    created = NULL;

    /* double */

    testrun(!ov_convert_double_to_string(1.5, NULL, &size));
    testrun(!ov_convert_double_to_string(1.5, &ptr, NULL));

    memset(buffer, 'x', sizeof(buffer));
    size = 3;
    testrun(!ov_convert_double_to_string(-1.25, &ptr, &size));
    testrun(3 == size);
    testrun('x' == buffer[0]);

    size = 5;
    testrun(ov_convert_double_to_string(-1.25, &ptr, &size));
    testrun(5 == size);
    testrun(0 == memcmp(buffer, "-1.25", 5));
    testrun('x' == buffer[5]);

    memset(buffer, 'x', sizeof(buffer));
    size = sizeof(buffer);
    testrun(ov_convert_double_to_string(1e100, &ptr, &size));
    testrun(6 == size);
    testrun(0 == strcmp(buffer, "1e+100"));

    testrun(ov_convert_double_to_string(0.5, &created, &size));
    testrun(3 == size);
    testrun(0 == strcmp(created, "0.5"));
    free(created);
    created = NULL;

    /* string to double: a number, the whole number, nothing but a number */

    double number = 1;
    testrun(ov_convert_string_to_double("-12.5e1", 7, &number));
    testrun(-125 == number);
    // the size given ends the number
    testrun(ov_convert_string_to_double("12345", 2, &number));
    testrun(12 == number);
    // characters of a number which are none
    number = 1;
    testrun(!ov_convert_string_to_double("e", 1, &number));
    testrun(0 == number);
    number = 1;
    testrun(!ov_convert_string_to_double("1.2.3", 5, &number));
    testrun(0 == number);
    number = 1;
    testrun(!ov_convert_string_to_double("1e", 2, &number));
    testrun(0 == number);
    testrun(!ov_convert_string_to_double("--1", 3, &number));
    // not a finite number
    number = 1;
    testrun(!ov_convert_string_to_double("1e999", 5, &number));
    testrun(0 == number);
    testrun(!ov_convert_string_to_double("1x", 2, &number));
    testrun(!ov_convert_string_to_double(" 1", 2, &number));

    /* hex */

    uint8_t binary[3] = {0x01, 0xAB, 0xFF};
    uint8_t hex[8] = {0};
    uint8_t *out = hex;

    // room for the digits, but not for the terminator
    memset(hex, 'x', sizeof(hex));
    size = 6;
    testrun(!ov_convert_binary_to_hex(binary, 3, &out, &size));
    testrun('x' == hex[0]);
    testrun(6 == size);
    size = 7;
    testrun(ov_convert_binary_to_hex(binary, 3, &out, &size));
    testrun(6 == size);
    testrun(0 == strcmp((char *)hex, "01ABFF"));
    testrun('x' == hex[7]);

    testrun(!ov_convert_binary_to_hex(NULL, 3, &out, &size));
    testrun(!ov_convert_binary_to_hex(binary, 0, &out, &size));
    testrun(!ov_convert_binary_to_hex(binary, 3, NULL, &size));
    testrun(!ov_convert_binary_to_hex(binary, 3, &out, NULL));

    uint8_t bin[4] = {0};
    out = bin;
    memset(bin, 0x55, sizeof(bin));
    size = 2;
    testrun(!ov_convert_hex_to_binary((const uint8_t *)"01abFF", 6, &out,
                                      &size));
    testrun(0x55 == bin[0]);
    size = 3;
    testrun(ov_convert_hex_to_binary((const uint8_t *)"01abFF", 6, &out,
                                     &size));
    testrun(3 == size);
    testrun(0 == memcmp(bin, binary, 3));
    testrun(0x55 == bin[3]);

    // spaces and 0x at the start of a byte are skipped
    memset(bin, 0x55, sizeof(bin));
    size = 4;
    testrun(ov_convert_hex_to_binary((const uint8_t *)"0x01 0xAB\tff", 12,
                                     &out, &size));
    testrun(3 == size);
    testrun(0 == memcmp(bin, binary, 3));

    // half a byte, no digits behind 0x, something which is no digit
    size = 4;
    testrun(!ov_convert_hex_to_binary((const uint8_t *)"01a", 3, &out, &size));
    testrun(!ov_convert_hex_to_binary((const uint8_t *)"0x1", 3, &out, &size));
    testrun(!ov_convert_hex_to_binary((const uint8_t *)"0xg1", 4, &out,
                                      &size));
    testrun(!ov_convert_hex_to_binary((const uint8_t *)"0x1g", 4, &out,
                                      &size));
    testrun(!ov_convert_hex_to_binary((const uint8_t *)"01zz", 4, &out,
                                      &size));
    testrun(!ov_convert_hex_to_binary(NULL, 4, &out, &size));
    testrun(!ov_convert_hex_to_binary((const uint8_t *)"01", 0, &out, &size));
    testrun(!ov_convert_hex_to_binary((const uint8_t *)"01", 2, NULL, &size));
    testrun(!ov_convert_hex_to_binary((const uint8_t *)"01", 2, &out, NULL));

    char nibble = 99;
    testrun(!hextobin('a', NULL));
    testrun(hextobin('F', &nibble));
    testrun(15 == nibble);
    testrun(hextobin('0', &nibble));
    testrun(0 == nibble);
    testrun(!hextobin('g', &nibble));

    /* volume */

    testrun(0 == ov_convert_to_vol_percent(0, 3));
    testrun(100 == ov_convert_to_vol_percent(100, 3));
    testrun(100 == ov_convert_to_vol_percent(255, 3));
    testrun(10 == ov_convert_to_vol_percent(1, 3));
    testrun(20 == ov_convert_to_vol_percent(11, 3));
    testrun(11 == ov_convert_to_vol_percent(2, 3));
    testrun(90 == ov_convert_to_vol_percent(99, 3));
    testrun(81 == ov_convert_to_vol_percent(71, 3));
    for (uint8_t percent = 10; percent <= 90; percent += 10) {
        testrun(percent == ov_convert_to_vol_percent(
                               ov_convert_from_vol_percent(percent, 3), 3));
    }
    testrun(0 == ov_convert_from_vol_percent(0, 3));
    testrun(100 == ov_convert_from_vol_percent(200, 3));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_convert", test_ov_convert_msecs_to_samples,
            test_ov_convert_samples_to_msecs, test_ov_convert_string_to_uint64,
            test_ov_convert_string_to_int64, test_ov_convert_string_to_double,
            test_ov_convert_double_to_string, test_ov_convert_int64_to_string,
            test_ov_convert_uint64_to_string,
            test_ov_convert_hex_string_to_uint64, test_ov_convert_binary_to_hex,
            test_ov_convert_hex_to_binary, test_ov_convert_from_db,
            test_ov_convert_from_vol_percent,
            test_ov_convert_to_vol_percent, check_convert_long_strings,
            check_strict_numbers, check_sample_macros,
            check_convert_regressions, check_number_to_buffer);

/*----------------------------------------------------------------------------*/
