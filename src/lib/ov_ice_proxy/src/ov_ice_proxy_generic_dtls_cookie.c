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
        @file           ov_ice_proxy_generic_dtls_cookie.c
        @author         Markus

        @date           2024-07-26


        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_proxy_generic_dtls_cookie.h"

#include <ov_base/ov_data_function.h>
#include <ov_encryption/ov_dtls_cookie.h>

#define ov_ice_proxy_generic_dtls_COOKIE_STORE_MAGIC_BYTES 0xcc02

struct ov_ice_proxy_generic_dtls_cookie_store {

    uint16_t magic_bytes;
    ov_dtls_cookie_store *store;
};

/*----------------------------------------------------------------------------*/

ov_ice_proxy_generic_dtls_cookie_store *
ov_ice_proxy_generic_dtls_cookie_store_create(void) {

    ov_ice_proxy_generic_dtls_cookie_store *self =
        calloc(1, sizeof(ov_ice_proxy_generic_dtls_cookie_store));
    if (!self)
        return NULL;

    self->magic_bytes = ov_ice_proxy_generic_dtls_COOKIE_STORE_MAGIC_BYTES;
    self->store = ov_dtls_cookie_store_create();
    if (!self->store) {
        free(self);
        return NULL;
    }

    return self;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_generic_dtls_cookie_store *
ov_ice_proxy_generic_dtls_cookie_store_free(
    ov_ice_proxy_generic_dtls_cookie_store *self) {

    if (!self)
        return NULL;

    if (self->magic_bytes != ov_ice_proxy_generic_dtls_COOKIE_STORE_MAGIC_BYTES)
        return self;

    self->store = ov_dtls_cookie_store_free(self->store);
    self->magic_bytes = 0;
    return ov_data_pointer_free(self);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_generic_dtls_cookie_store_initialize(
    ov_ice_proxy_generic_dtls_cookie_store *self, size_t quantity,
    size_t length) {

    if (!self ||
        (self->magic_bytes !=
         ov_ice_proxy_generic_dtls_COOKIE_STORE_MAGIC_BYTES))
        return false;

    return ov_dtls_cookie_store_initialize(self->store, quantity, length);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_generic_dtls_cookie_store_attach(
    ov_ice_proxy_generic_dtls_cookie_store *self, SSL_CTX *ctx) {

    if (!ctx)
        return false;

    if (!self)
        return ov_dtls_cookie_store_attach(NULL, ctx);

    if (self->magic_bytes != ov_ice_proxy_generic_dtls_COOKIE_STORE_MAGIC_BYTES)
        return false;

    return ov_dtls_cookie_store_attach(self->store, ctx);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_generic_dtls_cookie_set_peer(SSL *ssl,
                                               const ov_socket_data *peer) {

    return ov_dtls_cookie_set_peer(ssl, peer);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_generic_dtls_cookie_store_verify(
    ov_ice_proxy_generic_dtls_cookie_store *self, const ov_socket_data *peer,
    const uint8_t *cookie, size_t cookie_len) {

    if (!self || !peer || (0 == peer->host[0]) || !cookie ||
        (0 == cookie_len) || (cookie_len > DTLS1_COOKIE_LENGTH))
        return false;

    if (self->magic_bytes != ov_ice_proxy_generic_dtls_COOKIE_STORE_MAGIC_BYTES)
        return false;

    return ov_dtls_cookie_store_verify_for_peer(self->store, peer->host,
                                                peer->port, cookie,
                                                (unsigned int)cookie_len);
}

/*----------------------------------------------------------------------------*/

int ov_ice_proxy_generic_dtls_cookie_verify(SSL *ssl,
                                            const unsigned char *cookie,
                                            unsigned int cookie_len) {

    return ov_dtls_cookie_verify(ssl, cookie, cookie_len);
}

/*----------------------------------------------------------------------------*/

int ov_ice_proxy_generic_dtls_cookie_generate(SSL *ssl, unsigned char *cookie,
                                              unsigned int *cookie_len) {

    return ov_dtls_cookie_generate(ssl, cookie, cookie_len);
}
