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
        @file           ov_dtls_cookie_test.c

        Unit tests for the shared DTLS cookie store (bank-rotation and
        generation-rotation modes).

        ------------------------------------------------------------------------
*/
#include "../include/ov_hmac.h"

/* The HMAC of the store, with a key whose HMAC fails */
static bool hmac_with_faults(ov_hash_function type, const uint8_t *buffer,
                             size_t size, const void *key, size_t key_len,
                             uint8_t *result, size_t *result_len);

#define ov_hmac hmac_with_faults
#include "ov_dtls_cookie.c"
#undef ov_hmac

#include <ov_test/testrun.h>

static const uint8_t *g_hmac_fails_for = NULL;

static bool hmac_with_faults(ov_hash_function type, const uint8_t *buffer,
                             size_t size, const void *key, size_t key_len,
                             uint8_t *result, size_t *result_len) {

    if (g_hmac_fails_for && (key == (const void *)g_hmac_fails_for))
        return false;

    return ov_hmac(type, buffer, size, key, key_len, result, result_len);
}

static int test_bank_mode_and_ssl_callbacks(void) {

    ov_dtls_cookie_store *store = ov_dtls_cookie_store_create();
    testrun(store);
    testrun(0 == ov_dtls_cookie_store_key_count(store));
    testrun(0 == ov_dtls_cookie_store_previous_key_count(store));

    /* Invalid bounds */
    testrun(!ov_dtls_cookie_store_initialize(NULL, 1, 16));
    testrun(!ov_dtls_cookie_store_initialize(store, 0, 16));
    testrun(!ov_dtls_cookie_store_initialize(store, OV_DTLS_COOKIE_KEYS_MAX + 1,
                                             16));
    testrun(!ov_dtls_cookie_store_initialize(store, 1, 1));
    testrun(!ov_dtls_cookie_store_initialize(
        store, 1, OV_DTLS_COOKIE_KEY_MIN_LENGTH - 1));
    testrun(!ov_dtls_cookie_store_initialize(store, 1, DTLS1_COOKIE_LENGTH + 1));

    testrun(ov_dtls_cookie_store_initialize(store, 4, 20));
    testrun(4 == ov_dtls_cookie_store_key_count(store));
    testrun(0 == ov_dtls_cookie_store_previous_key_count(store));
    testrun(20 == ov_dtls_cookie_store_key_length(store));
    testrun(OV_SHA256_SIZE == ov_dtls_cookie_store_cookie_length(store));

    SSL_CTX *ctx = SSL_CTX_new(DTLS_method());
    testrun(ctx);
    testrun(ov_dtls_cookie_store_attach(store, ctx));

    SSL *ssl = SSL_new(ctx);
    SSL *other = SSL_new(ctx);
    testrun(ssl && other);

    /* Without peer address: refused */
    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = 0;
    testrun(0 == ov_dtls_cookie_generate(ssl, cookie, &len));

    ov_socket_data p1 = {.host = "192.0.2.1", .port = 4000};
    ov_socket_data p2 = {.host = "192.0.2.2", .port = 4000};
    testrun(ov_dtls_cookie_set_peer(ssl, &p1));
    testrun(ov_dtls_cookie_set_peer(other, &p2));

    testrun(1 == ov_dtls_cookie_generate(ssl, cookie, &len));
    testrun(OV_SHA256_SIZE == len);

    /* An SSL a valid cookie was returned to is marked: the peer showed to
     * receive at its address. One with a wrong cookie is not. */
    testrun(!ov_dtls_cookie_is_returned(ssl));
    testrun(!ov_dtls_cookie_is_returned(NULL));
    testrun(!ov_dtls_cookie_mark_returned(NULL));

    testrun(0 == ov_dtls_cookie_verify(ssl, cookie, len - 1));
    testrun(!ov_dtls_cookie_is_returned(ssl));
    testrun(1 == ov_dtls_cookie_verify(ssl, cookie, len));
    testrun(ov_dtls_cookie_is_returned(ssl));
    testrun(0 == ov_dtls_cookie_verify(other, cookie, len));
    testrun(!ov_dtls_cookie_is_returned(other));
    testrun(0 == ov_dtls_cookie_verify(ssl, cookie, len - 1));
    // (marked by hand, for callbacks of their own)
    testrun(ov_dtls_cookie_mark_returned(other));
    testrun(ov_dtls_cookie_is_returned(other));

    /* Stateless wrappers */
    unsigned char scookie[DTLS1_COOKIE_LENGTH] = {0};
    size_t slen = 0;
    testrun(1 == ov_dtls_cookie_stateless_generate(ssl, scookie, &slen));
    testrun(OV_SHA256_SIZE == slen);
    testrun(1 == ov_dtls_cookie_stateless_verify(ssl, scookie, slen));
    testrun(0 == ov_dtls_cookie_stateless_verify(ssl, scookie,
                                                 DTLS1_COOKIE_LENGTH + 1));

    /* First renewal keeps previous bank valid; second drops it */
    testrun(ov_dtls_cookie_store_initialize(store, 2, 16));
    testrun(2 == ov_dtls_cookie_store_key_count(store));
    testrun(4 == ov_dtls_cookie_store_previous_key_count(store));
    testrun(1 == ov_dtls_cookie_verify(ssl, cookie, len));

    testrun(ov_dtls_cookie_store_initialize(store, 2, 16));
    testrun(0 == ov_dtls_cookie_verify(ssl, cookie, len));

    testrun(ov_dtls_cookie_store_attach(NULL, ctx));
    testrun(0 == ov_dtls_cookie_generate(ssl, cookie, &len));

    SSL_free(ssl);
    SSL_free(other);
    SSL_CTX_free(ctx);
    testrun(NULL == ov_dtls_cookie_store_free(store));
    return testrun_log_success();
}

static int test_generation_mode(void) {

    ov_dtls_cookie_store *store = ov_dtls_cookie_store_create();
    testrun(store);

    testrun(!ov_dtls_cookie_store_rotate(NULL, 3, 20));
    testrun(!ov_dtls_cookie_store_rotate(store, 0, 20));
    testrun(!ov_dtls_cookie_store_rotate(store, 3, 1));

    testrun(ov_dtls_cookie_store_rotate(store, 3, 20));
    testrun(1 == ov_dtls_cookie_store_key_count(store));
    testrun(20 == ov_dtls_cookie_store_cookie_length(store));

    unsigned char c1[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int l1 = 0;
    testrun(ov_dtls_cookie_store_generate_for_peer(store, "10.0.0.1", 5000, c1,
                                                   &l1));
    testrun(20 == l1);
    testrun(ov_dtls_cookie_store_verify_for_peer(store, "10.0.0.1", 5000, c1,
                                                 l1));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "10.0.0.1", 5001, c1,
                                                  l1));

    /* Rotate twice: gen 0 -> gen 2, still valid */
    testrun(ov_dtls_cookie_store_rotate(store, 3, 20));
    testrun(ov_dtls_cookie_store_rotate(store, 3, 20));
    testrun(3 == ov_dtls_cookie_store_key_count(store));
    testrun(ov_dtls_cookie_store_verify_for_peer(store, "10.0.0.1", 5000, c1,
                                                 l1));

    /* Rotate third time: oldest generation evicted */
    testrun(ov_dtls_cookie_store_rotate(store, 3, 20));
    testrun(3 == ov_dtls_cookie_store_key_count(store));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "10.0.0.1", 5000, c1,
                                                  l1));

    /* Clamping bounds */
    testrun(ov_dtls_cookie_store_rotate(store, 99999, 99999));
    testrun(OV_DTLS_COOKIE_OCTETS_MAX ==
            ov_dtls_cookie_store_cookie_length(store));
    testrun(ov_dtls_cookie_store_rotate(store, 99999, 2));
    testrun(OV_DTLS_COOKIE_OCTETS_MIN ==
            ov_dtls_cookie_store_cookie_length(store));

    testrun(NULL == ov_dtls_cookie_store_free(store));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_hmac_of_peer(void) {

    uint8_t key[32] = {0};
    uint8_t other_key[32] = {0};
    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (uint8_t)(i + 1);
        other_key[i] = (uint8_t)(0x80 + i);
    }

    uint8_t a[OV_SHA256_SIZE] = {0};
    uint8_t b[OV_SHA256_SIZE] = {0};
    uint8_t zero[OV_SHA256_SIZE] = {0};

    /* what is refused */

    testrun(!hmac_peer(NULL, 1, key, sizeof(key), a, sizeof(a)));
    testrun(!hmac_peer("", 1, key, sizeof(key), a, sizeof(a)));
    testrun(!hmac_peer("h", 1, NULL, sizeof(key), a, sizeof(a)));
    testrun(!hmac_peer("h", 1, key, 0, a, sizeof(a)));
    testrun(!hmac_peer("h", 1, key, sizeof(key), NULL, sizeof(a)));
    testrun(!hmac_peer("h", 1, key, sizeof(key), a, 0));
    testrun(!hmac_peer("h", 1, key, sizeof(key), a, OV_SHA256_SIZE + 1));

    testrun(!hmac_peer_indexed(NULL, 1, 0, key, sizeof(key), a, sizeof(a)));
    testrun(!hmac_peer_indexed("", 1, 0, key, sizeof(key), a, sizeof(a)));
    testrun(!hmac_peer_indexed("h", 1, 0, NULL, sizeof(key), a, sizeof(a)));
    testrun(!hmac_peer_indexed("h", 1, 0, key, 0, a, sizeof(a)));
    testrun(!hmac_peer_indexed("h", 1, 0, key, sizeof(key), NULL, sizeof(a)));
    testrun(!hmac_peer_indexed("h", 1, 0, key, sizeof(key), a, 0));
    testrun(!hmac_peer_indexed("h", 1, 0, key, sizeof(key), a,
                               OV_SHA256_SIZE + 1));

    // nothing was written
    testrun(0 == memcmp(a, zero, sizeof(a)));

    // a host which is longer than a host
    char long_host[OV_HOST_NAME_MAX + 64] = {0};
    memset(long_host, 'h', sizeof(long_host) - 1);
    testrun(!hmac_peer(long_host, 1, key, sizeof(key), a, sizeof(a)));
    testrun(!hmac_peer_indexed(long_host, 1, 0, key, sizeof(key), a,
                               sizeof(a)));

    /* the same for the same peer and key, something else for each other
     * host, port, key (and index) */

    testrun(hmac_peer("192.0.2.1", 4000, key, sizeof(key), a, sizeof(a)));
    testrun(0 != memcmp(a, zero, sizeof(a)));
    testrun(hmac_peer("192.0.2.1", 4000, key, sizeof(key), b, sizeof(b)));
    testrun(0 == memcmp(a, b, sizeof(a)));

    testrun(hmac_peer("192.0.2.2", 4000, key, sizeof(key), b, sizeof(b)));
    testrun(0 != memcmp(a, b, sizeof(a)));
    testrun(hmac_peer("192.0.2.1", 4001, key, sizeof(key), b, sizeof(b)));
    testrun(0 != memcmp(a, b, sizeof(a)));
    testrun(hmac_peer("192.0.2.1", 4000, other_key, sizeof(key), b, sizeof(b)));
    testrun(0 != memcmp(a, b, sizeof(a)));
    testrun(hmac_peer("192.0.2.1", 4000, key, sizeof(key) - 1, b, sizeof(b)));
    testrun(0 != memcmp(a, b, sizeof(a)));

    // host and port are not just concatenated digits
    testrun(hmac_peer("192.0.2.14", 0, key, sizeof(key), a, sizeof(a)));
    testrun(hmac_peer("192.0.2.1", 40, key, sizeof(key), b, sizeof(b)));
    testrun(0 != memcmp(a, b, sizeof(a)));

    // a shorter one is the start of the long one
    testrun(hmac_peer("192.0.2.1", 4000, key, sizeof(key), a, sizeof(a)));
    memset(b, 0, sizeof(b));
    testrun(hmac_peer("192.0.2.1", 4000, key, sizeof(key), b, 8));
    testrun(0 == memcmp(a, b, 8));
    testrun(0 == memcmp(b + 8, zero, sizeof(b) - 8));

    // The HMAC-SHA256 of "host:port"
    uint8_t expect[OV_SHA256_SIZE] = {0};
    size_t expect_len = sizeof(expect);
    testrun(ov_hmac(OV_HASH_SHA256, (const uint8_t *)"192.0.2.1:4000", 14, key,
                    sizeof(key), expect, &expect_len));
    testrun(0 == memcmp(a, expect, sizeof(a)));

    testrun(hmac_peer_indexed("192.0.2.1", 4000, 7, key, sizeof(key), a,
                              sizeof(a)));
    testrun(0 != memcmp(a, expect, sizeof(a)));

    expect_len = sizeof(expect);
    testrun(ov_hmac(OV_HASH_SHA256, (const uint8_t *)"192.0.2.1:4000:7", 16,
                    key, sizeof(key), expect, &expect_len));
    testrun(0 == memcmp(a, expect, sizeof(a)));

    testrun(hmac_peer_indexed("192.0.2.1", 4000, 8, key, sizeof(key), b,
                              sizeof(b)));
    testrun(0 != memcmp(a, b, sizeof(a)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_bank_cookies(void) {

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = 0;

    ov_dtls_cookie_store *store = ov_dtls_cookie_store_create();
    testrun(store);

    /* a store without keys: no cookie, and none is accepted */

    testrun(0 == ov_dtls_cookie_store_key_length(store));
    testrun(0 == ov_dtls_cookie_store_cookie_length(store));

    testrun(!ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                    cookie, &len));
    testrun(0 == len);
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie, OV_SHA256_SIZE));

    /* one key: the cookie is index 0 and the HMAC of the peer */

    testrun(ov_dtls_cookie_store_initialize(store, 1, 16));

    testrun(!ov_dtls_cookie_store_generate_for_peer(NULL, "192.0.2.1", 4000,
                                                    cookie, &len));
    testrun(!ov_dtls_cookie_store_generate_for_peer(store, NULL, 4000, cookie,
                                                    &len));
    testrun(!ov_dtls_cookie_store_generate_for_peer(store, "", 4000, cookie,
                                                    &len));
    testrun(!ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                    NULL, &len));
    testrun(!ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                    cookie, NULL));
    testrun(0 == len);

    memset(cookie, 0xee, sizeof(cookie));
    testrun(ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                   cookie, &len));
    testrun(OV_SHA256_SIZE == len);
    testrun(0 == cookie[0]);
    testrun(0 == cookie[1]);

    uint8_t expect[OV_SHA256_SIZE] = {0};
    testrun(hmac_peer_indexed("192.0.2.1", 4000, 0, store->current.bytes, 16,
                              expect, OV_SHA256_SIZE - 2));
    testrun(0 == memcmp(expect, cookie + 2, OV_SHA256_SIZE - 2));

    // nothing behind the cookie was written
    testrun(0xee == cookie[OV_SHA256_SIZE]);

    testrun(ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                 cookie, len));

    testrun(!ov_dtls_cookie_store_verify_for_peer(NULL, "192.0.2.1", 4000,
                                                  cookie, len));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, NULL, 4000, cookie,
                                                  len));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "", 4000, cookie, len));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  NULL, len));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie, 0));

    // some other port, host, length
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4001,
                                                  cookie, len));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.2", 4000,
                                                  cookie, len));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie, len - 1));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie, len + 1));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie, 2));

    // each byte of the cookie counts
    for (size_t i = 0; i < OV_SHA256_SIZE; i++) {

        unsigned char changed[OV_SHA256_SIZE] = {0};
        memcpy(changed, cookie, OV_SHA256_SIZE);
        changed[i] ^= 0x01;
        testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                      changed, len));
    }

    // an index of a key which is none (0xffff is beyond any bank)
    unsigned char bad_index[OV_SHA256_SIZE] = {0};
    memcpy(bad_index, cookie, OV_SHA256_SIZE);
    bad_index[0] = 0xff;
    bad_index[1] = 0xff;
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  bad_index, len));

    /* check_bank */

    testrun(check_bank(cookie, len, &store->current, "192.0.2.1", 4000));
    testrun(!check_bank(cookie, len, NULL, "192.0.2.1", 4000));
    testrun(!check_bank(cookie, len, &store->previous, "192.0.2.1", 4000));
    testrun(!check_bank(cookie, len - 1, &store->current, "192.0.2.1", 4000));
    testrun(!check_bank(cookie, len, &store->current, "", 4000));

    key_bank no_bytes = {.quantity = 1, .length = 16, .bytes = NULL};
    testrun(!check_bank(cookie, len, &no_bytes, "192.0.2.1", 4000));

    /* Many keys: each cookie names its key, and is the HMAC with it */

    testrun(ov_dtls_cookie_store_initialize(store, 5, 24));
    testrun(1 == ov_dtls_cookie_store_previous_key_count(store));
    testrun(24 == ov_dtls_cookie_store_key_length(store));

    bool used[5] = {0};

    for (size_t i = 0; i < 200; i++) {

        unsigned char c[DTLS1_COOKIE_LENGTH] = {0};
        unsigned int l = 0;

        testrun(ov_dtls_cookie_store_generate_for_peer(store, "2001:db8::1",
                                                       5000, c, &l));
        testrun(OV_SHA256_SIZE == l);

        size_t idx = ((size_t)c[0] << 8) | c[1];
        testrun(idx < 5);
        used[idx] = true;

        testrun(hmac_peer_indexed("2001:db8::1", 5000, (uint16_t)idx,
                                  store->current.bytes + idx * 24, 24, expect,
                                  OV_SHA256_SIZE - 2));
        testrun(0 == memcmp(expect, c + 2, OV_SHA256_SIZE - 2));

        testrun(ov_dtls_cookie_store_verify_for_peer(store, "2001:db8::1", 5000,
                                                     c, l));

        // the HMAC of one key under the index of another one
        c[1] = (unsigned char)((idx + 1) % 5);
        testrun(!ov_dtls_cookie_store_verify_for_peer(store, "2001:db8::1",
                                                      5000, c, l));

        // an index behind the last key
        c[1] = 5;
        testrun(!ov_dtls_cookie_store_verify_for_peer(store, "2001:db8::1",
                                                      5000, c, l));
    }

    // not always the same key (5 keys, 200 cookies)
    size_t keys_used = 0;
    for (size_t i = 0; i < 5; i++)
        keys_used += used[i] ? 1 : 0;
    testrun(keys_used > 1);

    // the cookie of the previous key is still accepted
    testrun(ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                 cookie, len));

    /* banks and generations are not used together */

    testrun(ov_dtls_cookie_store_rotate(store, 3, 16));
    testrun(1 == ov_dtls_cookie_store_key_count(store));
    testrun(0 == ov_dtls_cookie_store_previous_key_count(store));
    testrun(GEN_SECRET_OCTETS == ov_dtls_cookie_store_key_length(store));
    testrun(16 == ov_dtls_cookie_store_cookie_length(store));
    testrun(NULL == store->current.bytes);
    testrun(NULL == store->previous.bytes);

    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie, len));

    unsigned char gen[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int gen_len = 0;
    testrun(ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                   gen, &gen_len));
    testrun(16 == gen_len);

    testrun(ov_dtls_cookie_store_initialize(store, 2, 16));
    testrun(2 == ov_dtls_cookie_store_key_count(store));
    testrun(0 == ov_dtls_cookie_store_previous_key_count(store));
    testrun(OV_SHA256_SIZE == ov_dtls_cookie_store_cookie_length(store));
    testrun(0 == store->gen_count);

    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000, gen,
                                                  gen_len));

    testrun(NULL == ov_dtls_cookie_store_free(store));

    /* nothing which is no store */

    testrun(0 == ov_dtls_cookie_store_key_count(NULL));
    testrun(0 == ov_dtls_cookie_store_previous_key_count(NULL));
    testrun(0 == ov_dtls_cookie_store_key_length(NULL));
    testrun(0 == ov_dtls_cookie_store_cookie_length(NULL));
    testrun(NULL == ov_dtls_cookie_store_free(NULL));

    ov_dtls_cookie_store no_store = {0};

    testrun(&no_store == ov_dtls_cookie_store_free(&no_store));
    testrun(!ov_dtls_cookie_store_initialize(&no_store, 2, 16));
    testrun(!ov_dtls_cookie_store_rotate(&no_store, 2, 16));
    testrun(0 == ov_dtls_cookie_store_key_count(&no_store));
    testrun(0 == ov_dtls_cookie_store_previous_key_count(&no_store));
    testrun(0 == ov_dtls_cookie_store_key_length(&no_store));
    testrun(0 == ov_dtls_cookie_store_cookie_length(&no_store));
    testrun(!ov_dtls_cookie_store_generate_for_peer(&no_store, "192.0.2.1",
                                                    4000, cookie, &len));
    testrun(!ov_dtls_cookie_store_verify_for_peer(&no_store, "192.0.2.1", 4000,
                                                  cookie, len));

    bank_clear(NULL);
    generations_clear(NULL);
    store_release(NULL);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_generation_cookies(void) {

    ov_dtls_cookie_store *store = ov_dtls_cookie_store_create();
    testrun(store);

    unsigned char cookie[4][DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len[4] = {0};

    /* the cookie is the start of the HMAC of the peer with the secret */

    testrun(ov_dtls_cookie_store_rotate(store, 4, 12));
    testrun(ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                   cookie[0], &len[0]));
    testrun(12 == len[0]);

    uint8_t expect[OV_SHA256_SIZE] = {0};
    testrun(hmac_peer("192.0.2.1", 4000, store->gen_secret[0],
                      GEN_SECRET_OCTETS, expect, sizeof(expect)));
    testrun(0 == memcmp(expect, cookie[0], 12));
    testrun(0 == cookie[0][12]);

    // the same peer gets the same cookie as long as the secret is the same
    testrun(ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                   cookie[1], &len[1]));
    testrun(0 == memcmp(cookie[0], cookie[1], 12));

    // each byte counts, and the length
    for (size_t i = 0; i < 12; i++) {

        unsigned char changed[12] = {0};
        memcpy(changed, cookie[0], 12);
        changed[i] ^= 0x80;
        testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                      changed, 12));
    }

    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie[0], 11));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  expect, 13));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  expect, OV_SHA256_SIZE));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.2", 4000,
                                                  cookie[0], 12));

    /* one cookie of each generation */

    for (size_t i = 1; i < 4; i++) {

        testrun(ov_dtls_cookie_store_rotate(store, 4, 12));
        testrun(i + 1 == ov_dtls_cookie_store_key_count(store));
        testrun(ov_dtls_cookie_store_generate_for_peer(
            store, "192.0.2.1", 4000, cookie[i], &len[i]));
        testrun(0 != memcmp(cookie[i], cookie[i - 1], 12));
    }

    for (size_t i = 0; i < 4; i++)
        testrun(ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                     cookie[i], len[i]));

    /* The HMAC of one generation fails: a cookie of another generation is
     * valid still, one of that generation is not */

    g_hmac_fails_for = store->gen_secret[1];
    testrun(ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                 cookie[3], len[3]));
    testrun(ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                 cookie[0], len[0]));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie[2], len[2]));
    g_hmac_fails_for = NULL;
    testrun(ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                 cookie[2], len[2]));

    /* fewer generations from now on: the newest ones are kept, the
     * secrets of the other ones are gone */

    testrun(ov_dtls_cookie_store_rotate(store, 2, 12));
    testrun(2 == ov_dtls_cookie_store_key_count(store));

    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie[0], len[0]));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie[1], len[1]));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie[2], len[2]));
    testrun(ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                 cookie[3], len[3]));

    uint8_t zero[GEN_SECRET_OCTETS] = {0};
    testrun(0 != memcmp(zero, store->gen_secret[0], GEN_SECRET_OCTETS));
    testrun(0 != memcmp(zero, store->gen_secret[1], GEN_SECRET_OCTETS));
    testrun(0 == memcmp(zero, store->gen_secret[2], GEN_SECRET_OCTETS));
    testrun(0 == memcmp(zero, store->gen_secret[3], GEN_SECRET_OCTETS));

    // one generation only
    testrun(ov_dtls_cookie_store_rotate(store, 1, 12));
    testrun(1 == ov_dtls_cookie_store_key_count(store));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie[3], len[3]));
    testrun(0 == memcmp(zero, store->gen_secret[1], GEN_SECRET_OCTETS));

    /* a cookie of some other length than the one of now is none */

    testrun(ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                   cookie[0], &len[0]));
    testrun(12 == len[0]);
    testrun(ov_dtls_cookie_store_rotate(store, 2, 20));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie[0], len[0]));

    // never more than the generations there is room for
    for (size_t i = 0; i < OV_DTLS_COOKIE_GENERATIONS_MAX + 5; i++)
        testrun(ov_dtls_cookie_store_rotate(store, SIZE_MAX, 20));

    testrun(OV_DTLS_COOKIE_GENERATIONS_MAX ==
            ov_dtls_cookie_store_key_count(store));

    testrun(NULL == ov_dtls_cookie_store_free(store));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_store_and_context(void) {

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = 0;
    size_t slen = 77;

    ov_dtls_cookie_store *one = ov_dtls_cookie_store_create();
    ov_dtls_cookie_store *two = ov_dtls_cookie_store_create();
    testrun(one && two);

    testrun(ov_dtls_cookie_store_initialize(one, 2, 16));
    testrun(ov_dtls_cookie_store_initialize(two, 2, 16));

    SSL_CTX *ctx = SSL_CTX_new(DTLS_method());
    testrun(ctx);

    testrun(!ov_dtls_cookie_store_attach(one, NULL));
    testrun(!ov_dtls_cookie_store_attach(NULL, NULL));

    ov_dtls_cookie_store no_store = {0};
    testrun(!ov_dtls_cookie_store_attach(&no_store, ctx));

    SSL *ssl = SSL_new(ctx);
    testrun(ssl);

    ov_socket_data p1 = {.host = "192.0.2.1", .port = 4000};
    ov_socket_data p2 = {.host = "192.0.2.1", .port = 4001};
    ov_socket_data no_host = {.port = 4000};

    /* the peer */

    testrun(!ov_dtls_cookie_set_peer(NULL, &p1));
    testrun(!ov_dtls_cookie_set_peer(ssl, NULL));
    testrun(!ov_dtls_cookie_set_peer(ssl, &no_host));
    testrun(NULL == get_peer(ssl));
    testrun(NULL == get_peer(NULL));

    testrun(ov_dtls_cookie_set_peer(ssl, &p1));

    const struct cookie_peer *peer = get_peer(ssl);
    testrun(peer);
    testrun(0 == strcmp(peer->host, "192.0.2.1"));
    testrun(4000 == peer->port);

    /* a context without store: no cookies */

    testrun(NULL == get_store_retained(ssl));
    testrun(NULL == get_store_retained(NULL));
    testrun(0 == ov_dtls_cookie_generate(ssl, cookie, &len));
    testrun(0 == ov_dtls_cookie_verify(ssl, cookie, OV_SHA256_SIZE));
    testrun(0 == ov_dtls_cookie_generate(NULL, cookie, &len));
    testrun(0 == ov_dtls_cookie_verify(NULL, cookie, OV_SHA256_SIZE));
    testrun(0 == ov_dtls_cookie_stateless_generate(ssl, cookie, &slen));
    testrun(77 == slen);
    testrun(0 == ov_dtls_cookie_stateless_generate(ssl, cookie, NULL));

    /* The store is used by the context as long as it is attached */

    testrun(1 == atomic_load(&one->refcount));
    testrun(ov_dtls_cookie_store_attach(one, ctx));
    testrun(2 == atomic_load(&one->refcount));

    // attached again: not counted twice
    testrun(ov_dtls_cookie_store_attach(one, ctx));
    testrun(2 == atomic_load(&one->refcount));

    ov_dtls_cookie_store *retained = get_store_retained(ssl);
    testrun(one == retained);
    testrun(3 == atomic_load(&one->refcount));
    store_release(retained);
    testrun(2 == atomic_load(&one->refcount));

    testrun(1 == ov_dtls_cookie_generate(ssl, cookie, &len));
    testrun(OV_SHA256_SIZE == len);
    testrun(2 == atomic_load(&one->refcount));
    testrun(1 == ov_dtls_cookie_verify(ssl, cookie, len));
    testrun(2 == atomic_load(&one->refcount));

    testrun(ov_dtls_cookie_store_verify_for_peer(one, "192.0.2.1", 4000, cookie,
                                                 len));
    testrun(!ov_dtls_cookie_store_verify_for_peer(two, "192.0.2.1", 4000,
                                                  cookie, len));

    testrun(0 == ov_dtls_cookie_stateless_generate(ssl, cookie, NULL));

    /* The peer of the stream changed: the cookie is the one of the
     * address it was made for */

    testrun(ov_dtls_cookie_set_peer(ssl, &p2));
    testrun(peer == get_peer(ssl));
    testrun(4001 == peer->port);
    testrun(0 == ov_dtls_cookie_verify(ssl, cookie, len));
    testrun(0 == ov_dtls_cookie_stateless_verify(ssl, cookie, len));

    testrun(ov_dtls_cookie_set_peer(ssl, &p1));
    testrun(1 == ov_dtls_cookie_verify(ssl, cookie, len));
    testrun(1 == ov_dtls_cookie_stateless_verify(ssl, cookie, len));
    testrun(0 == ov_dtls_cookie_stateless_verify(ssl, cookie, len - 1));

    // a shorter host leaves nothing of the longer one
    ov_socket_data short_host = {.host = "::1", .port = 1};
    testrun(ov_dtls_cookie_set_peer(ssl, &short_host));
    testrun(0 == strcmp(peer->host, "::1"));
    testrun(0 == peer->host[4]);
    testrun(ov_dtls_cookie_set_peer(ssl, &p1));

    /* some other store for the context: the first one is released, its
     * cookies are no longer accepted */

    testrun(ov_dtls_cookie_store_attach(two, ctx));
    testrun(1 == atomic_load(&one->refcount));
    testrun(2 == atomic_load(&two->refcount));

    testrun(0 == ov_dtls_cookie_verify(ssl, cookie, len));

    testrun(1 == ov_dtls_cookie_generate(ssl, cookie, &len));
    testrun(1 == ov_dtls_cookie_verify(ssl, cookie, len));
    testrun(!ov_dtls_cookie_store_verify_for_peer(one, "192.0.2.1", 4000,
                                                  cookie, len));

    /* The store is freed while the context is alive: it is not used any
     * more, and gone with the context */

    testrun(NULL == ov_dtls_cookie_store_free(two));
    testrun(1 == atomic_load(&two->refcount));

    testrun(NULL == get_store_retained(ssl));
    testrun(0 == ov_dtls_cookie_generate(ssl, cookie, &len));
    testrun(0 == ov_dtls_cookie_verify(ssl, cookie, len));

    // freed once only, and not attached again
    testrun(two == ov_dtls_cookie_store_free(two));
    testrun(1 == atomic_load(&two->refcount));
    testrun(!ov_dtls_cookie_store_attach(two, ctx));
    testrun(!ov_dtls_cookie_store_initialize(two, 2, 16));

    // the first one again
    testrun(ov_dtls_cookie_store_attach(one, ctx));
    testrun(2 == atomic_load(&one->refcount));
    testrun(1 == ov_dtls_cookie_generate(ssl, cookie, &len));

    testrun(ov_dtls_cookie_store_attach(NULL, ctx));
    testrun(1 == atomic_load(&one->refcount));
    testrun(0 == ov_dtls_cookie_verify(ssl, cookie, len));

    // detached twice
    testrun(ov_dtls_cookie_store_attach(NULL, ctx));
    testrun(1 == atomic_load(&one->refcount));

    SSL_free(ssl);
    SSL_CTX_free(ctx);

    testrun(NULL == ov_dtls_cookie_store_free(one));

    return testrun_log_success();
}

static int test_no_keys_and_long_hosts(void) {

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned char zero[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = 77;

    char long_host[OV_HOST_NAME_MAX + 64] = {0};
    memset(long_host, 'h', sizeof(long_host) - 1);

    /* a store whose mode is set, but which has neither keys nor secrets:
     * no cookie is created, none is valid */

    ov_dtls_cookie_store *store = ov_dtls_cookie_store_create();
    testrun(store);
    testrun(COOKIE_MODE_NONE == store->mode);

    testrun(0 == ov_dtls_cookie_store_cookie_length(store));
    testrun(!ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                    cookie, &len));
    testrun(77 == len);
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  zero, OV_SHA256_SIZE));

    store->mode = COOKIE_MODE_BANKS;
    testrun(0 == store->current.quantity);

    testrun(0 == ov_dtls_cookie_store_cookie_length(store));
    testrun(!ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                    cookie, &len));
    testrun(77 == len);
    testrun(0 == memcmp(cookie, zero, sizeof(cookie)));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  zero, OV_SHA256_SIZE));

    store->mode = COOKIE_MODE_GENERATIONS;
    testrun(0 == store->gen_count);

    testrun(0 == ov_dtls_cookie_store_cookie_length(store));
    testrun(!ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                    cookie, &len));
    testrun(77 == len);
    testrun(0 == memcmp(cookie, zero, sizeof(cookie)));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  zero, OV_SHA256_SIZE));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  zero, 1));

    store->mode = COOKIE_MODE_NONE;

    /* keys: a host which is longer than a host gets no cookie, and none of
     * another peer is valid for it */

    testrun(ov_dtls_cookie_store_initialize(store, 2, 20));
    testrun(OV_SHA256_SIZE == ov_dtls_cookie_store_cookie_length(store));

    testrun(!ov_dtls_cookie_store_generate_for_peer(store, long_host, 4000,
                                                    cookie, &len));
    testrun(77 == len);

    testrun(ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                   cookie, &len));
    testrun(OV_SHA256_SIZE == len);
    testrun(ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                 cookie, len));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, long_host, 4000,
                                                  cookie, len));

    /* secrets: the same */

    testrun(ov_dtls_cookie_store_rotate(store, 3, 12));
    testrun(ov_dtls_cookie_store_rotate(store, 3, 12));
    testrun(12 == ov_dtls_cookie_store_cookie_length(store));

    len = 77;
    testrun(!ov_dtls_cookie_store_generate_for_peer(store, long_host, 4000,
                                                    cookie, &len));
    testrun(77 == len);

    testrun(ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                   cookie, &len));
    testrun(12 == len);
    testrun(ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                 cookie, len));
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, long_host, 4000,
                                                  cookie, len));

    // secrets, but none left
    size_t count = store->gen_count;
    testrun(2 == count);
    store->gen_count = 0;
    len = 77;
    testrun(!ov_dtls_cookie_store_generate_for_peer(store, "192.0.2.1", 4000,
                                                    cookie, &len));
    testrun(77 == len);
    testrun(!ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                  cookie, 12));
    store->gen_count = count;
    testrun(ov_dtls_cookie_store_verify_for_peer(store, "192.0.2.1", 4000,
                                                 cookie, 12));

    testrun(NULL == ov_dtls_cookie_store_free(store));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_bank_mode_and_ssl_callbacks);
    testrun_test(test_generation_mode);
    testrun_test(test_hmac_of_peer);
    testrun_test(test_bank_cookies);
    testrun_test(test_generation_cookies);
    testrun_test(test_store_and_context);
    testrun_test(test_no_keys_and_long_hosts);
    return testrun_counter;
}

testrun_run(all_tests);
