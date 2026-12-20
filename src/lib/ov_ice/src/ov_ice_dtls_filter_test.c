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
        @file           ov_ice_core_dtls_filter_test.c
        @author         Markus

        @date           2024-09-11


        ------------------------------------------------------------------------
*/
#include "ov_ice_dtls_filter.c"
#include <errno.h>
#include <ov_test/testrun.h>

#include "../include/ov_ice.h"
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

int test_ov_ice_dtls_filter_init(void) {

    /* One method for the process, used by each ICE core: the first one
     * which was freed had taken it from the others */

    testrun(NULL == g_ice_dtls_filter.method);
    testrun(0 == g_ice_dtls_filter.users);

    // nothing to give back
    ov_ice_dtls_filter_deinit();
    testrun(0 == g_ice_dtls_filter.users);

    testrun(ov_ice_dtls_filter_init());
    testrun(g_ice_dtls_filter.method);
    testrun(1 == g_ice_dtls_filter.users);

    BIO_METHOD *method = g_ice_dtls_filter.method;

    testrun(ov_ice_dtls_filter_init());
    testrun(method == g_ice_dtls_filter.method);
    testrun(2 == g_ice_dtls_filter.users);

    ov_ice_dtls_filter_deinit();
    testrun(method == g_ice_dtls_filter.method);
    testrun(1 == g_ice_dtls_filter.users);

    BIO *bio = ov_ice_dtls_filter_pair_bio_create(NULL);
    testrun(bio);
    BIO_free(bio);

    ov_ice_dtls_filter_deinit();
    testrun(NULL == g_ice_dtls_filter.method);
    testrun(0 == g_ice_dtls_filter.users);

    // no method, no BIO
    testrun(NULL == ov_ice_dtls_filter_pair_bio_create(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_dtls_filter_pair_bio_create(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    // of the core
    testrun(1 == g_ice_dtls_filter.users);

    BIO *bio = ov_ice_dtls_filter_pair_bio_create(&f.pair);
    testrun(bio);
    testrun(&f.pair == BIO_get_data(bio));

    /* What is written to the BIO is sent over the pair */

    testrun(5 == BIO_write(bio, "hello", 5));

    char in[100] = {0};
    struct sockaddr_in from = {0};
    socklen_t len = sizeof(from);

    testrun(5 == recvfrom(f.peer, in, sizeof(in), 0, (struct sockaddr *)&from,
                          &len));
    testrun(0 == memcmp(in, "hello", 5));
    testrun(f.local.port == ntohs(from.sin_port));

    testrun(1 == BIO_flush(bio));
    testrun(0 == BIO_pending(bio));
    testrun(0 == BIO_wpending(bio));

    /* A pair which cannot send, for a reason which is not of the socket:
     * whatever errno was left by an earlier call (EAGAIN of the last read
     * of the event loop) does not make it a write to be repeated */

    f.pair.remote = NULL;
    errno = EAGAIN;
    testrun(-1 == BIO_write(bio, "hello", 5));
    testrun(!BIO_should_retry(bio));
    f.pair.remote = &f.remote;

    /* A BIO without its pair sends nothing (a write to it had been a
     * call with NULL) */

    BIO_set_data(bio, NULL);
    testrun(-1 == BIO_write(bio, "hello", 5));

    // something which is no pair
    BIO_set_data(bio, &f.stream);
    testrun(-1 == BIO_write(bio, "hello", 5));

    testrun(-1 == recv(f.peer, in, sizeof(in), MSG_DONTWAIT));

    BIO_free(bio);

    /* Used by an SSL: its records leave over the pair */

    SSL *ssl = SSL_new(ov_ice_get_dtls_client_ctx(f.ice));
    testrun(ssl);

    SSL_set_bio(ssl, BIO_new(BIO_s_mem()),
                ov_ice_dtls_filter_pair_bio_create(&f.pair));
    SSL_set_connect_state(ssl);

    testrun(1 != SSL_do_handshake(ssl));

    ssize_t n = recv(f.peer, in, sizeof(in), 0);
    testrun(n > 13);

    // a DTLS handshake record
    testrun(22 == in[0]);

    SSL_free(ssl);

    testrun(fixture_clear(&f));
    testrun(0 == g_ice_dtls_filter.users);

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
    testrun_test(test_ov_ice_dtls_filter_init);
    testrun_test(test_ov_ice_dtls_filter_pair_bio_create);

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
