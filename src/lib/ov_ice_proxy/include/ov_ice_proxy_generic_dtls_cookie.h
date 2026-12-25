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
        @file           ov_ice_proxy_generic_dtls_cookie.h
        @author         Markus Toepfer

        @date           2024-07-26


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_proxy_generic_dtls_cookie_h
#define ov_ice_proxy_generic_dtls_cookie_h

#include <openssl/ssl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ov_net/ov_socket.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque store managing rotating DTLS stateless cookie HMAC keys. */
typedef struct ov_ice_proxy_generic_dtls_cookie_store
    ov_ice_proxy_generic_dtls_cookie_store;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Allocate and return a new DTLS cookie key store. */
ov_ice_proxy_generic_dtls_cookie_store *
ov_ice_proxy_generic_dtls_cookie_store_create(void);

/*----------------------------------------------------------------------------*/

/** Free a DTLS cookie key store and erase its keys. */
ov_ice_proxy_generic_dtls_cookie_store *
ov_ice_proxy_generic_dtls_cookie_store_free(
    ov_ice_proxy_generic_dtls_cookie_store *self);

/*----------------------------------------------------------------------------*/

/**
 *  (Re) initialize the store with the amount (quantity) of keys with a given
 *  quality (length in bytes).
 *
 *  This function generates quantity new keys. The keys replaced stay valid
 *  for verification until the next call.
 *
 *  @param self     instance pointer
 *  @param quantity amount of cookies to use
 *  @param length   length of the cookies to be created.
 */
bool ov_ice_proxy_generic_dtls_cookie_store_initialize(
    ov_ice_proxy_generic_dtls_cookie_store *self, size_t quantity,
    size_t length);

/*----------------------------------------------------------------------------*/

/**
 *  Use the store for the cookies of all SSL of ctx.
 *
 *  The store MUST outlive ctx, or be detached with store NULL before it is
 *  freed.
 */
bool ov_ice_proxy_generic_dtls_cookie_store_attach(
    ov_ice_proxy_generic_dtls_cookie_store *self, SSL_CTX *ctx);

/*----------------------------------------------------------------------------*/

/**
 *  Set the address of the peer of ssl.
 *
 *  A cookie is valid for the address it was generated for only. Without the
 *  address no cookie is generated nor accepted.
 */
bool ov_ice_proxy_generic_dtls_cookie_set_peer(SSL *ssl,
                                               const ov_socket_data *peer);

/*----------------------------------------------------------------------------*/

/**
 *  true if the cookie was generated for the address peer under the current
 *  or the previous keys of the store: the check of
 *  ov_ice_proxy_generic_dtls_cookie_verify without an SSL.
 */
bool ov_ice_proxy_generic_dtls_cookie_store_verify(
    ov_ice_proxy_generic_dtls_cookie_store *self, const ov_socket_data *peer,
    const uint8_t *cookie, size_t cookie_len);

/*----------------------------------------------------------------------------*/

/**
 *  Function to be used in SSL_CTX_set_cookie_verify_cb
 *
 *  1 if the cookie was generated for the peer of ssl under the current or
 *  the previous keys of the store attached to the context of ssl.
 */
int ov_ice_proxy_generic_dtls_cookie_verify(SSL *ssl,
                                            const unsigned char *cookie,
                                            unsigned int cookie_len);

/*----------------------------------------------------------------------------*/

/**
 *  Function to be used in SSL_CTX_set_cookie_generate_cb
 *
 *  The cookie is the HMAC-SHA256 of the address of the peer, see
 *  ov_ice_proxy_generic_dtls_cookie_set_peer, under one of the keys of the
 *  store attached to the context of ssl.
 */
int ov_ice_proxy_generic_dtls_cookie_generate(SSL *ssl, unsigned char *cookie,
                                              unsigned int *cookie_len);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_proxy_generic_dtls_cookie_h */
