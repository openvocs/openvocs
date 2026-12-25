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
        @file           ov_hmac.c
        @author         Markus Toepfer

        @date           2019-03-08

        @ingroup        ov_hmac

        @brief          Implementation of


        ------------------------------------------------------------------------
*/
#include "../include/ov_hmac.h"

#include <limits.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/hmac.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

bool ov_hmac(ov_hash_function type, const uint8_t *buffer, size_t size,
             const void *key, size_t key_len, uint8_t *result,
             size_t *result_len) {

    unsigned char mac[EVP_MAX_MD_SIZE] = {0};
    unsigned int mac_len = 0;

    if (!buffer || !key || !result || !result_len)
        goto error;

    // the key length is an int for openssl
    if (key_len > INT_MAX)
        goto error;

    const EVP_MD *hash_func = ov_hash_function_to_EVP(type);
    if (!hash_func)
        goto error;

    /* Into a buffer which is big enough for any hash, with the length
     * openssl uses: result might be too small, and result_len is no
     * unsigned int. */

    if (!HMAC(hash_func, key, (int)key_len, buffer, size, mac, &mac_len)) {
        ERR_clear_error(); // else the next one to ask for its error gets it
        goto error;
    }

    if ((size_t)mac_len > *result_len)
        goto error;

    memcpy(result, mac, mac_len);
    *result_len = mac_len;

    OPENSSL_cleanse(mac, sizeof(mac));
    return true;

error:
    OPENSSL_cleanse(mac, sizeof(mac));
    return false;
}
