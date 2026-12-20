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
        @file           ov_ice_proxy_generic_dtls_cookie_test.c
        @author         Markus

        @date           2024-07-26


        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_generic_dtls_cookie.c"
#include <openssl/ssl.h>
#include <string.h>
#include <ov_encryption/ov_hash.h>
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

static SSL *peer_ssl(SSL_CTX *ctx, const char *host, uint16_t port) {

    SSL *ssl = SSL_new(ctx);
    if (!ssl)
        return NULL;

    ov_socket_data peer = {0};
    strncpy(peer.host, host, OV_HOST_NAME_MAX - 1);
    peer.port = port;

    if (!ov_ice_proxy_generic_dtls_cookie_set_peer(ssl, &peer)) {
        SSL_free(ssl);
        return NULL;
    }

    return ssl;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_generic_dtls_cookie_store_create(void) {

    ov_ice_proxy_generic_dtls_cookie_store *store =
        ov_ice_proxy_generic_dtls_cookie_store_create();
    testrun(store);
    testrun(store->store);
    testrun(0 == ov_dtls_cookie_store_key_count(store->store));
    testrun(0 == ov_dtls_cookie_store_previous_key_count(store->store));

    // no global store any longer, two stores are independent
    ov_ice_proxy_generic_dtls_cookie_store *other =
        ov_ice_proxy_generic_dtls_cookie_store_create();
    testrun(other);
    testrun(other != store);

    testrun(NULL == ov_ice_proxy_generic_dtls_cookie_store_free(store));
    testrun(NULL == ov_ice_proxy_generic_dtls_cookie_store_free(other));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_generic_dtls_cookie_store_free(void) {

    testrun(NULL == ov_ice_proxy_generic_dtls_cookie_store_free(NULL));

    ov_ice_proxy_generic_dtls_cookie_store *store =
        ov_ice_proxy_generic_dtls_cookie_store_create();
    testrun(store);
    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 3, 20));
    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 3, 20));
    testrun(NULL == ov_ice_proxy_generic_dtls_cookie_store_free(store));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_generic_dtls_cookie_store_initialize(void) {

    ov_ice_proxy_generic_dtls_cookie_store *store =
        ov_ice_proxy_generic_dtls_cookie_store_create();
    testrun(store);

    testrun(!ov_ice_proxy_generic_dtls_cookie_store_initialize(NULL, 0, 0));
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 0, 1));
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 1, 0));
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 1, 1));
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 1, 2));
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_initialize(
        store, 1, OV_DTLS_COOKIE_KEY_MIN_LENGTH - 1));

    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(
        store, 1, OV_DTLS_COOKIE_KEY_MIN_LENGTH));
    testrun(1 == ov_dtls_cookie_store_key_count(store->store));
    testrun(OV_DTLS_COOKIE_KEY_MIN_LENGTH ==
            ov_dtls_cookie_store_key_length(store->store));
    testrun(0 == ov_dtls_cookie_store_previous_key_count(store->store));

    for (size_t i = 1; i < 10; i++) {

        testrun(
            ov_ice_proxy_generic_dtls_cookie_store_initialize(store, i, 20));
        testrun(i == ov_dtls_cookie_store_key_count(store->store));
        testrun(20 == ov_dtls_cookie_store_key_length(store->store));
    }

    // the keys replaced are kept
    testrun(8 == ov_dtls_cookie_store_previous_key_count(store->store));

    /* a quantity of 256 and more never ended, the counter was an uint8_t */
    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 300, 16));
    testrun(300 == ov_dtls_cookie_store_key_count(store->store));

    testrun(!ov_ice_proxy_generic_dtls_cookie_store_initialize(
        store, OV_DTLS_COOKIE_KEYS_MAX + 1, 16));

    // store remains usable after an invalid initialize call
    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 4, 16));
    testrun(4 == ov_dtls_cookie_store_key_count(store->store));

    testrun(NULL == ov_ice_proxy_generic_dtls_cookie_store_free(store));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_generic_dtls_cookie_generate(void) {

    ov_ice_proxy_generic_dtls_cookie_store *store =
        ov_ice_proxy_generic_dtls_cookie_store_create();
    testrun(store);

    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 10, 16));

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = DTLS1_COOKIE_LENGTH;
    SSL_CTX *ctx = SSL_CTX_new(DTLS_method());
    SSL *ssl = peer_ssl(ctx, "127.0.0.1", 1234);
    testrun(ssl);

    testrun(0 == ov_ice_proxy_generic_dtls_cookie_generate(NULL, NULL, NULL));
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_generate(ssl, cookie, NULL));
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_generate(NULL, cookie, &len));
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_generate(ssl, NULL, &len));

    // no store attached to the context
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_generate(ssl, cookie, &len));

    testrun(ov_ice_proxy_generic_dtls_cookie_store_attach(store, ctx));

    testrun(1 == ov_ice_proxy_generic_dtls_cookie_generate(ssl, cookie, &len));
    testrun(OV_SHA256_SIZE == len);
    testrun(1 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, len));

    // no peer, no cookie
    SSL *anonymous = SSL_new(ctx);
    len = DTLS1_COOKIE_LENGTH;
    testrun(0 ==
            ov_ice_proxy_generic_dtls_cookie_generate(anonymous, cookie, &len));
    SSL_free(anonymous);

    /* An empty store generated a cookie with ov_random_range(1, 0), which is
     * any number */
    ov_ice_proxy_generic_dtls_cookie_store *empty =
        ov_ice_proxy_generic_dtls_cookie_store_create();
    testrun(empty);
    testrun(ov_ice_proxy_generic_dtls_cookie_store_attach(empty, ctx));
    len = DTLS1_COOKIE_LENGTH;
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_generate(ssl, cookie, &len));
    testrun(ov_ice_proxy_generic_dtls_cookie_store_attach(NULL, ctx));
    testrun(NULL == ov_ice_proxy_generic_dtls_cookie_store_free(empty));

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    testrun(NULL == ov_ice_proxy_generic_dtls_cookie_store_free(store));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_proxy_generic_dtls_cookie_verify(void) {

    ov_ice_proxy_generic_dtls_cookie_store *store =
        ov_ice_proxy_generic_dtls_cookie_store_create();
    testrun(store);

    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 10, 16));

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = DTLS1_COOKIE_LENGTH;
    SSL_CTX *ctx = SSL_CTX_new(DTLS_method());
    testrun(ov_ice_proxy_generic_dtls_cookie_store_attach(store, ctx));

    SSL *ssl = peer_ssl(ctx, "127.0.0.1", 1234);
    SSL *other_port = peer_ssl(ctx, "127.0.0.1", 1235);
    SSL *other_host = peer_ssl(ctx, "127.0.0.2", 1234);
    testrun(ssl && other_port && other_host);

    testrun(1 == ov_ice_proxy_generic_dtls_cookie_generate(ssl, cookie, &len));
    testrun(1 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, len));
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_verify(NULL, cookie, len));
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, NULL, len));
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, 0));

    /* The cookie was compared over the length the peer sent: any prefix was
     * accepted, down to a single byte */
    for (unsigned int i = 1; i < len; i++) {
        testrun(0 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, i));
    }

    int hits = 0;
    for (int c = 0; c < 256; c++) {
        unsigned char b = c;
        hits += ov_ice_proxy_generic_dtls_cookie_verify(ssl, &b, 1);
    }
    testrun(0 == hits);

    // a cookie is valid for its peer only
    testrun(0 ==
            ov_ice_proxy_generic_dtls_cookie_verify(other_port, cookie, len));
    testrun(0 ==
            ov_ice_proxy_generic_dtls_cookie_verify(other_host, cookie, len));

    // a changed byte
    cookie[len - 1] ^= 1;
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, len));
    cookie[len - 1] ^= 1;

    /* ov_ice_proxy_generic_dtls_cookie_store_verify: the same, without an
     * SSL */

    ov_socket_data peer = {.host = "127.0.0.1", .port = 1234};
    testrun(ov_ice_proxy_generic_dtls_cookie_store_verify(store, &peer, cookie,
                                                          len));
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_verify(NULL, &peer, cookie,
                                                           len));
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_verify(store, NULL, cookie,
                                                           len));
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_verify(store, &peer, NULL,
                                                           len));
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_verify(store, &peer,
                                                           cookie, 0));
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_verify(store, &peer,
                                                           cookie, len - 1));

    // longer than a cookie may be: limit, limit + 1
    {
        uint8_t big[DTLS1_COOKIE_LENGTH + 1] = {0};
        memcpy(big, cookie, len);
        testrun(!ov_ice_proxy_generic_dtls_cookie_store_verify(
            store, &peer, big, DTLS1_COOKIE_LENGTH));
        testrun(!ov_ice_proxy_generic_dtls_cookie_store_verify(
            store, &peer, big, DTLS1_COOKIE_LENGTH + 1));
    }

    peer.port = 1235;
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_verify(store, &peer, cookie,
                                                           len));
    peer.port = 1234;
    memcpy(peer.host, "127.0.0.2", 10);
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_verify(store, &peer, cookie,
                                                           len));
    memset(peer.host, 0, sizeof(peer.host));
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_verify(store, &peer, cookie,
                                                           len));

    // still valid after one renewal of the keys, not after the second one
    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 10, 16));
    testrun(1 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, len));

    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 10, 16));
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, len));

    // a cookie of another store is not valid
    ov_ice_proxy_generic_dtls_cookie_store *second =
        ov_ice_proxy_generic_dtls_cookie_store_create();
    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(second, 10, 16));
    SSL_CTX *ctx2 = SSL_CTX_new(DTLS_method());
    testrun(ov_ice_proxy_generic_dtls_cookie_store_attach(second, ctx2));
    SSL *ssl2 = peer_ssl(ctx2, "127.0.0.1", 1234);
    len = DTLS1_COOKIE_LENGTH;
    testrun(1 == ov_ice_proxy_generic_dtls_cookie_generate(ssl2, cookie, &len));
    testrun(1 == ov_ice_proxy_generic_dtls_cookie_verify(ssl2, cookie, len));
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, len));

    SSL_free(ssl2);
    SSL_CTX_free(ctx2);
    testrun(NULL == ov_ice_proxy_generic_dtls_cookie_store_free(second));

    SSL_free(ssl);
    SSL_free(other_port);
    SSL_free(other_host);
    SSL_CTX_free(ctx);
    testrun(NULL == ov_ice_proxy_generic_dtls_cookie_store_free(store));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

int test_cookie_quantity_one_and_limits(void) {

    ov_ice_proxy_generic_dtls_cookie_store *store =
        ov_ice_proxy_generic_dtls_cookie_store_create();
    testrun(store);

    /* Reject oversized cookie length (> DTLS1_COOKIE_LENGTH) */
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_initialize(
        store, 4, DTLS1_COOKIE_LENGTH + 1));

    /* C2: quantity == 1 must not OOB-read in ov_random_range(0, 0) */
    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 1, 16));

    SSL_CTX *ctx = SSL_CTX_new(DTLS_method());
    testrun(ctx);
    testrun(ov_ice_proxy_generic_dtls_cookie_store_attach(store, ctx));

    SSL *ssl = peer_ssl(ctx, "127.0.0.1", 4321);
    testrun(ssl);

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = DTLS1_COOKIE_LENGTH;

    testrun(1 == ov_ice_proxy_generic_dtls_cookie_generate(ssl, cookie, &len));
    testrun(len > 0 && len <= DTLS1_COOKIE_LENGTH);
    testrun(1 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, len));

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    testrun(NULL == ov_ice_proxy_generic_dtls_cookie_store_free(store));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cookie_invalid_input(void) {

    ov_ice_proxy_generic_dtls_cookie_store *store =
        ov_ice_proxy_generic_dtls_cookie_store_create();
    testrun(store);

    // something else than a store is neither initialized nor freed
    store->magic_bytes = 0;
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 1, 16));
    testrun(store == ov_ice_proxy_generic_dtls_cookie_store_free(store));
    store->magic_bytes = ov_ice_proxy_generic_dtls_COOKIE_STORE_MAGIC_BYTES;

    testrun(!ov_ice_proxy_generic_dtls_cookie_store_attach(store, NULL));

    SSL_CTX *ctx = SSL_CTX_new(DTLS_method());
    testrun(ctx);
    SSL *ssl = SSL_new(ctx);
    testrun(ssl);

    ov_socket_data peer = {.host = "127.0.0.1", .port = 1};
    testrun(!ov_ice_proxy_generic_dtls_cookie_set_peer(NULL, &peer));
    testrun(!ov_ice_proxy_generic_dtls_cookie_set_peer(ssl, NULL));

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = DTLS1_COOKIE_LENGTH;

    testrun(ov_ice_proxy_generic_dtls_cookie_store_initialize(store, 2, 16));
    testrun(ov_ice_proxy_generic_dtls_cookie_store_attach(store, ctx));

    // no peer set: neither generated nor verified
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, len));

    // a peer set twice: the data of the SSL is reused, the last one counts
    testrun(ov_ice_proxy_generic_dtls_cookie_set_peer(ssl, &peer));
    peer.port = 2;
    testrun(ov_ice_proxy_generic_dtls_cookie_set_peer(ssl, &peer));

    testrun(1 == ov_ice_proxy_generic_dtls_cookie_generate(ssl, cookie, &len));
    testrun(1 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, len));

    // cookie belongs to port 2, not port 1
    peer.port = 1;
    testrun(ov_ice_proxy_generic_dtls_cookie_set_peer(ssl, &peer));
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, len));
    peer.port = 2;
    testrun(ov_ice_proxy_generic_dtls_cookie_set_peer(ssl, &peer));
    testrun(1 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, len));

    // attaching an invalid wrapper fails
    store->magic_bytes = 0;
    testrun(!ov_ice_proxy_generic_dtls_cookie_store_attach(store, ctx));
    store->magic_bytes = ov_ice_proxy_generic_dtls_COOKIE_STORE_MAGIC_BYTES;

    // no store attached at all
    testrun(ov_ice_proxy_generic_dtls_cookie_store_attach(NULL, ctx));
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_verify(ssl, cookie, 32));
    testrun(0 == ov_ice_proxy_generic_dtls_cookie_generate(ssl, cookie, &len));

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    testrun(NULL == ov_ice_proxy_generic_dtls_cookie_store_free(store));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_ice_proxy_generic_dtls_cookie_store_create);
    testrun_test(test_ov_ice_proxy_generic_dtls_cookie_store_free);
    testrun_test(test_ov_ice_proxy_generic_dtls_cookie_store_initialize);

    testrun_test(test_ov_ice_proxy_generic_dtls_cookie_generate);
    testrun_test(test_ov_ice_proxy_generic_dtls_cookie_verify);
    testrun_test(test_cookie_quantity_one_and_limits);
    testrun_test(test_cookie_invalid_input);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
