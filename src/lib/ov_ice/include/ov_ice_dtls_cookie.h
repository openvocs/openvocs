/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ice_dtls_cookie.h
        @author         Markus Töpfer

        @date           2024-09-11


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_dtls_cookie_h
#define ov_ice_dtls_cookie_h

#include <openssl/ssl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque ICE DTLS cookie secret store. */
typedef struct ov_ice_dtls_cookie_store ov_ice_dtls_cookie_store;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new ICE DTLS cookie store. */
ov_ice_dtls_cookie_store *ov_ice_dtls_cookie_store_create(void);

/*----------------------------------------------------------------------------*/

/** Free an ICE DTLS cookie store and return NULL. */
ov_ice_dtls_cookie_store *
ov_ice_dtls_cookie_store_free(ov_ice_dtls_cookie_store *self);

/*----------------------------------------------------------------------------*/

/**
 *  Add a new secret to the store and set the length of the cookies. The
 *  store keeps up to `quantity` secrets, the oldest one is dropped: call
 *  this function again to renew them.
 *
 *  A cookie is the HMAC of the address of the peer: it is valid for the
 *  address it was sent to. Each ov_ice has a store of its own.
 *
 *  @param self     instance pointer
 *  @param quantity amount of secrets to keep (up to 64)
 *  @param length   length of the cookies to be created (8 to 32 octets)
 */
bool ov_ice_dtls_cookie_store_initialize(ov_ice_dtls_cookie_store *self,
                                         size_t quantity, size_t length);

/*----------------------------------------------------------------------------*/

/**
 *  true if the cookie was generated for the address host:port with one of
 *  the secrets of the store: the check of ov_ice_dtls_cookie_verify without
 *  an SSL.
 */
bool ov_ice_dtls_cookie_store_verify(ov_ice_dtls_cookie_store *self,
                                     const char *host, uint16_t port,
                                     const uint8_t *cookie, size_t cookie_len);

/*----------------------------------------------------------------------------*/

/**
 *  Function to be used in SSL_CTX_set_cookie_verify_cb: 1 if the cookie is
 *  one of the address of the pair of the SSL. The selected pair of a stream
 *  takes the cookie of the address of another pair of the stream as well,
 *  if a check of that address succeeded: the peer got its
 *  HelloVerifyRequest there, before this pair was selected. An SSL a cookie
 *  is taken for is marked (ov_dtls_cookie_mark_returned).
 */
int ov_ice_dtls_cookie_verify(SSL *ssl, const unsigned char *cookie,
                              unsigned int cookie_len);

/*----------------------------------------------------------------------------*/

/**
 *  Function to be used in SSL_CTX_set_cookie_generate_cb
 */
int ov_ice_dtls_cookie_generate(SSL *ssl, unsigned char *cookie,
                                unsigned int *cookie_len);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_core_dtls_cookie_h */
