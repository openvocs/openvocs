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
        @file           ov_crypto_util.c
        @author         Markus Töpfer
        @date           2026-12-16

        @ingroup        ov_encryption

        Implementation of ov_crypto_util.h

        ------------------------------------------------------------------------
*/
#include "../include/ov_crypto_util.h"

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/x509.h>

#include <errno.h>
#include <limits.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

static const EVP_MD *alg_to_evp(ov_crypto_hash_alg alg) {

    switch (alg) {
    case OV_CRYPTO_HASH_MD5:
        return EVP_md5();
    case OV_CRYPTO_HASH_SHA1:
        return EVP_sha1();
    case OV_CRYPTO_HASH_SHA224:
        return EVP_sha224();
    case OV_CRYPTO_HASH_SHA256:
        return EVP_sha256();
    case OV_CRYPTO_HASH_SHA384:
        return EVP_sha384();
    case OV_CRYPTO_HASH_SHA512:
        return EVP_sha512();
    default:
        return NULL;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_crypto_random_bytes(uint8_t *out, size_t size) {

    if (!out || (0 == size) || ((size_t)INT_MAX < size)) return false;

    if (1 == RAND_bytes(out, (int)size)) return true;

    ERR_clear_error();
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_crypto_cleanse(void *ptr, size_t size) {

    if (!ptr || (0 == size)) return;
    OPENSSL_cleanse(ptr, size);
}

/*----------------------------------------------------------------------------*/

bool ov_crypto_memcmp(const void *a, const void *b, size_t size) {

    if (!a || !b) return false;
    return 0 == CRYPTO_memcmp(a, b, size);
}

/*----------------------------------------------------------------------------*/

bool ov_crypto_hash(ov_crypto_hash_alg alg, const uint8_t *data, size_t size,
                    uint8_t *out, size_t *out_size) {

    if (!out || !out_size || (!data && (0 < size))) return false;

    const EVP_MD *md = alg_to_evp(alg);
    if (!md) return false;

    const int md_size = EVP_MD_size(md);
    if ((0 >= md_size) || (*out_size < (size_t)md_size)) return false;

    unsigned int len = 0;
    static const uint8_t empty = 0;
    const uint8_t *src = data ? data : &empty;

    if (1 != EVP_Digest(src, size, out, &len, md, NULL)) {
        ERR_clear_error(); // else the next one to ask for its error gets it
        return false;
    }

    *out_size = (size_t)len;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_crypto_hash_fd(ov_crypto_hash_alg alg, int fd, uint8_t *out,
                       size_t *out_size, uint64_t *bytes_read) {

    if ((0 > fd) || !out || !out_size) return false;

    const EVP_MD *md = alg_to_evp(alg);
    if (!md) return false;

    const int md_size = EVP_MD_size(md);
    if ((0 >= md_size) || (*out_size < (size_t)md_size)) return false;

    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx) return false;

    uint8_t buffer[65536];
    uint64_t total = 0;
    unsigned int len = 0;

    bool ok = (1 == EVP_DigestInit_ex(ctx, md, NULL));

    while (ok) {

        ssize_t n = read(fd, buffer, sizeof(buffer));

        if ((0 > n) && (EINTR == errno)) continue;
        if (0 > n) {
            ok = false;
            break;
        }
        if (0 == n) break;

        total += (uint64_t)n;
        ok = (1 == EVP_DigestUpdate(ctx, buffer, (size_t)n));
    }

    ok = ok && (1 == EVP_DigestFinal_ex(ctx, out, &len));
    EVP_MD_CTX_free(ctx);
    if (!ok) ERR_clear_error();
    OPENSSL_cleanse(buffer, sizeof(buffer));

    if (!ok) return false;

    *out_size = (size_t)len;
    if (bytes_read) *bytes_read = total;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_crypto_hmac(ov_crypto_hash_alg alg, const uint8_t *data,
                    size_t data_size, const void *key, size_t key_size,
                    uint8_t *out, size_t *out_size) {

    if (!out || !out_size || (!data && (0 < data_size)) ||
        (!key && (0 < key_size)) || ((size_t)INT_MAX < key_size))
        return false;

    const EVP_MD *md = alg_to_evp(alg);
    if (!md) return false;

    const int md_size = EVP_MD_size(md);
    if ((0 >= md_size) || (*out_size < (size_t)md_size)) return false;

    static const uint8_t empty = 0;
    const uint8_t *msg = data ? data : &empty;
    const void *k = key ? key : (const void *)&empty;
    unsigned int len = 0;

    if (!HMAC(md, k, (int)key_size, msg, data_size, out, &len)) {
        ERR_clear_error();
        return false;
    }

    *out_size = (size_t)len;
    return true;
}

/*----------------------------------------------------------------------------*/

const char *ov_crypto_default_ca_file(void) {

    return X509_get_default_cert_file();
}

/*----------------------------------------------------------------------------*/

const char *ov_crypto_default_ca_dir(void) {

    return X509_get_default_cert_dir();
}
