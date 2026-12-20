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
        @file           ov_hash.c
        @author         Markus Toepfer

        @date           2019-05-01

        @ingroup        ov_hash

        @brief          Implementation of


        ------------------------------------------------------------------------
*/
#include "ov_hash.h"

#include <string.h>
#include <strings.h>

/*----------------------------------------------------------------------------*/

const char *ov_hash_function_to_string(ov_hash_function func) {

    switch (func) {

    case OV_HASH_SHA1:
        return "sha1";
        break;
    case OV_HASH_SHA256:
        return "sha256";
        break;
    case OV_HASH_SHA512:
        return "sha512";
        break;
    case OV_HASH_MD5:
        return "md5";
        break;
    case OV_HASH_SHA224:
        return "sha224";
        break;
    case OV_HASH_SHA384:
        return "sha384";
        break;
    case OV_HASH_UNSPEC:
        return "unspec";
        break;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

const char *ov_hash_function_to_RFC8122_string(ov_hash_function func) {

    /*
                    "sha-1" / "sha-224" / "sha-256" /
                    "sha-384" / "sha-512" /
                    "md5" / "md2" / token

    */
    switch (func) {

    case OV_HASH_SHA1:
        return "sha-1";
        break;
    case OV_HASH_SHA256:
        return "sha-256";
        break;
    case OV_HASH_SHA512:
        return "sha-512";
        break;
    case OV_HASH_MD5:
        return "md5";
        break;
    case OV_HASH_SHA224:
        return "sha-224";
        break;
    case OV_HASH_SHA384:
        return "sha-384";
        break;

    default:
        break;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_hash_function ov_hash_function_from_string(const char *string,
                                              size_t length) {

    if (!string)
        goto error;

    switch (length) {

    case 3:

        if (0 == strncasecmp(string, "md5", length))
            return OV_HASH_MD5;

        break;
    case 4:

        if (0 == strncasecmp(string, "sha1", length))
            return OV_HASH_SHA1;

        break;

    case 5:
        if (0 == strncasecmp(string, "sha-1", length))
            return OV_HASH_SHA1;

        break;

    case 6:

        if (0 == strncasecmp(string, "sha256", length))
            return OV_HASH_SHA256;

        if (0 == strncasecmp(string, "sha512", length))
            return OV_HASH_SHA512;

        if (0 == strncasecmp(string, "sha224", length))
            return OV_HASH_SHA224;

        if (0 == strncasecmp(string, "sha384", length))
            return OV_HASH_SHA384;

        break;

    case 7:

        if (0 == strncasecmp(string, "sha-256", length))
            return OV_HASH_SHA256;

        if (0 == strncasecmp(string, "sha-512", length))
            return OV_HASH_SHA512;

        if (0 == strncasecmp(string, "sha-224", length))
            return OV_HASH_SHA224;

        if (0 == strncasecmp(string, "sha-384", length))
            return OV_HASH_SHA384;

        break;

    default:
        break;
    }

error:
    return OV_HASH_UNSPEC;
}

/*----------------------------------------------------------------------------*/

const EVP_MD *ov_hash_function_to_EVP(ov_hash_function type) {

    switch (type) {

    case OV_HASH_SHA1:
        return EVP_sha1();
        break;
    case OV_HASH_SHA256:
        return EVP_sha256();
        break;
    case OV_HASH_SHA512:
        return EVP_sha512();
        break;
    case OV_HASH_MD5:
        return EVP_md5();
        break;
    case OV_HASH_SHA224:
        return EVP_sha224();
        break;
    case OV_HASH_SHA384:
        return EVP_sha384();
        break;
    default:
        break;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

struct part {

    const void *data;
    size_t length;
};

/*----------------------------------------------------------------------------*/

/* Hash of the parts, or of the strings if there are no parts.
 * FILL / CREATE mode @see ov_hash */
static bool hash_parts(ov_hash_function func, const struct part *parts,
                       const char *strings[], size_t items, uint8_t **result,
                       size_t *result_length) {

    EVP_MD_CTX *ctx = NULL;

    unsigned char md_value[EVP_MAX_MD_SIZE] = {0};
    unsigned int md_len = 0;

    const EVP_MD *name = ov_hash_function_to_EVP(func);
    if (!name)
        goto error;

    ctx = EVP_MD_CTX_new();
    if (!ctx)
        goto error;

    if (1 != EVP_DigestInit_ex(ctx, name, NULL))
        goto error;

    for (size_t i = 0; i < items; i++) {

        const void *data = parts ? parts[i].data : strings[i];
        if (!data)
            goto error;

        size_t length = parts ? parts[i].length : strlen(strings[i]);

        if (1 != EVP_DigestUpdate(ctx, data, length))
            goto error;
    }

    if (1 != EVP_DigestFinal_ex(ctx, md_value, &md_len))
        goto error;

    EVP_MD_CTX_free(ctx);
    ctx = NULL;

    if (!*result) {

        *result = calloc(md_len + 1, sizeof(uint8_t));
        if (!*result)
            goto error;

        *result_length = md_len;
    }

    if (*result_length < md_len)
        goto error;

    memcpy(*result, md_value, md_len);
    *result_length = (size_t)md_len;
    OPENSSL_cleanse(md_value, sizeof(md_value));
    return true;

error:
    OPENSSL_cleanse(md_value, sizeof(md_value));
    if (ctx)
        EVP_MD_CTX_free(ctx);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_hash(ov_hash_function func, const char *array[], size_t array_items,
             uint8_t **result, size_t *result_length) {

    if (!array || array_items < 1 || !result || !result_length)
        return false;

    return hash_parts(func, NULL, array, array_items, result, result_length);
}

/*----------------------------------------------------------------------------*/

bool ov_hash_string(ov_hash_function func, const uint8_t *source,
                    size_t source_length, uint8_t **result,
                    size_t *result_length) {

    if (!source || source_length < 1 || !result || !result_length)
        return false;

    /* The bytes as they are. They used to be copied to the stack and hashed
     * as a string: the hash ended at the first 0, and big sources did not
     * fit on the stack. */

    struct part part = {.data = source, .length = source_length};

    return hash_parts(func, &part, NULL, 1, result, result_length);
}
