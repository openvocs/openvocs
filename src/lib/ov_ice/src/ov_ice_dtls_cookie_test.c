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
        @file           ov_ice_core_dtls_cookie_test.c
        @author         Markus

        @date           2024-09-11


        ------------------------------------------------------------------------
*/
#include "ov_ice_dtls_cookie.c"
#include <ov_test/testrun.h>

#include "../include/ov_ice.h"
#include "../include/ov_ice_dtls_filter.h"
#include <ov_base/ov_linked_list.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      A pair with what it points to, without a session of the library:
 *      stream and session are the structs of the test, the ICE core is real.
 *
 *      ------------------------------------------------------------------------
 */

struct fixture {

    ov_event_loop *loop;
    ov_ice *ice;

    ov_ice_session session;
    ov_ice_stream stream;
    ov_ice_base base;

    ov_ice_candidate local;
    ov_ice_candidate remote;
    ov_ice_pair pair;

    int peer;
    uint16_t peer_port;
};

/*----------------------------------------------------------------------------*/

static int fixture_socket(uint16_t *port) {

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in sa = {.sin_family = AF_INET};
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(fd, (struct sockaddr *)&sa, sizeof(sa));
    socklen_t len = sizeof(sa);
    getsockname(fd, (struct sockaddr *)&sa, &len);
    *port = ntohs(sa.sin_port);
    struct timeval tv = {.tv_usec = 300 * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

/*----------------------------------------------------------------------------*/

static bool fixture_init(struct fixture *f) {

    memset(f, 0, sizeof(*f));

    f->loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_ice_config config = {.loop = f->loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    f->ice = ov_ice_create(&config);
    if (!f->ice)
        return false;

    f->session.node.type = OV_ICE_SESSION_MAGIC_BYTES;
    f->session.ice = f->ice;
    f->session.controlling = true;
    strcpy(f->session.uuid, "session");

    f->stream.node.type = OV_ICE_STREAM_MAGIC_BYTES;
    f->stream.session = &f->session;
    f->stream.valid = ov_linked_list_create((ov_list_config){0});
    f->stream.trigger = ov_linked_list_create((ov_list_config){0});

    uint16_t port = 0;

    f->base.node.type = OV_ICE_BASE_MAGIC_BYTES;
    f->base.stream = &f->stream;
    f->base.socket = fixture_socket(&port);

    if (!ov_socket_get_data(f->base.socket, &f->base.local.data, NULL))
        return false;

    f->peer = fixture_socket(&f->peer_port);

    f->local.node.type = OV_ICE_CANDIDATE_MAGIC_BYTES;
    f->local.type = OV_ICE_HOST;
    f->local.transport = UDP;
    f->local.component_id = 1;
    f->local.priority = 2000;
    f->local.base = &f->base;
    f->local.gathering = OV_ICE_GATHERING_SUCCESS;
    strcpy(f->local.addr, "127.0.0.1");
    f->local.port = port;

    f->remote.node.type = OV_ICE_CANDIDATE_MAGIC_BYTES;
    f->remote.type = OV_ICE_HOST;
    f->remote.transport = UDP;
    f->remote.component_id = 1;
    f->remote.priority = 1000;
    strcpy(f->remote.addr, "127.0.0.1");
    f->remote.port = f->peer_port;

    f->pair.node.type = OV_ICE_PAIR_MAGIC_BYTES;
    f->pair.stream = &f->stream;
    f->pair.local = &f->local;
    f->pair.remote = &f->remote;

    return (f->stream.valid && f->stream.trigger);
}

/*----------------------------------------------------------------------------*/

static bool fixture_clear(struct fixture *f) {

    while (f->stream.pairs)
        ov_ice_pair_free(f->stream.pairs);

    f->stream.valid = ov_list_free(f->stream.valid);
    f->stream.trigger = ov_list_free(f->stream.trigger);

    close(f->base.socket);
    close(f->peer);

    f->ice = ov_ice_free(f->ice);
    f->loop = ov_event_loop_free(f->loop);

    return (NULL == f->ice) && (NULL == f->loop);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ice_dtls_cookie_store(void) {

    ov_ice_dtls_cookie_store *store = ov_ice_dtls_cookie_store_create();
    testrun(store);
    testrun(0 == ov_dtls_cookie_store_key_count(store->store));

    testrun(!ov_ice_dtls_cookie_store_initialize(NULL, 5, 20));
    testrun(!ov_ice_dtls_cookie_store_initialize(store, 0, 20));
    testrun(!ov_ice_dtls_cookie_store_initialize(store, 5, 0));
    testrun(0 == ov_dtls_cookie_store_key_count(store->store));

    testrun(ov_ice_dtls_cookie_store_initialize(store, 3, 20));
    testrun(1 == ov_dtls_cookie_store_key_count(store->store));
    testrun(20 == ov_dtls_cookie_store_cookie_length(store->store));

    /* Generate a cookie with the first secret and verify it stays valid for
     * up to 3 generations, then is evicted on the 4th rotation. */
    unsigned char first_cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int first_len = 0;
    testrun(ov_dtls_cookie_store_generate_for_peer(
        store->store, "127.0.0.1", 5000, first_cookie, &first_len));
    testrun(20 == first_len);
    testrun(ov_dtls_cookie_store_verify_for_peer(
        store->store, "127.0.0.1", 5000, first_cookie, first_len));

    /* A new secret, the ones before are one generation older */

    testrun(ov_ice_dtls_cookie_store_initialize(store, 3, 20));
    testrun(2 == ov_dtls_cookie_store_key_count(store->store));
    testrun(ov_dtls_cookie_store_verify_for_peer(
        store->store, "127.0.0.1", 5000, first_cookie, first_len));

    unsigned char second_cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int second_len = 0;
    testrun(ov_dtls_cookie_store_generate_for_peer(
        store->store, "127.0.0.1", 5000, second_cookie, &second_len));
    testrun(20 == second_len);
    testrun(0 != memcmp(first_cookie, second_cookie, first_len));

    testrun(ov_ice_dtls_cookie_store_initialize(store, 3, 20));
    testrun(3 == ov_dtls_cookie_store_key_count(store->store));
    testrun(ov_dtls_cookie_store_verify_for_peer(
        store->store, "127.0.0.1", 5000, first_cookie, first_len));

    // the oldest is lost
    testrun(ov_ice_dtls_cookie_store_initialize(store, 3, 20));
    testrun(3 == ov_dtls_cookie_store_key_count(store->store));
    testrun(!ov_dtls_cookie_store_verify_for_peer(
        store->store, "127.0.0.1", 5000, first_cookie, first_len));
    testrun(ov_dtls_cookie_store_verify_for_peer(
        store->store, "127.0.0.1", 5000, second_cookie, second_len));

    /* Whatever is configured: within what the store and DTLS can hold */

    testrun(ov_ice_dtls_cookie_store_initialize(store, 100000, 100000));
    testrun(ov_dtls_cookie_store_key_count(store->store) <=
            OV_DTLS_COOKIE_GENERATIONS_MAX);
    testrun(OV_DTLS_COOKIE_OCTETS_MAX ==
            ov_dtls_cookie_store_cookie_length(store->store));
    testrun(OV_DTLS_COOKIE_OCTETS_MAX <= DTLS1_COOKIE_LENGTH);

    for (size_t i = 0; i < 2 * OV_DTLS_COOKIE_GENERATIONS_MAX; i++)
        testrun(ov_ice_dtls_cookie_store_initialize(store, 100000, 2));

    testrun(OV_DTLS_COOKIE_GENERATIONS_MAX ==
            ov_dtls_cookie_store_key_count(store->store));
    testrun(OV_DTLS_COOKIE_OCTETS_MIN ==
            ov_dtls_cookie_store_cookie_length(store->store));

    // less generations than there are
    testrun(ov_ice_dtls_cookie_store_initialize(store, 2, 20));
    testrun(2 == ov_dtls_cookie_store_key_count(store->store));

    testrun(NULL == ov_ice_dtls_cookie_store_free(store));
    testrun(NULL == ov_ice_dtls_cookie_store_free(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_dtls_cookie_generate(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_dtls_cookie_store *store = ov_ice_get_dtls_cookies(f.ice);
    testrun(store);
    testrun(1 == ov_dtls_cookie_store_key_count(store->store));

    SSL *ssl = SSL_new(ov_ice_get_dtls_ctx(f.ice));
    testrun(ssl);

    SSL_set_bio(ssl, BIO_new(BIO_s_mem()),
                ov_ice_dtls_filter_pair_bio_create(&f.pair));

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned char again[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = 0;
    unsigned int len2 = 0;

    testrun(0 == ov_ice_dtls_cookie_generate(NULL, cookie, &len));
    testrun(0 == ov_ice_dtls_cookie_generate(ssl, NULL, &len));
    testrun(0 == ov_ice_dtls_cookie_generate(ssl, cookie, NULL));

    testrun(1 == ov_ice_dtls_cookie_generate(ssl, cookie, &len));
    testrun(ov_dtls_cookie_store_cookie_length(store->store) == len);
    testrun(len >= OV_DTLS_COOKIE_OCTETS_MIN);

    /* A cookie belongs to an address: the same for the same address,
     * another one for each other address or port. (A cookie had been one
     * of a list, valid for whoever sent it.) */

    testrun(1 == ov_ice_dtls_cookie_generate(ssl, again, &len2));
    testrun(len == len2);
    testrun(0 == memcmp(cookie, again, len));

    testrun(1 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    testrun(0 == ov_ice_dtls_cookie_verify(NULL, cookie, len));
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, NULL, len));

    // all of it
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len - 1));
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, 1));
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, 0));
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len + 1));

    cookie[3] ^= 1;
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    cookie[3] ^= 1;

    f.remote.port++;
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    testrun(1 == ov_ice_dtls_cookie_generate(ssl, again, &len2));
    testrun(0 != memcmp(cookie, again, len));
    f.remote.port--;

    strcpy(f.remote.addr, "127.0.0.2");
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    strcpy(f.remote.addr, "127.0.0.1");

    testrun(1 == ov_ice_dtls_cookie_verify(ssl, cookie, len));

    /* ov_ice_dtls_cookie_store_verify: the same without an SSL */

    testrun(ov_ice_dtls_cookie_store_verify(store, f.remote.addr,
                                            f.remote.port, cookie, len));
    testrun(!ov_ice_dtls_cookie_store_verify(NULL, f.remote.addr,
                                             f.remote.port, cookie, len));
    testrun(!ov_ice_dtls_cookie_store_verify(store, NULL, f.remote.port,
                                             cookie, len));
    testrun(!ov_ice_dtls_cookie_store_verify(store, f.remote.addr,
                                             f.remote.port, NULL, len));
    testrun(!ov_ice_dtls_cookie_store_verify(store, f.remote.addr,
                                             f.remote.port, cookie, 0));
    testrun(!ov_ice_dtls_cookie_store_verify(store, f.remote.addr,
                                             f.remote.port, cookie, len - 1));
    testrun(!ov_ice_dtls_cookie_store_verify(
        store, f.remote.addr, (uint16_t)(f.remote.port + 1), cookie, len));
    testrun(!ov_ice_dtls_cookie_store_verify(store, "127.0.0.2",
                                             f.remote.port, cookie, len));

    // longer than a cookie may be: limit, limit + 1
    {
        uint8_t big[DTLS1_COOKIE_LENGTH + 1] = {0};
        memcpy(big, cookie, len);
        testrun(!ov_ice_dtls_cookie_store_verify(
            store, f.remote.addr, f.remote.port, big, DTLS1_COOKIE_LENGTH));
        testrun(!ov_ice_dtls_cookie_store_verify(store, f.remote.addr,
                                                 f.remote.port, big,
                                                 DTLS1_COOKIE_LENGTH + 1));
    }

    /* ov_ice_pair_dtls_hello_is_own: a first ClientHello, or one with a
     * cookie of the address of the pair */

    {
        // record header, handshake header, version, random, session id
        uint8_t hello[25 + 2 + 32 + 1 + 1 + DTLS1_COOKIE_LENGTH + 8] = {0};
        hello[0] = 22;
        hello[1] = 0xfe;
        hello[2] = 0xfd;
        hello[13] = 1;
        hello[25] = 0xfe;
        hello[26] = 0xfd;

        size_t body = 2 + 32 + 1 + 1 + len + 8;
        hello[11] = (uint8_t)((12 + body) >> 8);
        hello[12] = (uint8_t)(12 + body);
        hello[16] = (uint8_t)body;
        hello[24] = (uint8_t)body;
        hello[60] = (uint8_t)len;
        memcpy(hello + 61, cookie, len);
        size_t size = 13 + 12 + body;

        // message_seq 1: the cookie decides
        hello[18] = 1;
        f.session.ice = f.ice;
        testrun(ov_ice_pair_dtls_hello_is_own(&f.pair, hello, size));
        testrun(!ov_ice_pair_dtls_hello_is_own(NULL, hello, size));
        testrun(!ov_ice_pair_dtls_hello_is_own(&f.pair, NULL, size));
        testrun(!ov_ice_pair_dtls_hello_is_own(&f.pair, hello, size - 1));

        f.remote.port++;
        testrun(!ov_ice_pair_dtls_hello_is_own(&f.pair, hello, size));
        f.remote.port--;

        hello[61] ^= 1;
        testrun(!ov_ice_pair_dtls_hello_is_own(&f.pair, hello, size));

        // message_seq 0: a handshake starts, whatever the cookie
        hello[18] = 0;
        testrun(ov_ice_pair_dtls_hello_is_own(&f.pair, hello, size));
        hello[61] ^= 1;

        // no cookie, message_seq 1
        hello[18] = 1;
        hello[60] = 0;
        testrun(!ov_ice_pair_dtls_hello_is_own(&f.pair, hello, size));
        hello[60] = (uint8_t)len;

        // no ClientHello
        hello[13] = 2;
        testrun(!ov_ice_pair_dtls_hello_is_own(&f.pair, hello, size));
    }

    /* The secret is renewed: cookies handed out before stay valid for as
     * many renewals as generations are kept */

    testrun(ov_ice_dtls_cookie_store_initialize(store, 3, len));
    testrun(1 == ov_ice_dtls_cookie_verify(ssl, cookie, len));

    testrun(1 == ov_ice_dtls_cookie_generate(ssl, again, &len2));
    testrun(0 != memcmp(cookie, again, len));
    testrun(1 == ov_ice_dtls_cookie_verify(ssl, again, len2));

    testrun(ov_ice_dtls_cookie_store_initialize(store, 3, len));
    testrun(1 == ov_ice_dtls_cookie_verify(ssl, cookie, len));

    testrun(ov_ice_dtls_cookie_store_initialize(store, 3, len));
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    testrun(1 == ov_ice_dtls_cookie_verify(ssl, again, len2));

    /* Of this instance: another one has secrets of its own */

    ov_ice_config config = {.loop = f.loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    ov_ice *other = ov_ice_create(&config);
    testrun(other);

    testrun(1 == ov_ice_dtls_cookie_generate(ssl, cookie, &len));

    f.session.ice = other;
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    f.session.ice = f.ice;
    testrun(1 == ov_ice_dtls_cookie_verify(ssl, cookie, len));

    testrun(NULL == ov_ice_free(other));

    /* An SSL which is not one of a pair */

    SSL *plain = SSL_new(ov_ice_get_dtls_ctx(f.ice));
    testrun(plain);
    testrun(0 == ov_ice_dtls_cookie_generate(plain, cookie, &len));
    testrun(0 == ov_ice_dtls_cookie_verify(plain, cookie, len));

    SSL_set_bio(plain, BIO_new(BIO_s_mem()), BIO_new(BIO_s_mem()));
    testrun(0 == ov_ice_dtls_cookie_generate(plain, cookie, &len));
    testrun(0 == ov_ice_dtls_cookie_verify(plain, cookie, len));

    SSL_free(plain);
    SSL_free(ssl);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_dtls_cookie_verify_selected(void) {

    /* The selected pair takes the cookie of the address of another pair of
     * its stream (the peer got its HelloVerifyRequest there before the
     * pair was selected), if a check of it succeeded. Not one of a peer
     * reflexive candidate which was not checked (anybody who sent a
     * captured Binding request again), nor one of a signaled candidate
     * which was not checked (anybody who has that address, e.g. a private
     * one of the peer), and no pair but the selected one. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_candidate remote2 = f.remote;
    remote2.port = (uint16_t)(f.remote.port + 1);

    ov_ice_pair other = {0};
    other.node.type = OV_ICE_PAIR_MAGIC_BYTES;
    other.stream = &f.stream;
    other.local = &f.local;
    other.remote = &remote2;

    testrun(ov_node_push((void **)&f.stream.pairs, &f.pair));
    testrun(ov_node_push((void **)&f.stream.pairs, &other));

    SSL *ssl = SSL_new(ov_ice_get_dtls_ctx(f.ice));
    SSL *ssl2 = SSL_new(ov_ice_get_dtls_ctx(f.ice));
    testrun(ssl && ssl2);

    SSL_set_bio(ssl, BIO_new(BIO_s_mem()),
                ov_ice_dtls_filter_pair_bio_create(&f.pair));
    SSL_set_bio(ssl2, BIO_new(BIO_s_mem()),
                ov_ice_dtls_filter_pair_bio_create(&other));

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = 0;

    // the cookie of the address of the other pair
    testrun(1 == ov_ice_dtls_cookie_generate(ssl2, cookie, &len));
    testrun(1 == ov_ice_dtls_cookie_verify(ssl2, cookie, len));

    // not selected
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));

    f.stream.selected = &f.pair;

    // a signaled candidate: once checked
    testrun(OV_ICE_PAIR_SUCCESS != other.state);
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    testrun(!ov_dtls_cookie_is_returned(ssl));
    other.success_count = 1;
    testrun(1 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    testrun(ov_dtls_cookie_is_returned(ssl));
    other.success_count = 0;
    other.state = OV_ICE_PAIR_FAILED;
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    other.state = OV_ICE_PAIR_SUCCESS;
    testrun(1 == ov_ice_dtls_cookie_verify(ssl, cookie, len));

    cookie[0] ^= 1;
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    cookie[0] ^= 1;

    // a peer reflexive candidate: once checked
    remote2.type = OV_ICE_PEER_REFLEXIVE;
    other.state = OV_ICE_PAIR_FROZEN;
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    other.state = OV_ICE_PAIR_SUCCESS;
    testrun(1 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    other.state = OV_ICE_PAIR_FAILED;
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    remote2.type = OV_ICE_HOST;

    // the other pair does not take the cookie of the selected one
    testrun(1 == ov_ice_dtls_cookie_generate(ssl, cookie, &len));
    testrun(1 == ov_ice_dtls_cookie_verify(ssl, cookie, len));
    testrun(0 == ov_ice_dtls_cookie_verify(ssl2, cookie, len));

    // an address which is not one of a pair of the stream
    remote2.port++;
    testrun(1 == ov_ice_dtls_cookie_generate(ssl2, cookie, &len));
    remote2.port--;
    testrun(0 == ov_ice_dtls_cookie_verify(ssl, cookie, len));

    SSL_free(ssl);
    SSL_free(ssl2);

    f.stream.selected = NULL;
    f.stream.pairs = NULL;
    testrun(fixture_clear(&f));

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
    testrun_test(test_ov_ice_dtls_cookie_store);
    testrun_test(test_ov_ice_dtls_cookie_generate);
    testrun_test(test_ov_ice_dtls_cookie_verify_selected);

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
