/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_password_test.c
        @author         Markus Töpfer

        @date           2021-02-20


        ------------------------------------------------------------------------
*/
#include <openssl/evp.h>
#include <openssl/kdf.h>

/* What is derived: iterations of PBKDF2 and N of scrypt, summed up */
static uint64_t derived_pbkdf2 = 0;
static uint64_t derived_scrypt = 0;
static size_t derivations = 0;

static int counted_pbkdf2(const char *pass, int pass_len,
                          const unsigned char *salt, int salt_len, int iter,
                          const EVP_MD *digest, int len, unsigned char *out) {

    derived_pbkdf2 += (uint64_t)iter;
    derivations++;
    return PKCS5_PBKDF2_HMAC(pass, pass_len, salt, salt_len, iter, digest, len,
                             out);
}

static int counted_scrypt_n(EVP_PKEY_CTX *ctx, uint64_t n) {

    derived_scrypt += n;
    derivations++;
    return EVP_PKEY_CTX_set_scrypt_N(ctx, n);
}

#define PKCS5_PBKDF2_HMAC counted_pbkdf2
#define EVP_PKEY_CTX_set_scrypt_N counted_scrypt_n
#include "ov_password.c"
#undef PKCS5_PBKDF2_HMAC
#undef EVP_PKEY_CTX_set_scrypt_N

#include <ov_test/testrun.h>

#include <ov_base/ov_dump.h>
#include <ov_base/ov_time.h>

/*----------------------------------------------------------------------------*/

static bool
ov_password_hash_scrypt(uint8_t *out, size_t *len, const char *pass,
                             const char *salt,
                             ov_password_hash_parameter params) {

    if (!out || !len || !pass || !salt)
        return false;

    return hash_scrypt(out, len, pass, (const uint8_t *)salt, strlen(salt),
                       params);
}

/*----------------------------------------------------------------------------*/

static bool
ov_password_hash_pdkdf2(uint8_t *out, size_t *len, const char *pass,
                             const char *salt,
                             ov_password_hash_parameter params) {

    if (!out || !len || !pass || !salt)
        return false;

    return hash_pdkdf2(out, *len, pass, (const uint8_t *)salt, strlen(salt),
                       params);
}

/*----------------------------------------------------------------------------*/

static ov_password_hash_parameter
ov_password_params_from_value(const ov_value *input) {

    ov_password_hash_parameter params = {0};

    if (!params_from_value(input, &params))
        return (ov_password_hash_parameter){0};

    return params;
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_password_hash_scrypt(void) {

    /* using the example of openssl
     * https://www.openssl.org/docs/man1.1.1/man7/scrypt.html */

    const unsigned char expected[64] = {
        0xfd, 0xba, 0xbe, 0x1c, 0x9d, 0x34, 0x72, 0x00, 0x78, 0x56, 0xe7,
        0x19, 0x0d, 0x01, 0xe9, 0xfe, 0x7c, 0x6a, 0xd7, 0xcb, 0xc8, 0x23,
        0x78, 0x30, 0xe7, 0x73, 0x76, 0x63, 0x4b, 0x37, 0x31, 0x62, 0x2e,
        0xaf, 0x30, 0xd9, 0x2e, 0x22, 0xa3, 0x88, 0x6f, 0xf1, 0x09, 0x27,
        0x9d, 0x98, 0x30, 0xda, 0xc7, 0x27, 0xaf, 0xb9, 0x4a, 0x83, 0xee,
        0x6d, 0x83, 0x60, 0xcb, 0xdf, 0xa2, 0xcc, 0x06, 0x40};

    size_t size = 1024;
    char buffer[size];
    memset(buffer, 0, size);

    uint8_t *out = (uint8_t *)buffer;
    size_t len = 64;

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(ov_password_hash_scrypt(out, &len, "password", "NaCl",
                                    (ov_password_hash_parameter){0}));
    uint64_t end = ov_time_get_current_time_usecs();

    testrun(len == 64);
    testrun(0 == memcmp(out, expected, 64));
    fprintf(stdout, "HASH time %" PRIu64 " usec\n", end - start);
    // ov_dump_binary_as_hex(stdout, out, len);
    fprintf(stdout, "\n");

    // double all defaults
    start = ov_time_get_current_time_usecs();
    memset(buffer, 0, size);
    testrun(ov_password_hash_scrypt(
        out, &len, "password", "NaCl",
        (ov_password_hash_parameter){
            .workfactor = 2048, .blocksize = 16, .parallel = 32}));
    end = ov_time_get_current_time_usecs();
    fprintf(stdout, "HASH time %" PRIu64 " usec\n", end - start);
    // ov_dump_binary_as_hex(stdout, out, len);
    testrun(0 != memcmp(out, expected, 64));
    fprintf(stdout, "\n");

    // double all defaults and len
    len = 128;
    start = ov_time_get_current_time_usecs();
    memset(buffer, 0, size);
    testrun(ov_password_hash_scrypt(
        out, &len, "password", "NaCl",
        (ov_password_hash_parameter){
            .workfactor = 2048, .blocksize = 16, .parallel = 32}));
    end = ov_time_get_current_time_usecs();
    fprintf(stdout, "HASH time %" PRIu64 " usec\n", end - start);
    // ov_dump_binary_as_hex(stdout, out, len);
    testrun(0 != memcmp(out, expected, 64));
    fprintf(stdout, "\n");

    // check with small parameter
    len = 64;
    start = ov_time_get_current_time_usecs();
    memset(buffer, 0, size);
    testrun(ov_password_hash_scrypt(
        out, &len, "password", "NaCl",
        (ov_password_hash_parameter){
            .workfactor = 1024, .blocksize = 8, .parallel = 1}));
    end = ov_time_get_current_time_usecs();
    fprintf(stdout, "HASH time %" PRIu64 " usec\n", end - start);
    // ov_dump_binary_as_hex(stdout, out, len);
    testrun(0 != memcmp(out, expected, 64));
    fprintf(stdout, "\n");

    // check with tiny parameter
    len = 64;
    start = ov_time_get_current_time_usecs();
    memset(buffer, 0, size);
    testrun(ov_password_hash_scrypt(
        out, &len, "password", "NaCl",
        (ov_password_hash_parameter){
            .workfactor = 2, .blocksize = 2, .parallel = 1}));
    end = ov_time_get_current_time_usecs();
    fprintf(stdout, "HASH time %" PRIu64 " usec\n", end - start);
    // ov_dump_binary_as_hex(stdout, out, len);
    testrun(0 != memcmp(out, expected, 64));
    fprintf(stdout, "\n");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_password_hash_pdkdf2(void) {

    size_t size = 1024;
    char buffer[size];
    memset(buffer, 0, size);

    uint8_t *out = (uint8_t *)buffer;
    size_t len = 64;

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(ov_password_hash_pdkdf2(out, &len, "password", "NaCl",
                                    (ov_password_hash_parameter){0}));
    uint64_t end = ov_time_get_current_time_usecs();

    fprintf(stdout, "HASH time %" PRIu64 " usec\n", end - start);
    // ov_dump_binary_as_hex(stdout, out, len);
    fprintf(stdout, "\n");

    start = ov_time_get_current_time_usecs();
    testrun(
        ov_password_hash_pdkdf2(out, &len, "password", "NaCl",
                                (ov_password_hash_parameter){.workfactor = 1}));
    end = ov_time_get_current_time_usecs();

    fprintf(stdout, "HASH time %" PRIu64 " usec\n", end - start);
    // ov_dump_binary_as_hex(stdout, out, len);
    fprintf(stdout, "\n");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_password_params_from_value(void) {

    ov_password_hash_parameter params = {0};

    params = ov_password_params_from_value(NULL);
    testrun(0 == params.workfactor);
    testrun(0 == params.blocksize);
    testrun(0 == params.parallel);

    ov_value *object = ov_value_object();
    params = ov_password_params_from_value(object);
    testrun(0 == params.workfactor);
    testrun(0 == params.blocksize);
    testrun(0 == params.parallel);

    ov_value *val = ov_value_number(1);
    testrun(ov_value_object_set(object, OV_AUTH_KEY_WORKFACTOR, val));
    val = ov_value_number(2);
    testrun(ov_value_object_set(object, OV_AUTH_KEY_BLOCKSIZE, val));
    val = ov_value_number(3);
    testrun(ov_value_object_set(object, OV_AUTH_KEY_PARALLEL, val));

    params = ov_password_params_from_value(object);
    testrun(1 == params.workfactor);
    testrun(2 == params.blocksize);
    testrun(3 == params.parallel);

    testrun(NULL == ov_value_free(object));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_password_params_to_value(void) {

    ov_password_hash_parameter params = {0};

    ov_value *val = ov_password_params_to_value(params);
    testrun(val);
    testrun(ov_value_object_get(val, OV_AUTH_KEY_WORKFACTOR));
    testrun(ov_value_object_get(val, OV_AUTH_KEY_BLOCKSIZE));
    testrun(ov_value_object_get(val, OV_AUTH_KEY_PARALLEL));
    testrun(0 == ov_value_get_number(
                     ov_value_object_get(val, OV_AUTH_KEY_WORKFACTOR)));
    testrun(0 ==
            ov_value_get_number(ov_value_object_get(val, OV_AUTH_KEY_BLOCKSIZE)));
    testrun(0 ==
            ov_value_get_number(ov_value_object_get(val, OV_AUTH_KEY_PARALLEL)));
    val = ov_value_free(val);

    params.workfactor = 1;
    params.blocksize = 2;
    params.parallel = 3;
    val = ov_password_params_to_value(params);
    testrun(val);
    testrun(ov_value_object_get(val, OV_AUTH_KEY_WORKFACTOR));
    testrun(ov_value_object_get(val, OV_AUTH_KEY_BLOCKSIZE));
    testrun(ov_value_object_get(val, OV_AUTH_KEY_PARALLEL));
    testrun(1 == ov_value_get_number(
                     ov_value_object_get(val, OV_AUTH_KEY_WORKFACTOR)));
    testrun(2 ==
            ov_value_get_number(ov_value_object_get(val, OV_AUTH_KEY_BLOCKSIZE)));
    testrun(3 ==
            ov_value_get_number(ov_value_object_get(val, OV_AUTH_KEY_PARALLEL)));
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_password_is_valid(void) {

    const char *pass = "password";
    const char *salt = "NaCl";

    /* prepare valid input */

    uint8_t buffer[64] = {0};
    size_t len = 64;
    testrun(ov_password_hash_pdkdf2(buffer, &len, pass, salt,
                                    (ov_password_hash_parameter){0}));

    uint8_t *base64_hash_buffer = NULL;
    size_t base64_hash_buffer_length = 0;
    testrun(ov_base64_encode(buffer, len, &base64_hash_buffer,
                             &base64_hash_buffer_length));

    uint8_t *base64_salt_buffer = NULL;
    size_t base64_salt_buffer_length = 0;
    testrun(ov_base64_encode((uint8_t *)salt, strlen(salt), &base64_salt_buffer,
                             &base64_salt_buffer_length));

    ov_value *json = ov_value_object();
    ov_value *val = ov_value_string((char *)base64_salt_buffer);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_SALT, val));
    val = ov_value_string((char *)base64_hash_buffer);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_HASH, val));

    testrun(!ov_password_is_valid(NULL, NULL));
    testrun(!ov_password_is_valid(pass, NULL));
    testrun(!ov_password_is_valid(NULL, json));

    char *s = ov_value_json_encode(json);
    fprintf(stdout, "%s\n", s);
    s = ov_data_pointer_free(s);

    testrun(ov_password_is_valid(pass, json));

    // check missing input
    testrun(ov_value_object_del(json, OV_AUTH_KEY_HASH));
    testrun(!ov_password_is_valid(pass, json));

    val = ov_value_string((char *)base64_hash_buffer);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_HASH, val));
    testrun(ov_value_object_del(json, OV_AUTH_KEY_SALT));
    testrun(!ov_password_is_valid(pass, json));

    val = ov_value_string((char *)base64_salt_buffer);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_SALT, val));
    testrun(ov_password_is_valid(pass, json));

    // the hash was created without any params,
    // which means IMPL_WORKFACTOR_DEFAULT was uses as iteration
    // check with a different iteration size
    /*
        for (size_t i = 1; i < 2048; i++){

            val = ov_value_number( i);
            testrun(ov_value_object_set(json, OV_AUTH_KEY_WORKFACTOR, val));
            if (i == IMPL_WORKFACTOR_DEFAULT){
                testrun(ov_password_is_valid(pass, json));
            } else {
                testrun(!ov_password_is_valid(pass, json));
            }
        }

        val = ov_value_number( IMPL_WORKFACTOR_DEFAULT);
        testrun(ov_value_object_set(json, OV_AUTH_KEY_WORKFACTOR, val));
        testrun(ov_password_is_valid(pass, json));
    */
    // set some parallel to force to use scrypt instead of pdkdf2
    val = ov_value_number(1);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_PARALLEL, val));
    testrun(!ov_password_is_valid(pass, json));
    testrun(ov_value_object_del(json, OV_AUTH_KEY_PARALLEL));
    testrun(ov_password_is_valid(pass, json));

    // set some blocksize to force to use srcypt instead of pkdf2
    val = ov_value_number(1);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_BLOCKSIZE, val));
    testrun(!ov_password_is_valid(pass, json));
    testrun(ov_value_object_del(json, OV_AUTH_KEY_BLOCKSIZE));
    testrun(ov_password_is_valid(pass, json));

    // check different password
    testrun(!ov_password_is_valid("abcd", json));
    // check case sensitive password
    testrun(!ov_password_is_valid("Password", json));

    json = ov_value_free(json);

    // check scrypt

    memset(buffer, 0, 64);
    testrun(ov_password_hash_scrypt(buffer, &len, pass, salt,
                                    (ov_password_hash_parameter){0}));

    base64_hash_buffer = ov_data_pointer_free(base64_hash_buffer);
    testrun(ov_base64_encode(buffer, len, &base64_hash_buffer,
                             &base64_hash_buffer_length));

    json = ov_value_object();
    val = ov_value_string((char *)base64_salt_buffer);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_SALT, val));
    val = ov_value_string((char *)base64_hash_buffer);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_HASH, val));

    testrun(!ov_password_is_valid(pass, json));

    // set correct params for scrypt
    val = ov_value_number(IMPL_BLOCKSIZE_DEFAULT);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_BLOCKSIZE, val));
    val = ov_value_number(IMPL_WORKFACTOR_DEFAULT);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_WORKFACTOR, val));
    val = ov_value_number(IMPL_PARALLEL_DEFAULT);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_PARALLEL, val));

    testrun(ov_password_is_valid(pass, json));

    // wrong blocksize
    val = ov_value_number(1);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_BLOCKSIZE, val));
    testrun(!ov_password_is_valid(pass, json));
    val = ov_value_number(IMPL_BLOCKSIZE_DEFAULT);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_BLOCKSIZE, val));
    testrun(ov_password_is_valid(pass, json));

    // wrong parallel
    val = ov_value_number(1);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_PARALLEL, val));
    testrun(!ov_password_is_valid(pass, json));
    val = ov_value_number(IMPL_PARALLEL_DEFAULT);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_PARALLEL, val));
    testrun(ov_password_is_valid(pass, json));

    // wrong workfactor
    val = ov_value_number(1);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_WORKFACTOR, val));
    testrun(!ov_password_is_valid(pass, json));
    val = ov_value_number(IMPL_WORKFACTOR_DEFAULT);
    testrun(ov_value_object_set(json, OV_AUTH_KEY_WORKFACTOR, val));
    testrun(ov_password_is_valid(pass, json));

    // check different password
    testrun(!ov_password_is_valid("abcd", json));
    // check case sensitive password
    testrun(!ov_password_is_valid("Password", json));

    base64_hash_buffer = ov_data_pointer_free(base64_hash_buffer);
    base64_salt_buffer = ov_data_pointer_free(base64_salt_buffer);
    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_password_hash(void) {

    const char *pass = "password";
    char *str = NULL;

    testrun(!ov_password_hash(NULL, (ov_password_hash_parameter){0}, 0));

    ov_value *out =
        ov_password_hash(pass, (ov_password_hash_parameter){0}, 0);

    testrun(out);
    str = ov_value_json_encode(out);
    fprintf(stdout, "%s\n", str);
    str = ov_data_pointer_free(str);
    // the workfactor used is part of the record
    testrun(3 == ov_value_object_count(out));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_SALT));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_HASH));
    testrun(IMPL_PBKDF2_ITERATIONS_DEFAULT ==
            ov_value_get_number(
                ov_value_object_get(out, OV_AUTH_KEY_WORKFACTOR)));
    testrun(600000 <= IMPL_PBKDF2_ITERATIONS_DEFAULT);
    testrun(ov_password_is_valid(pass, out));
    out = ov_value_free(out);

    // set explicit length
    out = ov_password_hash(pass, (ov_password_hash_parameter){0}, 16);

    testrun(out);
    str = ov_value_json_encode(out);
    fprintf(stdout, "%s\n", str);
    str = ov_data_pointer_free(str);
    // the workfactor used is part of the record
    testrun(3 == ov_value_object_count(out));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_SALT));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_HASH));
    testrun(IMPL_PBKDF2_ITERATIONS_DEFAULT ==
            ov_value_get_number(
                ov_value_object_get(out, OV_AUTH_KEY_WORKFACTOR)));
    testrun(600000 <= IMPL_PBKDF2_ITERATIONS_DEFAULT);
    testrun(ov_password_is_valid(pass, out));
    out = ov_value_free(out);

    // set explicit length and iteration
    out = ov_password_hash(pass,
                           (ov_password_hash_parameter){.workfactor = 2048}, 0);

    testrun(out);
    str = ov_value_json_encode(out);
    fprintf(stdout, "%s\n", str);
    str = ov_data_pointer_free(str);
    testrun(3 == ov_value_object_count(out));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_SALT));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_HASH));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_WORKFACTOR));
    testrun(2048 == ov_value_get_number(
                        ov_value_object_get(out, OV_AUTH_KEY_WORKFACTOR)));
    testrun(ov_password_is_valid(pass, out));
    out = ov_value_free(out);

    // set explicit blocksize
    out = ov_password_hash(pass, (ov_password_hash_parameter){.blocksize = 16},
                           0);

    testrun(out);
    str = ov_value_json_encode(out);
    fprintf(stdout, "%s\n", str);
    str = ov_data_pointer_free(str);
    testrun(4 == ov_value_object_count(out));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_SALT));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_HASH));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_BLOCKSIZE));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_WORKFACTOR));
    testrun(16 ==
            ov_value_get_number(ov_value_object_get(out, OV_AUTH_KEY_BLOCKSIZE)));
    testrun(ov_password_is_valid(pass, out));
    out = ov_value_free(out);

    // set explicit parallel
    out =
        ov_password_hash(pass, (ov_password_hash_parameter){.parallel = 16}, 0);

    testrun(out);
    str = ov_value_json_encode(out);
    fprintf(stdout, "%s\n", str);
    str = ov_data_pointer_free(str);
    testrun(4 == ov_value_object_count(out));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_SALT));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_HASH));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_PARALLEL));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_WORKFACTOR));
    testrun(16 ==
            ov_value_get_number(ov_value_object_get(out, OV_AUTH_KEY_PARALLEL)));
    testrun(ov_password_is_valid(pass, out));
    out = ov_value_free(out);

    // set all
    out =
        ov_password_hash(pass,
                         (ov_password_hash_parameter){
                             .parallel = 2, .blocksize = 4, .workfactor = 1024},
                         128);

    testrun(out);
    str = ov_value_json_encode(out);
    fprintf(stdout, "%s\n", str);
    str = ov_data_pointer_free(str);
    testrun(5 == ov_value_object_count(out));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_SALT));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_HASH));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_WORKFACTOR));
    testrun(1024 == ov_value_get_number(
                        ov_value_object_get(out, OV_AUTH_KEY_WORKFACTOR)));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_PARALLEL));
    testrun(2 ==
            ov_value_get_number(ov_value_object_get(out, OV_AUTH_KEY_PARALLEL)));
    testrun(ov_value_object_get(out, OV_AUTH_KEY_BLOCKSIZE));
    testrun(4 ==
            ov_value_get_number(ov_value_object_get(out, OV_AUTH_KEY_BLOCKSIZE)));
    testrun(ov_password_is_valid(pass, out));
    out = ov_value_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *record_create(const uint8_t *hash, size_t hash_len,
                                    const uint8_t *salt, size_t salt_len) {

    uint8_t *b64 = NULL;
    size_t b64_len = 0;

    ov_value *out = ov_value_object();

    if (!ov_base64_encode(hash, hash_len, &b64, &b64_len))
        return ov_value_free(out);

    ov_value_object_set(out, OV_AUTH_KEY_HASH, ov_value_string((char *)b64));
    b64 = ov_data_pointer_free(b64);

    if (!ov_base64_encode(salt, salt_len, &b64, &b64_len))
        return ov_value_free(out);

    ov_value_object_set(out, OV_AUTH_KEY_SALT, ov_value_string((char *)b64));
    b64 = ov_data_pointer_free(b64);

    return out;
}

/*----------------------------------------------------------------------------*/

int check_salt_bytes(void) {

    /* The salt was used as some string: up to the first zero byte of the
     * random bytes, 22% of the salts of 64 bytes were shortened, one of 256
     * was empty. */

    const char *pass = "password";

    const uint8_t salt[] = {'N', 'a', 0, 'C', 'l', 1, 2, 3};

    uint8_t hash_all[64] = {0};
    uint8_t hash_legacy[64] = {0};
    size_t len = 64;

    testrun(hash_pdkdf2(hash_all, 64, pass, salt, sizeof(salt),
                        (ov_password_hash_parameter){0}));

    // what the former versions stored for this salt
    testrun(ov_password_hash_pdkdf2(hash_legacy, &len, pass, (char *)salt,
                                    (ov_password_hash_parameter){0}));

    testrun(0 != memcmp(hash_all, hash_legacy, 64));

    // all bytes of the salt are used
    ov_value *record = record_create(hash_all, 64, salt, sizeof(salt));
    testrun(record);
    testrun(ov_password_is_valid(pass, record));
    testrun(!ov_password_is_valid("passwore", record));
    record = ov_value_free(record);

    // a record of a former version is still valid
    record = record_create(hash_legacy, 64, salt, sizeof(salt));
    testrun(record);
    testrun(ov_password_is_valid(pass, record));
    testrun(!ov_password_is_valid("passwore", record));
    record = ov_value_free(record);

    // same with scrypt
    ov_password_hash_parameter params = {.parallel = 1};
    len = 64;
    testrun(hash_scrypt(hash_all, &len, pass, salt, sizeof(salt), params));
    testrun(ov_password_hash_scrypt(hash_legacy, &len, pass, (char *)salt,
                                    params));
    testrun(0 != memcmp(hash_all, hash_legacy, 64));

    record = record_create(hash_all, 64, salt, sizeof(salt));
    ov_value_object_set(record, OV_AUTH_KEY_PARALLEL, ov_value_number(1));
    testrun(ov_password_is_valid(pass, record));
    testrun(!ov_password_is_valid("passwore", record));
    record = ov_value_free(record);

    record = record_create(hash_legacy, 64, salt, sizeof(salt));
    ov_value_object_set(record, OV_AUTH_KEY_PARALLEL, ov_value_number(1));
    testrun(ov_password_is_valid(pass, record));
    testrun(!ov_password_is_valid("passwore", record));
    record = ov_value_free(record);

    // a salt which starts with zero was an empty salt
    const uint8_t zero[] = {0, 'a', 'b', 'c'};
    len = 64;
    testrun(ov_password_hash_pdkdf2(hash_legacy, &len, pass, "",
                                    (ov_password_hash_parameter){0}));
    record = record_create(hash_legacy, 64, zero, sizeof(zero));
    testrun(ov_password_is_valid(pass, record));
    record = ov_value_free(record);

    // new salts are created without zero bytes
    for (size_t i = 0; i < 300; i++) {

        record = ov_password_hash(pass,
                                  (ov_password_hash_parameter){.workfactor = 1},
                                  64);
        testrun(record);

        const char *str =
            ov_value_get_string(ov_value_object_get(record, OV_AUTH_KEY_SALT));
        testrun(str);

        uint8_t *bytes = NULL;
        size_t bytes_len = 0;
        testrun(ov_base64_decode((uint8_t *)str, strlen(str), &bytes,
                                 &bytes_len));
        testrun(64 == bytes_len);
        testrun(NULL == memchr(bytes, 0, bytes_len));
        bytes = ov_data_pointer_free(bytes);

        testrun(ov_password_is_valid(pass, record));
        record = ov_value_free(record);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_needs_rehash(void) {

    const char *pass = "password";
    const uint8_t salt[] = {'N', 'a', 'C', 'l'};
    const ov_password_hash_parameter none = {0};
    const ov_password_hash_parameter scrypt = {
        .workfactor = 1024, .blocksize = 8, .parallel = 1};

    uint8_t hash[64] = {0};

    testrun(hash_pdkdf2(hash, 64, pass, salt, sizeof(salt), none));

    // a record without workfactor is one of 1024 iterations
    ov_value *record = record_create(hash, 64, salt, sizeof(salt));
    testrun(ov_password_is_valid(pass, record));
    testrun(ov_password_needs_rehash(record, none, 0));
    testrun(ov_password_needs_rehash(record, none, 64));
    testrun(!ov_password_needs_rehash(
        record, (ov_password_hash_parameter){.workfactor = 1024}, 64));
    testrun(!ov_password_needs_rehash(
        record, (ov_password_hash_parameter){.workfactor = 1000}, 64));
    testrun(ov_password_needs_rehash(
        record, (ov_password_hash_parameter){.workfactor = 1025}, 64));
    testrun(ov_password_needs_rehash(record, scrypt, 64));
    record = ov_value_free(record);

    // a record with a workfactor of 1 is valid, and to be replaced
    record =
        ov_password_hash(pass, (ov_password_hash_parameter){.workfactor = 1}, 0);
    testrun(ov_password_is_valid(pass, record));
    testrun(ov_password_needs_rehash(record, none, 0));
    testrun(!ov_password_needs_rehash(
        record, (ov_password_hash_parameter){.workfactor = 1}, 0));
    record = ov_value_free(record);

    // a new hash is not replaced by one of the same parameters
    record = ov_password_hash(pass, none, 0);
    testrun(!ov_password_needs_rehash(record, none, 0));
    testrun(!ov_password_needs_rehash(record, none, 64));
    testrun(!ov_password_needs_rehash(record, none, 32));
    testrun(!ov_password_needs_rehash(
        record, (ov_password_hash_parameter){.workfactor = 2048}, 0));
    testrun(ov_password_needs_rehash(
        record, (ov_password_hash_parameter){.workfactor = 600001}, 0));
    testrun(ov_password_needs_rehash(record, none, 65));
    testrun(ov_password_needs_rehash(record, scrypt, 0));
    record = ov_value_free(record);

    for (size_t length = 30; length < 36; length++) {

        record = ov_password_hash(
            pass, (ov_password_hash_parameter){.workfactor = 2}, length);
        testrun(record);
        testrun(!ov_password_needs_rehash(
            record, (ov_password_hash_parameter){.workfactor = 2}, length));
        testrun(ov_password_needs_rehash(
            record, (ov_password_hash_parameter){.workfactor = 2}, 37));
        record = ov_value_free(record);
    }

    // scrypt: each parameter on its own
    record = ov_password_hash(pass, scrypt, 0);
    testrun(ov_password_is_valid(pass, record));
    testrun(!ov_password_needs_rehash(record, scrypt, 0));
    testrun(ov_password_needs_rehash(record, none, 0));
    testrun(ov_password_needs_rehash(
        record,
        (ov_password_hash_parameter){
            .workfactor = 2048, .blocksize = 8, .parallel = 1},
        0));
    testrun(ov_password_needs_rehash(
        record,
        (ov_password_hash_parameter){
            .workfactor = 1024, .blocksize = 16, .parallel = 1},
        0));
    testrun(ov_password_needs_rehash(
        record,
        (ov_password_hash_parameter){
            .workfactor = 1024, .blocksize = 8, .parallel = 2},
        0));
    testrun(!ov_password_needs_rehash(
        record,
        (ov_password_hash_parameter){
            .workfactor = 512, .blocksize = 4, .parallel = 1},
        0));
    record = ov_value_free(record);

    // no record
    testrun(!ov_password_needs_rehash(NULL, none, 0));

    record = ov_value_object();
    testrun(!ov_password_needs_rehash(record, none, 0));
    testrun(ov_value_object_set(record, OV_AUTH_KEY_HASH,
                                ov_value_string("aGFzaA==")));
    testrun(ov_value_object_set(record, OV_AUTH_KEY_WORKFACTOR,
                                ov_value_number(-1)));
    testrun(!ov_password_needs_rehash(record, none, 0));
    record = ov_value_free(record);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_record_limits(void) {

    /* The parameters of a stored record were casted from double to uint16_t
     * without a look at the value, the buffer of the hash was some array at
     * the stack of the length of the stored string. */

    const char *pass = "password";
    const uint8_t salt[] = {'N', 'a', 'C', 'l'};

    uint8_t hash[2048] = {0};

    testrun(hash_pdkdf2(hash, 64, pass, salt, sizeof(salt),
                        (ov_password_hash_parameter){0}));

    ov_value *record = record_create(hash, 64, salt, sizeof(salt));
    testrun(ov_password_is_valid(pass, record));

    // workfactor out of range, 1e30 was taken as 0: the default
    const double invalid[] = {1e30, -5, 1.5, 65536.0 * 65536.0 + 1024,
                              IMPL_PBKDF2_ITERATIONS_MAX + 1.0};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        testrun(ov_value_object_set(record, OV_AUTH_KEY_WORKFACTOR,
                                   ov_value_number(invalid[i])));
        testrun(!ov_password_is_valid(pass, record));

        ov_password_hash_parameter params =
            ov_password_params_from_value(record);
        testrun(0 == params.workfactor);
    }

    testrun(ov_value_object_set(record, OV_AUTH_KEY_WORKFACTOR,
                               ov_value_string("1024")));
    testrun(!ov_password_is_valid(pass, record));

    testrun(ov_value_object_set(record, OV_AUTH_KEY_WORKFACTOR,
                               ov_value_number(1024)));
    testrun(ov_password_is_valid(pass, record));

    // more than 65535 iterations are possible
    testrun(hash_pdkdf2(hash, 64, pass, salt, sizeof(salt),
                        (ov_password_hash_parameter){.workfactor = 70000}));
    record = ov_value_free(record);
    record = record_create(hash, 64, salt, sizeof(salt));
    testrun(ov_value_object_set(record, OV_AUTH_KEY_WORKFACTOR,
                               ov_value_number(70000)));
    testrun(ov_password_is_valid(pass, record));
    testrun(ov_value_object_set(record, OV_AUTH_KEY_WORKFACTOR,
                               ov_value_number(70000 - 65536)));
    testrun(!ov_password_is_valid(pass, record));
    record = ov_value_free(record);

    // scrypt parameter out of range
    record = record_create(hash, 64, salt, sizeof(salt));
    testrun(ov_value_object_set(record, OV_AUTH_KEY_PARALLEL,
                               ov_value_number(-5)));
    testrun(!ov_password_is_valid(pass, record));
    testrun(ov_value_object_set(record, OV_AUTH_KEY_PARALLEL,
                               ov_value_number(1)));
    testrun(ov_value_object_set(record, OV_AUTH_KEY_BLOCKSIZE,
                               ov_value_number(70000)));
    testrun(!ov_password_is_valid(pass, record));
    testrun(ov_value_object_set(record, OV_AUTH_KEY_BLOCKSIZE,
                               ov_value_number(8)));
    // no power of 2
    testrun(ov_value_object_set(record, OV_AUTH_KEY_WORKFACTOR,
                               ov_value_number(1000)));
    testrun(!ov_password_is_valid(pass, record));
    record = ov_value_free(record);

    // empty hash, empty salt
    record = ov_value_object();
    ov_value_object_set(record, OV_AUTH_KEY_HASH, ov_value_string(""));
    ov_value_object_set(record, OV_AUTH_KEY_SALT, ov_value_string("TmFDbA=="));
    testrun(!ov_password_is_valid(pass, record));
    testrun(!ov_password_is_valid("", record));
    ov_value_object_set(record, OV_AUTH_KEY_HASH, ov_value_string("TmFDbA=="));
    ov_value_object_set(record, OV_AUTH_KEY_SALT, ov_value_string(""));
    testrun(!ov_password_is_valid(pass, record));
    record = ov_value_free(record);

    // hash of the max length and longer
    testrun(hash_pdkdf2(hash, IMPL_LENGTH_MAX + 1, pass, salt, sizeof(salt),
                        (ov_password_hash_parameter){0}));

    record = record_create(hash, IMPL_LENGTH_MAX, salt, sizeof(salt));
    testrun(ov_password_is_valid(pass, record));
    record = ov_value_free(record);

    record = record_create(hash, IMPL_LENGTH_MAX + 1, salt, sizeof(salt));
    testrun(!ov_password_is_valid(pass, record));
    record = ov_value_free(record);

    testrun(!ov_password_hash(pass, (ov_password_hash_parameter){0},
                              IMPL_LENGTH_MAX + 1));

    // parameter out of range for a new hash
    testrun(!ov_password_hash(
        pass,
        (ov_password_hash_parameter){.workfactor =
                                         IMPL_PBKDF2_ITERATIONS_MAX + 1},
        0));
    testrun(!ov_password_hash(
        pass, (ov_password_hash_parameter){.workfactor = 1000, .parallel = 1},
        0));

    // OWASP scrypt N=32768, r=8, p=1 (~32 MiB) must succeed with maxmem cap
    ov_value *scrypt_owasp = ov_password_hash(
        pass,
        (ov_password_hash_parameter){
            .workfactor = 32768, .blocksize = 8, .parallel = 1},
        0);
    testrun(scrypt_owasp);
    testrun(ov_password_is_valid(pass, scrypt_owasp));
    testrun(!ov_password_is_valid("wrong", scrypt_owasp));
    scrypt_owasp = ov_value_free(scrypt_owasp);

    // Oversized salt (> IMPL_LENGTH_MAX) must be rejected
    uint8_t big_salt[IMPL_LENGTH_MAX + 16];
    memset(big_salt, 's', sizeof(big_salt));
    record = record_create(hash, 32, big_salt, sizeof(big_salt));
    testrun(record);
    testrun(!ov_password_is_valid(pass, record));
    record = ov_value_free(record);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

int check_scrypt_params(void) {

    // N: a power of 2 above 1, up to the max
    testrun(!scrypt_params_valid(0, 8, 1));
    testrun(!scrypt_params_valid(1, 8, 1));
    testrun(scrypt_params_valid(2, 8, 1));
    testrun(!scrypt_params_valid(3, 8, 1));
    testrun(scrypt_params_valid(4, 8, 1));
    testrun(!scrypt_params_valid(1000, 8, 1));
    testrun(scrypt_params_valid(1024, 8, 1));
    testrun(scrypt_params_valid(IMPL_SCRYPT_WORKFACTOR_MAX, 1, 1));
    testrun(!scrypt_params_valid(IMPL_SCRYPT_WORKFACTOR_MAX, 8, 1)); // > 256 MiB
    testrun(!scrypt_params_valid(IMPL_SCRYPT_WORKFACTOR_MAX + 1, 1, 1));
    // the memory OpenSSL needs: 128 * r * (N + p + 2)
    testrun(scrypt_params_valid(4096, 511, 6));
    testrun(!scrypt_params_valid(4096, 511, 8));
    testrun(!scrypt_params_valid(2 * (uint64_t)IMPL_SCRYPT_WORKFACTOR_MAX, 1,
                                 1));

    // r
    testrun(!scrypt_params_valid(2, 0, 1));
    testrun(scrypt_params_valid(2, 1, 1));
    testrun(scrypt_params_valid(2, IMPL_SCRYPT_BLOCKSIZE_MAX, 1));
    testrun(!scrypt_params_valid(2, IMPL_SCRYPT_BLOCKSIZE_MAX + 1, 1));

    // p
    testrun(!scrypt_params_valid(2, 1, 0));
    testrun(scrypt_params_valid(2, 1, IMPL_SCRYPT_PARALLEL_MAX));
    testrun(!scrypt_params_valid(2, 1, (uint64_t)IMPL_SCRYPT_PARALLEL_MAX + 1));

    // total CPU work N * r * p <= IMPL_SCRYPT_WORK_MAX and memory <= 256 MiB
    testrun(scrypt_params_valid(1ULL << 17, 8, 1));   // ~128 MiB: allowed
    testrun(scrypt_params_valid(1ULL << 20, 1, 16));  // 2^24 work, ~128 MiB
    testrun(!scrypt_params_valid(1ULL << 20, 8, 2));  // ~1 GiB > 256 MiB: rejected
    testrun(!scrypt_params_valid(1ULL << 18, 8, 1));  // 256 MiB + 1024: rejected
    testrun(!scrypt_params_valid(1ULL << 20, 1, 32)); // 2^25 work: rejected
    testrun(!scrypt_params_valid(1ULL << 20, 8, 4));  // 2^25: rejected
    testrun(!scrypt_params_valid(1ULL << 20, 16, 2)); // 2^25: rejected

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_hash_functions(void) {

    const char *pass = "password";
    const uint8_t salt[] = {1, 2, 3, 4, 5, 6, 7, 8};

    uint8_t one[32] = {0};
    uint8_t two[32] = {0};
    uint8_t zero[32] = {0};
    size_t len = sizeof(one);

    ov_password_hash_parameter fast = {
        .workfactor = 4, .blocksize = 1, .parallel = 1};

    /* scrypt */

    testrun(!hash_scrypt(NULL, &len, pass, salt, sizeof(salt), fast));
    testrun(!hash_scrypt(one, NULL, pass, salt, sizeof(salt), fast));
    testrun(!hash_scrypt(one, &len, NULL, salt, sizeof(salt), fast));
    testrun(!hash_scrypt(one, &len, pass, NULL, sizeof(salt), fast));
    testrun(0 == memcmp(one, zero, sizeof(one)));

    // parameter out of range
    ov_password_hash_parameter invalid = fast;
    invalid.workfactor = 3;
    testrun(!hash_scrypt(one, &len, pass, salt, sizeof(salt), invalid));
    invalid.workfactor = 1;
    testrun(!hash_scrypt(one, &len, pass, salt, sizeof(salt), invalid));
    invalid.workfactor = IMPL_SCRYPT_WORKFACTOR_MAX * 2;
    testrun(!hash_scrypt(one, &len, pass, salt, sizeof(salt), invalid));
    invalid = fast;
    invalid.blocksize = IMPL_SCRYPT_BLOCKSIZE_MAX + 1;
    testrun(!hash_scrypt(one, &len, pass, salt, sizeof(salt), invalid));
    testrun(0 == memcmp(one, zero, sizeof(one)));

    // more memory than allowed (N * r * 128 bytes > 256 MiB)
    invalid = (ov_password_hash_parameter){
        .workfactor = IMPL_SCRYPT_WORKFACTOR_MAX,
        .blocksize = IMPL_SCRYPT_BLOCKSIZE_MAX,
        .parallel = 1};
    testrun(!hash_scrypt(one, &len, pass, salt, sizeof(salt), invalid));

    // the same input: the same hash of the length asked for
    testrun(hash_scrypt(one, &len, pass, salt, sizeof(salt), fast));
    testrun(sizeof(one) == len);
    testrun(0 != memcmp(one, zero, sizeof(one)));
    testrun(hash_scrypt(two, &len, pass, salt, sizeof(salt), fast));
    testrun(0 == memcmp(one, two, sizeof(one)));

    // another password, salt, length of the salt or parameter: another hash
    testrun(hash_scrypt(two, &len, "Password", salt, sizeof(salt), fast));
    testrun(0 != memcmp(one, two, sizeof(one)));

    const uint8_t other_salt[] = {1, 2, 3, 4, 5, 6, 7, 9};
    testrun(hash_scrypt(two, &len, pass, other_salt, sizeof(salt), fast));
    testrun(0 != memcmp(one, two, sizeof(one)));

    testrun(hash_scrypt(two, &len, pass, salt, sizeof(salt) - 1, fast));
    testrun(0 != memcmp(one, two, sizeof(one)));

    ov_password_hash_parameter other = fast;
    other.workfactor = 8;
    testrun(hash_scrypt(two, &len, pass, salt, sizeof(salt), other));
    testrun(0 != memcmp(one, two, sizeof(one)));

    other = fast;
    other.blocksize = 2;
    testrun(hash_scrypt(two, &len, pass, salt, sizeof(salt), other));
    testrun(0 != memcmp(one, two, sizeof(one)));

    other = fast;
    other.parallel = 2;
    testrun(hash_scrypt(two, &len, pass, salt, sizeof(salt), other));
    testrun(0 != memcmp(one, two, sizeof(one)));

    // an empty password and an empty salt are hashed
    testrun(hash_scrypt(two, &len, "", salt, 0, fast));
    testrun(0 != memcmp(two, zero, sizeof(two)));
    testrun(0 != memcmp(one, two, sizeof(one)));

    // a shorter hash is the start of the longer one
    len = 16;
    memset(two, 0, sizeof(two));
    testrun(hash_scrypt(two, &len, pass, salt, sizeof(salt), fast));
    testrun(16 == len);
    testrun(0 == memcmp(one, two, 16));
    testrun(0 == memcmp(two + 16, zero, 16));
    len = sizeof(one);

    // parameter not set are the defaults of records without
    ov_password_hash_parameter defaults = {
        .workfactor = IMPL_WORKFACTOR_DEFAULT,
        .blocksize = IMPL_BLOCKSIZE_DEFAULT,
        .parallel = IMPL_PARALLEL_DEFAULT};

    testrun(hash_scrypt(one, &len, pass, salt, sizeof(salt), defaults));
    testrun(hash_scrypt(two, &len, pass, salt, sizeof(salt),
                        (ov_password_hash_parameter){0}));
    testrun(0 == memcmp(one, two, sizeof(one)));

    // the wrapper with the salt as string
    testrun(!ov_password_hash_scrypt(NULL, &len, pass, "salt", fast));
    testrun(!ov_password_hash_scrypt(one, NULL, pass, "salt", fast));
    testrun(!ov_password_hash_scrypt(one, &len, NULL, "salt", fast));
    testrun(!ov_password_hash_scrypt(one, &len, pass, NULL, fast));
    testrun(ov_password_hash_scrypt(one, &len, pass, "salt", fast));
    testrun(hash_scrypt(two, &len, pass, (const uint8_t *)"salt", 4, fast));
    testrun(0 == memcmp(one, two, sizeof(one)));

    /* pbkdf2 */

    ov_password_hash_parameter iterations = {.workfactor = 2};

    memset(one, 0, sizeof(one));
    testrun(!hash_pdkdf2(NULL, len, pass, salt, sizeof(salt), iterations));
    testrun(!hash_pdkdf2(one, len, NULL, salt, sizeof(salt), iterations));
    testrun(!hash_pdkdf2(one, len, pass, NULL, sizeof(salt), iterations));
    testrun(!hash_pdkdf2(one, 0, pass, salt, sizeof(salt), iterations));
    testrun(!hash_pdkdf2(one, (size_t)INT_MAX + 1, pass, salt, sizeof(salt),
                         iterations));
    testrun(!hash_pdkdf2(one, len, pass, salt, (size_t)INT_MAX + 1,
                         iterations));
    testrun(!hash_pdkdf2(
        one, len, pass, salt, sizeof(salt),
        (ov_password_hash_parameter){.workfactor =
                                         IMPL_PBKDF2_ITERATIONS_MAX + 1}));
    testrun(0 == memcmp(one, zero, sizeof(one)));

    testrun(hash_pdkdf2(one, len, pass, salt, sizeof(salt), iterations));
    testrun(0 != memcmp(one, zero, sizeof(one)));
    testrun(hash_pdkdf2(two, len, pass, salt, sizeof(salt), iterations));
    testrun(0 == memcmp(one, two, sizeof(one)));

    testrun(hash_pdkdf2(two, len, "Password", salt, sizeof(salt), iterations));
    testrun(0 != memcmp(one, two, sizeof(one)));

    testrun(hash_pdkdf2(two, len, pass, other_salt, sizeof(salt), iterations));
    testrun(0 != memcmp(one, two, sizeof(one)));

    testrun(hash_pdkdf2(two, len, pass, salt, sizeof(salt),
                        (ov_password_hash_parameter){.workfactor = 3}));
    testrun(0 != memcmp(one, two, sizeof(one)));

    // without workfactor: the one of records without
    testrun(hash_pdkdf2(one, len, pass, salt, sizeof(salt),
                        (ov_password_hash_parameter){0}));
    testrun(hash_pdkdf2(
        two, len, pass, salt, sizeof(salt),
        (ov_password_hash_parameter){.workfactor = IMPL_WORKFACTOR_DEFAULT}));
    testrun(0 == memcmp(one, two, sizeof(one)));

    testrun(!ov_password_hash_pdkdf2(NULL, &len, pass, "salt", iterations));
    testrun(!ov_password_hash_pdkdf2(one, NULL, pass, "salt", iterations));
    testrun(!ov_password_hash_pdkdf2(one, &len, NULL, "salt", iterations));
    testrun(!ov_password_hash_pdkdf2(one, &len, pass, NULL, iterations));
    testrun(ov_password_hash_pdkdf2(one, &len, pass, "salt", iterations));
    testrun(hash_pdkdf2(two, len, pass, (const uint8_t *)"salt", 4,
                        iterations));
    testrun(0 == memcmp(one, two, sizeof(one)));

    /* Which function is used: scrypt with a blocksize or parallel */

    ov_password_hash_parameter choice = {.workfactor = 4};
    testrun(hash_with_params(one, len, pass, salt, sizeof(salt), choice));
    testrun(hash_pdkdf2(two, len, pass, salt, sizeof(salt), choice));
    testrun(0 == memcmp(one, two, sizeof(one)));

    choice.blocksize = 1;
    testrun(hash_with_params(one, len, pass, salt, sizeof(salt), choice));
    testrun(0 != memcmp(one, two, sizeof(one)));
    ov_password_hash_parameter full = {
        .workfactor = 4, .blocksize = 1, .parallel = IMPL_PARALLEL_DEFAULT};
    testrun(hash_scrypt(two, &len, pass, salt, sizeof(salt), full));
    testrun(0 == memcmp(one, two, sizeof(one)));

    choice = (ov_password_hash_parameter){.workfactor = 4, .parallel = 1};
    testrun(hash_with_params(one, len, pass, salt, sizeof(salt), choice));
    full = (ov_password_hash_parameter){
        .workfactor = 4, .blocksize = IMPL_BLOCKSIZE_DEFAULT, .parallel = 1};
    testrun(hash_scrypt(two, &len, pass, salt, sizeof(salt), full));
    testrun(0 == memcmp(one, two, sizeof(one)));

    choice.workfactor = 3;
    testrun(!hash_with_params(one, len, pass, salt, sizeof(salt), choice));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_record_parameter(void) {

    uint32_t out = 5;

    ov_value *val = ov_value_object();
    testrun(param_from_value(val, "key", 10, &out));
    testrun(0 == out);

    struct {
        const char *json;
        bool valid;
        uint32_t expect;
    } data[] = {{"{\"key\":0}", true, 0},      {"{\"key\":1}", true, 1},
                {"{\"key\":10}", true, 10},    {"{\"key\":11}", false, 0},
                {"{\"key\":-1}", false, 0},    {"{\"key\":1.5}", false, 0},
                {"{\"key\":1e30}", false, 0},  {"{\"key\":\"1\"}", false, 0},
                {"{\"key\":true}", false, 0},  {"{\"key\":null}", false, 0},
                {"{\"key\":[1]}", false, 0},   {"{\"other\":11}", true, 0}};

    val = ov_value_free(val);

    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {

        val = ov_value_json_parse(data[i].json, strlen(data[i].json),
                                  ov_value_config_default(), NULL);
        testrun(val);
        out = 5;
        testrun(data[i].valid == param_from_value(val, "key", 10, &out));
        testrun(data[i].expect == out);
        val = ov_value_free(val);
    }

    ov_password_hash_parameter params = {.workfactor = 77};

    testrun(!params_from_value(NULL, &params));
    val = ov_value_object();
    testrun(!params_from_value(val, NULL));
    testrun(77 == params.workfactor);
    testrun(params_from_value(val, &params));
    testrun(0 == params.workfactor);
    testrun(0 == params.blocksize);
    testrun(0 == params.parallel);
    val = ov_value_free(val);

    // each parameter up to its max
    char json[200] = {0};
    snprintf(json, sizeof(json),
             "{\"workfactor\":%d,\"blocksize\":%d,\"parallel\":%d}",
             IMPL_PBKDF2_ITERATIONS_MAX, IMPL_SCRYPT_BLOCKSIZE_MAX,
             IMPL_SCRYPT_PARALLEL_MAX);
    val = ov_value_json_parse(json, strlen(json), ov_value_config_default(),
                              NULL);
    testrun(val);
    testrun(params_from_value(val, &params));
    testrun(IMPL_PBKDF2_ITERATIONS_MAX == params.workfactor);
    testrun(IMPL_SCRYPT_BLOCKSIZE_MAX == params.blocksize);
    testrun(IMPL_SCRYPT_PARALLEL_MAX == params.parallel);

    params = ov_password_params_from_value(val);
    testrun(IMPL_PBKDF2_ITERATIONS_MAX == params.workfactor);
    val = ov_value_free(val);

    // one of them out of range: none of them is used
    const char *invalid[] = {
        "{\"workfactor\":10000001,\"blocksize\":8,\"parallel\":1}",
        "{\"workfactor\":1024,\"blocksize\":1025,\"parallel\":1}",
        "{\"workfactor\":1024,\"blocksize\":8,\"parallel\":33}",
        "{\"workfactor\":1024,\"blocksize\":8,\"parallel\":65536}",
        "{\"workfactor\":\"1024\",\"blocksize\":8,\"parallel\":1}",
        "{\"workfactor\":1024,\"blocksize\":8.5,\"parallel\":1}",
        "{\"workfactor\":1024,\"blocksize\":8,\"parallel\":-1}"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        val = ov_value_json_parse(invalid[i], strlen(invalid[i]),
                                  ov_value_config_default(), NULL);
        testrun(val);

        params = (ov_password_hash_parameter){.workfactor = 77};
        testrun(!params_from_value(val, &params));
        testrun(77 == params.workfactor);

        params = ov_password_params_from_value(val);
        testrun(0 == params.workfactor);
        testrun(0 == params.blocksize);
        testrun(0 == params.parallel);

        // not a record of a valid password, whatever hash and salt are
        testrun(ov_value_object_set(val, OV_AUTH_KEY_HASH,
                                    ov_value_string("aGFzaA==")));
        testrun(ov_value_object_set(val, OV_AUTH_KEY_SALT,
                                    ov_value_string("c2FsdA==")));
        testrun(!ov_password_is_valid("password", val));

        val = ov_value_free(val);
    }

    params = ov_password_params_from_value(NULL);
    testrun(0 == params.workfactor);

    // Total scrypt work N * r * p > IMPL_SCRYPT_WORK_MAX rejected before KDF
    val = ov_value_json_decode(
        "{\"hash\":\"aGFzaA==\",\"salt\":\"c2FsdA==\","
        "\"workfactor\":1048576,\"blocksize\":8,\"parallel\":4}");
    testrun(val);
    testrun(!ov_password_is_valid("password", val));
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_records(void) {

    const char *pass = "password";

    ov_password_hash_parameter fast_scrypt = {
        .workfactor = 4, .blocksize = 1, .parallel = 1};
    ov_password_hash_parameter fast_pbkdf2 = {.workfactor = 2};

    testrun(NULL == ov_password_hash(NULL, fast_pbkdf2, 32));
    testrun(NULL == ov_password_hash(pass, fast_pbkdf2, IMPL_LENGTH_MAX + 1));

    // scrypt parameter which are not valid: no record
    testrun(NULL == ov_password_hash(
                        pass,
                        (ov_password_hash_parameter){
                            .workfactor = 3, .blocksize = 1, .parallel = 1},
                        32));
    testrun(NULL == ov_password_hash(
                        pass,
                        (ov_password_hash_parameter){
                            .workfactor = IMPL_PBKDF2_ITERATIONS_MAX + 1},
                        32));

    /* A record with all parameter used, hash and salt of the length */

    ov_value *record = ov_password_hash(pass, fast_scrypt, 30);
    testrun(record);
    testrun(5 == ov_value_object_count(record));
    testrun(4 == ov_value_get_number(
                     ov_value_object_get(record, OV_AUTH_KEY_WORKFACTOR)));
    testrun(1 == ov_value_get_number(
                     ov_value_object_get(record, OV_AUTH_KEY_BLOCKSIZE)));
    testrun(1 == ov_value_get_number(
                     ov_value_object_get(record, OV_AUTH_KEY_PARALLEL)));

    const char *hash =
        ov_value_get_string(ov_value_object_get(record, OV_AUTH_KEY_HASH));
    const char *salt =
        ov_value_get_string(ov_value_object_get(record, OV_AUTH_KEY_SALT));
    testrun(hash && salt);
    // 30 bytes are 40 characters base64
    testrun(40 == strlen(hash));
    testrun(40 == strlen(salt));
    testrun(0 != strcmp(hash, salt));

    testrun(ov_password_is_valid(pass, record));
    testrun(!ov_password_is_valid("Password", record));
    testrun(!ov_password_is_valid("", record));
    testrun(!ov_password_is_valid("password ", record));
    testrun(!ov_password_is_valid(NULL, record));
    testrun(!ov_password_is_valid(pass, NULL));

    // another record of the same password: another salt, another hash
    ov_value *second = ov_password_hash(pass, fast_scrypt, 30);
    testrun(second);
    testrun(0 != strcmp(salt, ov_value_get_string(ov_value_object_get(
                                  second, OV_AUTH_KEY_SALT))));
    testrun(0 != strcmp(hash, ov_value_get_string(ov_value_object_get(
                                  second, OV_AUTH_KEY_HASH))));
    testrun(ov_password_is_valid(pass, second));

    // the hash of one with the salt of the other is no record of it
    ov_value *mixed = NULL;
    testrun(ov_value_copy((void **)&mixed, record));
    testrun(ov_value_object_set(
        mixed, OV_AUTH_KEY_SALT,
        ov_value_string(ov_value_get_string(
            ov_value_object_get(second, OV_AUTH_KEY_SALT)))));
    testrun(!ov_password_is_valid(pass, mixed));
    mixed = ov_value_free(mixed);
    second = ov_value_free(second);

    /* Changed parameter: not valid any more */

    ov_value *changed = NULL;
    testrun(ov_value_copy((void **)&changed, record));
    testrun(ov_value_object_set(changed, OV_AUTH_KEY_WORKFACTOR,
                                ov_value_number(8)));
    testrun(!ov_password_is_valid(pass, changed));
    testrun(ov_value_object_set(changed, OV_AUTH_KEY_WORKFACTOR,
                                ov_value_number(4)));
    testrun(ov_password_is_valid(pass, changed));
    testrun(ov_value_object_set(changed, OV_AUTH_KEY_PARALLEL,
                                ov_value_number(2)));
    testrun(!ov_password_is_valid(pass, changed));
    testrun(ov_value_object_set(changed, OV_AUTH_KEY_PARALLEL,
                                ov_value_number(1)));
    testrun(ov_value_object_set(changed, OV_AUTH_KEY_BLOCKSIZE,
                                ov_value_number(2)));
    testrun(!ov_password_is_valid(pass, changed));

    // a workfactor scrypt cannot use
    testrun(ov_value_object_set(changed, OV_AUTH_KEY_BLOCKSIZE,
                                ov_value_number(1)));
    testrun(ov_value_object_set(changed, OV_AUTH_KEY_WORKFACTOR,
                                ov_value_number(5)));
    testrun(!ov_password_is_valid(pass, changed));
    changed = ov_value_free(changed);

    /* Hash or salt missing, of the wrong type, no base64 or empty */

    const char *keys[] = {OV_AUTH_KEY_HASH, OV_AUTH_KEY_SALT};

    for (size_t i = 0; i < 2; i++) {

        testrun(ov_value_copy((void **)&changed, record));
        testrun(ov_value_object_del(changed, keys[i]));
        testrun(!ov_password_is_valid(pass, changed));

        testrun(ov_value_object_set(changed, keys[i], ov_value_number(1)));
        testrun(!ov_password_is_valid(pass, changed));

        testrun(ov_value_object_set(changed, keys[i],
                                    ov_value_string("!!! no base64 !!!")));
        testrun(!ov_password_is_valid(pass, changed));

        testrun(ov_value_object_set(changed, keys[i], ov_value_string("")));
        testrun(!ov_password_is_valid(pass, changed));

        // too long (1025 bytes)
        uint8_t bytes[IMPL_LENGTH_MAX + 1];
        memset(bytes, 'x', sizeof(bytes));
        uint8_t *b64 = NULL;
        size_t b64_len = 0;
        testrun(ov_base64_encode(bytes, sizeof(bytes), &b64, &b64_len));
        testrun(ov_value_object_set(changed, keys[i],
                                    ov_value_string((char *)b64)));
        b64 = ov_data_pointer_free(b64);
        testrun(!ov_password_is_valid(pass, changed));

        changed = ov_value_free(changed);
    }

    // a hash cut to its first bytes is a valid (shorter) hash of the
    // password, a hash with one byte changed is none
    uint8_t *bytes = NULL;
    size_t bytes_len = 0;
    testrun(ov_base64_decode((uint8_t *)hash, strlen(hash), &bytes,
                             &bytes_len));
    testrun(30 == bytes_len);

    uint8_t *b64 = NULL;
    size_t b64_len = 0;

    bytes[29] ^= 0x01;
    testrun(ov_base64_encode(bytes, bytes_len, &b64, &b64_len));
    testrun(ov_value_copy((void **)&changed, record));
    testrun(ov_value_object_set(changed, OV_AUTH_KEY_HASH,
                                ov_value_string((char *)b64)));
    b64 = ov_data_pointer_free(b64);
    testrun(!ov_password_is_valid(pass, changed));

    bytes[29] ^= 0x01;
    bytes[0] ^= 0x80;
    testrun(ov_base64_encode(bytes, bytes_len, &b64, &b64_len));
    testrun(ov_value_object_set(changed, OV_AUTH_KEY_HASH,
                                ov_value_string((char *)b64)));
    b64 = ov_data_pointer_free(b64);
    testrun(!ov_password_is_valid(pass, changed));
    changed = ov_value_free(changed);
    bytes = ov_data_pointer_free(bytes);

    record = ov_value_free(record);

    /* A record of pbkdf2: the workfactor only */

    record = ov_password_hash(pass, fast_pbkdf2, 16);
    testrun(record);
    testrun(3 == ov_value_object_count(record));
    testrun(2 == ov_value_get_number(
                     ov_value_object_get(record, OV_AUTH_KEY_WORKFACTOR)));
    testrun(NULL == ov_value_object_get(record, OV_AUTH_KEY_BLOCKSIZE));
    testrun(NULL == ov_value_object_get(record, OV_AUTH_KEY_PARALLEL));
    // 16 bytes are 24 characters base64
    testrun(24 == strlen(ov_value_get_string(
                      ov_value_object_get(record, OV_AUTH_KEY_HASH))));
    testrun(24 == strlen(ov_value_get_string(
                      ov_value_object_get(record, OV_AUTH_KEY_SALT))));
    testrun(ov_password_is_valid(pass, record));
    testrun(!ov_password_is_valid("other", record));

    // without its workfactor it is one of the default of old records
    testrun(ov_value_object_del(record, OV_AUTH_KEY_WORKFACTOR));
    testrun(!ov_password_is_valid(pass, record));
    record = ov_value_free(record);

    // the max length
    record = ov_password_hash(pass, fast_pbkdf2, IMPL_LENGTH_MAX);
    testrun(record);
    testrun(ov_password_is_valid(pass, record));
    record = ov_value_free(record);

    /* scrypt without workfactor: the default of today is written to the
     * record, with the parameter given */

    record = ov_password_hash(
        pass, (ov_password_hash_parameter){.blocksize = 1}, 16);
    testrun(record);
    testrun(IMPL_SCRYPT_WORKFACTOR_DEFAULT ==
            ov_value_get_number(
                ov_value_object_get(record, OV_AUTH_KEY_WORKFACTOR)));
    testrun(1 == ov_value_get_number(
                     ov_value_object_get(record, OV_AUTH_KEY_BLOCKSIZE)));
    testrun(NULL == ov_value_object_get(record, OV_AUTH_KEY_PARALLEL));
    testrun(ov_password_is_valid(pass, record));
    testrun(!ov_password_is_valid("other", record));
    record = ov_value_free(record);

    return testrun_log_success();
}

static void derived_reset(void) {

    derived_pbkdf2 = 0;
    derived_scrypt = 0;
    derivations = 0;
}

/* A wrong password takes the derivations of a record of today, whatever the
 * record is: counted, not timed */
static int check_padded(void) {

    ov_password_hash_parameter today = {.workfactor = 20000};
    ov_password_hash_parameter weak = {.workfactor = 1024};

    ov_value *strong = ov_password_hash("secret", today, 32);
    ov_value *legacy = ov_password_hash("secret", weak, 0);
    testrun(strong);
    testrun(legacy);
    testrun(ov_value_object_del(legacy, OV_AUTH_KEY_WORKFACTOR));

    // the one of today: as it is
    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", strong, today, 32));
    testrun(20000 == derived_pbkdf2);
    testrun(1 == derivations);

    // longer or shorter, but the same blocks: nothing more
    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", strong, today, 64));
    testrun(20000 == derived_pbkdf2);

    // 1024 iterations and the ones missing
    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", legacy, today, 32));
    testrun(20000 == derived_pbkdf2);
    testrun(2 == derivations);

    // ov_password_is_valid does what the record tells
    derived_reset();
    testrun(!ov_password_is_valid("wrong", legacy));
    testrun(1024 == derived_pbkdf2);

    // valid: nothing to hide
    derived_reset();
    testrun(ov_password_is_valid_padded("secret", legacy, today, 32));
    testrun(1024 == derived_pbkdf2);
    testrun(ov_password_is_valid_padded("secret", strong, today, 32));

    // default parameters
    derived_reset();
    testrun(!ov_password_is_valid_padded(
        "wrong", legacy, (ov_password_hash_parameter){0}, 0));
    testrun(IMPL_PBKDF2_ITERATIONS_DEFAULT == derived_pbkdf2);

    // a stronger one is not made shorter
    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", strong, weak, 32));
    testrun(20000 == derived_pbkdf2);
    testrun(1 == derivations);

    // no user, and records nothing is derived for
    const char *none[] = {
        "{}",
        "\"secret\"",
        "{\"hash\":\"\",\"salt\":\"\"}",
        "{\"hash\":\"!!!\",\"salt\":\"YWJj\"}",
        "{\"hash\":\"YWJj\",\"salt\":\"!!!\"}",
        "{\"hash\":\"YWJj\",\"salt\":\"YWJj\",\"workfactor\":-1}",
        "{\"hash\":\"YWJj\",\"salt\":\"YWJj\",\"workfactor\":3,\"blocksize\":8}",
    };

    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", NULL, today, 32));
    testrun(20000 == derived_pbkdf2);

    for (size_t i = 0; i < sizeof(none) / sizeof(none[0]); i++) {

        ov_value *record = ov_value_json_decode(none[i]);
        testrun(record);
        derived_reset();
        testrun(!ov_password_is_valid_padded("wrong", record, today, 32));
        testrun(20000 == derived_pbkdf2);
        testrun(0 == derived_scrypt);
        record = ov_value_free(record);
    }

    // a salt with a zero byte is tried twice, which counts
    ov_value *zero = ov_value_json_decode(
        "{\"hash\":\"YWJj\",\"salt\":\"YQBi\",\"workfactor\":4000}");
    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", zero, today, 32));
    testrun(20000 == derived_pbkdf2);
    testrun(3 == derivations);
    zero = ov_value_free(zero);

    // more blocks today: the same work, not the same iterations
    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", strong, today, 128));
    testrun(30000 == derived_pbkdf2);

    // scrypt: weaker, of today, and of the other function
    ov_password_hash_parameter scrypt = {
        .workfactor = 4096, .blocksize = 8, .parallel = 1};
    ov_password_hash_parameter small = {
        .workfactor = 1024, .blocksize = 8, .parallel = 1};

    ov_value *s_strong = ov_password_hash("secret", scrypt, 32);
    ov_value *s_weak = ov_password_hash("secret", small, 32);
    testrun(s_strong);
    testrun(s_weak);

    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", s_strong, scrypt, 32));
    testrun(4096 == derived_scrypt);

    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", s_weak, scrypt, 32));
    testrun(4096 == derived_scrypt); // 1024, 2048, 1024
    testrun(3 == derivations);

    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", NULL, scrypt, 32));
    testrun(4096 == derived_scrypt);

    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", legacy, scrypt, 32));
    testrun(4096 == derived_scrypt);
    testrun(1024 == derived_pbkdf2);

    derived_reset();
    testrun(!ov_password_is_valid_padded("wrong", s_strong, today, 32));
    testrun(4096 == derived_scrypt);
    testrun(20000 == derived_pbkdf2);

    // no password: nothing to derive
    testrun(!ov_password_is_valid_padded(NULL, strong, today, 32));
    derived_reset();

    // parameters which cannot be used: the default ones
    testrun(!ov_password_is_valid_padded("wrong", NULL, today, 2000));
    testrun(IMPL_PBKDF2_ITERATIONS_DEFAULT == derived_pbkdf2);

    ov_password_hash_parameter unusable[] = {
        {.workfactor = 3, .blocksize = 8, .parallel = 1},
        {.blocksize = 2000},
        {.workfactor = 1 << 20, .blocksize = 1024},
        {.workfactor = IMPL_PBKDF2_ITERATIONS_MAX + 1},
    };

    for (size_t i = 0; i < sizeof(unusable) / sizeof(unusable[0]); i++) {

        testrun(!ov_password_params_usable(unusable[i], 32));
        derived_reset();
        testrun(!ov_password_is_valid_padded("wrong", NULL, unusable[i], 32));
        testrun(IMPL_PBKDF2_ITERATIONS_DEFAULT == derived_pbkdf2);
        testrun(0 == derived_scrypt);
        derived_reset();
        testrun(!ov_password_is_valid_padded("wrong", legacy, unusable[i], 32));
        testrun(IMPL_PBKDF2_ITERATIONS_DEFAULT == derived_pbkdf2);
    }

    testrun(ov_password_params_usable(today, 0));
    testrun(ov_password_params_usable(today, 1024));
    testrun(!ov_password_params_usable(today, 1025));
    testrun(ov_password_params_usable(scrypt, 32));
    testrun(ov_password_params_usable((ov_password_hash_parameter){0}, 0));
    testrun(ov_password_params_usable(
        (ov_password_hash_parameter){.blocksize = 8}, 0));

    // a salt with a zero byte is replaced, as strong as the record is
    ov_value *twice = NULL;
    testrun(ov_value_copy((void **)&twice, strong));
    testrun(!ov_password_needs_rehash(twice, today, 32));
    testrun(ov_value_object_set(twice, OV_AUTH_KEY_SALT,
                                ov_value_string("YQBi")));
    testrun(ov_password_needs_rehash(twice, today, 32));
    twice = ov_value_free(twice);

    ov_value_free(strong);
    ov_value_free(legacy);
    ov_value_free(s_strong);
    ov_value_free(s_weak);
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

/* A record of a later version: no password is valid for it, and a refused one
 * takes the time of any other */
static int check_algorithm(void) {

    const ov_password_hash_parameter today = {
        .workfactor = 1024, .blocksize = 8, .parallel = 1};
    const ov_password_hash_parameter more = {
        .workfactor = 4096, .blocksize = 8, .parallel = 1};
    ov_value *record = ov_password_hash("secret", today, 32);
    testrun(record);
    testrun(!ov_value_object_get(record, OV_AUTH_KEY_ALGORITHM));
    testrun(ov_password_algorithm_known(record));
    testrun(ov_password_algorithm_known(NULL));
    testrun(ov_password_is_valid("secret", record));
    testrun(ov_password_needs_rehash(record, more, 32));

    ov_value *values[] = {ov_value_string("argon2id"), ov_value_string("scrypt"),
                          ov_value_null(), ov_value_number(1)};

    derived_reset();
    testrun(!ov_password_is_valid_padded("other", record, today, 32));
    const uint64_t wrong = derived_scrypt;
    testrun(0 < wrong);

    for (size_t i = 0; i < 4; i++) {

        testrun(ov_value_object_set(record, OV_AUTH_KEY_ALGORITHM, values[i]));
        testrun(!ov_password_algorithm_known(record));
        testrun(!ov_password_is_valid("secret", record));
        testrun(!ov_password_needs_rehash(record, more, 32));

        derived_reset();
        testrun(!ov_password_is_valid_padded("secret", record, today, 32));
        testrun(wrong == derived_scrypt);
        testrun(0 == derived_pbkdf2);
    }

    ov_value_free(record);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_password_hash_scrypt);
    testrun_test(test_ov_password_hash_pdkdf2);

    testrun_test(test_ov_password_params_from_value);
    testrun_test(test_ov_password_params_to_value);

    testrun_test(test_ov_password_is_valid);
    testrun_test(test_ov_password_hash);

    testrun_test(check_salt_bytes);
    testrun_test(check_record_limits);
    testrun_test(check_needs_rehash);
    testrun_test(check_scrypt_params);
    testrun_test(check_hash_functions);
    testrun_test(check_record_parameter);
    testrun_test(check_records);
    testrun_test(check_padded);
    testrun_test(check_algorithm);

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
