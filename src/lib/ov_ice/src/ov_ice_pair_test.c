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
        @file           ov_ice_pair_test.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include <errno.h>
#include <sys/socket.h>

/* 0, or the errno each sendto of ov_ice_pair.c fails with */
static int g_sendto_errno = 0;

static ssize_t test_sendto(int fd, const void *buffer, size_t size, int flags,
                           const struct sockaddr *to, socklen_t length) {

    if (0 != g_sendto_errno) {
        errno = g_sendto_errno;
        return -1;
    }

    return sendto(fd, buffer, size, flags, to, length);
}

#define sendto test_sendto
#include "ov_ice_pair.c"
#undef sendto
#include <ov_test/testrun.h>

#include "../include/ov_ice.h"
#include <ov_base/ov_linked_list.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>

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

int test_ov_ice_pair_create(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    testrun(NULL == ov_ice_pair_create(NULL, &f.local, &f.remote));
    testrun(NULL == ov_ice_pair_create(&f.stream, NULL, &f.remote));
    testrun(NULL == ov_ice_pair_create(&f.stream, &f.local, NULL));

    ov_ice_pair *pair = ov_ice_pair_create(&f.stream, &f.local, &f.remote);
    testrun(pair);
    testrun(ov_ice_pair_cast(pair));
    testrun(NULL == ov_ice_pair_cast(&f.stream));
    testrun(NULL == ov_ice_pair_cast(NULL));

    testrun(pair == f.stream.pairs);
    testrun(OV_ICE_PAIR_FROZEN == pair->state);
    testrun(pair->local == &f.local);
    testrun(pair->remote == &f.remote);
    testrun(!pair->nominated);
    testrun(NULL == pair->dtls.ssl);
    testrun(0 != pair->priority);

    /* Both candidates of a pair are of the same IP version, and the
     * remote one is an address: nothing is resolved for a pair */

    ov_ice_candidate v6 = f.remote;
    strcpy(v6.addr, "::1");
    testrun(NULL == ov_ice_pair_create(&f.stream, &f.local, &v6));

    ov_ice_candidate name = f.remote;
    strcpy(name.addr, "host.example.com");

    // (the shortest of some: the process may be held up in one of them)
    uint64_t shortest = UINT64_MAX;

    for (int i = 0; (i < 20) && (200 * 1000 <= shortest); i++) {

        uint64_t start = ov_time_get_current_time_usecs();
        testrun(NULL == ov_ice_pair_create(&f.stream, &f.local, &name));
        uint64_t took = ov_time_get_current_time_usecs() - start;

        if (took < shortest)
            shortest = took;
    }

    testrun(shortest < 200 * 1000);

    ov_ice_candidate nobase = f.local;
    nobase.base = NULL;
    testrun(NULL == ov_ice_pair_create(&f.stream, &nobase, &f.remote));

    testrun(1 == ov_node_count(f.stream.pairs));

    /* No more pairs than a check list may have */

    ov_ice_candidate remotes[OV_ICE_PAIRS_MAX + 5];

    for (size_t i = 0; i < OV_ICE_PAIRS_MAX + 5; i++) {

        remotes[i] = f.remote;
        remotes[i].port = 10000 + i;

        ov_ice_pair *p = ov_ice_pair_create(&f.stream, &f.local, &remotes[i]);

        if (i + 1 < OV_ICE_PAIRS_MAX) {
            testrun(p);
        } else {
            testrun(!p);
        }
    }

    testrun(OV_ICE_PAIRS_MAX == ov_node_count(f.stream.pairs));

    /* Freed: out of the lists of the stream, its transactions gone */

    uint8_t id[13] = {0};
    testrun(ov_ice_transaction_create(f.ice, id, 13, pair));
    testrun(ov_list_push(f.stream.valid, pair));
    testrun(ov_list_push(f.stream.trigger, pair));
    f.stream.selected = pair;

    testrun(NULL == ov_ice_pair_free(pair));

    testrun(NULL == f.stream.selected);
    testrun(ov_list_is_empty(f.stream.valid));
    testrun(ov_list_is_empty(f.stream.trigger));
    testrun(NULL == ov_ice_transaction_get(f.ice, id));
    testrun(OV_ICE_PAIRS_MAX - 1 == ov_node_count(f.stream.pairs));

    // something else is not freed
    testrun(&f.stream == ov_ice_pair_free(&f.stream));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_calculate_priority(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    testrun(!ov_ice_pair_calculate_priority(NULL, &f.session));
    testrun(!ov_ice_pair_calculate_priority(&f.pair, NULL));

    /* 2^32 * MIN(G,D) + 2 * MAX(G,D) + (G > D ? 1 : 0), G the priority of
     * the candidate of the controlling agent (RFC 8445 6.1.2.3) */

    f.local.priority = 2000;
    f.remote.priority = 1000;

    f.session.controlling = true;
    testrun(ov_ice_pair_calculate_priority(&f.pair, &f.session));
    testrun(((uint64_t)1000 << 32) + 4000 + 1 == f.pair.priority);

    f.session.controlling = false;
    testrun(ov_ice_pair_calculate_priority(&f.pair, &f.session));
    testrun(((uint64_t)1000 << 32) + 4000 == f.pair.priority);

    // the largest priorities there are
    f.local.priority = UINT32_MAX;
    f.remote.priority = UINT32_MAX;
    testrun(ov_ice_pair_calculate_priority(&f.pair, &f.session));
    testrun(((uint64_t)UINT32_MAX << 32) + 2 * (uint64_t)UINT32_MAX ==
            f.pair.priority);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_certificate_matches(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    FILE *fp = fopen(OV_TEST_CERT, "r");
    testrun(fp);
    X509 *cert = PEM_read_X509(fp, NULL, NULL, NULL);
    fclose(fp);
    testrun(cert);

    // "sha-256 XX:XX..." of the certificate of the test
    const char *fingerprint = ov_ice_get_fingerprint(f.ice);
    testrun(fingerprint);
    testrun(strlen(fingerprint) > 8 + 3 * 31);

    testrun(!ov_ice_pair_certificate_matches(NULL, cert));
    testrun(!ov_ice_pair_certificate_matches(&f.pair, NULL));

    // no fingerprint of the peer, nobody is the peer
    testrun(!ov_ice_pair_certificate_matches(&f.pair, cert));

    strcpy(f.stream.remote.fingerprint, fingerprint);
    testrun(ov_ice_pair_certificate_matches(&f.pair, cert));

    // hex digits and the name of the function in any case
    for (char *c = f.stream.remote.fingerprint; *c; c++)
        *c = tolower(*c);
    testrun(ov_ice_pair_certificate_matches(&f.pair, cert));

    for (char *c = f.stream.remote.fingerprint; *c; c++)
        *c = toupper(*c);
    testrun(ov_ice_pair_certificate_matches(&f.pair, cert));

    /* Each other fingerprint is the one of someone else */

    strcpy(f.stream.remote.fingerprint, fingerprint);
    size_t last = strlen(fingerprint) - 1;
    f.stream.remote.fingerprint[last] = ('0' == fingerprint[last]) ? '1' : '0';
    testrun(!ov_ice_pair_certificate_matches(&f.pair, cert));

    // a part of it
    strcpy(f.stream.remote.fingerprint, fingerprint);
    f.stream.remote.fingerprint[last - 2] = 0;
    testrun(!ov_ice_pair_certificate_matches(&f.pair, cert));

    strcpy(f.stream.remote.fingerprint, "sha-256 ");
    testrun(!ov_ice_pair_certificate_matches(&f.pair, cert));

    strcpy(f.stream.remote.fingerprint, "sha-256");
    testrun(!ov_ice_pair_certificate_matches(&f.pair, cert));

    // the hash of another function under the name of this one
    char sha1_fp[OV_DTLS_FINGERPRINT_MAX] = {0};
    testrun(ov_dtls_x509_fingerprint(cert, OV_HASH_SHA1, sha1_fp,
                                     sizeof(sha1_fp)));
    const char *sha1 = strchr(sha1_fp, ' ');
    testrun(sha1 && sha1[1]);
    sha1++;

    snprintf(f.stream.remote.fingerprint, sizeof(f.stream.remote.fingerprint),
             "sha-256 %s", sha1);
    testrun(!ov_ice_pair_certificate_matches(&f.pair, cert));

    /* Functions which are broken identify nobody (RFC 8122 5) */

    snprintf(f.stream.remote.fingerprint, sizeof(f.stream.remote.fingerprint),
             "%s", sha1_fp);
    testrun(!ov_ice_pair_certificate_matches(&f.pair, cert));

    char md5_fp[OV_DTLS_FINGERPRINT_MAX] = {0};
    if (ov_dtls_x509_fingerprint(cert, OV_HASH_MD5, md5_fp, sizeof(md5_fp))) {
        snprintf(f.stream.remote.fingerprint,
                 sizeof(f.stream.remote.fingerprint), "%s", md5_fp);
        testrun(!ov_ice_pair_certificate_matches(&f.pair, cert));
    }

    /* The other functions of RFC 8122 */

    char sha512_fp[OV_DTLS_FINGERPRINT_MAX] = {0};
    testrun(ov_dtls_x509_fingerprint(cert, OV_HASH_SHA512, sha512_fp,
                                     sizeof(sha512_fp)));
    const char *sha512 = strchr(sha512_fp, ' ');
    testrun(sha512 && sha512[1]);
    sha512++;

    snprintf(f.stream.remote.fingerprint, sizeof(f.stream.remote.fingerprint),
             "%s", sha512_fp);
    testrun(ov_ice_pair_certificate_matches(&f.pair, cert));

    snprintf(f.stream.remote.fingerprint, sizeof(f.stream.remote.fingerprint),
             "sha-384 %s", sha512);
    testrun(!ov_ice_pair_certificate_matches(&f.pair, cert));

    X509_free(cert);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_send(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    uint8_t in[1500] = {0};

    testrun(-1 == ov_ice_pair_send(NULL, (uint8_t *)"hello", 5));
    testrun(-1 == ov_ice_pair_send(&f.pair, NULL, 5));
    testrun(-1 == ov_ice_pair_send(&f.pair, (uint8_t *)"hello", 0));

    testrun(5 == ov_ice_pair_send(&f.pair, (uint8_t *)"hello", 5));
    testrun(5 == recv(f.peer, in, sizeof(in), 0));
    testrun(0 == memcmp(in, "hello", 5));

    // a candidate without its socket
    f.local.base = NULL;
    testrun(-1 == ov_ice_pair_send(&f.pair, (uint8_t *)"hello", 5));
    f.local.base = &f.base;

    /* The check of a pair: a request of the transaction of the pair, with
     * the credentials of the peer, the priority of a peer reflexive
     * candidate of the local one and the role of the session */

    // no credentials of the peer yet, no check: the pair waits for them
    testrun(ov_ice_pair_send_stun_binding_request(&f.pair));
    testrun(OV_ICE_PAIR_WAITING == f.pair.state);
    testrun(0 == f.pair.progress_count);
    testrun(0 > recv(f.peer, in, sizeof(in), MSG_DONTWAIT));

    strcpy(f.stream.uuid, "local");
    strcpy(f.stream.remote.user, "remote");
    strcpy(f.stream.remote.pass, "password of the remote one");

    f.local.priority = (126u << 24) | 0x00abcdef;
    f.session.controlling = true;
    f.session.tiebreaker = 77;

    testrun(ov_ice_pair_send_stun_binding_request(&f.pair));

    ssize_t n = recv(f.peer, in, sizeof(in), 0);
    testrun(n > 20);
    testrun(ov_stun_frame_is_valid(in, n));
    testrun(ov_stun_frame_class_is_request(in, n));
    testrun(STUN_BINDING == ov_stun_frame_get_method(in, n));
    testrun(0 == memcmp(f.pair.transaction_id,
                        ov_stun_frame_get_transaction_id(in, n), 12));

    uint8_t *attr[50] = {0};
    testrun(ov_stun_frame_slice(in, n, attr, 50));
    testrun(ov_stun_check_fingerprint(in, n, attr, 50, true));
    testrun(ov_stun_check_message_integrity(
        in, n, attr, 50, (uint8_t *)f.stream.remote.pass,
        strlen(f.stream.remote.pass), true));

    uint8_t *name = NULL;
    size_t name_len = 0;
    uint8_t *a = ov_stun_attributes_get_type(attr, 50, STUN_USERNAME);
    testrun(a);
    testrun(ov_stun_username_decode(a, n - (a - in), &name, &name_len));
    testrun(12 == name_len);
    testrun(0 == memcmp("remote:local", name, 12));

    uint32_t priority = 0;
    a = ov_stun_attributes_get_type(attr, 50, ICE_PRIORITY);
    testrun(a);
    testrun(ov_stun_ice_priority_decode(a, n - (a - in), &priority));
    testrun(((110u << 24) | 0x00abcdef) == priority);

    uint64_t tiebreaker = 0;
    a = ov_stun_attributes_get_type(attr, 50, ICE_CONTROLLING);
    testrun(a);
    testrun(ov_stun_ice_controlling_decode(a, n - (a - in), &tiebreaker));
    testrun(77 == tiebreaker);
    testrun(NULL == ov_stun_attributes_get_type(attr, 50, ICE_CONTROLLED));
    testrun(NULL == ov_stun_attributes_get_type(attr, 50, ICE_USE_CANDIDATE));

    // the pair waits for the answer
    testrun(&f.pair == ov_ice_transaction_get(f.ice, f.pair.transaction_id));

    /* Nominated by the controlling agent: USE-CANDIDATE */

    f.pair.nominated = true;
    testrun(ov_ice_pair_send_stun_binding_request(&f.pair));

    n = recv(f.peer, in, sizeof(in), 0);
    testrun(n > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(in, n, attr, 50));
    testrun(ov_stun_attributes_get_type(attr, 50, ICE_USE_CANDIDATE));

    f.session.controlling = false;
    testrun(ov_ice_pair_send_stun_binding_request(&f.pair));

    n = recv(f.peer, in, sizeof(in), 0);
    testrun(n > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(in, n, attr, 50));
    testrun(NULL == ov_stun_attributes_get_type(attr, 50, ICE_USE_CANDIDATE));
    testrun(ov_stun_attributes_get_type(attr, 50, ICE_CONTROLLED));
    testrun(NULL == ov_stun_attributes_get_type(attr, 50, ICE_CONTROLLING));

    /* Credentials of the peer which do not fit into a username */

    memset(f.stream.remote.user, 'u', OV_ICE_STUN_USER_MAX - 1);
    testrun(!ov_ice_pair_send_stun_binding_request(&f.pair));

    ov_ice_transaction_drop(f.ice, &f.pair);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_state_to_string(void) {

    testrun(0 ==
            strcmp(OV_KEY_FROZEN, ov_ice_pair_state_to_string(OV_ICE_PAIR_FROZEN)));
    testrun(0 == strcmp(OV_KEY_WAITING,
                        ov_ice_pair_state_to_string(OV_ICE_PAIR_WAITING)));
    testrun(0 == strcmp(OV_KEY_PROGRESS,
                        ov_ice_pair_state_to_string(OV_ICE_PAIR_PROGRESS)));
    testrun(0 == strcmp(OV_KEY_SUCCESS,
                        ov_ice_pair_state_to_string(OV_ICE_PAIR_SUCCESS)));
    testrun(0 ==
            strcmp(OV_KEY_FAILED, ov_ice_pair_state_to_string(OV_ICE_PAIR_FAILED)));

    // not a state
    testrun(NULL == ov_ice_pair_state_to_string((ov_ice_pair_state)4711));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Delivery over loopback is not done when sendto returns: what is expected
 * is waited for, -1 if nothing arrives in time */
static ssize_t recv_wait(int fd, uint8_t *buffer, size_t size) {

    struct pollfd p = {.fd = fd, .events = POLLIN};

    if (1 != poll(&p, 1, 1000))
        return -1;

    return recv(fd, buffer, size, MSG_DONTWAIT);
}

/*----------------------------------------------------------------------------*/

/* What is there to be read (about) now, -1 if there is nothing: used to
 * check that nothing was sent */
static ssize_t recv_now(int fd, uint8_t *buffer, size_t size) {

    struct pollfd p = {.fd = fd, .events = POLLIN};

    if (1 != poll(&p, 1, 5))
        return -1;

    return recv(fd, buffer, size, MSG_DONTWAIT);
}

/*----------------------------------------------------------------------------*/

/* A check which cannot be sent as there is no way to the peer right now is
 * one which got lost: the pair failed for good */
int test_ov_ice_pair_check_not_sent(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    strcpy(f.stream.uuid, "local");
    strcpy(f.stream.remote.user, "remote");
    strcpy(f.stream.remote.pass, "password of the remote one");

    ov_ice_pair *pair = ov_ice_pair_create(&f.stream, &f.local, &f.remote);
    testrun(pair);

    const int lost[] = {EAGAIN,       EWOULDBLOCK, ENOBUFS,
                        EINTR,        ENETUNREACH, EHOSTUNREACH,
                        ENETDOWN,     EHOSTDOWN,   EADDRNOTAVAIL,
                        EPERM};

    for (size_t i = 0; i < sizeof(lost) / sizeof(lost[0]); i++) {

        // checked the first time, and as the one in use
        pair->state = OV_ICE_PAIR_WAITING;
        pair->progress_count = 0;
        g_sendto_errno = lost[i];
        testrun(ov_ice_pair_send_stun_binding_request(pair));
        testrun(OV_ICE_PAIR_PROGRESS == pair->state);
        testrun(1 == pair->progress_count);

        pair->state = OV_ICE_PAIR_SUCCESS;
        testrun(ov_ice_pair_send_stun_binding_request(pair));
        testrun(OV_ICE_PAIR_SUCCESS == pair->state);

        // the way is back
        g_sendto_errno = 0;
        uint8_t in[1500] = {0};
        testrun(ov_ice_pair_send_stun_binding_request(pair));
        testrun(20 < recv_wait(f.peer, in, sizeof(in)));
        testrun(pair == ov_ice_transaction_peek(f.ice, pair->transaction_id));
    }

    /* It never comes back: after some checks at once the pair leaves the pace
     * to the others, longer each time, and fails after some 28 seconds: an
     * outage of 25 seconds is survived */
    g_sendto_errno = ENETUNREACH;
    pair->state = OV_ICE_PAIR_WAITING;
    pair->progress_count = 0;
    uint64_t waited = 0;

    for (size_t i = 1; i < SEND_ERRORS_MAX; i++) {

        testrun(ov_ice_pair_send_stun_binding_request(pair));
        testrun(i == pair->send.errors);

        // nothing was sent: no answer is awaited
        testrun(NULL == ov_ice_transaction_peek(f.ice, pair->transaction_id));

        if (i < SEND_ERRORS_AT_ONCE) {
            testrun(0 == pair->send.not_before_usec);
            continue;
        }

        uint64_t wait = pair->send.not_before_usec - pair->last_check_usec;
        testrun(SEND_ERROR_WAIT_MIN_USECS <= wait);
        testrun(SEND_ERROR_WAIT_MAX_USECS >= wait);
        waited += wait;
    }

    testrun(25 * 1000 * 1000 < waited);
    testrun(30 * 1000 * 1000 > waited);
    testrun(!ov_ice_pair_send_stun_binding_request(pair));
    testrun(OV_ICE_PAIR_FAILED == pair->state);

    // sent again: counted from the start
    g_sendto_errno = 0;
    pair->state = OV_ICE_PAIR_WAITING;
    pair->progress_count = 0;
    testrun(ov_ice_pair_send_stun_binding_request(pair));
    testrun(0 == pair->send.errors);
    testrun(0 == pair->send.not_before_usec);

    // an address nothing can be sent to: at once
    g_sendto_errno = EINVAL;
    pair->state = OV_ICE_PAIR_WAITING;
    pair->progress_count = 0;
    testrun(!ov_ice_pair_send_stun_binding_request(pair));
    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(NULL == ov_ice_transaction_peek(f.ice, pair->transaction_id));
    g_sendto_errno = 0;

    pair = ov_ice_pair_free(pair);
    ov_ice_transaction_drop(f.ice, &f.pair);
    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_check_state(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    uint8_t in[1500] = {0};

    strcpy(f.stream.uuid, "local");
    strcpy(f.stream.remote.user, "remote");
    strcpy(f.stream.remote.pass, "password of the remote one");

    ov_ice_pair *pair = ov_ice_pair_create(&f.stream, &f.local, &f.remote);
    testrun(pair);

    /* A check moves a pair to progress, and is counted */

    testrun(OV_ICE_PAIR_FROZEN == pair->state);
    testrun(0 == pair->progress_count);

    testrun(ov_ice_pair_send_stun_binding_request(pair));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(1 == pair->progress_count);
    testrun(20 < recv_wait(f.peer, in, sizeof(in)));
    testrun(pair == ov_ice_transaction_peek(f.ice, pair->transaction_id));

    /* A pair which succeeded stays so, when it is checked again */

    pair->state = OV_ICE_PAIR_SUCCESS;
    testrun(ov_ice_pair_send_stun_binding_request(pair));
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(2 == pair->progress_count);
    testrun(20 < recv_wait(f.peer, in, sizeof(in)));

    /* A request which cannot be sent fails the pair, nothing waits for an
     * answer */

    strcpy(f.remote.addr, "256.1.1.1");
    testrun(-1 == ov_ice_pair_send(pair, (uint8_t *)"hello", 5));
    testrun(!ov_ice_pair_send_stun_binding_request(pair));
    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(2 == pair->progress_count);
    testrun(NULL == ov_ice_transaction_peek(f.ice, pair->transaction_id));
    testrun(-1 == recv_now(f.peer, in, sizeof(in)));
    strcpy(f.remote.addr, "127.0.0.1");

    /* No more than 100 checks of a pair */

    pair->state = OV_ICE_PAIR_WAITING;
    pair->progress_count = 99;
    testrun(ov_ice_pair_send_stun_binding_request(pair));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(100 == pair->progress_count);

    testrun(!ov_ice_pair_send_stun_binding_request(pair));
    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(101 == pair->progress_count);

    testrun(!ov_ice_pair_send_stun_binding_request(NULL));

    /* A pair without one of its candidates sends nothing */

    while (0 < recv_now(f.peer, in, sizeof(in)))
        ;

    const ov_ice_candidate *local = pair->local;
    pair->local = NULL;
    testrun(-1 == ov_ice_pair_send(pair, (uint8_t *)"hello", 5));
    pair->local = local;

    pair->remote = NULL;
    testrun(-1 == ov_ice_pair_send(pair, (uint8_t *)"hello", 5));
    pair->remote = &f.remote;

    testrun(-1 == recv_now(f.peer, in, sizeof(in)));
    testrun(5 == ov_ice_pair_send(pair, (uint8_t *)"hello", 5));
    testrun(5 == recv_wait(f.peer, in, sizeof(in)));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_keepalive(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    uint8_t in[1500] = {0};
    uint8_t *attr[50] = {0};

    testrun(!ov_ice_pair_keepalive_start(NULL));

    ov_ice_pair *pair = ov_ice_pair_create(&f.stream, &f.local, &f.remote);
    testrun(pair);
    testrun(OV_TIMER_INVALID == pair->timer.keepalive);

    // a pair without stream
    f.pair.stream = NULL;
    testrun(!ov_ice_pair_keepalive_start(&f.pair));
    testrun(OV_TIMER_INVALID == f.pair.timer.keepalive);
    f.pair.stream = &f.stream;

    testrun(ov_ice_pair_keepalive_start(pair));
    uint32_t id = pair->timer.keepalive;
    testrun(OV_TIMER_INVALID != id);

    // started once
    testrun(ov_ice_pair_keepalive_start(pair));
    testrun(id == pair->timer.keepalive);

    /* The timer of a pair which is not the selected one: nothing is sent,
     * and nothing is sent later on */

    testrun(f.loop->timer.unset(f.loop, id, NULL));
    testrun(send_keepalive(id, pair));
    testrun(OV_TIMER_INVALID == pair->timer.keepalive);
    testrun(-1 == recv_now(f.peer, in, sizeof(in)));

    /* The selected pair: a Binding Indication with FINGERPRINT, and the
     * next one is scheduled */

    f.stream.selected = pair;
    testrun(send_keepalive(0, pair));
    testrun(OV_TIMER_INVALID != pair->timer.keepalive);

    ssize_t n = recv_wait(f.peer, in, sizeof(in));
    testrun(28 == n);
    testrun(ov_stun_frame_is_valid(in, n));
    testrun(ov_stun_frame_class_is_indication(in, n));
    testrun(STUN_BINDING == ov_stun_frame_get_method(in, n));
    testrun(ov_stun_frame_slice(in, n, attr, 50));
    testrun(STUN_FINGERPRINT == ov_stun_attribute_get_type(attr[0], 4));
    testrun(NULL == attr[1]);
    testrun(ov_stun_check_fingerprint(in, n, attr, 50, true));

    // nobody waits for an answer of an indication
    testrun(NULL ==
            ov_ice_transaction_peek(f.ice,
                                    ov_stun_frame_get_transaction_id(in, n)));

    // each indication has its own transaction id
    uint8_t first[12] = {0};
    memcpy(first, ov_stun_frame_get_transaction_id(in, n), 12);

    testrun(f.loop->timer.unset(f.loop, pair->timer.keepalive, NULL));
    testrun(send_keepalive(0, pair));
    testrun(28 == recv_wait(f.peer, in, sizeof(in)));
    testrun(0 != memcmp(first, ov_stun_frame_get_transaction_id(in, 28), 12));

    // not a pair
    testrun(!send_keepalive(0, &f.stream));
    testrun(!send_keepalive(0, NULL));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Turn the local candidate of the fixture into a relayed one of a TURN
 * server at fd */
static char fixture_realm[] = "some realm";
static char fixture_nonce[] = "nonce";

static int fixture_relayed(struct fixture *f) {

    uint16_t port = 0;
    int fd = fixture_socket(&port);

    f->local.type = OV_ICE_RELAYED;
    f->local.server.type = OV_ICE_TURN_SERVER;
    f->local.server.socket.type = UDP;
    strcpy(f->local.server.socket.host, "127.0.0.1");
    f->local.server.socket.port = port;
    strcpy(f->local.server.auth.user, "user");

    f->local.turn.realm = fixture_realm;
    f->local.turn.nonce = fixture_nonce;
    memset(f->local.turn.key, 0x5A, sizeof(f->local.turn.key));
    f->local.turn.key_valid = true;

    return fd;
}

/*----------------------------------------------------------------------------*/

/* true if the frame has an XOR-PEER-ADDRESS of host:port */
static bool frame_has_peer(const uint8_t *frame, size_t length, uint8_t **attr,
                           const char *host, uint16_t port) {

    uint8_t *a = ov_stun_attributes_get_type(attr, 50, TURN_XOR_PEER_ADDRESS);
    if (!a)
        return false;

    struct sockaddr_storage sa = {0};
    struct sockaddr_storage *ptr = &sa;

    if (!ov_turn_attr_xor_peer_address_decode(
            a, length - (size_t)(a - frame), frame, &ptr))
        return false;

    ov_socket_data data = ov_socket_data_from_sockaddr_storage(&sa);

    return (0 == strcmp(host, data.host)) && (port == data.port);
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_turn_permission(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    uint8_t in[1500] = {0};
    uint8_t *attr[50] = {0};

    /* Nothing to permit over a host candidate */

    testrun(!ov_ice_pair_create_turn_permission(NULL));
    testrun(!ov_ice_pair_create_turn_permission(&f.pair));
    testrun(!ov_ice_pair_turn_permission_confirmed(NULL));
    testrun(!ov_ice_pair_turn_permission_confirmed(&f.pair));
    testrun(OV_TIMER_INVALID == f.pair.timer.permission_renew);

    int turn = fixture_relayed(&f);

    /* No request without what the server asked for */

    f.local.turn.key_valid = false;
    testrun(!ov_ice_pair_create_turn_permission(&f.pair));
    f.local.turn.key_valid = true;

    f.local.turn.nonce = NULL;
    testrun(!ov_ice_pair_create_turn_permission(&f.pair));
    f.local.turn.nonce = fixture_nonce;

    f.local.turn.realm = NULL;
    testrun(!ov_ice_pair_create_turn_permission(&f.pair));
    f.local.turn.realm = fixture_realm;

    f.local.base = NULL;
    testrun(!ov_ice_pair_create_turn_permission(&f.pair));
    testrun(!ov_ice_pair_turn_permission_confirmed(&f.pair));
    f.local.base = &f.base;

    f.pair.remote = NULL;
    testrun(!ov_ice_pair_create_turn_permission(&f.pair));
    f.pair.remote = &f.remote;

    strcpy(f.remote.addr, "256.1.1.1");
    testrun(!ov_ice_pair_create_turn_permission(&f.pair));
    strcpy(f.remote.addr, "127.0.0.1");

    strcpy(f.local.server.socket.host, "256.1.1.1");
    testrun(!ov_ice_pair_create_turn_permission(&f.pair));
    strcpy(f.local.server.socket.host, "127.0.0.1");

    testrun(OV_TIMER_INVALID == f.pair.timer.permission_renew);
    testrun(-1 == recv_now(turn, in, sizeof(in)));

    /* A pair over a relayed candidate asks for its permission when it is
     * created: a CreatePermission for the remote candidate, with the long
     * term credentials of the allocation */

    ov_ice_pair *pair = ov_ice_pair_create(&f.stream, &f.local, &f.remote);
    testrun(pair);

    ssize_t n = recv_wait(turn, in, sizeof(in));
    testrun(n > 20);
    testrun(ov_stun_frame_is_valid(in, n));
    testrun(ov_stun_frame_class_is_request(in, n));
    testrun(ov_turn_method_is_create_permission(in, n));
    testrun(0 == memcmp(pair->permission_transaction_id,
                        ov_stun_frame_get_transaction_id(in, n), 12));
    testrun(ov_stun_frame_slice(in, n, attr, 50));
    testrun(frame_has_peer(in, n, attr, "127.0.0.1", f.peer_port));

    uint8_t *text = NULL;
    size_t len = 0;

    uint8_t *a = ov_stun_attributes_get_type(attr, 50, STUN_USERNAME);
    testrun(a);
    testrun(ov_stun_username_decode(a, n - (a - in), &text, &len));
    testrun((4 == len) && (0 == memcmp(text, "user", 4)));

    a = ov_stun_attributes_get_type(attr, 50, STUN_REALM);
    testrun(a);
    testrun(ov_stun_realm_decode(a, n - (a - in), &text, &len));
    testrun((10 == len) && (0 == memcmp(text, "some realm", 10)));

    a = ov_stun_attributes_get_type(attr, 50, STUN_NONCE);
    testrun(a);
    testrun(ov_stun_nonce_decode(a, n - (a - in), &text, &len));
    testrun((5 == len) && (0 == memcmp(text, "nonce", 5)));

    testrun(ov_stun_check_fingerprint(in, n, attr, 50, true));
    testrun(ov_stun_check_message_integrity(in, n, attr, 50, f.local.turn.key,
                                            16, true));

    // the pair waits for the answer, and asks again if there is none
    testrun(pair ==
            ov_ice_transaction_peek(f.ice, pair->permission_transaction_id));
    testrun(OV_TIMER_INVALID != pair->timer.permission_renew);

    // nothing went to the peer itself
    testrun(-1 == recv_now(f.peer, in, sizeof(in)));

    /* Asked again (438 Stale Nonce): one request at a time, the one
     * before is not waited for any longer */

    uint8_t old[13] = {0};
    memcpy(old, pair->permission_transaction_id, 13);

    char new_nonce[] = "another nonce";
    f.local.turn.nonce = new_nonce;

    testrun(ov_ice_pair_create_turn_permission(pair));
    testrun(0 != memcmp(old, pair->permission_transaction_id, 12));
    testrun(NULL == ov_ice_transaction_peek(f.ice, old));
    testrun(pair ==
            ov_ice_transaction_peek(f.ice, pair->permission_transaction_id));
    testrun(OV_TIMER_INVALID != pair->timer.permission_renew);

    n = recv_wait(turn, in, sizeof(in));
    testrun(n > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(in, n, attr, 50));
    a = ov_stun_attributes_get_type(attr, 50, STUN_NONCE);
    testrun(a);
    testrun(ov_stun_nonce_decode(a, n - (a - in), &text, &len));
    testrun((13 == len) && (0 == memcmp(text, "another nonce", 13)));

    /* Confirmed by the server: renewed later */

    testrun(ov_ice_pair_turn_permission_confirmed(pair));
    testrun(OV_TIMER_INVALID != pair->timer.permission_renew);
    testrun(-1 == recv_now(turn, in, sizeof(in)));

    /* The timer of the renewal: the request is sent again */

    testrun(f.loop->timer.unset(f.loop, pair->timer.permission_renew, NULL));
    testrun(renew_permission(0, pair));
    testrun(OV_TIMER_INVALID != pair->timer.permission_renew);

    n = recv_wait(turn, in, sizeof(in));
    testrun(n > 20);
    testrun(ov_turn_method_is_create_permission(in, n));
    testrun(0 == memcmp(pair->permission_transaction_id,
                        ov_stun_frame_get_transaction_id(in, n), 12));

    /* A renewal which cannot be sent is tried again: one failure does not
     * end the permission of the pair */

    testrun(f.loop->timer.unset(f.loop, pair->timer.permission_renew, NULL));
    f.local.turn.nonce = NULL;
    testrun(renew_permission(0, pair));
    testrun(OV_TIMER_INVALID != pair->timer.permission_renew);
    testrun(-1 == recv_now(turn, in, sizeof(in)));
    f.local.turn.nonce = fixture_nonce;

    /* ... unless the candidate is not a relayed one, or without base */

    testrun(f.loop->timer.unset(f.loop, pair->timer.permission_renew, NULL));
    f.local.type = OV_ICE_HOST;
    testrun(!renew_permission(0, pair));
    testrun(OV_TIMER_INVALID == pair->timer.permission_renew);
    f.local.type = OV_ICE_RELAYED;

    f.local.base = NULL;
    testrun(!renew_permission(0, pair));
    testrun(OV_TIMER_INVALID == pair->timer.permission_renew);
    f.local.base = &f.base;

    // not a pair
    testrun(!renew_permission(0, &f.stream));
    testrun(!renew_permission(0, NULL));
    testrun(-1 == recv_now(turn, in, sizeof(in)));

    /* A pair which is freed does not wait for the answer of the server */

    testrun(ov_ice_pair_create_turn_permission(pair));
    testrun(20 < recv_wait(turn, in, sizeof(in)));
    memcpy(old, pair->permission_transaction_id, 13);
    testrun(pair == ov_ice_transaction_peek(f.ice, old));

    testrun(NULL == ov_ice_pair_free(pair));
    testrun(NULL == ov_ice_transaction_peek(f.ice, old));
    testrun(NULL == f.stream.pairs);

    close(turn);
    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_send_relayed(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    uint8_t in[1500] = {0};
    uint8_t *attr[50] = {0};

    int turn = fixture_relayed(&f);

    /* What a pair over a relayed candidate sends is a Send Indication for
     * the TURN server, which has the remote candidate and the data */

    ssize_t out = ov_ice_pair_send(&f.pair, (uint8_t *)"hello", 5);
    testrun(out > 20);

    ssize_t n = recv_wait(turn, in, sizeof(in));
    testrun(n == out);
    testrun(-1 == recv_now(f.peer, in, sizeof(in)));

    testrun(ov_stun_frame_is_valid(in, n));
    testrun(ov_stun_frame_class_is_indication(in, n));
    testrun(TURN_SEND == ov_stun_frame_get_method(in, n));
    testrun(ov_stun_frame_slice(in, n, attr, 50));
    testrun(frame_has_peer(in, n, attr, "127.0.0.1", f.peer_port));

    const uint8_t *data = NULL;
    size_t len = 0;
    uint8_t *a = ov_stun_attributes_get_type(attr, 50, TURN_ATTR_DATA);
    testrun(a);
    testrun(ov_turn_attr_data_decode(a, n - (a - in), &data, &len));
    testrun(5 == len);
    testrun(0 == memcmp(data, "hello", 5));

    /* The check of a relayed pair goes the same way */

    strcpy(f.stream.uuid, "local");
    strcpy(f.stream.remote.user, "remote");
    strcpy(f.stream.remote.pass, "password of the remote one");

    testrun(ov_ice_pair_send_stun_binding_request(&f.pair));
    n = recv_wait(turn, in, sizeof(in));
    testrun(n > 20);
    testrun(-1 == recv_now(f.peer, in, sizeof(in)));
    testrun(TURN_SEND == ov_stun_frame_get_method(in, n));

    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(in, n, attr, 50));
    a = ov_stun_attributes_get_type(attr, 50, TURN_ATTR_DATA);
    testrun(a);
    testrun(ov_turn_attr_data_decode(a, n - (a - in), &data, &len));
    testrun(ov_stun_frame_is_valid(data, len));
    testrun(ov_stun_frame_class_is_request(data, len));
    testrun(STUN_BINDING == ov_stun_frame_get_method(data, len));
    testrun(0 == memcmp(f.pair.transaction_id,
                        ov_stun_frame_get_transaction_id(data, len), 12));

    ov_ice_transaction_drop(f.ice, &f.pair);

    /* No address of the server, no address of the peer: nothing is sent */

    strcpy(f.local.server.socket.host, "256.1.1.1");
    testrun(-1 == ov_ice_pair_send(&f.pair, (uint8_t *)"hello", 5));
    strcpy(f.local.server.socket.host, "127.0.0.1");

    strcpy(f.remote.addr, "256.1.1.1");
    testrun(-1 == ov_ice_pair_send(&f.pair, (uint8_t *)"hello", 5));
    strcpy(f.remote.addr, "127.0.0.1");

    testrun(-1 == recv_now(turn, in, sizeof(in)));
    testrun(-1 == pair_send_turn(NULL, (uint8_t *)"hello", 5));
    testrun(-1 == pair_send_turn(&f.pair, NULL, 5));
    testrun(-1 == pair_send_turn(&f.pair, (uint8_t *)"hello", 0));

    // data which does not fit into one indication
    uint8_t big[OV_UDP_PAYLOAD_OCTETS] = {0};
    testrun(-1 == ov_ice_pair_send(&f.pair, big, sizeof(big)));
    testrun(-1 == recv_now(turn, in, sizeof(in)));

    close(turn);
    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DTLS of two pairs, each one of its own ICE core: what the one sends
 *      arrives at the socket of its peer, and is given to the other one the
 *      way a base does it.
 *
 *      ------------------------------------------------------------------------
 */

static bool dtls_input(ov_ice_pair *pair, const uint8_t *buffer, size_t size) {

    if (pair->dtls.ssl &&
        (pair->dtls.handshaked || (OV_ICE_DTLS_ACTIVE == pair->dtls.type)))
        return ov_ice_pair_dtls_io(pair, buffer, size);

    return ov_ice_pair_handshake_passive(pair, buffer, size);
}

/*----------------------------------------------------------------------------*/

/* Deliver what was sent, until nothing is sent any longer */
static size_t dtls_exchange(struct fixture *a, ov_ice_pair *pa,
                            struct fixture *b, ov_ice_pair *pb) {

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t packets = 0;

    for (size_t round = 0; round < 200; round++) {

        struct pollfd p[2] = {{.fd = a->peer, .events = POLLIN},
                              {.fd = b->peer, .events = POLLIN}};

        if (1 > poll(p, 2, 50))
            break;

        ssize_t n = 0;

        if (p[0].revents & POLLIN) {
            n = recv(a->peer, in, sizeof(in), MSG_DONTWAIT);
            if (n > 0) {
                dtls_input(pb, in, (size_t)n);
                packets++;
            }
        }

        if (p[1].revents & POLLIN) {
            n = recv(b->peer, in, sizeof(in), MSG_DONTWAIT);
            if (n > 0) {
                dtls_input(pa, in, (size_t)n);
                packets++;
            }
        }
    }

    return packets;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_dtls_handshake(void) {

    struct fixture a;
    struct fixture b;
    testrun(fixture_init(&a));
    testrun(fixture_init(&b));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    ov_ice_pair *pa = ov_ice_pair_create(&a.stream, &a.local, &a.remote);
    ov_ice_pair *pb = ov_ice_pair_create(&b.stream, &b.local, &b.remote);
    testrun(pa);
    testrun(pb);

    /* No handshake is started without the fingerprint of the peer */

    testrun(!ov_ice_pair_handshake_active(NULL));
    testrun(!ov_ice_pair_handshake_active(pa));
    testrun(NULL == pa->dtls.ssl);
    testrun(OV_TIMER_INVALID == pa->timer.handshake);
    testrun(-1 == recv_now(a.peer, in, sizeof(in)));

    strcpy(a.stream.remote.fingerprint, ov_ice_get_fingerprint(b.ice));
    strcpy(b.stream.remote.fingerprint, ov_ice_get_fingerprint(a.ice));

    /* Input checks of the passive side */

    testrun(!ov_ice_pair_handshake_passive(NULL, in, 100));
    testrun(!ov_ice_pair_handshake_passive(pb, NULL, 100));
    testrun(!ov_ice_pair_handshake_passive(pb, in, 0));
    testrun(!ov_ice_pair_handshake_passive(pb, in, (size_t)INT_MAX + 1));
    testrun(NULL == pb->dtls.ssl);

    testrun(!ov_ice_pair_dtls_io(NULL, in, 100));
    testrun(!ov_ice_pair_dtls_io(pb, NULL, 100));
    testrun(!ov_ice_pair_dtls_io(pb, in, 0));
    testrun(!ov_ice_pair_dtls_io(pb, in, (size_t)INT_MAX + 1));
    // no association
    testrun(!ov_ice_pair_dtls_io(pb, in, 100));

    /* Something which is no ClientHello: no state is kept for it, nothing
     * is answered */

    memset(in, 0xFF, 100);
    testrun(ov_ice_pair_handshake_passive(pb, in, 100));
    testrun(NULL == pb->dtls.ssl);
    testrun(!pb->dtls.handshaked);
    testrun(OV_TIMER_INVALID == pb->timer.handshake);
    testrun(-1 == recv_now(b.peer, in, sizeof(in)));

    /* The active side sends its ClientHello, and repeats it by timer */

    testrun(ov_ice_pair_handshake_active(pa));
    testrun(pa->dtls.ssl);
    testrun(OV_ICE_DTLS_ACTIVE == pa->dtls.type);
    testrun(!pa->dtls.verified);
    testrun(OV_TIMER_INVALID != pa->timer.handshake);
    testrun(pa == BIO_get_data(pa->dtls.write));

    /* The handshake */

    testrun(2 < dtls_exchange(&a, pa, &b, pb));

    testrun(pa->dtls.verified);
    testrun(pb->dtls.verified);
    testrun(pb->dtls.handshaked);
    testrun(OV_ICE_DTLS_PASSIVE == pb->dtls.type);
    testrun(OV_ICE_COMPLETED == a.stream.dtls);
    testrun(OV_ICE_COMPLETED == b.stream.dtls);

    // nothing to repeat any longer
    testrun(OV_TIMER_INVALID == pa->timer.handshake);
    testrun(OV_TIMER_INVALID == pb->timer.handshake);

    /* Both have the same keys */

    testrun(pa->srtp.ready);
    testrun(pb->srtp.ready);
    testrun(pa->srtp.profile);
    testrun(pb->srtp.profile);
    testrun(0 == strcmp(pa->srtp.profile, pb->srtp.profile));
    testrun(0 < pa->srtp.key_len);
    testrun(0 < pa->srtp.salt_len);
    testrun(pa->srtp.key_len == pb->srtp.key_len);
    testrun(pa->srtp.salt_len == pb->srtp.salt_len);
    testrun(0 == memcmp(&pa->srtp.server, &pb->srtp.server,
                        sizeof(pa->srtp.server)));
    testrun(0 == memcmp(&pa->srtp.client, &pb->srtp.client,
                        sizeof(pa->srtp.client)));
    testrun(0 != memcmp(pa->srtp.server.key, pa->srtp.client.key,
                        pa->srtp.key_len));

    /* The timer of a completed handshake has nothing to do */

    testrun(handshake_timer(0, pa));
    testrun(pa->dtls.ssl);
    testrun(pa->dtls.verified);
    testrun(OV_TIMER_INVALID == pa->timer.handshake);
    testrun(-1 == recv_now(a.peer, in, sizeof(in)));

    /* Something which is no DTLS record is ignored by the association */

    memset(in, 0xFF, 100);
    testrun(ov_ice_pair_dtls_io(pb, in, 100));
    testrun(pb->dtls.ssl);
    testrun(pb->dtls.verified);
    testrun(pb->srtp.ready);

    /* The association is moved to another pair of the stream, with its
     * keys */

    ov_ice_candidate other = b.remote;
    other.port = (uint16_t)(b.remote.port + 1);
    ov_ice_pair *pc = ov_ice_pair_create(&b.stream, &b.local, &other);
    testrun(pc);

    testrun(!ov_ice_pair_adopt_dtls(NULL, pb));
    testrun(!ov_ice_pair_adopt_dtls(pc, NULL));
    testrun(!ov_ice_pair_adopt_dtls(pb, pb));
    // nothing to adopt
    testrun(!ov_ice_pair_adopt_dtls(pb, pc));
    // the pair of another stream
    testrun(!ov_ice_pair_adopt_dtls(pa, pb));
    testrun(pb->dtls.verified);
    testrun(pa->dtls.verified);

    SSL *ssl = pb->dtls.ssl;
    char *profile = pb->srtp.profile;

    testrun(ov_ice_pair_adopt_dtls(pc, pb));

    testrun(ssl == pc->dtls.ssl);
    testrun(pc->dtls.verified);
    testrun(pc->dtls.handshaked);
    testrun(OV_ICE_DTLS_PASSIVE == pc->dtls.type);
    testrun(pc->srtp.ready);
    testrun(profile == pc->srtp.profile);
    testrun(pc->srtp.key_len == pa->srtp.key_len);
    testrun(pc->srtp.salt_len == pa->srtp.salt_len);
    testrun(0 == memcmp(&pc->srtp.server, &pa->srtp.server,
                        sizeof(pa->srtp.server)));
    testrun(0 == memcmp(&pc->srtp.client, &pa->srtp.client,
                        sizeof(pa->srtp.client)));
    // verified, no timer needed
    testrun(OV_TIMER_INVALID == pc->timer.handshake);

    // what the association sends goes over the new pair
    testrun(pc == BIO_get_data(pc->dtls.write));

    // nothing is left at the old one
    testrun(NULL == pb->dtls.ssl);
    testrun(NULL == pb->dtls.read);
    testrun(NULL == pb->dtls.write);
    testrun(!pb->dtls.verified);
    testrun(!pb->dtls.handshaked);
    testrun(!pb->srtp.ready);
    testrun(NULL == pb->srtp.profile);

    uint8_t zero[sizeof(pb->srtp.server)] = {0};
    testrun(0 == memcmp(&pb->srtp.server, zero, sizeof(zero)));
    testrun(0 == memcmp(&pb->srtp.client, zero, sizeof(zero)));

    /* The peer closes the association: it is dropped with its keys */

    testrun(0 <= SSL_shutdown(pa->dtls.ssl));
    ssize_t n = recv_wait(a.peer, in, sizeof(in));
    testrun(n > 0);

    testrun(!ov_ice_pair_dtls_io(pc, in, (size_t)n));
    testrun(NULL == pc->dtls.ssl);
    testrun(!pc->dtls.verified);
    testrun(!pc->srtp.ready);
    testrun(NULL == pc->srtp.profile);
    testrun(0 == memcmp(&pc->srtp.server, zero, sizeof(zero)));
    testrun(0 == memcmp(&pc->srtp.client, zero, sizeof(zero)));

    testrun(fixture_clear(&a));
    testrun(fixture_clear(&b));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Hand what a client wrote to the pair, datagram by datagram of at most
 * the size of `out` */
int test_ov_ice_pair_dtls_bad_records(void) {

    /* Anyone may send datagrams with the address of the peer. Records which
     * are not of the association are dropped (RFC 6347 4.1.2.7): the
     * verified association and its keys stay as they are. */

    struct fixture a;
    struct fixture b;
    struct fixture c;
    testrun(fixture_init(&a));
    testrun(fixture_init(&b));
    testrun(fixture_init(&c));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    ov_ice_pair *pa = ov_ice_pair_create(&a.stream, &a.local, &a.remote);
    ov_ice_pair *pb = ov_ice_pair_create(&b.stream, &b.local, &b.remote);
    ov_ice_pair *pc = ov_ice_pair_create(&c.stream, &c.local, &c.remote);
    testrun(pa);
    testrun(pb);
    testrun(pc);

    strcpy(a.stream.remote.fingerprint, ov_ice_get_fingerprint(b.ice));
    strcpy(b.stream.remote.fingerprint, ov_ice_get_fingerprint(a.ice));
    strcpy(c.stream.remote.fingerprint, ov_ice_get_fingerprint(a.ice));

    testrun(ov_ice_pair_handshake_active(pa));
    testrun(2 < dtls_exchange(&a, pa, &b, pb));
    testrun(pa->dtls.verified);
    testrun(pb->dtls.verified);

    ov_ice_pair *pairs[] = {pa, pb};

    for (size_t p = 0; p < 2; p++) {

        ov_ice_pair *pair = pairs[p];
        SSL *ssl = pair->dtls.ssl;

        // every first byte which is DTLS by RFC 7983
        size_t sizes[] = {1, 12, 13, 14, 60, 200, 1400};
        uint8_t fill[] = {0x00, 0xff, 0x01, 0xfe};

        for (uint8_t first = 20; first < 64; first++) {
            for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
                for (size_t f = 0; f < sizeof(fill); f++) {

                    memset(in, fill[f], sizes[k]);
                    in[0] = first;

                    ov_ice_pair_dtls_io(pair, in, sizes[k]);

                    if (ssl != pair->dtls.ssl)
                        testrun_log_failure(
                            "dropped by %i, %zu bytes of %02x", first,
                            sizes[k], fill[f]);

                    testrun(ssl == pair->dtls.ssl);
                    testrun(pair->dtls.verified);
                    testrun(pair->srtp.ready);
                }
            }
        }

        // a ClientHello of someone else, with the address of the peer
        testrun(ov_ice_pair_handshake_active(pc));
        ssize_t n = recv_wait(c.peer, in, sizeof(in));
        testrun(n > 0);
        ov_ice_pair_dtls_io(pair, in, (size_t)n);
        testrun(ssl == pair->dtls.ssl);
        testrun(pair->dtls.verified);
        testrun(pair->srtp.ready);
    }

    /* The association is still the one of the peer: its close is read */

    testrun(0 <= SSL_shutdown(pa->dtls.ssl));
    ssize_t n = recv_wait(a.peer, in, sizeof(in));
    testrun(n > 0);
    testrun(!ov_ice_pair_dtls_io(pb, in, (size_t)n));
    testrun(NULL == pb->dtls.ssl);
    testrun(!pb->dtls.verified);

    testrun(fixture_clear(&a));
    testrun(fixture_clear(&b));
    testrun(fixture_clear(&c));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t client_flush(SSL *ssl, ov_ice_pair *pair) {

    uint8_t out[8192] = {0};
    size_t count = 0;

    for (;;) {

        int n = BIO_read(SSL_get_wbio(ssl), out, sizeof(out));
        if (n <= 0)
            break;

        dtls_input(pair, out, (size_t)n);
        count++;
    }

    return count;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_dtls12_peer(void) {

    /* A peer which speaks DTLS 1.2 only: its ClientHello is answered
     * without any state (HelloVerifyRequest), the handshake is done once
     * the peer shows the cookie it received at its address. */

    struct fixture a;
    testrun(fixture_init(&a));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t out[8192] = {0};

    ov_ice_pair *pa = ov_ice_pair_create(&a.stream, &a.local, &a.remote);
    testrun(pa);

    testrun(ov_dtls_cert_file_fingerprint(OV_TEST_CERT_ONE, OV_HASH_SHA256,
                                          a.stream.remote.fingerprint,
                                          OV_ICE_DTLS_FINGERPRINT_MAX));

    SSL_CTX *ctx = SSL_CTX_new(DTLS_client_method());
    testrun(ctx);
    testrun(1 == SSL_CTX_set_max_proto_version(ctx, DTLS1_2_VERSION));
    testrun(1 == SSL_CTX_use_certificate_file(ctx, OV_TEST_CERT_ONE,
                                              SSL_FILETYPE_PEM));
    testrun(1 == SSL_CTX_use_PrivateKey_file(ctx, OV_TEST_CERT_ONE_KEY,
                                             SSL_FILETYPE_PEM));
    testrun(0 == SSL_CTX_set_tlsext_use_srtp(ctx, "SRTP_AES128_CM_SHA1_80"));

    SSL *ssl = SSL_new(ctx);
    testrun(ssl);

    BIO *rbio = BIO_new(BIO_s_mem());
    BIO *wbio = BIO_new(BIO_s_mem());
    testrun(rbio);
    testrun(wbio);
    BIO_set_mem_eof_return(rbio, -1);
    BIO_set_mem_eof_return(wbio, -1);
    SSL_set_bio(ssl, rbio, wbio);
    SSL_set_connect_state(ssl);

    /* The first ClientHello: answered with a HelloVerifyRequest, and
     * nothing is kept for it */

    testrun(1 > SSL_do_handshake(ssl));

    int n = BIO_read(wbio, out, sizeof(out));
    testrun(n > 60);
    testrun(!ov_dtls_client_hello_offers_dtls13(out, (size_t)n));

    testrun(ov_ice_pair_handshake_passive(pa, out, (size_t)n));
    testrun(NULL == pa->dtls.ssl);
    testrun(!pa->dtls.handshaked);
    testrun(!pa->dtls.verified);
    testrun(OV_TIMER_INVALID == pa->timer.handshake);

    ssize_t m = recv_wait(a.peer, in, sizeof(in));
    testrun(m > 25);
    // a handshake record with a HelloVerifyRequest
    testrun(22 == in[0]);
    testrun(3 == in[13]);
    testrun(-1 == recv_now(a.peer, in, sizeof(in)));

    /* The ClientHello with the cookie */

    testrun(m == BIO_write(rbio, in, (int)m));
    testrun(1 > SSL_do_handshake(ssl));

    n = BIO_read(wbio, out, sizeof(out));
    testrun(n > 60);
    testrun(0 >= BIO_read(wbio, in, sizeof(in)));

    /* ... but with some other cookie first: that one is answered like
     * the ClientHello without, again without any state */

    uint8_t forged[8192] = {0};
    memcpy(forged, out, (size_t)n);

    // record (13), handshake header (12), version (2), random (32),
    // empty session id (1), length of the cookie (1), cookie
    testrun(1 == forged[13]);
    testrun(0 == forged[59]);
    testrun(0 < forged[60]);
    forged[61] ^= 0xFF;

    testrun(ov_ice_pair_handshake_passive(pa, forged, (size_t)n));
    testrun(NULL == pa->dtls.ssl);
    testrun(!pa->dtls.handshaked);
    testrun(OV_TIMER_INVALID == pa->timer.handshake);

    m = recv_wait(a.peer, in, sizeof(in));
    testrun(m > 25);
    testrun(22 == in[0]);
    testrun(3 == in[13]);
    testrun(-1 == recv_now(a.peer, in, sizeof(in)));

    /* The cookie which was handed out: the handshake is started */

    testrun(ov_ice_pair_handshake_passive(pa, out, (size_t)n));
    testrun(pa->dtls.ssl);
    testrun(pa->dtls.handshaked);
    testrun(OV_ICE_DTLS_PASSIVE == pa->dtls.type);
    testrun(!pa->dtls.verified);
    testrun(OV_TIMER_INVALID != pa->timer.handshake);
    testrun(pa == BIO_get_data(pa->dtls.write));

    for (size_t round = 0; round < 50; round++) {

        struct pollfd p = {.fd = a.peer, .events = POLLIN};

        while (0 < poll(&p, 1, 50)) {

            m = recv(a.peer, in, sizeof(in), MSG_DONTWAIT);
            if (m > 0)
                testrun(m == BIO_write(rbio, in, (int)m));
        }

        int r = SSL_do_handshake(ssl);
        client_flush(ssl, pa);

        if ((1 == r) && pa->dtls.verified)
            break;
    }

    testrun(SSL_is_init_finished(ssl));
    testrun(DTLS1_2_VERSION == SSL_version(ssl));
    testrun(pa->dtls.verified);
    testrun(OV_ICE_COMPLETED == a.stream.dtls);
    testrun(OV_TIMER_INVALID == pa->timer.handshake);

    /* The keys are the ones of the peer (RFC 5764 4.2: client key,
     * server key, client salt, server salt) */

    testrun(pa->srtp.ready);
    testrun(pa->srtp.profile);
    testrun(0 == strcmp("SRTP_AES128_CM_SHA1_80", pa->srtp.profile));
    testrun(16 == pa->srtp.key_len);
    testrun(14 == pa->srtp.salt_len);

    uint8_t material[60] = {0};
    testrun(1 == SSL_export_keying_material(ssl, material, sizeof(material),
                                            "EXTRACTOR-dtls_srtp", 19, NULL, 0,
                                            0));

    testrun(0 == memcmp(pa->srtp.client.key, material, 16));
    testrun(0 == memcmp(pa->srtp.server.key, material + 16, 16));
    testrun(0 == memcmp(pa->srtp.client.salt, material + 32, 14));
    testrun(0 == memcmp(pa->srtp.server.salt, material + 46, 14));

    /* Data of the peer over the association is read and ignored */

    testrun(4 == SSL_write(ssl, "data", 4));
    n = BIO_read(wbio, out, sizeof(out));
    testrun(n > 4);
    testrun(ov_ice_pair_dtls_io(pa, out, (size_t)n));
    testrun(pa->dtls.ssl);
    testrun(pa->dtls.verified);
    testrun(pa->srtp.ready);

    /* The peer closes */

    testrun(0 <= SSL_shutdown(ssl));
    n = BIO_read(wbio, out, sizeof(out));
    testrun(n > 0);
    testrun(!ov_ice_pair_dtls_io(pa, out, (size_t)n));
    testrun(NULL == pa->dtls.ssl);
    testrun(!pa->dtls.verified);
    testrun(!pa->srtp.ready);

    SSL_free(ssl);
    SSL_CTX_free(ctx);

    testrun(fixture_clear(&a));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A DTLS 1.2 client with the certificate the stream of `a` expects, and
 * its handshake with the pair up to an association which is not done: the
 * ClientHello with the cookie was accepted. */
static SSL *dtls12_client_started(struct fixture *a, ov_ice_pair *pa,
                                  SSL_CTX **ctx_out) {

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t out[8192] = {0};

    if (!ov_dtls_cert_file_fingerprint(OV_TEST_CERT_ONE, OV_HASH_SHA256,
                                       a->stream.remote.fingerprint,
                                       OV_ICE_DTLS_FINGERPRINT_MAX))
        return NULL;

    SSL_CTX *ctx = SSL_CTX_new(DTLS_client_method());
    if (!ctx)
        return NULL;

    *ctx_out = ctx;

    if ((1 != SSL_CTX_set_max_proto_version(ctx, DTLS1_2_VERSION)) ||
        (1 != SSL_CTX_use_certificate_file(ctx, OV_TEST_CERT_ONE,
                                           SSL_FILETYPE_PEM)) ||
        (1 != SSL_CTX_use_PrivateKey_file(ctx, OV_TEST_CERT_ONE_KEY,
                                          SSL_FILETYPE_PEM)) ||
        (0 != SSL_CTX_set_tlsext_use_srtp(ctx, "SRTP_AES128_CM_SHA1_80")))
        return NULL;

    SSL *ssl = SSL_new(ctx);
    BIO *rbio = BIO_new(BIO_s_mem());
    BIO *wbio = BIO_new(BIO_s_mem());

    if (!ssl || !rbio || !wbio) {
        BIO_free(rbio);
        BIO_free(wbio);
        SSL_free(ssl);
        return NULL;
    }

    BIO_set_mem_eof_return(rbio, -1);
    BIO_set_mem_eof_return(wbio, -1);
    SSL_set_bio(ssl, rbio, wbio);
    SSL_set_connect_state(ssl);

    // ClientHello, HelloVerifyRequest, ClientHello with the cookie
    for (int i = 0; (i < 2) && !pa->dtls.ssl; i++) {

        SSL_do_handshake(ssl);
        ERR_clear_error();

        int n = BIO_read(wbio, out, sizeof(out));
        if (n <= 0)
            break;

        ov_ice_pair_handshake_passive(pa, out, (size_t)n);

        if (pa->dtls.ssl)
            break;

        ssize_t m = recv_wait(a->peer, in, sizeof(in));
        if (m <= 0)
            break;

        BIO_write(rbio, in, (int)m);
    }

    if (!pa->dtls.ssl || pa->dtls.verified) {
        SSL_free(ssl);
        return NULL;
    }

    return ssl;
}

/*----------------------------------------------------------------------------*/

#ifdef DTLS1_3_VERSION

/* The first flight of a new DTLS 1.3 client */
static int dtls13_client_hello(uint8_t *out, size_t size) {

    SSL_CTX *ctx = SSL_CTX_new(DTLS_client_method());
    if (!ctx)
        return -1;

    SSL *ssl = SSL_new(ctx);
    BIO *rbio = BIO_new(BIO_s_mem());
    BIO *wbio = BIO_new(BIO_s_mem());
    int n = -1;

    if (!ssl || !rbio || !wbio) {
        BIO_free(rbio);
        BIO_free(wbio);
        goto done;
    }

    BIO_set_mem_eof_return(rbio, -1);
    SSL_set_bio(ssl, rbio, wbio);
    SSL_set_connect_state(ssl);
    SSL_do_handshake(ssl);
    n = BIO_read(wbio, out, (int)size);

done:
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ERR_clear_error();
    return n;
}

#endif

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_dtls13_passive_window(void) {

    /* Passive DTLS 1.3 handshakes are limited in a window, not for the
     * lifetime of the pair: 5 handshakes broken off refused DTLS 1.3 at
     * it for good. Only those whose peer returned our cookie count: spoofed
     * ClientHellos used up the attempts of the peer. */

#ifdef DTLS1_3_VERSION
    struct fixture a;
    testrun(fixture_init(&a));

    ov_ice_pair *pa = ov_ice_pair_create(&a.stream, &a.local, &a.remote);
    testrun(pa);

    uint8_t out[8192] = {0};
    int n = dtls13_client_hello(out, sizeof(out));
    testrun(n > 60);

    if (!ov_dtls_client_hello_offers_dtls13(out, (size_t)n)) {
        // OpenSSL offers no DTLS 1.3
        testrun(fixture_clear(&a));
        return testrun_log_success();
    }

    /* ClientHellos of whoever only claims the address (no cookie returned):
     * not counted, they do not keep the peer out */
    for (uint32_t i = 0; i < 3 * OV_ICE_PAIR_HANDSHAKE_PASSIVE_MAX; i++) {
        n = dtls13_client_hello(out, sizeof(out));
        testrun(ov_ice_pair_handshake_passive(pa, out, (size_t)n));
        testrun(pa->dtls.ssl);
        testrun(0 == pa->passive_handshake_attempts);
        dtls_reset(pa);
    }

    // handshakes whose peer returned the cookie are, once each
    for (uint32_t i = 0; i < OV_ICE_PAIR_HANDSHAKE_PASSIVE_MAX; i++) {
        n = dtls13_client_hello(out, sizeof(out));
        testrun(ov_ice_pair_handshake_passive(pa, out, (size_t)n));
        testrun(ov_dtls_cookie_mark_returned(pa->dtls.ssl));
        count_passive_handshake(pa);
        count_passive_handshake(pa);
        testrun(i + 1 == pa->passive_handshake_attempts);
        dtls_reset(pa);
    }

    n = dtls13_client_hello(out, sizeof(out));
    testrun(!ov_ice_pair_handshake_passive(pa, out, (size_t)n));
    testrun(NULL == pa->dtls.ssl);

    // the window is over
    pa->passive_handshake_window -= OV_ICE_PAIR_HANDSHAKE_PASSIVE_WINDOW_USEC;
    testrun(ov_ice_pair_handshake_passive(pa, out, (size_t)n));
    testrun(0 == pa->passive_handshake_attempts);
    testrun(ov_dtls_cookie_mark_returned(pa->dtls.ssl));
    count_passive_handshake(pa);
    testrun(1 == pa->passive_handshake_attempts);
    dtls_reset(pa);

    testrun(fixture_clear(&a));
#endif
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_dtls12_deadline(void) {

    /* Whoever returns the cookie of a DTLS 1.2 handshake and nothing else
     * has an association: it is given 15 seconds, as one of DTLS 1.3, and
     * dropped then - the one of this pair only. It had no deadline, and
     * was kept as long as OpenSSL sent its flight again. */

    struct fixture a;
    testrun(fixture_init(&a));

    ov_ice_pair *pa = ov_ice_pair_create(&a.stream, &a.local, &a.remote);
    testrun(pa);

    ov_ice_candidate other = a.remote;
    other.port = (uint16_t)(a.remote.port + 1);
    ov_ice_pair *second = ov_ice_pair_create(&a.stream, &a.local, &other);
    testrun(second);

    uint64_t before = ov_time_get_current_time_usecs();

    SSL_CTX *ctx = NULL;
    SSL *ssl = dtls12_client_started(&a, pa, &ctx);
    testrun(ssl);

    uint64_t after = ov_time_get_current_time_usecs();

    testrun(pa->dtls.ssl);
    testrun(pa->dtls.handshaked);
    testrun(!pa->dtls.verified);
    testrun(OV_TIMER_INVALID != pa->timer.handshake);

    testrun(before + 15000000ULL <= pa->dtls.handshake_deadline_usec);
    testrun(after + 15000000ULL >= pa->dtls.handshake_deadline_usec);

    // an association of another pair, which is none of this deadline
    testrun(ov_ice_pair_handshake_active(second));
    SSL *of_second = second->dtls.ssl;
    testrun(of_second);
    testrun(0 == second->dtls.handshake_deadline_usec);

    /* Before the deadline the association is kept */

    SSL *of_pair = pa->dtls.ssl;

    testrun(a.loop->timer.unset(a.loop, pa->timer.handshake, NULL));
    testrun(handshake_timer(0, pa));
    testrun(of_pair == pa->dtls.ssl);
    testrun(OV_TIMER_INVALID != pa->timer.handshake);

    testrun(a.loop->timer.unset(a.loop, pa->timer.handshake, NULL));
    pa->dtls.handshake_deadline_usec =
        ov_time_get_current_time_usecs() + 60ULL * 1000 * 1000;
    testrun(handshake_timer(0, pa));
    testrun(of_pair == pa->dtls.ssl);
    testrun(OV_TIMER_INVALID != pa->timer.handshake);

    /* At the deadline it is dropped */

    testrun(a.loop->timer.unset(a.loop, pa->timer.handshake, NULL));
    pa->dtls.handshake_deadline_usec = ov_time_get_current_time_usecs();
    testrun(handshake_timer(0, pa));

    testrun(NULL == pa->dtls.ssl);
    testrun(!pa->dtls.handshaked);
    testrun(0 == pa->dtls.handshake_deadline_usec);
    testrun(OV_TIMER_INVALID == pa->timer.handshake);

    testrun(of_second == second->dtls.ssl);
    testrun(OV_TIMER_INVALID != second->timer.handshake);
    testrun(OV_ICE_COMPLETED != a.stream.dtls);

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ERR_clear_error();

    testrun(fixture_clear(&a));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Hands well-formed records which are not of the association to the pair:
 * handshake messages, alerts, ChangeCipherSpec and data, of all epochs,
 * with the lengths they announce. true if the association is the same
 * afterwards. */
static bool forged_records_ignored(ov_ice_pair *pair) {

    uint8_t rec[13 + 12 + 64] = {0};

    SSL *ssl = pair->dtls.ssl;

    const uint8_t versions[][2] = {{0xfe, 0xfd}, {0xfe, 0xff}, {0xfe, 0xfc}};
    const uint16_t epochs[] = {0, 1, 2, 3, 0xffff};
    const uint8_t sequences[] = {0, 1, 0xff};

    for (size_t v = 0; v < 3; v++) {
        for (size_t e = 0; e < 5; e++) {
            for (size_t q = 0; q < 3; q++) {
                for (int type = 20; type <= 26; type++) {
                    for (int msg = 0; msg <= 25; msg++) {

                        memset(rec, 0, sizeof(rec));

                        rec[0] = (uint8_t)type;
                        rec[1] = versions[v][0];
                        rec[2] = versions[v][1];
                        rec[3] = (uint8_t)(epochs[e] >> 8);
                        rec[4] = (uint8_t)(epochs[e] & 0xff);
                        // sequence number, 48 bit
                        memset(rec + 5, sequences[q], 6);

                        size_t payload = 0;

                        switch (type) {

                        case 20: // ChangeCipherSpec
                            rec[13] = 1;
                            payload = 1;
                            break;

                        case 21: // alert: level, description
                            rec[13] = (msg & 1) ? 2 : 1;
                            rec[14] = (uint8_t)(msg * 4);
                            payload = 2;
                            break;

                        case 22: // handshake message of 64 bytes
                            rec[13] = (uint8_t)msg;
                            rec[16] = 64;
                            rec[18] = sequences[q];
                            rec[24] = 64;
                            memset(rec + 25, (uint8_t)msg, 64);
                            payload = 12 + 64;
                            break;

                        default:
                            memset(rec + 13, (uint8_t)msg, 40);
                            payload = 40;
                            break;
                        }

                        rec[11] = (uint8_t)(payload >> 8);
                        rec[12] = (uint8_t)(payload & 0xff);

                        ov_ice_pair_dtls_io(pair, rec, 13 + payload);

                        if ((ssl != pair->dtls.ssl) || !pair->dtls.verified ||
                            !pair->srtp.ready) {

                            testrun_log_failure(
                                "dropped by record type %i version %02x%02x "
                                "epoch %u sequence %u message %i",
                                type, versions[v][0], versions[v][1],
                                epochs[e], sequences[q], msg);
                            return false;
                        }

                        // alerts and data need no more than a few
                        if ((22 != type) && (21 != type) && (msg > 3))
                            break;
                    }
                }
            }
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* As before with each kind of record: type, version, epoch, length, content.
 * Also for an association which waits for the SDP answer. */
static bool any_record_ignored(ov_ice_pair *pair) {

    static const uint8_t types[] = {0,  20, 21, 22,   23,  24,
                                    25, 26, 47, 0x3f, 255};
    static const uint8_t versions[] = {0xfd, 0xff, 0xfc, 0};
    static const uint16_t sizes[] = {0,  1,  2,  7,  12,  13,
                                     16, 24, 40, 64, 300, 1400};
    static const uint8_t contents[] = {0, 1, 2, 0xff};

    const SSL *ssl = pair->dtls.ssl;
    const size_t count = sizeof(types) * sizeof(versions) * 5 *
                         (sizeof(sizes) / sizeof(sizes[0])) * sizeof(contents);

    for (size_t n = 0; n < count; n++) {

        uint8_t record[13 + 1400] = {0};
        size_t i = n;

        record[0] = types[i % sizeof(types)];
        i /= sizeof(types);
        record[1] = 0xfe;
        record[2] = versions[i % sizeof(versions)];
        i /= sizeof(versions);
        record[4] = (uint8_t)(i % 5); // epoch
        i /= 5;
        const uint16_t size = sizes[i % (sizeof(sizes) / sizeof(sizes[0]))];
        i /= sizeof(sizes) / sizeof(sizes[0]);
        record[10] = 200; // sequence number
        record[11] = (uint8_t)(size >> 8);
        record[12] = (uint8_t)(size & 0xff);
        memset(record + 13, contents[i], size);

        ov_ice_pair_dtls_io(pair, record, 13u + size);

        if ((NULL == ssl) || (ssl != pair->dtls.ssl)) {
            testrun_log_failure("dropped by record type %u version %u epoch %u "
                                "size %u", record[0], record[2], record[4],
                                size);
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_dtls_forged_records(void) {

    /* Whoever knows the address of the peer may send records which look
     * like the ones of a handshake: none of them ends the association the
     * media runs with, in either role, with DTLS 1.3 and with DTLS 1.2 */

    struct fixture a;
    struct fixture b;
    struct fixture c;
    testrun(fixture_init(&a));
    testrun(fixture_init(&b));
    testrun(fixture_init(&c));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    ov_ice_pair *pa = ov_ice_pair_create(&a.stream, &a.local, &a.remote);
    ov_ice_pair *pb = ov_ice_pair_create(&b.stream, &b.local, &b.remote);
    ov_ice_pair *pc = ov_ice_pair_create(&c.stream, &c.local, &c.remote);
    testrun(pa);
    testrun(pb);
    testrun(pc);

    strcpy(a.stream.remote.fingerprint, ov_ice_get_fingerprint(b.ice));
    strcpy(b.stream.remote.fingerprint, ov_ice_get_fingerprint(a.ice));

    testrun(ov_ice_pair_handshake_active(pa));
    testrun(2 < dtls_exchange(&a, pa, &b, pb));
    testrun(pa->dtls.verified);
    testrun(pb->dtls.verified);

    testrun(forged_records_ignored(pa));
    testrun(any_record_ignored(pa));
    testrun(forged_records_ignored(pb));
    testrun(any_record_ignored(pb));

    /* DTLS 1.2 */

    SSL_CTX *ctx = NULL;
    SSL *ssl = dtls12_client_started(&c, pc, &ctx);
    testrun(ssl);

    for (size_t round = 0; round < 50; round++) {

        struct pollfd p = {.fd = c.peer, .events = POLLIN};

        while (0 < poll(&p, 1, 50)) {

            ssize_t m = recv(c.peer, in, sizeof(in), MSG_DONTWAIT);
            if (m > 0)
                testrun(m == BIO_write(SSL_get_rbio(ssl), in, (int)m));
        }

        int r = SSL_do_handshake(ssl);
        client_flush(ssl, pc);

        if ((1 == r) && pc->dtls.verified)
            break;
    }

    testrun(pc->dtls.verified);
    testrun(DTLS1_2_VERSION == SSL_version(ssl));

    testrun(forged_records_ignored(pc));
    testrun(any_record_ignored(pc));

    // still the association of the peer: its data is read
    testrun(4 == SSL_write(ssl, "data", 4));
    int n = BIO_read(SSL_get_wbio(ssl), in, sizeof(in));
    testrun(n > 4);
    testrun(ov_ice_pair_dtls_io(pc, in, (size_t)n));
    testrun(pc->dtls.verified);

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ERR_clear_error();

    testrun(fixture_clear(&a));
    testrun(fixture_clear(&b));
    testrun(fixture_clear(&c));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_dtls_fingerprint(void) {

    /* Whoever completes a handshake is the peer only with the certificate
     * of the SDP: nothing of the association is used without. */

    struct fixture a;
    struct fixture b;
    testrun(fixture_init(&a));
    testrun(fixture_init(&b));

    ov_ice_pair *pa = ov_ice_pair_create(&a.stream, &a.local, &a.remote);
    ov_ice_pair *pb = ov_ice_pair_create(&b.stream, &b.local, &b.remote);
    testrun(pa);
    testrun(pb);

    /* (1) The passive side does not know a fingerprint (yet): the
     * handshake itself is done, and nothing of it is used until the
     * fingerprint is known. */

    // 0: the one of the peer, 1: another one, 2: none until the deadline
    for (size_t i = 0; i < 3; i++) {

        strcpy(a.stream.remote.fingerprint, ov_ice_get_fingerprint(b.ice));
        b.stream.remote.fingerprint[0] = 0;

        testrun(ov_ice_pair_handshake_active(pa));
        testrun(2 < dtls_exchange(&a, pa, &b, pb));
        testrun(pa->dtls.verified);

        testrun(!pb->dtls.verified);
        testrun(!pb->srtp.ready);
        testrun(NULL == pb->srtp.profile);
        testrun(pb->dtls.ssl);
        testrun(SSL_is_init_finished(pb->dtls.ssl));
        testrun(OV_TIMER_INVALID != pb->timer.handshake);
        testrun(OV_ICE_COMPLETED != b.stream.dtls);

        /* What the peer sends meanwhile is read: it filled the BIO until the
         * association was dropped, and a last flight sent again by the peer
         * had no answer */
        for (size_t n = 0; (0 == i) && (n < 200); n++) {

            uint8_t junk[1400] = {22, 0xfe, 0xfd};
            junk[11] = (uint8_t)((sizeof(junk) - 13) >> 8);
            junk[12] = (uint8_t)((sizeof(junk) - 13) & 0xff);
            testrun(ov_ice_pair_dtls_io(pb, junk, sizeof(junk)));
            testrun(pb->dtls.ssl);
            testrun(0 == BIO_ctrl_pending(pb->dtls.read));
        }

        testrun((0 != i) || any_record_ignored(pb));

        if (2 == i) {

            pb->dtls.handshake_deadline_usec = 1;

        } else {

            char *known = b.stream.remote.fingerprint;
            strcpy(known, ov_ice_get_fingerprint(a.ice));

            char *end = known + strlen(known) - 1;
            if (1 == i)
                *end = ('0' == *end) ? '1' : '0';
        }

        ov_ice_pair_fingerprint_known(pb);

        // not within the function
        testrun(!pb->dtls.verified);
        testrun(OV_TIMER_INVALID != pb->timer.handshake);

        b.loop->run(b.loop, 50 * 1000);

        testrun((0 == i) == pb->dtls.verified);
        testrun((0 == i) == pb->srtp.ready);
        testrun((0 == i) == (NULL != pb->dtls.ssl));
        testrun((0 == i) == (OV_ICE_COMPLETED == b.stream.dtls));
        testrun(OV_TIMER_INVALID == pb->timer.handshake);

        // nothing to be done
        ov_ice_pair_fingerprint_known(pb);
        ov_ice_pair_fingerprint_known(NULL);
        testrun(OV_TIMER_INVALID == pb->timer.handshake);

        dtls_reset(pa);
        dtls_reset(pb);
        a.stream.dtls = OV_ICE_INIT;
        b.stream.dtls = OV_ICE_INIT;

        uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
        while (0 < recv_now(a.peer, in, sizeof(in))) {
        }
        while (0 < recv_now(b.peer, in, sizeof(in))) {
        }
    }

    /* (2) The passive side knows another fingerprint than the one of the
     * certificate presented */

    const char *fingerprint = ov_ice_get_fingerprint(a.ice);
    size_t last = strlen(fingerprint) - 1;

    strcpy(b.stream.remote.fingerprint, fingerprint);
    b.stream.remote.fingerprint[last] = ('0' == fingerprint[last]) ? '1' : '0';

    testrun(ov_ice_pair_handshake_active(pa));
    dtls_exchange(&a, pa, &b, pb);

    testrun(!pb->dtls.verified);
    testrun(!pb->srtp.ready);
    testrun(NULL == pb->srtp.profile);
    testrun(OV_ICE_COMPLETED != b.stream.dtls);

    dtls_reset(pa);
    dtls_reset(pb);
    a.stream.dtls = OV_ICE_INIT;

    /* (3) The active side knows another fingerprint than the one of the
     * certificate presented */

    strcpy(b.stream.remote.fingerprint, fingerprint);

    fingerprint = ov_ice_get_fingerprint(b.ice);
    last = strlen(fingerprint) - 1;
    strcpy(a.stream.remote.fingerprint, fingerprint);
    a.stream.remote.fingerprint[last] = ('0' == fingerprint[last]) ? '1' : '0';

    testrun(ov_ice_pair_handshake_active(pa));
    dtls_exchange(&a, pa, &b, pb);

    testrun(!pa->dtls.verified);
    testrun(!pa->srtp.ready);
    testrun(NULL == pa->srtp.profile);
    testrun(NULL == pa->dtls.ssl);
    testrun(OV_ICE_COMPLETED != a.stream.dtls);

    testrun(fixture_clear(&a));
    testrun(fixture_clear(&b));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_dtls_timer(void) {

    struct fixture a;
    testrun(fixture_init(&a));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    ov_ice_pair *pair = ov_ice_pair_create(&a.stream, &a.local, &a.remote);
    testrun(pair);

    strcpy(a.stream.remote.fingerprint, ov_ice_get_fingerprint(a.ice));

    // not a pair
    testrun(!handshake_timer(0, &a.stream));
    testrun(!handshake_timer(0, NULL));

    // a pair without association
    testrun(handshake_timer(0, pair));
    testrun(NULL == pair->dtls.ssl);
    testrun(OV_TIMER_INVALID == pair->timer.handshake);
    testrun(-1 == recv_now(a.peer, in, sizeof(in)));

    /* An unanswered ClientHello: the handshake goes on, the timer is set
     * again */

    testrun(ov_ice_pair_handshake_active(pair));
    ssize_t hello = recv_wait(a.peer, in, sizeof(in));
    testrun(hello > 0);

    // (a ClientHello may be more than one datagram)
    while (0 < recv_now(a.peer, in, sizeof(in)))
        ;

    // started once: the same timer
    uint32_t id = pair->timer.handshake;
    testrun(OV_TIMER_INVALID != id);
    testrun(handshake_timer_set(pair));
    testrun(id == pair->timer.handshake);

    testrun(a.loop->timer.unset(a.loop, pair->timer.handshake, NULL));
    testrun(handshake_timer(0, pair));
    testrun(pair->dtls.ssl);
    testrun(!pair->dtls.verified);
    testrun(OV_TIMER_INVALID != pair->timer.handshake);

    /* A handshake which is not done at its deadline is dropped */

    testrun(a.loop->timer.unset(a.loop, pair->timer.handshake, NULL));
    pair->dtls.handshake_deadline_usec = ov_time_get_current_time_usecs() +
                                         60 * 1000 * 1000;
    testrun(handshake_timer(0, pair));
    testrun(pair->dtls.ssl);
    testrun(OV_TIMER_INVALID != pair->timer.handshake);

    testrun(a.loop->timer.unset(a.loop, pair->timer.handshake, NULL));
    pair->dtls.handshake_deadline_usec = 1;
    testrun(handshake_timer(0, pair));
    testrun(NULL == pair->dtls.ssl);
    testrun(NULL == pair->dtls.read);
    testrun(NULL == pair->dtls.write);
    testrun(0 == pair->dtls.handshake_deadline_usec);
    testrun(OV_TIMER_INVALID == pair->timer.handshake);

    /* More unread input than a handshake needs: the association is
     * dropped */

    while (0 < recv_now(a.peer, in, sizeof(in)))
        ;

    testrun(ov_ice_pair_handshake_active(pair));
    testrun(pair->dtls.ssl);

    uint8_t *junk = calloc(1, 70000);
    testrun(junk);
    testrun(70000 == BIO_write(pair->dtls.read, junk, 70000));
    free(junk);

    testrun(!ov_ice_pair_dtls_io(pair, in, 100));
    testrun(NULL == pair->dtls.ssl);
    testrun(OV_TIMER_INVALID == pair->timer.handshake);

    /* A new start replaces the association of the pair */

    testrun(ov_ice_pair_handshake_active(pair));
    SSL *first = pair->dtls.ssl;
    testrun(first);
    id = pair->timer.handshake;
    testrun(OV_TIMER_INVALID != id);

    testrun(ov_ice_pair_handshake_active(pair));
    testrun(pair->dtls.ssl);
    testrun(OV_ICE_DTLS_ACTIVE == pair->dtls.type);
    testrun(OV_TIMER_INVALID != pair->timer.handshake);
    testrun(!pair->dtls.verified);
    testrun(!pair->srtp.ready);

    /* An association which is not verified keeps its timer when it is
     * moved to another pair */

    ov_ice_candidate other = a.remote;
    other.port = (uint16_t)(a.remote.port + 1);
    ov_ice_pair *second = ov_ice_pair_create(&a.stream, &a.local, &other);
    testrun(second);

    SSL *ssl = pair->dtls.ssl;
    testrun(ov_ice_pair_adopt_dtls(second, pair));
    testrun(ssl == second->dtls.ssl);
    testrun(OV_ICE_DTLS_ACTIVE == second->dtls.type);
    testrun(!second->dtls.verified);
    testrun(OV_TIMER_INVALID != second->timer.handshake);
    testrun(second == BIO_get_data(second->dtls.write));
    testrun(NULL == pair->dtls.ssl);
    testrun(OV_TIMER_INVALID == pair->timer.handshake);

    /* Freed with its association */

    testrun(NULL == ov_ice_pair_free(second));
    testrun(NULL == ov_ice_pair_free(pair));
    testrun(NULL == a.stream.pairs);

    testrun(fixture_clear(&a));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A timer which cannot be set */
static uint32_t timer_set_fails(ov_event_loop *self, uint64_t relative_usec,
                                void *data,
                                bool (*callback)(uint32_t id, void *data)) {

    UNUSED(self);
    UNUSED(relative_usec);
    UNUSED(data);
    UNUSED(callback);
    return OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_dtls_deadline_without_timer(void) {

    /* The deadline of an association which is not done is a timer: if the
     * timer cannot be set, the association had no deadline and was kept
     * for as long as the session. It is dropped at once instead. */

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    struct fixture a;
    testrun(fixture_init(&a));

    ov_ice_pair *pa = ov_ice_pair_create(&a.stream, &a.local, &a.remote);
    testrun(pa);

    ov_ice_candidate other = a.remote;
    other.port = (uint16_t)(a.remote.port + 1);
    ov_ice_pair *second = ov_ice_pair_create(&a.stream, &a.local, &other);
    testrun(second);

    uint32_t (*set)(ov_event_loop *, uint64_t, void *,
                    bool (*)(uint32_t, void *)) = a.loop->timer.set;

    /* The ClientHello with the cookie */

    a.loop->timer.set = timer_set_fails;

    SSL_CTX *ctx = NULL;
    SSL *ssl = dtls12_client_started(&a, pa, &ctx);
    testrun(NULL == ssl);
    testrun(NULL == pa->dtls.ssl);
    testrun(!pa->dtls.handshaked);
    testrun(0 == pa->dtls.handshake_deadline_usec);
    testrun(OV_TIMER_INVALID == pa->timer.handshake);
    SSL_CTX_free(ctx);
    ctx = NULL;

    // what was sent before the association was dropped
    while (0 < recv_now(a.peer, in, sizeof(in)))
        ;

    a.loop->timer.set = set;

    /* The timer of the flights runs out, no other one can be set */

    ssl = dtls12_client_started(&a, pa, &ctx);
    testrun(ssl);
    testrun(pa->dtls.ssl);
    testrun(OV_TIMER_INVALID != pa->timer.handshake);

    testrun(a.loop->timer.unset(a.loop, pa->timer.handshake, NULL));
    pa->timer.handshake = OV_TIMER_INVALID;

    a.loop->timer.set = timer_set_fails;
    testrun(handshake_timer(0, pa));
    a.loop->timer.set = set;

    testrun(NULL == pa->dtls.ssl);
    testrun(OV_TIMER_INVALID == pa->timer.handshake);

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ctx = NULL;

    // what was sent before the association was dropped
    while (0 < recv_now(a.peer, in, sizeof(in)))
        ;
    ERR_clear_error();

    /* The association moves to another pair, which gets no timer */

    ssl = dtls12_client_started(&a, pa, &ctx);
    testrun(ssl);
    testrun(pa->dtls.ssl);

    a.loop->timer.set = timer_set_fails;
    testrun(ov_ice_pair_adopt_dtls(second, pa));
    a.loop->timer.set = set;

    testrun(NULL == pa->dtls.ssl);
    testrun(OV_TIMER_INVALID == pa->timer.handshake);
    testrun(NULL == second->dtls.ssl);
    testrun(OV_TIMER_INVALID == second->timer.handshake);

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ERR_clear_error();

    testrun(fixture_clear(&a));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_without_core(void) {

    /* What a pair does without stream, session, ICE core or DTLS
     * association: nothing, and it says so. */

    struct fixture f;
    testrun(fixture_init(&f));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    ov_ice_session session = {0};
    ov_ice_stream stream = {0};
    session.node.type = OV_ICE_SESSION_MAGIC_BYTES;
    stream.node.type = OV_ICE_STREAM_MAGIC_BYTES;

    ov_ice_pair *lone = calloc(1, sizeof(ov_ice_pair));
    testrun(lone);
    lone->node.type = OV_ICE_PAIR_MAGIC_BYTES;

    /* dtls_reset drops the state in any case */

    dtls_reset(NULL);

    lone->timer.handshake = 4711;
    lone->dtls.handshaked = true;
    lone->dtls.verified = true;
    lone->dtls.handshake_deadline_usec = 17;
    lone->srtp.ready = true;
    lone->srtp.profile = ov_string_dup("profile");
    memset(&lone->srtp.server, 0xAB, sizeof(lone->srtp.server));

    // no stream
    dtls_reset(lone);
    testrun(OV_TIMER_INVALID == lone->timer.handshake);
    testrun(!lone->dtls.handshaked);
    testrun(!lone->dtls.verified);
    testrun(0 == lone->dtls.handshake_deadline_usec);
    testrun(!lone->srtp.ready);
    testrun(NULL == lone->srtp.profile);
    uint8_t zero[sizeof(lone->srtp.server)] = {0};
    testrun(0 == memcmp(zero, &lone->srtp.server, sizeof(zero)));

    // a stream without session
    lone->stream = &stream;
    lone->timer.handshake = 4711;
    lone->dtls.verified = true;
    dtls_reset(lone);
    testrun(OV_TIMER_INVALID == lone->timer.handshake);
    testrun(!lone->dtls.verified);

    // a session without ICE core (no loop)
    stream.session = &session;
    lone->timer.handshake = 4711;
    lone->srtp.ready = true;
    dtls_reset(lone);
    testrun(OV_TIMER_INVALID == lone->timer.handshake);
    testrun(!lone->srtp.ready);

    // no timer to unset
    dtls_reset(lone);
    testrun(OV_TIMER_INVALID == lone->timer.handshake);

    /* No keepalive without session or loop */

    testrun(!ov_ice_pair_keepalive_start(lone));
    testrun(OV_TIMER_INVALID == lone->timer.keepalive);

    stream.session = NULL;
    testrun(!ov_ice_pair_keepalive_start(lone));
    testrun(OV_TIMER_INVALID == lone->timer.keepalive);

    lone->stream = NULL;
    testrun(!ov_ice_pair_keepalive_start(lone));

    // the timer of a pair which lost its stream ends
    lone->timer.keepalive = 4711;
    testrun(send_keepalive(4711, lone));
    testrun(OV_TIMER_INVALID == lone->timer.keepalive);

    /* No permission without local candidate */

    lone->timer.permission_renew = 4711;
    testrun(!renew_permission(4711, lone));
    testrun(OV_TIMER_INVALID == lone->timer.permission_renew);
    testrun(!ov_ice_pair_turn_permission_confirmed(lone));
    testrun(!ov_ice_pair_create_turn_permission(lone));
    testrun(-1 == ov_ice_pair_send(lone, (uint8_t *)"hello", 5));

    /* No DTLS without association */

    testrun(!fingerprint_matches(NULL));
    testrun(!fingerprint_matches(lone));
    testrun(!export_srtp_keys(NULL));
    testrun(!export_srtp_keys(lone));
    testrun(!lone->srtp.ready);
    testrun(!handshake_continue(NULL));
    testrun(!handshake_continue(lone));

    testrun(!dtls_create(NULL, ov_ice_get_dtls_ctx(f.ice), OV_ICE_DTLS_ACTIVE));
    testrun(!dtls_create(lone, NULL, OV_ICE_DTLS_ACTIVE));
    testrun(NULL == lone->dtls.ssl);

    /* A pair without stream is freed with the context it holds */

    lone->dtls.ctx = SSL_CTX_new(DTLS_method());
    testrun(lone->dtls.ctx);
    testrun(NULL == ov_ice_pair_free(lone));

    /* A pair of a session which has no ICE core */

    ov_ice_pair *pair = ov_ice_pair_create(&f.stream, &f.local, &f.remote);
    testrun(pair);
    strcpy(f.stream.remote.fingerprint, ov_ice_get_fingerprint(f.ice));

    f.session.ice = NULL;

    memset(in, 0xFF, 100);
    testrun(!ov_ice_pair_handshake_passive(pair, in, 100));
    testrun(NULL == pair->dtls.ssl);
    testrun(!ov_ice_pair_handshake_active(pair));
    testrun(NULL == pair->dtls.ssl);
    testrun(OV_TIMER_INVALID == pair->timer.handshake);
    testrun(!ov_ice_pair_keepalive_start(pair));
    testrun(OV_TIMER_INVALID == pair->timer.keepalive);

    f.session.ice = f.ice;
    testrun(-1 == recv_now(f.peer, in, sizeof(in)));

    /* An association which is new: no certificate of the peer, no keys */

    testrun(dtls_create(pair, ov_ice_get_dtls_client_ctx(f.ice),
                        OV_ICE_DTLS_ACTIVE));
    testrun(pair->dtls.ssl);
    testrun(pair->dtls.read);
    testrun(pair->dtls.write);
    testrun(OV_ICE_DTLS_ACTIVE == pair->dtls.type);
    testrun(!fingerprint_matches(pair));
    testrun(!export_srtp_keys(pair));
    testrun(!pair->srtp.ready);
    testrun(NULL == pair->srtp.profile);

    // no input without the BIO to read of
    BIO *read = pair->dtls.read;
    pair->dtls.read = NULL;
    testrun(!ov_ice_pair_dtls_io(pair, in, 100));
    pair->dtls.read = read;

    // a handshake which is verified does not go on: nothing is sent
    pair->dtls.verified = true;
    testrun(handshake_continue(pair));
    testrun(-1 == recv_now(f.peer, in, sizeof(in)));
    pair->dtls.verified = false;

    dtls_reset(pair);
    testrun(NULL == pair->dtls.ssl);

    /* No timer for the handshake: the handshake is not started */

    uint32_t (*set)(ov_event_loop *, uint64_t, void *,
                    bool (*)(uint32_t, void *)) = f.loop->timer.set;

    f.loop->timer.set = timer_set_fails;

    testrun(!ov_ice_pair_handshake_active(pair));
    testrun(NULL == pair->dtls.ssl);
    testrun(OV_TIMER_INVALID == pair->timer.handshake);
    testrun(!ov_ice_pair_keepalive_start(pair));
    testrun(OV_TIMER_INVALID == pair->timer.keepalive);

    f.loop->timer.set = set;

    // the ClientHello was sent before
    testrun(0 < recv_wait(f.peer, in, sizeof(in)));
    while (0 < recv_now(f.peer, in, sizeof(in)))
        ;

    testrun(NULL == ov_ice_pair_free(pair));
    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_turn_permission_states(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    uint8_t in[1500] = {0};

    int turn = fixture_relayed(&f);

    ov_ice_pair *pair = ov_ice_pair_create(&f.stream, &f.local, &f.remote);
    testrun(pair);
    testrun(OV_TIMER_INVALID != pair->timer.permission_renew);
    testrun(20 < recv_wait(turn, in, sizeof(in)));

    /* Confirmed without a timer which waits: the renewal is set */

    testrun(f.loop->timer.unset(f.loop, pair->timer.permission_renew, NULL));
    pair->timer.permission_renew = OV_TIMER_INVALID;

    testrun(ov_ice_pair_turn_permission_confirmed(pair));
    testrun(OV_TIMER_INVALID != pair->timer.permission_renew);

    /* A nonce which does not fit a STUN attribute: no request, and
     * nothing is waited for */

    char *nonce = calloc(1, 1001);
    testrun(nonce);
    memset(nonce, 'n', 1000);

    f.local.turn.nonce = nonce;

    testrun(!ov_ice_pair_create_turn_permission(pair));
    testrun(NULL ==
            ov_ice_transaction_peek(f.ice, pair->permission_transaction_id));
    testrun(-1 == recv_now(turn, in, sizeof(in)));

    f.local.turn.nonce = fixture_nonce;
    free(nonce);

    /* Without ICE core there is no loop: nothing is renewed, nothing is
     * tried again */

    f.local.turn.key_valid = false;
    f.session.ice = NULL;

    uint32_t id = pair->timer.permission_renew;

    testrun(!ov_ice_pair_turn_permission_confirmed(pair));
    testrun(id == pair->timer.permission_renew);

    testrun(!renew_permission(0, pair));
    testrun(OV_TIMER_INVALID == pair->timer.permission_renew);

    f.session.ice = f.ice;
    f.local.turn.key_valid = true;

    testrun(f.loop->timer.unset(f.loop, id, NULL));
    testrun(-1 == recv_now(turn, in, sizeof(in)));

    /* Sent again with what the server asked for */

    testrun(ov_ice_pair_create_turn_permission(pair));
    ssize_t n = recv_wait(turn, in, sizeof(in));
    testrun(n > 20);
    testrun(TURN_CREATE_PERMISSION == ov_stun_frame_get_method(in, n));
    testrun(0 == memcmp(pair->permission_transaction_id,
                        ov_stun_frame_get_transaction_id(in, n), 12));

    testrun(NULL == ov_ice_pair_free(pair));
    testrun(fixture_clear(&f));
    close(turn);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int fixture_socket6(uint16_t *port) {

    int fd = socket(AF_INET6, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;

    struct sockaddr_in6 sa = {.sin6_family = AF_INET6};
    sa.sin6_addr = in6addr_loopback;

    if (0 != bind(fd, (struct sockaddr *)&sa, sizeof(sa))) {
        close(fd);
        return -1;
    }

    socklen_t len = sizeof(sa);
    getsockname(fd, (struct sockaddr *)&sa, &len);
    *port = ntohs(sa.sin6_port);
    struct timeval tv = {.tv_usec = 300 * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_send_ipv6(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    uint8_t in[1500] = {0};
    uint8_t *attr[50] = {0};

    uint16_t port = 0;
    uint16_t peer_port = 0;
    uint16_t turn_port = 0;

    int base = fixture_socket6(&port);
    int peer = fixture_socket6(&peer_port);
    int turn = fixture_socket6(&turn_port);

    if ((base < 0) || (peer < 0) || (turn < 0)) {

        // a host without IPv6: nothing to test
        if (base >= 0)
            close(base);
        if (peer >= 0)
            close(peer);
        if (turn >= 0)
            close(turn);

        testrun(fixture_clear(&f));
        return testrun_log_success();
    }

    close(f.base.socket);
    close(f.peer);

    f.base.socket = base;
    f.peer = peer;
    f.peer_port = peer_port;

    testrun(ov_socket_get_data(f.base.socket, &f.base.local.data, NULL));
    testrun(AF_INET6 == f.base.local.data.sa.ss_family);

    strcpy(f.local.addr, "::1");
    f.local.port = port;
    strcpy(f.remote.addr, "::1");
    f.remote.port = peer_port;

    /* Host candidate: sent to the peer as it is */

    testrun(5 == ov_ice_pair_send(&f.pair, (uint8_t *)"hello", 5));
    testrun(5 == recv_wait(f.peer, in, sizeof(in)));
    testrun(0 == memcmp(in, "hello", 5));

    // an IPv4 address is no destination of an IPv6 base
    strcpy(f.remote.addr, "127.0.0.1");
    testrun(-1 == ov_ice_pair_send(&f.pair, (uint8_t *)"hello", 5));
    strcpy(f.remote.addr, "::1");

    /* Relayed candidate: a Send Indication for the TURN server */

    f.local.type = OV_ICE_RELAYED;
    f.local.server.type = OV_ICE_TURN_SERVER;
    f.local.server.socket.type = UDP;
    strcpy(f.local.server.socket.host, "::1");
    f.local.server.socket.port = turn_port;
    strcpy(f.local.server.auth.user, "user");
    f.local.turn.realm = fixture_realm;
    f.local.turn.nonce = fixture_nonce;
    memset(f.local.turn.key, 0x5A, sizeof(f.local.turn.key));
    f.local.turn.key_valid = true;

    ssize_t out = ov_ice_pair_send(&f.pair, (uint8_t *)"hello", 5);
    testrun(out > 20);

    ssize_t n = recv_wait(turn, in, sizeof(in));
    testrun(n == out);
    testrun(ov_stun_frame_is_valid(in, n));
    testrun(ov_stun_frame_class_is_indication(in, n));
    testrun(TURN_SEND == ov_stun_frame_get_method(in, n));
    testrun(ov_stun_frame_slice(in, n, attr, 50));
    testrun(frame_has_peer(in, (size_t)n, attr, "::1", peer_port));
    testrun(-1 == recv_now(f.peer, in, sizeof(in)));

    /* ... and the permission is asked for at the TURN server */

    testrun(ov_ice_pair_create_turn_permission(&f.pair));
    testrun(OV_TIMER_INVALID != f.pair.timer.permission_renew);

    n = recv_wait(turn, in, sizeof(in));
    testrun(n > 20);
    testrun(ov_stun_frame_class_is_request(in, n));
    testrun(TURN_CREATE_PERMISSION == ov_stun_frame_get_method(in, n));
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(in, n, attr, 50));
    testrun(frame_has_peer(in, (size_t)n, attr, "::1", peer_port));
    testrun(&f.pair ==
            ov_ice_transaction_peek(f.ice, f.pair.permission_transaction_id));

    testrun(f.loop->timer.unset(f.loop, f.pair.timer.permission_renew, NULL));
    f.pair.timer.permission_renew = OV_TIMER_INVALID;
    testrun(ov_ice_transaction_drop(f.ice, &f.pair));

    close(turn);
    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_pair_timers_lost(void) {

    /* The timers of a pair which could not be set were never set again: no
     * permission was renewed, no consent was checked (the session failed), no
     * keepalive was sent. */

    struct fixture f;
    testrun(fixture_init(&f));

    int turn = fixture_relayed(&f);

    uint32_t (*set)(ov_event_loop *, uint64_t, void *,
                    bool (*)(uint32_t, void *)) = f.loop->timer.set;

    testrun(ov_ice_pair_i_timers_ensure(NULL));

    // (1) the permission of a relayed candidate

    f.loop->timer.set = timer_set_fails;

    ov_ice_pair *pair = ov_ice_pair_create(&f.stream, &f.local, &f.remote);
    testrun(pair);
    testrun(OV_TIMER_INVALID == pair->timer.permission_renew);
    testrun(f.ice->timer.sessions_lost);
    testrun(0 != f.ice->timer.lost_usec);

    testrun(!ov_ice_pair_i_timers_ensure(pair));
    f.loop->timer.set = set;
    testrun(ov_ice_pair_i_timers_ensure(pair));
    testrun(OV_TIMER_INVALID != pair->timer.permission_renew);

    // the renewal
    testrun(f.loop->timer.unset(f.loop, pair->timer.permission_renew, NULL));
    f.loop->timer.set = timer_set_fails;
    f.ice->timer.sessions_lost = false;
    renew_permission(pair->timer.permission_renew, pair);
    testrun(OV_TIMER_INVALID == pair->timer.permission_renew);
    testrun(f.ice->timer.sessions_lost);
    f.loop->timer.set = set;
    testrun(ov_ice_pair_i_timers_ensure(pair));
    const uint32_t permission = pair->timer.permission_renew;
    testrun(OV_TIMER_INVALID != permission);

    // one which is set stays
    testrun(ov_ice_pair_i_timers_ensure(pair));
    testrun(permission == pair->timer.permission_renew);

    // (2) not the pair of the media: no consent, no keepalive

    testrun(OV_TIMER_INVALID == pair->consent.timer);
    testrun(OV_TIMER_INVALID == pair->timer.keepalive);

    // (3) the consent checks: the session goes on

    f.stream.selected = pair;
    f.stream.state = OV_ICE_COMPLETED;
    f.session.state = OV_ICE_COMPLETED;
    f.session.streams = &f.stream;
    pair->state = OV_ICE_PAIR_SUCCESS;

    const uint64_t now = ov_time_get_current_time_usecs();
    pair->consent.last_usec = now;

    f.loop->timer.set = timer_set_fails;
    f.ice->timer.sessions_lost = false;
    testrun(consent_check(0, pair));
    testrun(OV_TIMER_INVALID == pair->consent.timer);
    testrun(OV_ICE_COMPLETED == f.session.state);
    testrun(OV_ICE_COMPLETED == f.stream.state);
    testrun(f.ice->timer.sessions_lost);
    testrun(!ov_ice_pair_i_timers_ensure(pair));

    // with time to answer for the peer, which was not asked meanwhile
    pair->consent.last_usec = 1;
    f.loop->timer.set = set;
    testrun(ov_ice_pair_i_timers_ensure(pair));
    testrun(OV_TIMER_INVALID != pair->consent.timer);
    testrun(OV_TIMER_INVALID != pair->timer.keepalive);

    uint64_t min = 0;
    uint64_t max = 0;
    uint64_t timeout = 0;
    testrun(ov_ice_i_consent(f.ice, &min, &max, &timeout));
    testrun(pair->consent.last_usec + timeout > now);

    f.session.streams = NULL;
    close(turn);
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
    testrun_test(test_ov_ice_pair_create);
    testrun_test(test_ov_ice_pair_calculate_priority);
    testrun_test(test_ov_ice_pair_certificate_matches);
    testrun_test(test_ov_ice_pair_send);
    testrun_test(test_ov_ice_pair_state_to_string);
    testrun_test(test_ov_ice_pair_check_state);
    testrun_test(test_ov_ice_pair_check_not_sent);
    testrun_test(test_ov_ice_pair_keepalive);
    testrun_test(test_ov_ice_pair_turn_permission);
    testrun_test(test_ov_ice_pair_send_relayed);
    testrun_test(test_ov_ice_pair_dtls_handshake);
    testrun_test(test_ov_ice_pair_dtls_bad_records);
    testrun_test(test_ov_ice_pair_dtls12_peer);
    testrun_test(test_ov_ice_pair_dtls12_deadline);
    testrun_test(test_ov_ice_pair_dtls13_passive_window);
    testrun_test(test_ov_ice_pair_dtls_forged_records);
    testrun_test(test_ov_ice_pair_dtls_fingerprint);
    testrun_test(test_ov_ice_pair_dtls_timer);
    testrun_test(test_ov_ice_pair_dtls_deadline_without_timer);
    testrun_test(test_ov_ice_pair_without_core);
    testrun_test(test_ov_ice_pair_turn_permission_states);
    testrun_test(test_ov_ice_pair_send_ipv6);
    testrun_test(test_ov_ice_pair_timers_lost);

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
