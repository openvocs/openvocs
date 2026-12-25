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
        @file           ov_password.c
        @author         Markus Töpfer

        @date           2021-02-20


        ------------------------------------------------------------------------
*/
#include "../include/ov_password.h"

#include <ov_base/ov_base64.h>
#include <ov_base/ov_data_function.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_memory_pointer.h>

#include <openssl/evp.h>
#include <openssl/err.h>
#include <openssl/kdf.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>

#include <limits.h>

#include <unistd.h>

/* Defaults of records without the parameter. Records written before the
 * defaults of ov_password_hash changed do not contain them, so these MUST
 * stay as they are to verify such records. */
#define IMPL_WORKFACTOR_DEFAULT 1024
#define IMPL_BLOCKSIZE_DEFAULT 8
#define IMPL_PARALLEL_DEFAULT 16
#define IMPL_LENGTH_DEFAULT 64

/* Iterations of a new PBKDF2 hash without workfactor given. It is written
 * to the record. */
#define IMPL_PBKDF2_ITERATIONS_DEFAULT 600000
#define IMPL_SCRYPT_WORKFACTOR_DEFAULT 32768

/* Limits for the parameters, of a stored record as well as of a new hash */
#define IMPL_PBKDF2_ITERATIONS_MAX 10000000
#define IMPL_SCRYPT_WORKFACTOR_MAX (1 << 20)
#define IMPL_SCRYPT_BLOCKSIZE_MAX 1024
#define IMPL_SCRYPT_PARALLEL_MAX 32
#define IMPL_SCRYPT_WORK_MAX (1ULL << 24)
#define IMPL_SCRYPT_MAXMEM_BYTES (256ULL * 1024ULL * 1024ULL)
#define IMPL_LENGTH_MAX 1024

/*----------------------------------------------------------------------------*/

static bool scrypt_params_valid(uint64_t n, uint64_t r, uint64_t p) {

    // N must be some power of 2 bigger than 1

    if ((n < 2) || (n > IMPL_SCRYPT_WORKFACTOR_MAX) || (0 != (n & (n - 1))))
        return false;

    if ((r < 1) || (r > IMPL_SCRYPT_BLOCKSIZE_MAX))
        return false;

    if ((p < 1) || (p > IMPL_SCRYPT_PARALLEL_MAX))
        return false;

    // Bound total scrypt CPU work (N * r * p) against DoS from untrusted params
    if ((n > IMPL_SCRYPT_WORK_MAX / r) ||
        (p > IMPL_SCRYPT_WORK_MAX / (n * r)))
        return false;

    /* Align memory bound with OpenSSL's EVP_PKEY_CTX_set_scrypt_maxmem_bytes:
     * it needs B (128 * r * p) and V (128 * r * (N + 2)) */
    if (128ULL * r * (n + p + 2) > IMPL_SCRYPT_MAXMEM_BYTES)
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool hash_scrypt(uint8_t *out, size_t *len, const char *pass,
                        const uint8_t *salt, size_t salt_len,
                        ov_password_hash_parameter params) {

    EVP_PKEY_CTX *pctx = NULL;

    if (!out || !len || !pass || !salt)
        goto error;

    if (0 == params.workfactor)
        params.workfactor = IMPL_WORKFACTOR_DEFAULT;

    if (0 == params.blocksize)
        params.blocksize = IMPL_BLOCKSIZE_DEFAULT;

    if (0 == params.parallel)
        params.parallel = IMPL_PARALLEL_DEFAULT;

    if (!scrypt_params_valid(params.workfactor, params.blocksize,
                             params.parallel))
        goto error;

    pctx = EVP_PKEY_CTX_new_id(EVP_PKEY_SCRYPT, NULL);
    if (!pctx)
        goto error;

    if (1 != EVP_PKEY_derive_init(pctx))
        goto error;

    size_t pass_len = strlen(pass);
    if (pass_len > INT_MAX)
        goto error;

    if (1 != EVP_PKEY_CTX_set1_pbe_pass(pctx, pass, (int)pass_len))
        goto error;

    if (salt_len > INT_MAX)
        goto error;

    if (1 != EVP_PKEY_CTX_set1_scrypt_salt(pctx, salt, (int)salt_len))
        goto error;

    if (1 != EVP_PKEY_CTX_set_scrypt_N(pctx, params.workfactor))
        goto error;

    if (1 != EVP_PKEY_CTX_set_scrypt_r(pctx, params.blocksize))
        goto error;

    if (1 != EVP_PKEY_CTX_set_scrypt_p(pctx, params.parallel))
        goto error;

    // Allow OWASP-recommended scrypt parameters (exceeding OpenSSL's 32 MiB
    // default) while still bounding memory against DoS.
    if (1 !=
        EVP_PKEY_CTX_set_scrypt_maxmem_bytes(pctx, IMPL_SCRYPT_MAXMEM_BYTES))
        goto error;

    if (1 != EVP_PKEY_derive(pctx, out, len))
        goto error;

    EVP_PKEY_CTX_free(pctx);
    return true;
error:
    ERR_clear_error();
    if (pctx)
        EVP_PKEY_CTX_free(pctx);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool hash_pdkdf2(uint8_t *out, size_t len, const char *pass,
                        const uint8_t *salt, size_t salt_len,
                        ov_password_hash_parameter params) {

    if (!out || !pass || !salt)
        goto error;

    if ((0 == len) || (len > INT_MAX) || (salt_len > INT_MAX))
        goto error;

    if (0 == params.workfactor)
        params.workfactor = IMPL_WORKFACTOR_DEFAULT;

    if (params.workfactor > IMPL_PBKDF2_ITERATIONS_MAX)
        goto error;

    size_t pass_len = strlen(pass);
    if (pass_len > INT_MAX)
        goto error;

    if (1 != PKCS5_PBKDF2_HMAC(pass, (int)pass_len, salt, (int)salt_len,
                               (int)params.workfactor, EVP_sha3_512(),
                               (int)len, out))
        goto error;

    return true;
error:
    ERR_clear_error();
    return false;
}

/*----------------------------------------------------------------------------*/

static bool param_from_value(const ov_value *input, const char *key,
                            double max, uint32_t *out) {

    /* A missing key is 0 (the default). A present one must be a whole
     * number from 0 to max: no cast of a negative, too large or fractional
     * double. */

    *out = 0;

    const ov_value *val = ov_value_object_get(input, key);
    if (!val)
        return true;

    if (!ov_value_is_number(val))
        return false;

    double number = ov_value_get_number(val);

    if (!(number >= 0) || (number > max))
        return false;

    uint32_t integer = (uint32_t)number;
    if ((double)integer != number)
        return false;

    *out = integer;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool params_from_value(const ov_value *input,
                             ov_password_hash_parameter *params) {

    uint32_t workfactor = 0;
    uint32_t blocksize = 0;
    uint32_t parallel = 0;

    if (!input || !params)
        return false;

    if (!param_from_value(input, OV_AUTH_KEY_WORKFACTOR,
                         IMPL_PBKDF2_ITERATIONS_MAX, &workfactor))
        return false;

    if (!param_from_value(input, OV_AUTH_KEY_BLOCKSIZE,
                         IMPL_SCRYPT_BLOCKSIZE_MAX, &blocksize))
        return false;

    if (!param_from_value(input, OV_AUTH_KEY_PARALLEL,
                         IMPL_SCRYPT_PARALLEL_MAX, &parallel))
        return false;

    *params = (ov_password_hash_parameter){.workfactor = workfactor,
                                           .blocksize = (uint16_t)blocksize,
                                           .parallel = (uint16_t)parallel};
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_value *ov_password_params_to_value(ov_password_hash_parameter params) {

    ov_value *out = ov_value_object();
    ov_value *val = NULL;

    val = ov_value_number(params.workfactor);
    if (!ov_value_object_set(out, OV_AUTH_KEY_WORKFACTOR, val))
        goto error;

    val = ov_value_number(params.blocksize);
    if (!ov_value_object_set(out, OV_AUTH_KEY_BLOCKSIZE, val))
        goto error;

    val = ov_value_number(params.parallel);
    if (!ov_value_object_set(out, OV_AUTH_KEY_PARALLEL, val))
        goto error;

    return out;

error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool hash_with_params(uint8_t *out, size_t len, const char *password,
                             const uint8_t *salt, size_t salt_len,
                             ov_password_hash_parameter params) {

    /* Implicit definition of the hash function by convention: if some
     * blocksize or some parallel is used scrypt is used, pdkdf2 otherwise */

    if ((0 != params.blocksize) || (0 != params.parallel)) {

        size_t length = len;

        if (!hash_scrypt(out, &length, password, salt, salt_len, params))
            return false;

        return (length == len);
    }

    return hash_pdkdf2(out, len, password, salt, salt_len, params);
}

/*----------------------------------------------------------------------------*/

/* The parameters a new hash is created with: a pdkdf2 hash without some
 * workfactor is created with the default of today. The workfactor is
 * written to the record, a record without is one of the former default. */
static ov_password_hash_parameter
params_of_new_hash(ov_password_hash_parameter params) {

    bool scrypt = ((0 != params.blocksize) || (0 != params.parallel));

    if (!scrypt && (0 == params.workfactor)) {
        params.workfactor = IMPL_PBKDF2_ITERATIONS_DEFAULT;
    } else if (scrypt && (0 == params.workfactor)) {
        uint32_t r = params.blocksize ? params.blocksize : IMPL_BLOCKSIZE_DEFAULT;
        uint32_t p = params.parallel ? params.parallel : IMPL_PARALLEL_DEFAULT;
        uint32_t n = IMPL_SCRYPT_WORKFACTOR_DEFAULT;
        while ((n > IMPL_WORKFACTOR_DEFAULT) &&
               !scrypt_params_valid(n, r, p)) {
            n >>= 1;
        }
        params.workfactor = n;
    }

    return params;
}

/*----------------------------------------------------------------------------*/

bool ov_password_params_usable(ov_password_hash_parameter params,
                               size_t length) {

    if (length > IMPL_LENGTH_MAX)
        return false;

    params = params_of_new_hash(params);

    if ((0 == params.blocksize) && (0 == params.parallel))
        return params.workfactor <= IMPL_PBKDF2_ITERATIONS_MAX;

    return scrypt_params_valid(
        params.workfactor,
        params.blocksize ? params.blocksize : IMPL_BLOCKSIZE_DEFAULT,
        params.parallel ? params.parallel : IMPL_PARALLEL_DEFAULT);
}

/*----------------------------------------------------------------------------*/

/* Former versions used the salt up to its first zero byte, see is_valid */
static bool salt_has_zero_byte(const ov_value *input) {

    const char *salt =
        ov_value_get_string(ov_value_object_get(input, OV_AUTH_KEY_SALT));

    uint8_t *bytes = NULL;
    size_t length = 0;

    bool out = salt &&
               ov_base64_decode((const uint8_t *)salt, strlen(salt), &bytes,
                                &length) &&
               bytes && (0 < length) && (NULL != memchr(bytes, 0, length));

    ov_data_pointer_free(bytes);
    return out;
}

/*----------------------------------------------------------------------------*/

bool ov_password_needs_rehash(const ov_value *input,
                              ov_password_hash_parameter params,
                              size_t length) {

    ov_password_hash_parameter record = {0};

    const char *hash =
        ov_value_get_string(ov_value_object_get(input, OV_AUTH_KEY_HASH));

    if (!hash || !ov_password_algorithm_known(input) ||
        !params_from_value(input, &record))
        return false;

    if (0 == length)
        length = IMPL_LENGTH_DEFAULT;

    params = params_of_new_hash(params);

    bool scrypt = ((0 != params.blocksize) || (0 != params.parallel));

    if (scrypt != ((0 != record.blocksize) || (0 != record.parallel)))
        return true;

    /* A record without some parameter was created with the former default
     * of it. Each one of scrypt is compared on its own: fewer blocks are not
     * made up for by more iterations. */

    if (0 == record.workfactor)
        record.workfactor = IMPL_WORKFACTOR_DEFAULT;

    if (record.workfactor < params.workfactor)
        return true;

    if (scrypt) {

        if (0 == record.blocksize)
            record.blocksize = IMPL_BLOCKSIZE_DEFAULT;
        if (0 == record.parallel)
            record.parallel = IMPL_PARALLEL_DEFAULT;
        if (0 == params.blocksize)
            params.blocksize = IMPL_BLOCKSIZE_DEFAULT;
        if (0 == params.parallel)
            params.parallel = IMPL_PARALLEL_DEFAULT;

        if ((record.blocksize < params.blocksize) ||
            (record.parallel < params.parallel))
            return true;
    }

    if (salt_has_zero_byte(input))
        return true;

    /* 4 chars of base64 are 3 bytes, less the ones padded */

    size_t chars = strlen(hash);
    size_t bytes = (chars / 4) * 3;

    for (size_t i = chars; (0 < i) && (0 < bytes) && ('=' == hash[i - 1]); i--)
        bytes--;

    return bytes < length;
}

/*----------------------------------------------------------------------------*/

bool ov_password_algorithm_known(const ov_value *input) {

    return NULL == ov_value_object_get(input, OV_AUTH_KEY_ALGORITHM);
}

/*----------------------------------------------------------------------------*/

/* What a derivation costs, to be compared with others of the same function:
 * iterations times blocks (of 64 bytes, SHA3-512) of PBKDF2, N * r * p of
 * scrypt */
struct work {

    bool scrypt;
    uint64_t done;
};

static uint64_t work_of(ov_password_hash_parameter params, size_t length) {

    uint64_t n = params.workfactor ? params.workfactor : IMPL_WORKFACTOR_DEFAULT;

    if ((0 == params.blocksize) && (0 == params.parallel))
        return n * ((length + 63) / 64);

    return n * (params.blocksize ? params.blocksize : IMPL_BLOCKSIZE_DEFAULT) *
           (params.parallel ? params.parallel : IMPL_PARALLEL_DEFAULT);
}

/*----------------------------------------------------------------------------*/

static bool is_valid(const char *password, const ov_value *input,
                     struct work *work) {

    uint8_t *hash_byte_string = NULL;
    size_t hash_byte_length = 0;

    uint8_t *salt_byte_string = NULL;
    size_t salt_byte_length = 0;

    uint8_t *hash_buffer = NULL;

    bool valid = false;

    if (!password || !input || !ov_password_algorithm_known(input))
        return false;

    /* parse the expected hash and salt to be used,
     * both are base64 encoded within the JSON */

    const char *hash =
        ov_value_get_string(ov_value_object_get(input, OV_AUTH_KEY_HASH));
    const char *salt =
        ov_value_get_string(ov_value_object_get(input, OV_AUTH_KEY_SALT));
    if (!hash || !salt)
        return false;

    /* parse the params to be used, a record with parameters out of range
     * is not valid
     *
     *  {
     *      "hash" : "<some base64 encoded byte string>",
     *      "salt" : "<some base64 encoded byte string>",
     *      "workfactor" : 1024,    (optional, 1024 if not contained)
     *      "blocksize" : 8         (optional, scrypt if contained)
     *      "parallel" : 16         (optional, scrypt if contained)
     *  }
     */

    ov_password_hash_parameter params = {0};
    if (!params_from_value(input, &params))
        return false;

    if (!ov_base64_decode((uint8_t *)hash, strlen(hash), &hash_byte_string,
                          &hash_byte_length))
        goto done;

    if (!ov_base64_decode((uint8_t *)salt, strlen(salt), &salt_byte_string,
                          &salt_byte_length))
        goto done;

    if (!hash_byte_string || !salt_byte_string)
        goto done;

    /* The buffer for the hash to compare with was some array at the stack
     * of the length of the stored string. The first bytes of a longer hash
     * are the same as the shorter hash for both functions, so the length
     * of the stored hash is created and compared. */

    if ((0 == hash_byte_length) || (hash_byte_length > IMPL_LENGTH_MAX) ||
        (0 == salt_byte_length) || (salt_byte_length > IMPL_LENGTH_MAX))
        goto done;

    hash_buffer = calloc(1, hash_byte_length);
    if (!hash_buffer)
        goto done;

    /* The salt is used with all of its bytes. A derivation which fails is
     * one of parameters refused, before anything is derived. */

    if (!hash_with_params(hash_buffer, hash_byte_length, password,
                          salt_byte_string, salt_byte_length, params))
        goto done;

    work->scrypt = ((0 != params.blocksize) || (0 != params.parallel));
    work->done = work_of(params, hash_byte_length);

    if (0 == CRYPTO_memcmp(hash_byte_string, hash_buffer, hash_byte_length)) {

        valid = true;
        goto done;
    }

    /* Records of former versions used the salt as some string: up to the
     * first zero byte of the random bytes. Such a record is still valid. */

    size_t legacy_length =
        strnlen((char *)salt_byte_string, salt_byte_length);

    if (legacy_length == salt_byte_length)
        goto done;

    work->done *= 2;

    if (hash_with_params(hash_buffer, hash_byte_length, password,
                         salt_byte_string, legacy_length, params) &&
        (0 ==
         CRYPTO_memcmp(hash_byte_string, hash_buffer, hash_byte_length))) {

        valid = true;
    }

done:
    if (hash_buffer) {
        OPENSSL_cleanse(hash_buffer, hash_byte_length);
        free(hash_buffer);
    }
    if (hash_byte_string) {
        OPENSSL_cleanse(hash_byte_string, hash_byte_length);
        hash_byte_string = ov_data_pointer_free(hash_byte_string);
    }
    if (salt_byte_string) {
        OPENSSL_cleanse(salt_byte_string, salt_byte_length);
        salt_byte_string = ov_data_pointer_free(salt_byte_string);
    }
    return valid;
}

/*----------------------------------------------------------------------------*/

bool ov_password_is_valid(const char *password, const ov_value *input) {

    struct work work = {0};
    return is_valid(password, input, &work);
}

/*----------------------------------------------------------------------------*/

/* Derives what a check of a record of params and length costs more than the
 * work done, the result is of no use */
static void derive_missing(const char *password, struct work work,
                           ov_password_hash_parameter params, size_t length) {

    static const uint8_t salt[IMPL_LENGTH_DEFAULT] = {1};
    uint8_t out[IMPL_LENGTH_MAX] = {0};

    if (0 == length)
        length = IMPL_LENGTH_DEFAULT;

    /* Nothing could be derived with them, which told the users again. Whoever
     * configures them is told, see ov_vocs_db_create. */
    if (!ov_password_params_usable(params, length)) {
        params = (ov_password_hash_parameter){0};
        length = IMPL_LENGTH_DEFAULT;
    }

    params = params_of_new_hash(params);

    const bool scrypt = ((0 != params.blocksize) || (0 != params.parallel));
    const uint64_t all = work_of(params, length);

    // the work of one function is none of the other one
    if (work.scrypt != scrypt)
        work.done = 0;

    if (work.done >= all)
        return;

    uint64_t missing = all - work.done;

    /* N of scrypt is a power of 2: the biggest ones which fit, one after the
     * other, down to 1/64. The iterations of PBKDF2 are any number. */

    while (missing > all / 64) {

        if (!scrypt) {

            params.workfactor =
                (uint32_t)((uint64_t)params.workfactor * missing / all);
            missing = 0;

            if (0 == params.workfactor)
                break;

        } else {

            while ((params.workfactor > 2) &&
                   (work_of(params, length) > missing))
                params.workfactor >>= 1;

            const uint64_t part = work_of(params, length);
            missing -= (part < missing) ? part : missing;
        }

        if (!hash_with_params(out, length, password, salt, sizeof(salt),
                              params))
            break;
    }

    OPENSSL_cleanse(out, sizeof(out));
}

/*----------------------------------------------------------------------------*/

bool ov_password_is_valid_padded(const char *password, const ov_value *input,
                                 ov_password_hash_parameter params,
                                 size_t length) {

    if (!password)
        return false;

    struct work work = {0};

    if (is_valid(password, input, &work))
        return true;

    derive_missing(password, work, params, length);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_password_hash(const char *password,
                                ov_password_hash_parameter params,
                                size_t length) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    uint8_t *hash = NULL;
    uint8_t *salt = NULL;

    uint8_t *b64 = NULL;
    size_t b64_len = 0;

    if (!password)
        goto error;

    if (0 == length)
        length = IMPL_LENGTH_DEFAULT;

    if (length > IMPL_LENGTH_MAX)
        goto error;

    /* We follow the recommendation to use the same length of
     * salt and hash */

    hash = calloc(1, length);
    salt = calloc(1, length);
    if (!hash || !salt)
        goto error;

    /* Create salt (using openssl CSPRNG)
     *
     * The salt is used with all of its bytes. It is created without zero
     * bytes: former versions used the salt up to the first zero byte. */

    if (1 != RAND_bytes(salt, (int)length))
        goto error;

    for (size_t i = 0; i < length; i++) {

        while (0 == salt[i]) {

            if (1 != RAND_bytes(salt + i, 1))
                goto error;
        }
    }

    params = params_of_new_hash(params);

    /* Create hash */

    if (!hash_with_params(hash, length, password, salt, length, params))
        goto error;

    /* Create params and remove unrequired entries */

    out = ov_password_params_to_value(params);
    if (!out)
        goto error;

    if (0 == params.workfactor)
        ov_value_object_del(out, OV_AUTH_KEY_WORKFACTOR);

    if (0 == params.blocksize)
        ov_value_object_del(out, OV_AUTH_KEY_BLOCKSIZE);

    if (0 == params.parallel)
        ov_value_object_del(out, OV_AUTH_KEY_PARALLEL);

    /* add base64 salt and hash */

    if (!ov_base64_encode(hash, length, &b64, &b64_len))
        goto error;

    val = ov_value_string((char *)b64);
    b64 = ov_data_pointer_free(b64);
    b64_len = 0;

    if (!ov_value_object_set(out, OV_AUTH_KEY_HASH, val))
        goto error;

    val = NULL;

    if (!ov_base64_encode(salt, length, &b64, &b64_len))
        goto error;

    val = ov_value_string((char *)b64);
    b64 = ov_data_pointer_free(b64);
    b64_len = 0;

    if (!ov_value_object_set(out, OV_AUTH_KEY_SALT, val))
        goto error;

    OPENSSL_cleanse(hash, length);
    free(hash);
    free(salt);
    return out;

error:
    if (hash) {
        OPENSSL_cleanse(hash, length);
        free(hash);
    }
    if (salt)
        free(salt);
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}
