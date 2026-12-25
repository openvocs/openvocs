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
        @file           ov_crypto_util.h
        @author         Markus Töpfer
        @date           2026-12-16

        @ingroup        ov_encryption

        Cryptographic utility primitives encapsulating OpenSSL without exposing
        any OpenSSL headers to callers.

        ------------------------------------------------------------------------
*/
#ifndef ov_crypto_util_h
#define ov_crypto_util_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Supported cryptographic hash algorithms (no OpenSSL header dependency). */
typedef enum ov_crypto_hash_alg {

    OV_CRYPTO_HASH_UNSPEC = 0,
    OV_CRYPTO_HASH_MD5,
    OV_CRYPTO_HASH_SHA1,
    OV_CRYPTO_HASH_SHA224,
    OV_CRYPTO_HASH_SHA256,
    OV_CRYPTO_HASH_SHA384,
    OV_CRYPTO_HASH_SHA512

} ov_crypto_hash_alg;

/** Bytes of a digest of MD5. */
#define OV_CRYPTO_MD5_SIZE 16
/** Bytes of a digest of SHA1. */
#define OV_CRYPTO_SHA1_SIZE 20
/** Bytes of a digest of SHA224. */
#define OV_CRYPTO_SHA224_SIZE 28
/** Bytes of a digest of SHA256. */
#define OV_CRYPTO_SHA256_SIZE 32
/** Bytes of a digest of SHA384. */
#define OV_CRYPTO_SHA384_SIZE 48
/** Bytes of a digest of SHA512. */
#define OV_CRYPTO_SHA512_SIZE 64
/** Bytes of the largest digest. */
#define OV_CRYPTO_MAX_DIGEST_SIZE 64

/*----------------------------------------------------------------------------*/

/**
 * Fill @p out with @p size cryptographically secure random bytes.
 * @returns false on invalid arguments or RNG failure.
 */
bool ov_crypto_random_bytes(uint8_t *out, size_t size);

/*----------------------------------------------------------------------------*/

/**
 * Securely erase sensitive memory (cannot be optimized away by the compiler).
 */
void ov_crypto_cleanse(void *ptr, size_t size);

/*----------------------------------------------------------------------------*/

/**
 * Constant-time comparison of @p size bytes at @p a and @p b.
 * @returns true if both pointers are valid and all @p size bytes are equal.
 */
bool ov_crypto_memcmp(const void *a, const void *b, size_t size);

/*----------------------------------------------------------------------------*/

/**
 * Compute a one-shot cryptographic digest of @p data[0..size).
 *
 * @param alg      Hash algorithm
 * @param data     Input buffer (may be NULL only if size == 0)
 * @param size     Input length in bytes
 * @param out      Caller-supplied output buffer
 * @param out_size In: capacity of @p out in bytes; Out: digest length written
 * @returns false on error or insufficient output capacity
 */
bool ov_crypto_hash(ov_crypto_hash_alg alg, const uint8_t *data, size_t size,
                    uint8_t *out, size_t *out_size);

/*----------------------------------------------------------------------------*/

/**
 * Stream and hash all remaining bytes from file descriptor @p fd until EOF.
 * Handles EINTR transparently.
 *
 * @param alg        Hash algorithm
 * @param fd         Open readable file descriptor
 * @param out        Caller-supplied output buffer
 * @param out_size   In: capacity of @p out in bytes; Out: digest length written
 * @param bytes_read Optional output receiving total bytes read (may be NULL)
 * @returns false on error, read failure, or insufficient output capacity
 */
bool ov_crypto_hash_fd(ov_crypto_hash_alg alg, int fd, uint8_t *out,
                       size_t *out_size, uint64_t *bytes_read);

/*----------------------------------------------------------------------------*/

/**
 * Compute an HMAC over @p data[0..data_size) using @p key[0..key_size).
 *
 * @param alg       Hash algorithm
 * @param data      Input message (may be NULL only if data_size == 0)
 * @param data_size Message length in bytes
 * @param key       HMAC secret key (may be NULL only if key_size == 0)
 * @param key_size  Key length in bytes
 * @param out       Caller-supplied output buffer
 * @param out_size  In: capacity of @p out in bytes; Out: MAC length written
 * @returns false on error or insufficient output capacity
 */
bool ov_crypto_hmac(ov_crypto_hash_alg alg, const uint8_t *data,
                    size_t data_size, const void *key, size_t key_size,
                    uint8_t *out, size_t *out_size);

/*----------------------------------------------------------------------------*/

/**
 * Return the default TLS CA bundle file path configured in the crypto library.
 */
const char *ov_crypto_default_ca_file(void);

/*----------------------------------------------------------------------------*/

/**
 * Return the default TLS CA directory path configured in the crypto library.
 */
const char *ov_crypto_default_ca_dir(void);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_crypto_util_h */
