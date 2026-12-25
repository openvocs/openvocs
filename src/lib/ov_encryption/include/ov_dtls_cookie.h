/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 Spacecomms GmbH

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
        @file           ov_dtls_cookie.h

        Canonical thread-safe, peer-bound HMAC-SHA256 DTLS cookie store
        shared by ov_dtls, ov_ice, and ov_ice_proxy (RFC 6347 §4.2.1).

        ------------------------------------------------------------------------
*/
#ifndef ov_dtls_cookie_h
#define ov_dtls_cookie_h

#include <openssl/ssl.h>
#include <ov_net/ov_socket.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Upper bound on keys per bank in bank-rotation mode. */
#define OV_DTLS_COOKIE_KEYS_MAX 1000
/** Upper bound on secret generations in generation-rotation mode. */
#define OV_DTLS_COOKIE_GENERATIONS_MAX 64
/** Minimum key length in bank-rotation mode (octets, 128-bit security). */
#define OV_DTLS_COOKIE_KEY_MIN_LENGTH 16
/** Minimum truncated cookie length in generation-rotation mode (octets). */
#define OV_DTLS_COOKIE_OCTETS_MIN 8
/** Maximum cookie length in generation-rotation mode (HMAC-SHA256 size). */
#define OV_DTLS_COOKIE_OCTETS_MAX 32

/** Opaque thread-safe DTLS cookie secret store. */
typedef struct ov_dtls_cookie_store ov_dtls_cookie_store;

/*
 *      ------------------------------------------------------------------------
 *
 *      LIFECYCLE & ROTATION
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new, empty DTLS cookie store. */
ov_dtls_cookie_store *ov_dtls_cookie_store_create(void);

/** Cleanse all secret material and free a DTLS cookie store; returns NULL. */
ov_dtls_cookie_store *ov_dtls_cookie_store_free(ov_dtls_cookie_store *self);

/**
 * Bank-rotation mode: generate `quantity` random keys of `length` bytes each
 * into the active bank and move the previously active bank into the previous
 * bank so in-flight handshakes remain valid until the next renewal.
 *
 * @param self     store instance
 * @param quantity number of keys (1 .. OV_DTLS_COOKIE_KEYS_MAX)
 * @param length   bytes per key (OV_DTLS_COOKIE_KEY_MIN_LENGTH .. DTLS1_COOKIE_LENGTH)
 * @returns true on success, false on invalid arguments or allocation failure.
 */
bool ov_dtls_cookie_store_initialize(ov_dtls_cookie_store *self,
                                     size_t quantity, size_t length);

/**
 * Generation-rotation mode: generate one new 32-byte secret, shift older
 * generations down (keeping up to `max_generations`, clamped to
 * 1..OV_DTLS_COOKIE_GENERATIONS_MAX), and set emitted cookie length to
 * `cookie_octets` (clamped to OV_DTLS_COOKIE_OCTETS_MIN..OV_DTLS_COOKIE_OCTETS_MAX).
 *
 * @param self            store instance
 * @param max_generations maximum generations to keep (>= 1)
 * @param cookie_octets   desired cookie length in bytes (>= 2)
 * @returns true on success, false on invalid arguments or CSPRNG failure.
 */
bool ov_dtls_cookie_store_rotate(ov_dtls_cookie_store *self,
                                 size_t max_generations, size_t cookie_octets);

/*
 *      ------------------------------------------------------------------------
 *
 *      INSPECTION HELPERS
 *
 *      ------------------------------------------------------------------------
 */

/** Return the number of active keys (or generations) in the store. */
size_t ov_dtls_cookie_store_key_count(const ov_dtls_cookie_store *self);

/** Return the number of keys retained in the previous bank (0 in generation mode). */
size_t ov_dtls_cookie_store_previous_key_count(const ov_dtls_cookie_store *self);

/** Return the byte length of each key in the active bank (or 32 in generation mode). */
size_t ov_dtls_cookie_store_key_length(const ov_dtls_cookie_store *self);

/** Return the byte length of cookies emitted by this store. */
size_t ov_dtls_cookie_store_cookie_length(const ov_dtls_cookie_store *self);

/*
 *      ------------------------------------------------------------------------
 *
 *      DIRECT PEER COOKIE GENERATION & VERIFICATION
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Compute a peer-bound HMAC-SHA256 DTLS cookie for (host, port) using the
 * store's active secret(s).
 *
 * @param self       store instance
 * @param host       peer host string (non-empty)
 * @param port       peer port
 * @param cookie     output buffer (capacity at least DTLS1_COOKIE_LENGTH)
 * @param cookie_len receives emitted cookie length
 * @returns true on success, false if store is empty or inputs are invalid.
 */
bool ov_dtls_cookie_store_generate_for_peer(ov_dtls_cookie_store *self,
                                            const char *host, uint16_t port,
                                            unsigned char *cookie,
                                            unsigned int *cookie_len);

/**
 * Verify a peer-bound HMAC-SHA256 DTLS cookie for (host, port) in constant
 * time against all active and retained keys/generations.
 *
 * @param self       store instance
 * @param host       peer host string (non-empty)
 * @param port       peer port
 * @param cookie     received cookie bytes
 * @param cookie_len received cookie length
 * @returns true if valid, false otherwise.
 */
bool ov_dtls_cookie_store_verify_for_peer(ov_dtls_cookie_store *self,
                                          const char *host, uint16_t port,
                                          const unsigned char *cookie,
                                          unsigned int cookie_len);

/*
 *      ------------------------------------------------------------------------
 *
 *      OPENSSL SSL / SSL_CTX INTEGRATION
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Attach a cookie store to an OpenSSL SSL_CTX via ex_data. Pass self == NULL
 * to detach before freeing the store.
 */
bool ov_dtls_cookie_store_attach(ov_dtls_cookie_store *self, SSL_CTX *ctx);

/**
 * Bind the peer address to an OpenSSL SSL object for cookie generation and
 * verification. Without a peer address, no cookie is generated or accepted.
 */
bool ov_dtls_cookie_set_peer(SSL *ssl, const ov_socket_data *peer);

/**
 * Mark the SSL as one a valid cookie was returned to: the peer showed to
 * receive at its address. ov_dtls_cookie_verify marks the SSL itself; a
 * cookie callback of its own marks it with this function.
 */
bool ov_dtls_cookie_mark_returned(SSL *ssl);

/**
 * true if a valid cookie was returned to the SSL (see
 * ov_dtls_cookie_mark_returned). An association of a server which is not
 * marked was started by a ClientHello without cookie (DTLS 1.3, answered
 * with a HelloRetryRequest): anybody can send one with any source address.
 */
bool ov_dtls_cookie_is_returned(const SSL *ssl);

/** OpenSSL SSL_CTX_set_cookie_generate_cb callback. */
int ov_dtls_cookie_generate(SSL *ssl, unsigned char *cookie,
                            unsigned int *cookie_len);

/** OpenSSL SSL_CTX_set_cookie_verify_cb callback. */
int ov_dtls_cookie_verify(SSL *ssl, const unsigned char *cookie,
                          unsigned int cookie_len);

/** OpenSSL SSL_CTX_set_stateless_cookie_generate_cb callback. */
int ov_dtls_cookie_stateless_generate(SSL *ssl, unsigned char *cookie,
                                      size_t *cookie_len);

/** OpenSSL SSL_CTX_set_stateless_cookie_verify_cb callback. */
int ov_dtls_cookie_stateless_verify(SSL *ssl, const unsigned char *cookie,
                                    size_t cookie_len);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_dtls_cookie_h */
