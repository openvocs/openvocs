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
*/
#include "fuzz.h"

#include <openssl/ssl.h>
#include <ov_ice_proxy/ov_ice_proxy_generic_dtls_cookie.h>

static SSL_CTX *g_ctx = NULL;

static SSL_CTX *get_ctx(void) {
    if (!g_ctx)
        g_ctx = SSL_CTX_new(DTLS_server_method());
    return g_ctx;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size < 6 || size > 4096)
        return 0;

    SSL_CTX *ctx = get_ctx();
    if (!ctx)
        return 0;

    ov_ice_proxy_generic_dtls_cookie_store *store =
        ov_ice_proxy_generic_dtls_cookie_store_create();
    if (!store)
        return 0;

    size_t qty = (size_t)(data[0] % 8) + 1;
    size_t len = (size_t)(data[1] % 32) + 8;

    if (!ov_ice_proxy_generic_dtls_cookie_store_initialize(store, qty, len)) {
        store = ov_ice_proxy_generic_dtls_cookie_store_free(store);
        return 0;
    }

    if (ov_ice_proxy_generic_dtls_cookie_store_attach(store, ctx)) {
        SSL *ssl = SSL_new(ctx);
        if (ssl) {
            ov_socket_data peer = {0};
            peer.port = (uint16_t)((data[2] << 8) | data[3]);
            if (data[4] & 1) {
                peer.sa.ss_family = AF_INET6;
                snprintf(peer.host, sizeof(peer.host), "2001:db8::%x",
                         (unsigned)data[5]);
            } else {
                peer.sa.ss_family = AF_INET;
                snprintf(peer.host, sizeof(peer.host), "127.0.0.%u",
                         (unsigned)(data[5] % 254 + 1));
            }

            if (ov_ice_proxy_generic_dtls_cookie_set_peer(ssl, &peer)) {
                unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
                unsigned int cookie_len = 0;

                if (1 == ov_ice_proxy_generic_dtls_cookie_generate(
                             ssl, cookie, &cookie_len)) {
                    FUZZ_CHECK(1 == ov_ice_proxy_generic_dtls_cookie_verify(
                                        ssl, cookie, cookie_len));
                    if (ov_ice_proxy_generic_dtls_cookie_store_initialize(
                            store, qty, len)) {
                        FUZZ_CHECK(1 == ov_ice_proxy_generic_dtls_cookie_verify(
                                            ssl, cookie, cookie_len));
                    }
                }

                (void)ov_ice_proxy_generic_dtls_cookie_verify(
                    ssl, data + 6, (unsigned int)(size - 6));
            }
            SSL_free(ssl);
        }
        ov_ice_proxy_generic_dtls_cookie_store_attach(NULL, ctx);
    }

    store = ov_ice_proxy_generic_dtls_cookie_store_free(store);
    return 0;
}
