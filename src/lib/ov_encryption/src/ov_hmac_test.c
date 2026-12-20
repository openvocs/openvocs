/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_hmac_test.c
        @author         Markus Toepfer

        @date           2019-03-08

        @ingroup        ov_hmac

        @brief          Unit tests of


        ------------------------------------------------------------------------
*/
#include "ov_hmac.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

static bool from_hex(const char *hex, uint8_t *out, size_t size) {

    if (strlen(hex) != 2 * size)
        return false;

    for (size_t i = 0; i < size; i++) {

        unsigned int byte = 0;
        if (1 != sscanf(hex + 2 * i, "%2x", &byte))
            return false;
        out[i] = (uint8_t)byte;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool check(ov_hash_function type, const uint8_t *data, size_t size,
                  const uint8_t *key, size_t key_len, const char *expect_hex) {

    uint8_t expect[EVP_MAX_MD_SIZE] = {0};
    uint8_t result[EVP_MAX_MD_SIZE] = {0};

    size_t expect_len = strlen(expect_hex) / 2;
    size_t len = sizeof(result);

    if (!from_hex(expect_hex, expect, expect_len))
        return false;

    if (!ov_hmac(type, data, size, key, key_len, result, &len))
        return false;

    return (len == expect_len) && (0 == memcmp(expect, result, len));
}

/*----------------------------------------------------------------------------*/

int test_ov_hmac(void) {

    uint8_t key[131] = {0};
    uint8_t data[50] = {0};

    /* RFC 2202 (MD5, SHA-1) and RFC 4231 (SHA-2), test case 1:
     * key 0x0b, data "Hi There" */

    const uint8_t *hi = (const uint8_t *)"Hi There";

    memset(key, 0x0b, 20);

    testrun(check(OV_HASH_SHA1, hi, 8, key, 20,
                  "b617318655057264e28bc0b6fb378c8ef146be00"));

    testrun(check(OV_HASH_SHA224, hi, 8, key, 20,
                  "896fb1128abbdf196832107cd49df33f"
                  "47b4b1169912ba4f53684b22"));

    testrun(check(OV_HASH_SHA256, hi, 8, key, 20,
                  "b0344c61d8db38535ca8afceaf0bf12b"
                  "881dc200c9833da726e9376c2e32cff7"));

    testrun(check(OV_HASH_SHA384, hi, 8, key, 20,
                  "afd03944d84895626b0825f4ab46907f"
                  "15f9dadbe4101ec682aa034c7cebc59c"
                  "faea9ea9076ede7f4af152e8b2fa9cb6"));

    testrun(check(OV_HASH_SHA512, hi, 8, key, 20,
                  "87aa7cdea5ef619d4ff0b4241a1d6cb0"
                  "2379f4e2ce4ec2787ad0b30545e17cde"
                  "daa833b7d6b8a702038b274eaea3f4e4"
                  "be9d914eeb61f1702e696c203a126854"));

    memset(key, 0x0b, 16);

    testrun(
        check(OV_HASH_MD5, hi, 8, key, 16, "9294727a3638bb1c13f48ef8158bfc9d"));

    /* Test case 2: key "Jefe", data "what do ya want for nothing?" */

    const uint8_t *what = (const uint8_t *)"what do ya want for nothing?";
    const uint8_t *jefe = (const uint8_t *)"Jefe";

    testrun(check(OV_HASH_SHA1, what, 28, jefe, 4,
                  "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79"));

    testrun(check(OV_HASH_SHA256, what, 28, jefe, 4,
                  "5bdcc146bf60754e6a042426089575c7"
                  "5a003f089d2739839dec58b964ec3843"));

    /* Test case 3: key 0xaa, 50 bytes 0xdd. Neither key nor data are
     * strings. */

    memset(key, 0xaa, 20);
    memset(data, 0xdd, 50);

    testrun(check(OV_HASH_SHA256, data, 50, key, 20,
                  "773ea91e36800e46854db8ebd09181a7"
                  "2959098b3ef8c122d9635514ced565fe"));

    /* RFC 4231 test case 6: a key which is longer than a block */

    memset(key, 0xaa, 131);

    const uint8_t *larger =
        (const uint8_t
             *)"Test Using Larger Than Block-Size Key - Hash Key First";

    testrun(check(OV_HASH_SHA256, larger, 54, key, 131,
                  "60e431591ee0b67f0d8a26aacbf5b77f"
                  "8e0bc6213728c5140546040f0ee37f54"));

    // 0 bytes within key and data count
    uint8_t zero_key[4] = {'k', 0, 'e', 'y'};
    uint8_t zero_data[4] = {'d', 0, 't', 'a'};
    uint8_t one[OV_SHA256_SIZE] = {0};
    uint8_t two[OV_SHA256_SIZE] = {0};
    size_t len = sizeof(one);

    testrun(ov_hmac(OV_HASH_SHA256, zero_data, 4, zero_key, 4, one, &len));
    testrun(OV_SHA256_SIZE == len);

    zero_data[3] = 'x';
    testrun(ov_hmac(OV_HASH_SHA256, zero_data, 4, zero_key, 4, two, &len));
    testrun(0 != memcmp(one, two, sizeof(one)));

    zero_data[3] = 'a';
    zero_key[3] = 'x';
    testrun(ov_hmac(OV_HASH_SHA256, zero_data, 4, zero_key, 4, two, &len));
    testrun(0 != memcmp(one, two, sizeof(one)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_result_length(void) {

    const uint8_t *data = (const uint8_t *)"data";
    const uint8_t *key = (const uint8_t *)"key";

    uint8_t result[OV_SHA512_SIZE + 8] = {0};
    size_t len = sizeof(result);

    testrun(!ov_hmac(OV_HASH_SHA256, NULL, 4, key, 3, result, &len));
    testrun(!ov_hmac(OV_HASH_SHA256, data, 4, NULL, 3, result, &len));
    testrun(!ov_hmac(OV_HASH_SHA256, data, 4, key, 3, NULL, &len));
    testrun(!ov_hmac(OV_HASH_SHA256, data, 4, key, 3, result, NULL));
    testrun(!ov_hmac(OV_HASH_UNSPEC, data, 4, key, 3, result, &len));
    testrun(sizeof(result) == len);

    /* The length is the size of the result going in: nothing is written
     * beyond it. It used to be ignored. */

    memset(result, 0x55, sizeof(result));

    len = 4;
    testrun(!ov_hmac(OV_HASH_SHA512, data, 4, key, 3, result, &len));
    testrun(4 == len);

    len = OV_SHA512_SIZE - 1;
    testrun(!ov_hmac(OV_HASH_SHA512, data, 4, key, 3, result, &len));

    len = 0;
    testrun(!ov_hmac(OV_HASH_SHA1, data, 4, key, 3, result, &len));

    for (size_t i = 0; i < sizeof(result); i++) {
        testrun(0x55 == result[i]);
    }

    // exactly as big as needed
    len = OV_SHA512_SIZE;
    testrun(ov_hmac(OV_HASH_SHA512, data, 4, key, 3, result, &len));
    testrun(OV_SHA512_SIZE == len);

    for (size_t i = OV_SHA512_SIZE; i < sizeof(result); i++) {
        testrun(0x55 == result[i]);
    }

    /* The whole length is set, not half of it: it was written as
     * unsigned int. */

    len = SIZE_MAX;
    testrun(ov_hmac(OV_HASH_SHA256, data, 4, key, 3, result, &len));
    testrun(OV_SHA256_SIZE == len);

    len = sizeof(result);
    testrun(ov_hmac(OV_HASH_SHA1, data, 4, key, 3, result, &len));
    testrun(OV_SHA1_SIZE == len);

    // no data is data too
    len = sizeof(result);
    testrun(ov_hmac(OV_HASH_SHA256, data, 0, key, 3, result, &len));
    testrun(OV_SHA256_SIZE == len);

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

int check_key_length(void) {

    /* The length of the key is an int for openssl: a longer one was
     * some other (negative) length. */

    const uint8_t data[] = "data";
    const uint8_t key[] = "key";

    uint8_t result[OV_SHA512_SIZE] = {0};
    uint8_t zero[OV_SHA512_SIZE] = {0};
    size_t length = sizeof(result);

    testrun(!ov_hmac(OV_HASH_SHA256, data, 4, key, (size_t)INT_MAX + 1, result,
                     &length));
    testrun(sizeof(result) == length);
    testrun(0 == memcmp(result, zero, sizeof(result)));

    testrun(!ov_hmac(OV_HASH_SHA256, data, 4, key, SIZE_MAX, result, &length));
    testrun(sizeof(result) == length);

    // no hash
    testrun(!ov_hmac(OV_HASH_UNSPEC, data, 4, key, 3, result, &length));
    testrun(sizeof(result) == length);
    testrun(0 == memcmp(result, zero, sizeof(result)));

    testrun(ov_hmac(OV_HASH_SHA256, data, 4, key, 3, result, &length));
    testrun(OV_SHA256_SIZE == length);

    // RFC 2104 with SHA-256, key "key", data "data"
    const uint8_t expect[] = {0x50, 0x31, 0xfe, 0x3d, 0x98, 0x9c, 0x6d, 0x15,
                              0x37, 0xa0, 0x13, 0xfa, 0x6e, 0x73, 0x9d, 0xa2,
                              0x34, 0x63, 0xfd, 0xae, 0xc3, 0xb7, 0x01, 0x37,
                              0xd8, 0x28, 0xe3, 0x6a, 0xce, 0x22, 0x1b, 0xd0};
    testrun(0 == memcmp(result, expect, sizeof(expect)));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER (extended)
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_hmac);
    testrun_test(check_result_length);
    testrun_test(check_key_length);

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
