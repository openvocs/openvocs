/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_crypto_util_test.c
        @author         Markus Töpfer
        @date           2026-12-16

        ------------------------------------------------------------------------
*/
#include "ov_crypto_util.c"
#include <ov_test/testrun.h>

#include <fcntl.h>
#include <stdio.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

int test_ov_crypto_random_and_cleanse(void) {

    uint8_t a[32] = {0};
    uint8_t b[32] = {0};

    testrun(!ov_crypto_random_bytes(NULL, sizeof(a)));
    testrun(!ov_crypto_random_bytes(a, 0));

    testrun(ov_crypto_random_bytes(a, sizeof(a)));
    testrun(ov_crypto_random_bytes(b, sizeof(b)));
    testrun(!ov_crypto_memcmp(a, b, sizeof(a)));
    testrun(ov_crypto_memcmp(a, a, sizeof(a)));
    testrun(!ov_crypto_memcmp(NULL, b, sizeof(a)));
    testrun(!ov_crypto_memcmp(a, NULL, sizeof(a)));

    ov_crypto_cleanse(a, sizeof(a));
    ov_crypto_cleanse(NULL, 10);
    ov_crypto_cleanse(b, 0);

    uint8_t zeros[32] = {0};
    testrun(ov_crypto_memcmp(a, zeros, sizeof(a)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_crypto_hash(void) {

    // Known SHA-256("abc") = ba7816bf8f01cfea414140de5dae2223...
    static const uint8_t expected_sha256[OV_CRYPTO_SHA256_SIZE] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40,
        0xde, 0x5d, 0xae, 0x22, 0x23, 0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17,
        0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};

    // Known MD5("abc") = 900150983cd24fb0d6963f7d28e17f72
    static const uint8_t expected_md5[OV_CRYPTO_MD5_SIZE] = {
        0x90, 0x01, 0x50, 0x98, 0x3c, 0xd2, 0x4f, 0xb0,
        0xd6, 0x96, 0x3f, 0x7d, 0x28, 0xe1, 0x7f, 0x72};

    uint8_t out[OV_CRYPTO_MAX_DIGEST_SIZE] = {0};
    size_t len = sizeof(out);

    testrun(ov_crypto_hash(OV_CRYPTO_HASH_SHA256, (const uint8_t *)"abc", 3,
                           out, &len));
    testrun(OV_CRYPTO_SHA256_SIZE == len);
    testrun(0 == memcmp(out, expected_sha256, OV_CRYPTO_SHA256_SIZE));

    len = sizeof(out);
    testrun(ov_crypto_hash(OV_CRYPTO_HASH_MD5, (const uint8_t *)"abc", 3, out,
                           &len));
    testrun(OV_CRYPTO_MD5_SIZE == len);
    testrun(0 == memcmp(out, expected_md5, OV_CRYPTO_MD5_SIZE));

    // Empty input with NULL data pointer
    len = sizeof(out);
    testrun(ov_crypto_hash(OV_CRYPTO_HASH_SHA256, NULL, 0, out, &len));
    testrun(OV_CRYPTO_SHA256_SIZE == len);

    // Invalid cases
    len = 4;
    testrun(!ov_crypto_hash(OV_CRYPTO_HASH_SHA256, (const uint8_t *)"abc", 3,
                            out, &len));
    len = sizeof(out);
    testrun(!ov_crypto_hash(OV_CRYPTO_HASH_UNSPEC, (const uint8_t *)"abc", 3,
                            out, &len));
    testrun(!ov_crypto_hash(OV_CRYPTO_HASH_SHA256, NULL, 3, out, &len));
    testrun(!ov_crypto_hash(OV_CRYPTO_HASH_SHA256, (const uint8_t *)"abc", 3,
                            NULL, &len));
    testrun(!ov_crypto_hash(OV_CRYPTO_HASH_SHA256, (const uint8_t *)"abc", 3,
                            out, NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_crypto_hash_fd(void) {

    static const uint8_t expected_sha256[OV_CRYPTO_SHA256_SIZE] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40,
        0xde, 0x5d, 0xae, 0x22, 0x23, 0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17,
        0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};

    char tmpl[] = "/tmp/ov_crypto_hash_fd_XXXXXX";
    int fd = mkstemp(tmpl);
    testrun(0 <= fd);
    unlink(tmpl);

    testrun(3 == write(fd, "abc", 3));
    testrun(0 == lseek(fd, 0, SEEK_SET));

    uint8_t out[OV_CRYPTO_MAX_DIGEST_SIZE] = {0};
    size_t len = sizeof(out);
    uint64_t bytes = 0;

    testrun(ov_crypto_hash_fd(OV_CRYPTO_HASH_SHA256, fd, out, &len, &bytes));
    testrun(OV_CRYPTO_SHA256_SIZE == len);
    testrun(3 == bytes);
    testrun(0 == memcmp(out, expected_sha256, OV_CRYPTO_SHA256_SIZE));

    // Invalid fd / small buffer
    len = 4;
    testrun(!ov_crypto_hash_fd(OV_CRYPTO_HASH_SHA256, fd, out, &len, NULL));
    len = sizeof(out);
    testrun(!ov_crypto_hash_fd(OV_CRYPTO_HASH_SHA256, -1, out, &len, NULL));

    close(fd);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_crypto_hmac(void) {

    // RFC 4231 Test Case 2: HMAC-SHA-256("Jefe", "what do ya want for nothing?")
    static const uint8_t expected[OV_CRYPTO_SHA256_SIZE] = {
        0x5b, 0xdc, 0xc1, 0x46, 0xbf, 0x60, 0x75, 0x4e, 0x6a, 0x04, 0x24,
        0x26, 0x08, 0x95, 0x75, 0xc7, 0x5a, 0x00, 0x3f, 0x08, 0x9d, 0x27,
        0x39, 0x83, 0x9d, 0xec, 0x58, 0xb9, 0x64, 0xec, 0x38, 0x43};

    const char *key = "Jefe";
    const char *msg = "what do ya want for nothing?";

    uint8_t out[OV_CRYPTO_MAX_DIGEST_SIZE] = {0};
    size_t len = sizeof(out);

    testrun(ov_crypto_hmac(OV_CRYPTO_HASH_SHA256, (const uint8_t *)msg,
                           strlen(msg), key, strlen(key), out, &len));
    testrun(OV_CRYPTO_SHA256_SIZE == len);
    testrun(0 == memcmp(out, expected, OV_CRYPTO_SHA256_SIZE));

    len = 4;
    testrun(!ov_crypto_hmac(OV_CRYPTO_HASH_SHA256, (const uint8_t *)msg,
                            strlen(msg), key, strlen(key), out, &len));
    len = sizeof(out);
    testrun(!ov_crypto_hmac(OV_CRYPTO_HASH_UNSPEC, (const uint8_t *)msg,
                            strlen(msg), key, strlen(key), out, &len));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_crypto_default_ca(void) {

    const char *file = ov_crypto_default_ca_file();
    const char *dir = ov_crypto_default_ca_dir();
    testrun(file && (0 < strlen(file)));
    testrun(dir && (0 < strlen(dir)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_crypto_random_and_cleanse);
    testrun_test(test_ov_crypto_hash);
    testrun_test(test_ov_crypto_hash_fd);
    testrun_test(test_ov_crypto_hmac);
    testrun_test(test_ov_crypto_default_ca);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
