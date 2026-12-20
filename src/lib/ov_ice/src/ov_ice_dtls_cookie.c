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
        @file           ov_ice_dtls_cookie.c
        @author         Markus

        @date           2024-09-11


        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_dtls_cookie.h"
#include "../include/ov_ice.h"

#include <ov_base/ov_data_function.h>
#include <ov_encryption/ov_dtls_cookie.h>

#define OV_ICE_DTLS_COOKIE_STORE_MAGIC_BYTES 0xcc00

struct ov_ice_dtls_cookie_store {

    uint16_t magic_bytes;
    ov_dtls_cookie_store *store;
};

/*----------------------------------------------------------------------------*/

ov_ice_dtls_cookie_store *ov_ice_dtls_cookie_store_create(void) {

    ov_ice_dtls_cookie_store *self =
        calloc(1, sizeof(ov_ice_dtls_cookie_store));
    if (!self)
        return NULL;

    self->magic_bytes = OV_ICE_DTLS_COOKIE_STORE_MAGIC_BYTES;
    self->store = ov_dtls_cookie_store_create();
    if (!self->store) {
        free(self);
        return NULL;
    }

    return self;
}

/*----------------------------------------------------------------------------*/

ov_ice_dtls_cookie_store *
ov_ice_dtls_cookie_store_free(ov_ice_dtls_cookie_store *self) {

    if (!self || (OV_ICE_DTLS_COOKIE_STORE_MAGIC_BYTES != self->magic_bytes))
        return self;

    self->store = ov_dtls_cookie_store_free(self->store);
    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_dtls_cookie_store_initialize(ov_ice_dtls_cookie_store *self,
                                         size_t quantity, size_t length) {

    if (!self || (OV_ICE_DTLS_COOKIE_STORE_MAGIC_BYTES != self->magic_bytes))
        return false;

    return ov_dtls_cookie_store_rotate(self->store, quantity, length);
}

/*----------------------------------------------------------------------------*/

static ov_ice_pair *pair_of_ssl(SSL *ssl) {

    if (!ssl)
        return NULL;

    BIO *bio = SSL_get_wbio(ssl);
    if (!bio)
        return NULL;

    ov_ice_pair *pair = ov_ice_pair_cast(BIO_get_data(bio));

    if (!pair || !pair->remote || !pair->stream || !pair->stream->session)
        return NULL;

    return pair;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_dtls_cookie_store_verify(ov_ice_dtls_cookie_store *self,
                                     const char *host, uint16_t port,
                                     const uint8_t *cookie, size_t cookie_len) {

    if (!self || (OV_ICE_DTLS_COOKIE_STORE_MAGIC_BYTES != self->magic_bytes) ||
        !host || !cookie || (0 == cookie_len) ||
        (cookie_len > DTLS1_COOKIE_LENGTH))
        return false;

    return ov_dtls_cookie_store_verify_for_peer(self->store, host, port, cookie,
                                                (unsigned int)cookie_len);
}

/*----------------------------------------------------------------------------*/

int ov_ice_dtls_cookie_verify(SSL *ssl, const unsigned char *cookie,
                              unsigned int cookie_len) {

    ov_ice_pair *pair = pair_of_ssl(ssl);
    if (!pair || !cookie)
        return 0;

    ov_ice_dtls_cookie_store *self =
        ov_ice_get_dtls_cookies(pair->stream->session->ice);
    if (!self || (OV_ICE_DTLS_COOKIE_STORE_MAGIC_BYTES != self->magic_bytes))
        return 0;

    /* An SSL a cookie was returned to is marked: the peer showed to receive
     * at the address (ov_ice_stream_drop_unanswered_candidate) */

    if (ov_dtls_cookie_store_verify_for_peer(self->store, pair->remote->addr,
                                             (uint16_t)pair->remote->port,
                                             cookie, cookie_len))
        return ov_dtls_cookie_mark_returned(ssl) ? 1 : 0;

    /* The selected pair takes the cookie of the address of another pair of
     * its stream as well: the peer got its HelloVerifyRequest there, the
     * pair of another of its addresses was selected then, and the peer
     * returns the cookie from there (RFC 6347 4.2.1 lets a client go on
     * with the cookie it has). A second HelloVerifyRequest is ignored by
     * the client (OpenSSL): the peer was never answered. The address of
     * the selected pair is checked by ICE, and so is the other address: a
     * check of it succeeded. A peer reflexive candidate which was not
     * checked may be of anybody who sent a captured Binding request again;
     * a signaled one which was not checked may be of anybody who has that
     * address (a private address of the peer, in the LAN of a stranger):
     * whoever got a cookie there returned it from the address of the
     * selected pair (spoofed), and its handshake was the one of the
     * selected pair until its deadline - the peer was not answered. */

    ov_ice_stream *stream = pair->stream;

    if (!stream || (pair != stream->selected))
        return 0;

    for (ov_ice_pair *other = stream->pairs; other;
         other = ov_node_next(other)) {

        if ((other == pair) || !other->remote)
            continue;

        if ((OV_ICE_PAIR_SUCCESS != other->state) &&
            (0 == other->success_count))
            continue;

        if (ov_dtls_cookie_store_verify_for_peer(
                self->store, other->remote->addr, (uint16_t)other->remote->port,
                cookie, cookie_len))
            return ov_dtls_cookie_mark_returned(ssl) ? 1 : 0;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

int ov_ice_dtls_cookie_generate(SSL *ssl, unsigned char *cookie,
                                unsigned int *cookie_len) {

    ov_ice_pair *pair = pair_of_ssl(ssl);
    if (!pair || !cookie || !cookie_len)
        return 0;

    ov_ice_dtls_cookie_store *self =
        ov_ice_get_dtls_cookies(pair->stream->session->ice);
    if (!self || (OV_ICE_DTLS_COOKIE_STORE_MAGIC_BYTES != self->magic_bytes))
        return 0;

    return ov_dtls_cookie_store_generate_for_peer(
               self->store, pair->remote->addr, (uint16_t)pair->remote->port,
               cookie, cookie_len)
               ? 1
               : 0;
}
