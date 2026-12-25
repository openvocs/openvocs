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
        @file           ov_ice_base_turn_test.c
        @author         Markus

        @date           2026-12-10

        The TURN client of an ICE base against the responses of a TURN
        server, which is a socket of the test: what the client sends is read
        there, what the server answers is crafted and handed to the
        functions which process it.

        ------------------------------------------------------------------------
*/
#include "ov_ice_base_turn.c"
#include <arpa/inet.h>
#include <fcntl.h>
#include <ov_test/testrun.h>

#include "../include/ov_ice.h"
#include "../include/ov_stun_error_code.h"
#include "../include/ov_stun_fingerprint.h"
#include "../include/ov_stun_message_integrity.h"
#include "../include/ov_stun_username.h"
#include "../include/ov_stun_xor_mapped_address.h"
#include <ov_sdp/ov_sdp.h>

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* declared by string.h with _GNU_SOURCE only, which the build does not set */
void *memmem(const void *haystack, size_t haystack_length, const void *needle,
             size_t needle_length);
#endif

#define ATTR IMPL_STUN_ATTR_FRAMES

#define RELAYED_HOST "192.0.2.7"
#define MAPPED_HOST "198.51.100.3"

static const char *OFFER = "v=0\r\n"
                           "o=- 1 1 IN IP4 0.0.0.0\r\n"
                           "s=-\r\n"
                           "t=0 0\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n";

/*----------------------------------------------------------------------------*/

typedef bool (*process_function)(ov_ice_base *base,
                                 const ov_socket_data *remote,
                                 const uint8_t *buffer, size_t length,
                                 uint8_t *attr[], size_t attr_size);

/*----------------------------------------------------------------------------*/

struct fixture {

    ov_event_loop *loop;
    ov_ice *ice;
    ov_ice_session *session;

    ov_ice_stream *stream;
    ov_ice_base *base;

    // the TURN server
    int server;
    uint16_t port;

    // the relayed candidate of base at the server
    ov_ice_candidate *c;

    // MD5(user:realm:secret)
    uint8_t key[16];
};

/*----------------------------------------------------------------------------*/

static int test_socket(uint16_t *port) {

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

static ov_ice_candidate *server_candidate(ov_ice_base *base,
                                          ov_ice_candidate_type type,
                                          uint16_t server_port) {

    ov_ice_candidate *c = ov_ice_candidate_create(base->stream);

    if (!c)
        return NULL;

    c->type = type;
    c->transport = UDP;
    c->component_id = 1;
    c->base = base;
    c->gathering = OV_ICE_GATHERING;
    c->server.socket.type = UDP;
    c->server.socket.port = server_port;
    strcpy(c->server.socket.host, "127.0.0.1");
    strcpy(c->server.auth.user, "user");
    strcpy(c->server.auth.pass, "secret");

    ov_list_push(base->candidates, c);
    ov_node_push((void **)&base->stream->candidates.local, c);

    return c;
}

/*----------------------------------------------------------------------------*/

static ov_ice_candidate *remote_candidate(ov_ice_stream *stream, uint16_t port,
                                          uint32_t priority) {

    ov_ice_candidate *c = ov_ice_candidate_create(stream);

    if (!c)
        return NULL;

    c->type = OV_ICE_HOST;
    c->transport = UDP;
    c->component_id = 1;
    c->priority = priority;
    c->port = port;
    strcpy(c->addr, "127.0.0.1");
    snprintf((char *)c->foundation, sizeof(c->foundation), "%u", port);

    ov_node_push((void **)&stream->candidates.remote, c);
    return c;
}

/*----------------------------------------------------------------------------*/

static bool long_term_key(const char *realm, uint8_t key[16]) {

    char input[256] = {0};
    unsigned char md[EVP_MAX_MD_SIZE] = {0};
    unsigned int md_len = 0;

    snprintf(input, sizeof(input), "user:%s:secret", realm);

    if (1 != EVP_Digest(input, strlen(input), md, &md_len, EVP_md5(), NULL))
        return false;

    if (16 != md_len)
        return false;

    memcpy(key, md, 16);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool fixture_init(struct fixture *f, bool allocated) {

    /* An ICE core with one interface, a session of two streams, and a
     * relayed candidate at the base of the first stream. `allocated`: as
     * if the server had answered the Allocate request already. */

    memset(f, 0, sizeof(*f));

    f->loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_ice_config config = {.loop = f->loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    f->ice = ov_ice_create(&config);

    if (!f->ice || !ov_ice_add_interface(f->ice, "127.0.0.1"))
        return false;

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    // of the test, not of the core
    f->session = ov_ice_session_create_offer(f->ice, sdp);
    ov_sdp_session_free(sdp);

    if (!f->session || !f->session->streams ||
        (2 != ov_node_count(f->session->streams)))
        return false;

    f->stream = f->session->streams;
    f->base = f->stream->bases;

    if (!f->base)
        return false;

    f->server = test_socket(&f->port);
    f->c = server_candidate(f->base, OV_ICE_RELAYED, f->port);

    if (!f->c || !long_term_key("realm", f->key))
        return false;

    if (allocated) {

        f->c->turn.realm = strdup("realm");
        f->c->turn.nonce = strdup("nonce1");
        memcpy(f->c->turn.key, f->key, 16);
        f->c->turn.key_valid = true;
        f->c->turn.lifetime = 600;
        f->c->gathering = OV_ICE_GATHERING_SUCCESS;
        f->c->port = 50000;
        strcpy(f->c->addr, RELAYED_HOST);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool fixture_clear(struct fixture *f) {

    f->stream->selected = NULL;

    f->session = ov_ice_session_free(f->session);
    f->ice = ov_ice_free(f->ice);
    f->loop = ov_event_loop_free(f->loop);
    close(f->server);
    return (NULL == f->ice) && (NULL == f->loop);
}

/*----------------------------------------------------------------------------*/

static void timer_drop(struct fixture *f, uint32_t *timer) {

    /* A timer callback which is called by the test: as if it had run */

    if (OV_TIMER_INVALID != *timer)
        f->loop->timer.unset(f->loop, *timer, NULL);

    *timer = OV_TIMER_INVALID;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      What the server reads
 *
 *      ------------------------------------------------------------------------
 */

struct request {

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS];
    uint8_t *attr[ATTR];
    ssize_t n;
    uint8_t tid[12];
};

/*----------------------------------------------------------------------------*/

static bool server_recv(int fd, struct request *r) {

    memset(r, 0, sizeof(*r));

    r->n = recv(fd, r->buf, sizeof(r->buf), 0);

    if (r->n < 20)
        return false;

    if (!ov_stun_frame_is_valid(r->buf, r->n))
        return false;

    if (!ov_stun_frame_slice(r->buf, r->n, r->attr, ATTR))
        return false;

    memcpy(r->tid, ov_stun_frame_get_transaction_id(r->buf, r->n), 12);
    return true;
}

/*----------------------------------------------------------------------------*/

static const char nothing[] = "nothing";

/*----------------------------------------------------------------------------*/

static bool send_nothing(struct fixture *f, uint16_t port) {

    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(port)};
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    return ((ssize_t)sizeof(nothing) ==
            sendto(f->base->socket, nothing, sizeof(nothing), 0,
                   (struct sockaddr *)&to, sizeof(to)));
}

/*----------------------------------------------------------------------------*/

static bool recv_nothing(int fd) {

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    ssize_t n = recv(fd, buf, sizeof(buf), 0);

    return (n == (ssize_t)sizeof(nothing)) &&
           (0 == memcmp(buf, nothing, sizeof(nothing)));
}

/*----------------------------------------------------------------------------*/

static bool socket_empty(struct fixture *f, int fd, uint16_t port) {

    /* Nothing was sent to `fd` (which is bound to `port`) if what is sent
     * to it now from the socket of the base is the next it reads: no
     * waiting for what does not arrive. (A datagram to a socket of the
     * loopback interface is not there yet when sendto returns.) */

    return send_nothing(f, port) && recv_nothing(fd);
}

/*----------------------------------------------------------------------------*/

static bool server_empty(struct fixture *f) {

    return socket_empty(f, f->server, f->port);
}

/*----------------------------------------------------------------------------*/

static bool server_drain(struct fixture *f) {

    if (!send_nothing(f, f->port))
        return false;

    // at most what a test sends
    for (size_t i = 0; i < 100; i++) {

        if (recv_nothing(f->server))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool request_is(struct request *r, uint16_t method) {

    return ov_stun_frame_class_is_request(r->buf, r->n) &&
           (method == ov_stun_frame_get_method(r->buf, r->n));
}

/*----------------------------------------------------------------------------*/

static bool request_has_integrity(struct request *r, const uint8_t key[16]) {

    uint8_t k[16] = {0};
    memcpy(k, key, 16);

    uint8_t *attr[ATTR] = {0};
    memcpy(attr, r->attr, sizeof(attr));

    return ov_stun_check_message_integrity(r->buf, r->n, attr, ATTR, k, 16,
                                           true);
}

/*----------------------------------------------------------------------------*/

static bool request_has_string(struct request *r, uint16_t type,
                               const char *expect) {

    uint8_t *a = ov_stun_attributes_get_type(r->attr, ATTR, type);
    uint8_t *value = NULL;
    size_t len = 0;

    if (!a)
        return false;

    size_t left = r->n - (a - r->buf);

    switch (type) {

    case STUN_USERNAME:
        if (!ov_stun_username_decode(a, left, &value, &len))
            return false;
        break;

    case STUN_REALM:
        if (!ov_stun_realm_decode(a, left, &value, &len))
            return false;
        break;

    case STUN_NONCE:
        if (!ov_stun_nonce_decode(a, left, &value, &len))
            return false;
        break;

    default:
        return false;
    }

    return (len == strlen(expect)) && (0 == memcmp(value, expect, len));
}

/*----------------------------------------------------------------------------*/

static bool request_is_authenticated(struct request *r, const uint8_t key[16],
                                     const char *realm, const char *nonce) {

    return request_has_integrity(r, key) &&
           request_has_string(r, STUN_USERNAME, "user") &&
           request_has_string(r, STUN_REALM, realm) &&
           request_has_string(r, STUN_NONCE, nonce);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      What the server answers
 *
 *      ------------------------------------------------------------------------
 */

enum class { SUCCESS = 0, ERROR, REQUEST, INDICATION };

struct response {

    enum class class;
    uint16_t method;
    const uint8_t *tid;

    // 0: no ERROR-CODE
    uint16_t code;
    const char *realm;
    const char *nonce;

    // 0: no XOR-RELAYED-ADDRESS / XOR-MAPPED-ADDRESS
    uint16_t relayed;
    uint16_t mapped;

    bool has_lifetime;
    uint32_t lifetime;

    // NULL: no MESSAGE-INTEGRITY
    const uint8_t *key;
};

/*----------------------------------------------------------------------------*/

static struct sockaddr_storage address(const char *host, uint16_t port) {

    struct sockaddr_storage out = {0};
    struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons(port)};
    inet_pton(AF_INET, host, &sa.sin_addr);
    memcpy(&out, &sa, sizeof(sa));
    return out;
}

/*----------------------------------------------------------------------------*/

static size_t response_build(struct response r, uint8_t *out, size_t size) {

    uint8_t tid[12] = {0};
    uint8_t *ptr = out + 20;

    // the transaction id MAY be the one of a candidate, which changes
    memcpy(tid, r.tid, 12);
    memset(out, 0, size);

    switch (r.class) {

    case SUCCESS:
        ov_stun_frame_set_success_response(out, size);
        break;
    case ERROR:
        ov_stun_frame_set_error_response(out, size);
        break;
    case REQUEST:
        ov_stun_frame_set_request(out, size);
        break;
    case INDICATION:
        ov_stun_frame_set_indication(out, size);
        break;
    }

    ov_stun_frame_set_method(out, size, r.method);
    ov_stun_frame_set_magic_cookie(out, size);
    ov_stun_frame_set_transaction_id(out, size, tid);

    if (r.code)
        ov_stun_error_code_encode(ptr, size - (ptr - out), &ptr, r.code,
                                  (uint8_t *)"error", 5);

    if (r.realm)
        ov_stun_realm_encode(ptr, size - (ptr - out), &ptr, (uint8_t *)r.realm,
                             strlen(r.realm));

    if (r.nonce)
        ov_stun_nonce_encode(ptr, size - (ptr - out), &ptr, (uint8_t *)r.nonce,
                             strlen(r.nonce));

    if (r.relayed) {

        struct sockaddr_storage sa = address(RELAYED_HOST, r.relayed);
        ov_turn_attr_xor_relayed_address_encode(ptr, size - (ptr - out), out,
                                                &ptr, &sa);
    }

    if (r.mapped) {

        struct sockaddr_storage sa = address(MAPPED_HOST, r.mapped);
        ov_stun_xor_mapped_address_encode(ptr, size - (ptr - out), out, &ptr,
                                          &sa);
    }

    if (r.has_lifetime)
        ov_turn_attr_lifetime_encode(ptr, size - (ptr - out), &ptr, r.lifetime);

    ov_stun_frame_set_length(out, size, (ptr - out) - 20);

    if (r.key)
        ov_stun_add_message_integrity(out, size, ptr, &ptr, r.key, 16);

    return ptr - out;
}

/*----------------------------------------------------------------------------*/

static bool deliver_raw(ov_ice_base *base, process_function process,
                        uint8_t *buf, size_t len, uint16_t from) {

    /* As io_external of the base does it: sliced, and with the address it
     * was sent from */

    uint8_t *attr[ATTR] = {0};

    if (!ov_stun_frame_is_valid(buf, len))
        return false;

    if (!ov_stun_frame_slice(buf, len, attr, ATTR))
        return false;

    ov_socket_data remote = {.port = from};
    strcpy(remote.host, "127.0.0.1");
    remote.sa = address("127.0.0.1", from);

    return process(base, &remote, buf, len, attr, ATTR);
}

/*----------------------------------------------------------------------------*/

static bool deliver(ov_ice_base *base, process_function process,
                    struct response r, uint16_t from) {

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = response_build(r, buf, sizeof(buf));

    return deliver_raw(base, process, buf, len, from);
}

/*----------------------------------------------------------------------------*/

static uint8_t *put_attribute(uint8_t *ptr, uint16_t type, const uint8_t *data,
                              uint16_t len) {

    /* Whatever the encoders refuse to write */

    ptr[0] = type >> 8;
    ptr[1] = type & 0xff;
    ptr[2] = len >> 8;
    ptr[3] = len & 0xff;
    memcpy(ptr + 4, data, len);

    size_t padded = len;
    if (padded % 4)
        padded += 4 - (padded % 4);

    return ptr + 4 + padded;
}

/*----------------------------------------------------------------------------*/

static bool challenge_raw(ov_ice_candidate *c, const char *realm,
                          size_t realm_len, const char *nonce,
                          size_t nonce_len) {

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *attr[ATTR] = {0};
    uint8_t tid[13] = "abcdefghijkl";
    size_t size = sizeof(buf);

    ov_stun_frame_set_error_response(buf, size);
    ov_stun_frame_set_method(buf, size, TURN_REFRESH);
    ov_stun_frame_set_magic_cookie(buf, size);
    ov_stun_frame_set_transaction_id(buf, size, tid);

    uint8_t *ptr = buf + 20;

    if (realm)
        ptr = put_attribute(ptr, STUN_REALM, (uint8_t *)realm, realm_len);

    if (nonce)
        ptr = put_attribute(ptr, STUN_NONCE, (uint8_t *)nonce, nonce_len);

    size_t len = ptr - buf;
    ov_stun_frame_set_length(buf, size, len - 20);

    if (!ov_stun_frame_slice(buf, len, attr, ATTR))
        return false;

    return ov_ice_base_turn_challenge(c, buf, len, attr, ATTR);
}

/*----------------------------------------------------------------------------*/

static bool is_pending(struct fixture *f, const uint8_t *tid, void *data) {

    return (data == ov_ice_transaction_peek(f->ice, tid));
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ice_base_turn_challenge(void) {

    /* (The key derivation and challenges with a 0 within are tested in
     * ov_ice_base_test.c) */

    struct fixture f;
    testrun(fixture_init(&f, false));

    ov_ice_candidate *c = f.c;

    char big[800] = {0};
    memset(big, 'r', sizeof(big) - 1);

    uint8_t buf[64] = {0};
    uint8_t *attr[ATTR] = {0};

    testrun(!ov_ice_base_turn_challenge(NULL, buf, sizeof(buf), attr, ATTR));
    testrun(!ov_ice_base_turn_challenge(c, NULL, sizeof(buf), attr, ATTR));
    testrun(!ov_ice_base_turn_challenge(c, buf, sizeof(buf), NULL, ATTR));
    // no attributes at all
    testrun(!ov_ice_base_turn_challenge(c, buf, sizeof(buf), attr, ATTR));
    testrun(!c->turn.key_valid);
    testrun(NULL == c->turn.realm);
    testrun(NULL == c->turn.nonce);

    /* Realm and nonce are of 763 octets at most, and not empty */

    testrun(!challenge_raw(c, big, 764, "nonce1", 6));
    testrun(!challenge_raw(c, "realm", 5, big, 764));
    testrun(!challenge_raw(c, big, 0, "nonce1", 6));
    testrun(!challenge_raw(c, "realm", 5, big, 0));
    testrun(!challenge_raw(c, NULL, 0, "nonce1", 6));
    testrun(!challenge_raw(c, "realm", 5, NULL, 0));
    testrun(!c->turn.key_valid);
    testrun(NULL == c->turn.realm);
    testrun(NULL == c->turn.nonce);

    // the most there is
    testrun(challenge_raw(c, big, 763, big, 763));
    testrun(c->turn.key_valid);
    testrun(763 == strlen(c->turn.realm));
    testrun(763 == strlen(c->turn.nonce));

    testrun(challenge_raw(c, "realm", 5, "nonce1", 6));
    testrun(c->turn.key_valid);
    testrun(0 == strcmp("realm", c->turn.realm));
    testrun(0 == strcmp("nonce1", c->turn.nonce));
    testrun(0 == memcmp(f.key, c->turn.key, 16));

    /* What is no challenge leaves the one before */

    testrun(!challenge_raw(c, big, 764, "nonce2", 6));
    testrun(!challenge_raw(c, "other", 5, big, 764));
    testrun(c->turn.key_valid);
    testrun(0 == strcmp("realm", c->turn.realm));
    testrun(0 == strcmp("nonce1", c->turn.nonce));
    testrun(0 == memcmp(f.key, c->turn.key, 16));

    /* While the allocation is requested the server MAY name another
     * realm. Once there is an allocation its realm is pinned: a 438 of
     * another realm would change the key. */

    uint8_t other[16] = {0};
    testrun(long_term_key("other", other));

    testrun(challenge_raw(c, "other", 5, "nonce2", 6));
    testrun(0 == strcmp("other", c->turn.realm));
    testrun(0 == strcmp("nonce2", c->turn.nonce));
    testrun(0 == memcmp(other, c->turn.key, 16));

    c->gathering = OV_ICE_GATHERING_SUCCESS;

    testrun(!challenge_raw(c, "realm", 5, "nonce3", 6));
    // a prefix, and what it is a prefix of
    testrun(!challenge_raw(c, "othe", 4, "nonce3", 6));
    testrun(!challenge_raw(c, "other1", 6, "nonce3", 6));
    testrun(0 == strcmp("other", c->turn.realm));
    testrun(0 == strcmp("nonce2", c->turn.nonce));
    testrun(0 == memcmp(other, c->turn.key, 16));
    testrun(c->turn.key_valid);

    // the realm of the allocation with the next nonce
    testrun(challenge_raw(c, "other", 5, "nonce3", 6));
    testrun(0 == strcmp("other", c->turn.realm));
    testrun(0 == strcmp("nonce3", c->turn.nonce));
    testrun(0 == memcmp(other, c->turn.key, 16));

    // no allocation any longer
    c->gathering = OV_ICE_GATHERING_FAILED;

    testrun(challenge_raw(c, "realm", 5, "nonce4", 6));
    testrun(0 == strcmp("realm", c->turn.realm));
    testrun(0 == memcmp(f.key, c->turn.key, 16));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_send_turn_allocate_request(void) {

    struct fixture f;
    testrun(fixture_init(&f, false));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    struct request r;

    testrun(!ov_ice_base_send_turn_allocate_request(NULL, c));
    testrun(!ov_ice_base_send_turn_allocate_request(base, NULL));
    testrun(!ov_ice_base_send_turn_allocate_request(NULL, NULL));

    // a candidate of another base
    ov_ice_stream *second = ov_node_next(f.stream);
    testrun(!ov_ice_base_send_turn_allocate_request(second->bases, c));

    testrun(is_pending(&f, c->transaction_id, NULL));
    testrun(server_empty(&f));

    /* Without credential: to be told realm and nonce */

    testrun(ov_ice_base_send_turn_allocate_request(base, c));
    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_ALLOCATE));
    testrun(0 == memcmp(r.tid, c->transaction_id, 12));
    testrun(is_pending(&f, r.tid, c));
    testrun(NULL ==
            ov_stun_attributes_get_type(r.attr, ATTR, STUN_MESSAGE_INTEGRITY));
    testrun(NULL == ov_stun_attributes_get_type(r.attr, ATTR, STUN_USERNAME));
    testrun(
        ov_stun_attributes_get_type(r.attr, ATTR, TURN_REQUESTED_TRANSPORT));
    testrun(ov_stun_check_fingerprint(r.buf, r.n, r.attr, ATTR, true));

    /* A key without realm or nonce is no credential */

    uint8_t first[12] = {0};
    memcpy(first, r.tid, 12);

    memcpy(c->turn.key, f.key, 16);
    c->turn.key_valid = true;

    testrun(ov_ice_base_send_turn_allocate_request(base, c));
    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_ALLOCATE));
    testrun(NULL ==
            ov_stun_attributes_get_type(r.attr, ATTR, STUN_MESSAGE_INTEGRITY));
    testrun(0 != memcmp(first, r.tid, 12));
    testrun(is_pending(&f, r.tid, c));

    /* With credential */

    c->turn.realm = strdup("realm");
    c->turn.nonce = strdup("nonce1");

    testrun(ov_ice_base_send_turn_allocate_request(base, c));
    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_ALLOCATE));
    testrun(request_is_authenticated(&r, f.key, "realm", "nonce1"));
    testrun(0 == memcmp(r.tid, c->transaction_id, 12));
    testrun(is_pending(&f, r.tid, c));
    testrun(NULL == memmem(r.buf, r.n, "secret", 6));

    /* A request which is not sent leaves nothing waiting for an answer:
     * a server which is no address, a socket which is closed */

    ov_ice_transaction_drop(f.ice, c);

    strcpy(c->server.socket.host, "no address");
    testrun(!ov_ice_base_send_turn_allocate_request(base, c));
    testrun(is_pending(&f, c->transaction_id, NULL));

    strcpy(c->server.socket.host, "127.0.0.1");

    int fd = base->socket;
    base->socket = -1;
    testrun(!ov_ice_base_send_turn_allocate_request(base, c));
    testrun(is_pending(&f, c->transaction_id, NULL));
    base->socket = fd;

    testrun(server_empty(&f));

    testrun(ov_ice_base_send_turn_allocate_request(base, c));
    testrun(server_recv(f.server, &r));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_null(void) {

    struct fixture f;
    testrun(fixture_init(&f, false));

    process_function process[] = {ov_ice_base_i_turn_process_allocate,
                                  ov_ice_base_i_turn_process_refresh,
                                  ov_ice_base_i_turn_process_data,
                                  ov_ice_base_i_turn_process_create_permission};

    uint16_t method[] = {TURN_ALLOCATE, TURN_REFRESH, TURN_DATA,
                         TURN_CREATE_PERMISSION};

    ov_socket_data remote = {.port = f.port};
    strcpy(remote.host, "127.0.0.1");

    for (size_t i = 0; i < sizeof(process) / sizeof(process[0]); i++) {

        uint8_t tid[13] = "abcdefghijkl";
        uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
        uint8_t *attr[ATTR] = {0};

        size_t len =
            response_build((struct response){.class = SUCCESS,
                                             .method = method[i],
                                             .tid = tid,
                                             .relayed = 50000,
                                             .key = f.key},
                           buf, sizeof(buf));

        testrun(ov_stun_frame_slice(buf, len, attr, ATTR));

        testrun(!process[i](NULL, &remote, buf, len, attr, ATTR));
        testrun(!process[i](f.base, NULL, buf, len, attr, ATTR));
        testrun(!process[i](f.base, &remote, NULL, len, attr, ATTR));
        testrun(!process[i](f.base, &remote, buf, 0, attr, ATTR));
        testrun(!process[i](f.base, &remote, buf, len, NULL, ATTR));
        testrun(!process[i](f.base, &remote, buf, len, attr, 0));

        // nobody waits for it
        testrun(process[i](f.base, &remote, buf, len, attr, ATTR));
    }

    testrun(OV_ICE_GATHERING == f.c->gathering);
    testrun(0 == f.c->addr[0]);
    testrun(!f.c->turn.key_valid);
    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_allocate_challenge(void) {

    struct fixture f;
    testrun(fixture_init(&f, false));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    process_function allocate = ov_ice_base_i_turn_process_allocate;
    struct request r;

    testrun(ov_ice_base_send_turn_allocate_request(base, c));
    testrun(server_recv(f.server, &r));
    testrun(!request_has_integrity(&r, f.key));

    uint8_t tid[12] = {0};
    memcpy(tid, r.tid, 12);

    /* No challenge: without realm, without nonce, of somebody else */

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .code = 401,
                                      .nonce = "nonce1"},
                    f.port));

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .code = 401,
                                      .realm = "realm"},
                    f.port));

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .code = 401,
                                      .realm = "realm",
                                      .nonce = "nonce1"},
                    f.port + 1));

    testrun(0 == c->turn.attempts);
    testrun(!c->turn.key_valid);
    testrun(NULL == c->turn.realm);
    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(is_pending(&f, tid, c));
    testrun(server_empty(&f));

    /* 401 with realm and nonce: the request again, with the credential */

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .code = 401,
                                      .realm = "realm",
                                      .nonce = "nonce1"},
                    f.port));

    testrun(1 == c->turn.attempts);
    testrun(c->turn.key_valid);
    testrun(0 == strcmp("realm", c->turn.realm));
    testrun(0 == strcmp("nonce1", c->turn.nonce));
    testrun(0 == memcmp(f.key, c->turn.key, 16));
    testrun(OV_ICE_GATHERING == c->gathering);

    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_ALLOCATE));
    testrun(request_is_authenticated(&r, f.key, "realm", "nonce1"));
    testrun(server_empty(&f));

    // a new transaction, the challenge is done with
    testrun(0 != memcmp(tid, r.tid, 12));
    testrun(0 == memcmp(c->transaction_id, r.tid, 12));
    testrun(is_pending(&f, tid, NULL));
    testrun(is_pending(&f, r.tid, c));

    // the challenge again: answered already
    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .code = 401,
                                      .realm = "realm",
                                      .nonce = "nonce9"},
                    f.port));

    testrun(1 == c->turn.attempts);
    testrun(0 == strcmp("nonce1", c->turn.nonce));
    testrun(server_empty(&f));

    /* 438: the nonce is stale, here is the next */

    memcpy(tid, r.tid, 12);

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm",
                                      .nonce = "nonce2"},
                    f.port));

    testrun(2 == c->turn.attempts);
    testrun(0 == strcmp("nonce2", c->turn.nonce));
    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_ALLOCATE));
    testrun(request_is_authenticated(&r, f.key, "realm", "nonce2"));
    testrun(is_pending(&f, tid, NULL));
    testrun(is_pending(&f, r.tid, c));

    /* Another realm while the allocation is requested: another key */

    uint8_t other[16] = {0};
    testrun(long_term_key("other", other));

    memcpy(tid, r.tid, 12);

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .code = 401,
                                      .realm = "other",
                                      .nonce = "nonce3"},
                    f.port));

    testrun(3 == c->turn.attempts);
    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_ALLOCATE));
    testrun(request_is_authenticated(&r, other, "other", "nonce3"));
    testrun(!request_has_integrity(&r, f.key));
    testrun(OV_ICE_GATHERING == c->gathering);

    /* Challenged again and again: the credential is not the one of the
     * server. No more requests. */

    memcpy(tid, r.tid, 12);

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .code = 401,
                                      .realm = "other",
                                      .nonce = "nonce4"},
                    f.port));

    testrun(OV_ICE_GATHERING_FAILED == c->gathering);
    testrun(3 == c->turn.attempts);
    testrun(0 == strcmp("nonce3", c->turn.nonce));
    testrun(is_pending(&f, tid, NULL));
    testrun(is_pending(&f, c->transaction_id, NULL));
    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    /* The request with the credential is not sent: no allocation */

    testrun(fixture_init(&f, false));

    c = f.c;
    base = f.base;

    testrun(ov_ice_base_send_turn_allocate_request(base, c));
    testrun(server_recv(f.server, &r));

    int fd = base->socket;
    base->socket = -1;

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = r.tid,
                                      .code = 401,
                                      .realm = "realm",
                                      .nonce = "nonce1"},
                    f.port));

    base->socket = fd;

    testrun(OV_ICE_GATHERING_FAILED == c->gathering);
    testrun(is_pending(&f, r.tid, NULL));
    testrun(is_pending(&f, c->transaction_id, NULL));
    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool allocate_challenged(struct fixture *f, uint8_t tid[12]) {

    /* Allocate, 401, Allocate with the credential: `tid` is the one of
     * the request the server is about to answer */

    struct request r;

    if (!ov_ice_base_send_turn_allocate_request(f->base, f->c))
        return false;

    if (!server_recv(f->server, &r))
        return false;

    if (!deliver(f->base, ov_ice_base_i_turn_process_allocate,
                 (struct response){.class = ERROR,
                                   .method = TURN_ALLOCATE,
                                   .tid = r.tid,
                                   .code = 401,
                                   .realm = "realm",
                                   .nonce = "nonce1"},
                 f->port))
        return false;

    if (!server_recv(f->server, &r))
        return false;

    if (!request_is_authenticated(&r, f->key, "realm", "nonce1"))
        return false;

    memcpy(tid, r.tid, 12);

    return is_pending(f, tid, f->c) && server_empty(f);
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_allocate_success(void) {

    struct fixture f;
    testrun(fixture_init(&f, false));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    process_function allocate = ov_ice_base_i_turn_process_allocate;
    struct request r;

    uint8_t tid[12] = {0};
    uint8_t wrong[16] = {0};
    memcpy(wrong, f.key, 16);
    wrong[0] ^= 0xff;

    uint16_t peer_port = 0;
    int peer = test_socket(&peer_port);

    ov_ice_candidate *remote = remote_candidate(f.stream, peer_port, 1000);
    testrun(remote);

    /* Success before the server asked for the credential: of whoever,
     * not of the server which knows the credential */

    testrun(ov_ice_base_send_turn_allocate_request(base, c));
    testrun(server_recv(f.server, &r));

    testrun(deliver(base, allocate,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_ALLOCATE,
                                      .tid = r.tid,
                                      .relayed = 50000,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(0 == c->addr[0]);
    testrun(is_pending(&f, r.tid, c));

    ov_ice_transaction_drop(f.ice, c);

    testrun(allocate_challenged(&f, tid));

    /* Without MESSAGE-INTEGRITY, with the one of another key, with the
     * right one from another address, as request or indication */

    testrun(deliver(base, allocate,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .relayed = 50000},
                    f.port));

    testrun(deliver(base, allocate,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .relayed = 50000,
                                      .key = wrong},
                    f.port));

    testrun(deliver(base, allocate,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .relayed = 50000,
                                      .key = f.key},
                    peer_port));

    testrun(deliver(base, allocate,
                    (struct response){.class = REQUEST,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .relayed = 50000,
                                      .key = f.key},
                    f.port));

    testrun(deliver(base, allocate,
                    (struct response){.class = INDICATION,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .relayed = 50000,
                                      .key = f.key},
                    f.port));

    // at the base of another stream
    ov_ice_stream *second = ov_node_next(f.stream);

    testrun(deliver(second->bases, allocate,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .relayed = 50000,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(0 == c->addr[0]);
    testrun(0 == c->port);
    testrun(OV_TIMER_INVALID == c->turn.timer_refresh);
    testrun(is_pending(&f, tid, c));
    testrun(NULL == f.stream->pairs);
    testrun(server_empty(&f));

    /* The answer of the server */

    testrun(deliver(base, allocate,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .relayed = 50000,
                                      .mapped = 40001,
                                      .has_lifetime = true,
                                      .lifetime = 1200,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(0 == strcmp(RELAYED_HOST, c->addr));
    testrun(50000 == c->port);
    testrun(0 == strcmp(MAPPED_HOST, c->raddr));
    testrun(40001 == c->rport);
    testrun(1200 == c->turn.lifetime);
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);
    testrun(is_pending(&f, tid, NULL));

    /* The relayed candidate is paired with the remote candidate, and the
     * server is asked for the permission to receive from it */

    ov_ice_pair *pair = f.stream->pairs;
    testrun(pair);
    testrun(1 == ov_node_count(f.stream->pairs));
    testrun(pair->local == c);
    testrun(pair->remote == remote);

    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_CREATE_PERMISSION));
    testrun(request_is_authenticated(&r, f.key, "realm", "nonce1"));
    testrun(is_pending(&f, r.tid, pair));

    uint8_t *a = ov_stun_attributes_get_type(r.attr, ATTR,
                                             TURN_XOR_PEER_ADDRESS);
    testrun(a);

    ov_socket_data permitted = {0};
    struct sockaddr_storage *sa = &permitted.sa;
    testrun(ov_turn_attr_xor_peer_address_decode(a, r.n - (a - r.buf), r.buf,
                                                 &sa));
    permitted = ov_socket_data_from_sockaddr_storage(&permitted.sa);
    testrun(peer_port == permitted.port);
    testrun(0 == strcmp("127.0.0.1", permitted.host));

    /* An allocation is answered once: the next success (and an error)
     * does not change it */

    testrun(server_drain(&f));

    testrun(ov_ice_base_send_turn_allocate_request(base, c));
    testrun(server_recv(f.server, &r));

    testrun(deliver(base, allocate,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_ALLOCATE,
                                      .tid = r.tid,
                                      .relayed = 50001,
                                      .has_lifetime = true,
                                      .lifetime = 30,
                                      .key = f.key},
                    f.port));

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = r.tid,
                                      .code = 437,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(50000 == c->port);
    testrun(1200 == c->turn.lifetime);
    testrun(is_pending(&f, r.tid, c));
    testrun(1 == ov_node_count(f.stream->pairs));

    close(peer);
    testrun(fixture_clear(&f));

    /* Neither LIFETIME nor XOR-MAPPED-ADDRESS: the default of 10 minutes
     * (RFC 8656 7.1), the related address is not known */

    testrun(fixture_init(&f, false));

    c = f.c;
    base = f.base;

    testrun(allocate_challenged(&f, tid));

    testrun(deliver(base, allocate,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .relayed = 50002,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(0 == strcmp(RELAYED_HOST, c->addr));
    testrun(50002 == c->port);
    testrun(0 == c->raddr[0]);
    testrun(0 == c->rport);
    testrun(600 == c->turn.lifetime);
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);
    testrun(is_pending(&f, tid, NULL));

    // no remote candidate, no pair, no permission
    testrun(NULL == f.stream->pairs);
    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    /* Without XOR-RELAYED-ADDRESS there is no relayed candidate. (The
     * answer is the one of the server: nothing else is waited for.) */

    testrun(fixture_init(&f, false));

    c = f.c;
    base = f.base;

    testrun(allocate_challenged(&f, tid));

    testrun(deliver(base, allocate,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .mapped = 40001,
                                      .has_lifetime = true,
                                      .lifetime = 1200,
                                      .key = f.key},
                    f.port));

    // the allocation failed, the candidate does not gather forever
    testrun(OV_ICE_GATHERING_FAILED == c->gathering);
    testrun(0 == c->addr[0]);
    testrun(0 == c->port);
    testrun(OV_TIMER_INVALID == c->turn.timer_refresh);
    testrun(is_pending(&f, tid, NULL));
    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_allocate_error(void) {

    struct fixture f;
    testrun(fixture_init(&f, false));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    process_function allocate = ov_ice_base_i_turn_process_allocate;
    struct request r;

    uint8_t tid[12] = {0};
    uint8_t wrong[16] = {0};
    memcpy(wrong, f.key, 16);
    wrong[0] ^= 0xff;

    /* Before there is a credential nothing can be signed: the error of
     * the server is taken as it is - of the server only */

    testrun(ov_ice_base_send_turn_allocate_request(base, c));
    testrun(server_recv(f.server, &r));

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = r.tid,
                                      .code = 403},
                    f.port + 1));

    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(is_pending(&f, r.tid, c));

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = r.tid,
                                      .code = 403},
                    f.port));

    testrun(OV_ICE_GATHERING_FAILED == c->gathering);
    testrun(is_pending(&f, r.tid, NULL));
    testrun(0 == c->turn.attempts);
    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    /* With a credential an error which is no challenge is signed */

    testrun(fixture_init(&f, false));

    c = f.c;
    base = f.base;

    testrun(allocate_challenged(&f, tid));

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .code = 403},
                    f.port));

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .code = 486,
                                      .key = wrong},
                    f.port));

    // no ERROR-CODE at all
    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid},
                    f.port));

    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(is_pending(&f, tid, c));
    testrun(1 == c->turn.attempts);

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .code = 486,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_GATHERING_FAILED == c->gathering);
    testrun(is_pending(&f, tid, NULL));
    testrun(0 == c->addr[0]);
    testrun(OV_TIMER_INVALID == c->turn.timer_refresh);
    testrun(server_empty(&f));

    // failed is failed
    testrun(deliver(base, allocate,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_ALLOCATE,
                                      .tid = tid,
                                      .relayed = 50000,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_GATHERING_FAILED == c->gathering);
    testrun(0 == c->addr[0]);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_allocate_candidate(void) {

    /* The answer to an Allocate request is for a relayed candidate of
     * the base it arrives at */

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_base *base = f.base;
    process_function allocate = ov_ice_base_i_turn_process_allocate;

    ov_ice_candidate *srflx =
        server_candidate(base, OV_ICE_SERVER_REFLEXIVE, f.port);
    testrun(srflx);

    memcpy(srflx->turn.key, f.key, 16);
    srflx->turn.key_valid = true;

    testrun(
        ov_ice_transaction_create(f.ice, srflx->transaction_id, 13, srflx));

    testrun(deliver(base, allocate,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_ALLOCATE,
                                      .tid = srflx->transaction_id,
                                      .relayed = 50001,
                                      .key = f.key},
                    f.port));

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = srflx->transaction_id,
                                      .code = 403,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_GATHERING == srflx->gathering);
    testrun(0 == srflx->addr[0]);
    testrun(0 == srflx->port);
    testrun(is_pending(&f, srflx->transaction_id, srflx));

    /* A pair waits for the answer */

    ov_ice_candidate *remote = remote_candidate(f.stream, 40000, 1000);
    testrun(remote);

    ov_ice_candidate *host = ov_list_get(base->candidates, 1);
    testrun(host && (OV_ICE_HOST == host->type));

    ov_ice_pair *pair = ov_ice_pair_create(f.stream, host, remote);
    testrun(pair);
    pair->state = OV_ICE_PAIR_PROGRESS;

    testrun(ov_ice_transaction_create(f.ice, pair->transaction_id, 13, pair));

    testrun(deliver(base, allocate,
                    (struct response){.class = ERROR,
                                      .method = TURN_ALLOCATE,
                                      .tid = pair->transaction_id,
                                      .code = 403,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(is_pending(&f, pair->transaction_id, pair));

    // the allocation of the fixture is as it was
    testrun(OV_ICE_GATHERING_SUCCESS == f.c->gathering);
    testrun(50000 == f.c->port);
    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_turn_refresh(void) {

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    struct request r;

    /* The timer of the refresh, one at a time */

    testrun(OV_TIMER_INVALID == c->turn.timer_refresh);
    testrun(turn_refresh_schedule(c));
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);

    // a lifetime of nothing is no timer of nothing
    c->turn.lifetime = 0;
    testrun(turn_refresh_schedule(c));
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);
    c->turn.lifetime = 600;

    // nothing is sent before the timer runs
    testrun(server_empty(&f));

    /* What the timer calls */

    testrun(!turn_refresh(0, NULL));
    testrun(!turn_refresh(0, f.stream));
    testrun(!turn_refresh(0, base));

    c->base = NULL;
    testrun(!turn_refresh(0, c));
    c->base = base;

    testrun(server_empty(&f));
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);

    timer_drop(&f, &c->turn.timer_refresh);
    testrun(turn_refresh(0, c));

    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_REFRESH));
    testrun(request_is_authenticated(&r, f.key, "realm", "nonce1"));
    testrun(ov_stun_check_fingerprint(r.buf, r.n, r.attr, ATTR, true));
    // the server keeps its default
    testrun(NULL == ov_stun_attributes_get_type(r.attr, ATTR, TURN_LIFETIME));
    testrun(0 == memcmp(r.tid, c->transaction_id, 12));
    testrun(is_pending(&f, r.tid, c));
    testrun(NULL == memmem(r.buf, r.n, "secret", 6));
    testrun(server_empty(&f));

    // and the next one is scheduled
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);

    /* A request which is not answered is replaced by the next one */

    uint8_t first[12] = {0};
    memcpy(first, r.tid, 12);

    timer_drop(&f, &c->turn.timer_refresh);
    testrun(turn_refresh(0, c));

    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_REFRESH));
    testrun(0 != memcmp(first, r.tid, 12));
    testrun(is_pending(&f, first, NULL));
    testrun(is_pending(&f, r.tid, c));
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);

    /* A request which is not sent: the next one is scheduled anyway */

    int fd = base->socket;
    base->socket = -1;

    timer_drop(&f, &c->turn.timer_refresh);
    testrun(turn_refresh(0, c));

    base->socket = fd;

    testrun(server_empty(&f));
    testrun(is_pending(&f, c->transaction_id, NULL));
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);

    /* No credential, no request */

    c->turn.key_valid = false;
    testrun(!turn_refresh_send(c));
    c->turn.key_valid = true;

    char *nonce = c->turn.nonce;
    c->turn.nonce = NULL;
    testrun(!turn_refresh_send(c));
    c->turn.nonce = nonce;

    char *realm = c->turn.realm;
    c->turn.realm = NULL;
    testrun(!turn_refresh_send(c));
    c->turn.realm = realm;

    testrun(server_empty(&f));
    testrun(is_pending(&f, c->transaction_id, NULL));

    testrun(turn_refresh_send(c));
    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_REFRESH));
    testrun(is_pending(&f, r.tid, c));

    /* No allocation: nothing to refresh, and the timer ends */

    ov_ice_transaction_drop(f.ice, c);
    timer_drop(&f, &c->turn.timer_refresh);

    c->gathering = OV_ICE_GATHERING_FAILED;
    testrun(turn_refresh(0, c));
    testrun(server_empty(&f));
    testrun(OV_TIMER_INVALID == c->turn.timer_refresh);
    testrun(is_pending(&f, c->transaction_id, NULL));

    c->gathering = OV_ICE_GATHERING;
    testrun(turn_refresh(0, c));
    testrun(server_empty(&f));
    testrun(OV_TIMER_INVALID == c->turn.timer_refresh);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint64_t g_refresh_usec = 0;
static uint32_t (*g_timer_set)(ov_event_loop *, uint64_t, void *,
                               bool (*)(uint32_t, void *)) = NULL;

static uint32_t record_timer(ov_event_loop *loop, uint64_t usec, void *data,
                             bool (*callback)(uint32_t, void *)) {

    g_refresh_usec = usec;
    return g_timer_set(loop, usec, data, callback);
}

static bool refresh_sent(struct fixture *f, uint8_t tid[12]);

/* A Refresh without answer is sent again long before the allocation expires:
 * the next one was sent when it did */
int test_turn_refresh_lost(void) {

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_candidate *c = f.c;
    ov_event_loop *loop = ov_ice_get_event_loop(f.ice);
    struct request r;

    g_timer_set = loop->timer.set;
    loop->timer.set = record_timer;

    const uint64_t second = 1000 * 1000;

    c->turn.lifetime = 600;
    testrun(turn_refresh_schedule(c));
    testrun(300 * second == g_refresh_usec);

    for (size_t i = 0; i < 2; i++) {

        // (each one may be answered with a new nonce)
        c->turn.refresh_attempts = 2;
        timer_drop(&f, &c->turn.timer_refresh);
        testrun(turn_refresh(0, c));
        testrun(TURN_REFRESH_RETRY_SECONDS * second == g_refresh_usec);
        testrun(0 == c->turn.refresh_attempts);
        testrun(server_recv(f.server, &r));
        testrun(request_is(&r, TURN_REFRESH));
    }

    // answered: as before, with the same lifetime as well
    testrun(deliver(f.base, ov_ice_base_i_turn_process_refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = r.tid,
                                      .has_lifetime = true,
                                      .lifetime = 600,
                                      .key = f.key},
                    f.port));
    testrun(0 == c->turn.refresh_unanswered);
    testrun(300 * second == g_refresh_usec);

    /* The timer could not be set (all of the loop are taken): set with the
     * answer, though its lifetime is the same. The allocation expired. */
    testrun(refresh_sent(&f, r.tid));
    timer_drop(&f, &c->turn.timer_refresh);
    testrun(OV_TIMER_INVALID == c->turn.timer_refresh);
    testrun(0 == c->turn.refresh_unanswered);
    testrun(deliver(f.base, ov_ice_base_i_turn_process_refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = r.tid,
                                      .has_lifetime = true,
                                      .lifetime = 600,
                                      .key = f.key},
                    f.port));
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);

    // expired for sure
    c->turn.refresh_unanswered = 300;
    testrun(turn_refresh_schedule(c));
    testrun(300 * second == g_refresh_usec);

    // never later than without
    c->turn.refresh_unanswered = 1;
    c->turn.lifetime = 2;
    testrun(turn_refresh_schedule(c));
    testrun(second == g_refresh_usec);

    loop->timer.set = g_timer_set;
    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool refresh_sent(struct fixture *f, uint8_t tid[12]) {

    struct request r;

    if (!turn_refresh_send(f->c))
        return false;

    if (!server_recv(f->server, &r))
        return false;

    if (!request_is(&r, TURN_REFRESH))
        return false;

    memcpy(tid, r.tid, 12);

    return is_pending(f, tid, f->c) && server_empty(f);
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_refresh(void) {

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    process_function refresh = ov_ice_base_i_turn_process_refresh;

    uint8_t tid[12] = {0};
    uint8_t wrong[16] = {0};
    memcpy(wrong, f.key, 16);
    wrong[0] ^= 0xff;

    testrun(turn_refresh_schedule(c));
    testrun(refresh_sent(&f, tid));

    c->turn.refresh_attempts = 1;

    /* Not the answer of the server */

    testrun(deliver(base, refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .has_lifetime = true,
                                      .lifetime = 1200},
                    f.port));

    testrun(deliver(base, refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .has_lifetime = true,
                                      .lifetime = 1200,
                                      .key = wrong},
                    f.port));

    testrun(deliver(base, refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .has_lifetime = true,
                                      .lifetime = 1200,
                                      .key = f.key},
                    f.port + 1));

    testrun(deliver(base, refresh,
                    (struct response){.class = REQUEST,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .has_lifetime = true,
                                      .lifetime = 1200,
                                      .key = f.key},
                    f.port));

    testrun(deliver(base, refresh,
                    (struct response){.class = INDICATION,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .has_lifetime = true,
                                      .lifetime = 1200,
                                      .key = f.key},
                    f.port));

    ov_ice_stream *second = ov_node_next(f.stream);

    testrun(deliver(second->bases, refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .has_lifetime = true,
                                      .lifetime = 1200,
                                      .key = f.key},
                    f.port));

    testrun(600 == c->turn.lifetime);
    testrun(1 == c->turn.refresh_attempts);
    testrun(is_pending(&f, tid, c));

    /* The answer of the server, with the lifetime it decided for */

    testrun(deliver(base, refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .has_lifetime = true,
                                      .lifetime = 1200,
                                      .key = f.key},
                    f.port));

    testrun(1200 == c->turn.lifetime);
    testrun(0 == c->turn.refresh_attempts);
    testrun(is_pending(&f, tid, NULL));
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);
    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);

    // once
    testrun(deliver(base, refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .has_lifetime = true,
                                      .lifetime = 300,
                                      .key = f.key},
                    f.port));

    testrun(1200 == c->turn.lifetime);

    /* A lifetime of 0 is the answer to a request to delete the
     * allocation, which was not sent: not taken. Neither is none. */

    c->turn.refresh_attempts = 1;
    testrun(refresh_sent(&f, tid));

    testrun(deliver(base, refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .has_lifetime = true,
                                      .lifetime = 0,
                                      .key = f.key},
                    f.port));

    testrun(1200 == c->turn.lifetime);
    testrun(0 == c->turn.refresh_attempts);
    testrun(is_pending(&f, tid, NULL));

    c->turn.refresh_attempts = 1;
    testrun(refresh_sent(&f, tid));

    testrun(deliver(base, refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .key = f.key},
                    f.port));

    testrun(1200 == c->turn.lifetime);
    testrun(0 == c->turn.refresh_attempts);
    testrun(is_pending(&f, tid, NULL));
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);

    /* Without an allocation there is nothing which was refreshed */

    testrun(refresh_sent(&f, tid));
    c->gathering = OV_ICE_GATHERING;

    testrun(deliver(base, refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .has_lifetime = true,
                                      .lifetime = 900,
                                      .key = f.key},
                    f.port));

    testrun(1200 == c->turn.lifetime);
    testrun(is_pending(&f, tid, c));

    c->gathering = OV_ICE_GATHERING_SUCCESS;

    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_refresh_stale_nonce(void) {

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    process_function refresh = ov_ice_base_i_turn_process_refresh;
    struct request r;

    uint8_t tid[12] = {0};

    testrun(refresh_sent(&f, tid));

    /* The realm of the allocation is pinned: a 438 (which is not signed)
     * with another realm would change the key, and the next Refresh was
     * signed for whoever sent it. A 401 is no answer to a Refresh. */

    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "other",
                                      .nonce = "nonce2"},
                    f.port));

    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 401,
                                      .realm = "realm",
                                      .nonce = "nonce2"},
                    f.port));

    // not of the server
    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm",
                                      .nonce = "nonce2"},
                    f.port + 1));

    // no nonce
    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm"},
                    f.port));

    testrun(0 == strcmp("realm", c->turn.realm));
    testrun(0 == strcmp("nonce1", c->turn.nonce));
    testrun(0 == memcmp(f.key, c->turn.key, 16));
    testrun(c->turn.key_valid);
    testrun(0 == c->turn.refresh_attempts);
    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(is_pending(&f, tid, c));
    testrun(server_empty(&f));

    /* 438 with the realm of the allocation: the Refresh again, with the
     * new nonce */

    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm",
                                      .nonce = "nonce2"},
                    f.port));

    testrun(1 == c->turn.refresh_attempts);
    testrun(0 == strcmp("nonce2", c->turn.nonce));
    testrun(0 == memcmp(f.key, c->turn.key, 16));
    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(is_pending(&f, tid, NULL));

    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_REFRESH));
    testrun(request_is_authenticated(&r, f.key, "realm", "nonce2"));
    testrun(is_pending(&f, r.tid, c));
    testrun(server_empty(&f));

    memcpy(tid, r.tid, 12);

    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm",
                                      .nonce = "nonce3"},
                    f.port));

    testrun(2 == c->turn.refresh_attempts);
    testrun(0 == strcmp("nonce3", c->turn.nonce));

    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_REFRESH));
    testrun(request_is_authenticated(&r, f.key, "realm", "nonce3"));

    /* Stale again and again: no more requests. The allocation is kept,
     * the error is not signed. */

    memcpy(tid, r.tid, 12);

    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm",
                                      .nonce = "nonce4"},
                    f.port));

    testrun(2 == c->turn.refresh_attempts);
    testrun(0 == strcmp("nonce3", c->turn.nonce));
    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(is_pending(&f, tid, c));
    testrun(server_empty(&f));

    /* A Refresh which is answered starts over */

    testrun(deliver(base, refresh,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .has_lifetime = true,
                                      .lifetime = 600,
                                      .key = f.key},
                    f.port));

    testrun(0 == c->turn.refresh_attempts);
    testrun(is_pending(&f, tid, NULL));

    testrun(refresh_sent(&f, tid));

    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm",
                                      .nonce = "nonce5"},
                    f.port));

    testrun(1 == c->turn.refresh_attempts);
    testrun(0 == strcmp("nonce5", c->turn.nonce));
    testrun(server_recv(f.server, &r));
    testrun(request_is_authenticated(&r, f.key, "realm", "nonce5"));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_refresh_error(void) {

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    process_function refresh = ov_ice_base_i_turn_process_refresh;

    uint8_t tid[12] = {0};
    uint8_t wrong[16] = {0};
    memcpy(wrong, f.key, 16);
    wrong[0] ^= 0xff;

    /* Two pairs over the relay, one of them the selected one, and a pair
     * of the socket itself */

    ov_ice_candidate *r1 = remote_candidate(f.stream, 40001, 1000);
    ov_ice_candidate *r2 = remote_candidate(f.stream, 40002, 900);
    ov_ice_candidate *host = ov_list_get(base->candidates, 1);
    testrun(r1 && r2 && host && (OV_ICE_HOST == host->type));

    ov_ice_pair *relayed = ov_ice_pair_create(f.stream, c, r1);
    ov_ice_pair *selected = ov_ice_pair_create(f.stream, c, r2);
    ov_ice_pair *direct = ov_ice_pair_create(f.stream, host, r1);
    testrun(relayed && selected && direct);

    relayed->state = OV_ICE_PAIR_PROGRESS;
    selected->state = OV_ICE_PAIR_SUCCESS;
    direct->state = OV_ICE_PAIR_WAITING;
    f.stream->selected = selected;

    // the permissions asked for
    testrun(server_drain(&f));

    testrun(turn_refresh_schedule(c));
    testrun(refresh_sent(&f, tid));

    /* An error which is not signed is of whoever: the allocation is kept
     */

    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 437},
                    f.port));

    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 437,
                                      .key = wrong},
                    f.port));

    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 437,
                                      .key = f.key},
                    f.port + 1));

    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(OV_TIMER_INVALID != c->turn.timer_refresh);
    testrun(OV_ICE_PAIR_PROGRESS == relayed->state);
    testrun(OV_ICE_PAIR_SUCCESS == selected->state);
    testrun(OV_ICE_PAIR_WAITING == direct->state);
    testrun(is_pending(&f, tid, c));

    /* The error of the server: the allocation is lost, and nothing is
     * sent over it. The selected pair is the one of the session, which
     * fails with it. */

    testrun(OV_ICE_FAILED != f.session->state);

    testrun(deliver(base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 437,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_FAILED == f.session->state);
    testrun(OV_ICE_GATHERING_FAILED == c->gathering);
    testrun(OV_TIMER_INVALID == c->turn.timer_refresh);
    testrun(OV_ICE_PAIR_FAILED == relayed->state);
    testrun(OV_ICE_PAIR_SUCCESS == selected->state);
    testrun(OV_ICE_PAIR_WAITING == direct->state);
    testrun(is_pending(&f, tid, NULL));
    testrun(server_empty(&f));

    // nothing left to refresh
    testrun(turn_refresh(0, c));
    testrun(OV_TIMER_INVALID == c->turn.timer_refresh);
    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    /* turn_allocation_lost without timer and without pairs */

    testrun(fixture_init(&f, true));

    turn_allocation_lost(f.base, f.c);
    testrun(OV_ICE_GATHERING_FAILED == f.c->gathering);
    testrun(OV_TIMER_INVALID == f.c->turn.timer_refresh);

    testrun(fixture_clear(&f));

    /* A signed 438 once the retries are used up is an error as any */

    testrun(fixture_init(&f, true));

    f.c->turn.refresh_attempts = 2;
    testrun(refresh_sent(&f, tid));

    testrun(deliver(f.base, refresh,
                    (struct response){.class = ERROR,
                                      .method = TURN_REFRESH,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm",
                                      .nonce = "nonce2",
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_GATHERING_FAILED == f.c->gathering);
    testrun(0 == strcmp("nonce1", f.c->turn.nonce));
    testrun(is_pending(&f, tid, NULL));
    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_ice_pair *relayed_pair(struct fixture *f, uint16_t remote_port,
                                 uint8_t tid[12]) {

    /* A pair of the relayed candidate, which asked the server for the
     * permission when it was created */

    struct request r;

    ov_ice_candidate *remote = remote_candidate(f->stream, remote_port, 1000);
    if (!remote)
        return NULL;

    ov_ice_pair *pair = ov_ice_pair_create(f->stream, f->c, remote);
    if (!pair)
        return NULL;

    if (!server_recv(f->server, &r))
        return NULL;

    if (!request_is(&r, TURN_CREATE_PERMISSION))
        return NULL;

    if (0 != memcmp(r.tid, pair->permission_transaction_id, 12))
        return NULL;

    memcpy(tid, r.tid, 12);

    if (!is_pending(f, tid, pair) || !server_empty(f))
        return NULL;

    pair->state = OV_ICE_PAIR_WAITING;
    return pair;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_create_permission(void) {

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    process_function permission = ov_ice_base_i_turn_process_create_permission;

    uint8_t tid[12] = {0};
    uint8_t wrong[16] = {0};
    memcpy(wrong, f.key, 16);
    wrong[0] ^= 0xff;

    ov_ice_pair *pair = relayed_pair(&f, 40001, tid);
    testrun(pair);

    pair->permission_attempts = 1;

    /* Not the answer of the server */

    testrun(deliver(base, permission,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid},
                    f.port));

    testrun(deliver(base, permission,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .key = wrong},
                    f.port));

    testrun(deliver(base, permission,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .key = f.key},
                    f.port + 1));

    testrun(deliver(base, permission,
                    (struct response){.class = REQUEST,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .key = f.key},
                    f.port));

    testrun(deliver(base, permission,
                    (struct response){.class = INDICATION,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .key = f.key},
                    f.port));

    ov_ice_stream *second = ov_node_next(f.stream);

    testrun(deliver(second->bases, permission,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .key = f.key},
                    f.port));

    testrun(1 == pair->permission_attempts);
    testrun(is_pending(&f, tid, pair));
    testrun(OV_ICE_PAIR_WAITING == pair->state);

    /* The answer of the server: the permission is there, to be renewed */

    testrun(deliver(base, permission,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .key = f.key},
                    f.port));

    testrun(0 == pair->permission_attempts);
    testrun(is_pending(&f, tid, NULL));
    testrun(OV_TIMER_INVALID != pair->timer.permission_renew);
    testrun(OV_ICE_PAIR_WAITING == pair->state);
    testrun(server_empty(&f));

    /* What a pair of the socket itself or a candidate waits for is no
     * permission */

    ov_ice_candidate *host = ov_list_get(base->candidates, 1);
    testrun(host && (OV_ICE_HOST == host->type));

    ov_ice_pair *direct = ov_ice_pair_create(f.stream, host, pair->remote);
    testrun(direct);
    direct->state = OV_ICE_PAIR_PROGRESS;

    testrun(
        ov_ice_transaction_create(f.ice, direct->transaction_id, 13, direct));

    pair->permission_attempts = 1;

    testrun(deliver(base, permission,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = direct->transaction_id,
                                      .key = f.key},
                    f.port));

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = direct->transaction_id,
                                      .code = 403,
                                      .key = f.key},
                    f.port));

    testrun(is_pending(&f, direct->transaction_id, direct));
    testrun(OV_ICE_PAIR_PROGRESS == direct->state);

    testrun(ov_ice_transaction_create(f.ice, c->transaction_id, 13, c));

    testrun(deliver(base, permission,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = c->transaction_id,
                                      .key = f.key},
                    f.port));

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = c->transaction_id,
                                      .code = 403,
                                      .key = f.key},
                    f.port));

    testrun(is_pending(&f, c->transaction_id, c));
    testrun(1 == pair->permission_attempts);
    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(OV_ICE_PAIR_WAITING == pair->state);
    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_create_permission_stale_nonce(void) {

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    process_function permission = ov_ice_base_i_turn_process_create_permission;
    struct request r;

    uint8_t tid[12] = {0};

    ov_ice_pair *pair = relayed_pair(&f, 40001, tid);
    testrun(pair);

    /* The realm of the allocation is pinned */

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "other",
                                      .nonce = "nonce2"},
                    f.port));

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm",
                                      .nonce = "nonce2"},
                    f.port + 1));

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .code = 401,
                                      .realm = "realm",
                                      .nonce = "nonce2"},
                    f.port));

    testrun(0 == strcmp("realm", c->turn.realm));
    testrun(0 == strcmp("nonce1", c->turn.nonce));
    testrun(0 == memcmp(f.key, c->turn.key, 16));
    testrun(0 == pair->permission_attempts);
    testrun(OV_ICE_PAIR_WAITING == pair->state);
    testrun(is_pending(&f, tid, pair));
    testrun(server_empty(&f));

    /* 438: the request again, with the new nonce */

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm",
                                      .nonce = "nonce2"},
                    f.port));

    testrun(1 == pair->permission_attempts);
    testrun(0 == strcmp("nonce2", c->turn.nonce));
    testrun(OV_ICE_PAIR_WAITING == pair->state);
    testrun(is_pending(&f, tid, NULL));

    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_CREATE_PERMISSION));
    testrun(request_is_authenticated(&r, f.key, "realm", "nonce2"));
    testrun(0 == memcmp(r.tid, pair->permission_transaction_id, 12));
    testrun(is_pending(&f, r.tid, pair));
    testrun(server_empty(&f));

    memcpy(tid, r.tid, 12);

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm",
                                      .nonce = "nonce3"},
                    f.port));

    testrun(2 == pair->permission_attempts);
    testrun(server_recv(f.server, &r));
    testrun(request_is(&r, TURN_CREATE_PERMISSION));
    testrun(request_is_authenticated(&r, f.key, "realm", "nonce3"));

    /* Stale again and again: no more requests. The pair is kept, the
     * error is not signed. */

    memcpy(tid, r.tid, 12);

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .code = 438,
                                      .realm = "realm",
                                      .nonce = "nonce4"},
                    f.port));

    testrun(2 == pair->permission_attempts);
    testrun(0 == strcmp("nonce3", c->turn.nonce));
    testrun(OV_ICE_PAIR_WAITING == pair->state);
    testrun(is_pending(&f, tid, pair));
    testrun(server_empty(&f));

    /* A permission which is confirmed starts over */

    testrun(deliver(base, permission,
                    (struct response){.class = SUCCESS,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .key = f.key},
                    f.port));

    testrun(0 == pair->permission_attempts);
    testrun(is_pending(&f, tid, NULL));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_create_permission_error(void) {

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_base *base = f.base;
    process_function permission = ov_ice_base_i_turn_process_create_permission;

    uint8_t tid[12] = {0};
    uint8_t tid_selected[12] = {0};
    uint8_t wrong[16] = {0};
    memcpy(wrong, f.key, 16);
    wrong[0] ^= 0xff;

    ov_ice_pair *pair = relayed_pair(&f, 40001, tid);
    ov_ice_pair *selected = relayed_pair(&f, 40002, tid_selected);
    testrun(pair && selected);

    selected->state = OV_ICE_PAIR_SUCCESS;
    f.stream->selected = selected;

    /* An error which is not signed is of whoever: the pair is kept */

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .code = 403},
                    f.port));

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .code = 403,
                                      .key = wrong},
                    f.port));

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .code = 403,
                                      .key = f.key},
                    f.port + 1));

    testrun(OV_ICE_PAIR_WAITING == pair->state);
    testrun(is_pending(&f, tid, pair));

    /* The error of the server: nothing arrives over this pair */

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid,
                                      .code = 403,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(is_pending(&f, tid, NULL));

    /* The selected pair is the one of the session: it fails on its own */

    testrun(deliver(base, permission,
                    (struct response){.class = ERROR,
                                      .method = TURN_CREATE_PERMISSION,
                                      .tid = tid_selected,
                                      .code = 403,
                                      .key = f.key},
                    f.port));

    testrun(OV_ICE_PAIR_SUCCESS == selected->state);
    testrun(is_pending(&f, tid_selected, NULL));

    testrun(OV_ICE_GATHERING_SUCCESS == f.c->gathering);
    testrun(server_empty(&f));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t data_indication(uint8_t *out, size_t size, uint16_t peer_port,
                              const uint8_t *data, size_t len) {

    uint8_t tid[13] = "data-indicat";
    uint8_t *next = NULL;

    struct sockaddr_storage peer = address("127.0.0.1", peer_port);

    if (!ov_turn_create_data(out, size, &next, tid, &peer, data, len, false))
        return 0;

    return next - out;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_data(void) {

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    process_function data = ov_ice_base_i_turn_process_data;
    struct request r;

    uint16_t peer_port = 0;
    int peer = test_socket(&peer_port);

    /* What the peer sent to the relayed address: a connectivity check of
     * a user nobody knows. It is answered, and the answer shows which way
     * the packet was taken to have arrived. */

    uint8_t inner_tid[13] = "inner-reques";
    uint8_t inner[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t inner_len = ov_stun_ice_encode_binding_request(
        inner, sizeof(inner), inner_tid, "nobody", "unknown", "password", 1000,
        false, 1, false);
    testrun(0 < inner_len);

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len =
        data_indication(buf, sizeof(buf), peer_port, inner, inner_len);
    testrun(0 < len);

    /* Not a Data indication of the server of an allocation of this
     * socket: of another address, of the server without an allocation,
     * a request or a response */

    testrun(deliver_raw(base, data, buf, len, f.port + 1));
    testrun(deliver_raw(base, data, buf, len, peer_port));

    c->gathering = OV_ICE_GATHERING;
    testrun(deliver_raw(base, data, buf, len, f.port));
    c->gathering = OV_ICE_GATHERING_FAILED;
    testrun(deliver_raw(base, data, buf, len, f.port));
    c->gathering = OV_ICE_GATHERING_SUCCESS;

    c->type = OV_ICE_SERVER_REFLEXIVE;
    testrun(deliver_raw(base, data, buf, len, f.port));
    c->type = OV_ICE_RELAYED;

    testrun(ov_stun_frame_set_request(buf, len));
    testrun(deliver_raw(base, data, buf, len, f.port));
    testrun(ov_stun_frame_set_success_response(buf, len));
    testrun(deliver_raw(base, data, buf, len, f.port));
    testrun(ov_stun_frame_set_error_response(buf, len));
    testrun(deliver_raw(base, data, buf, len, f.port));

    testrun(NULL == base->relay);
    testrun(server_empty(&f));
    testrun(socket_empty(&f, peer, peer_port));

    /* No Data within Data: a packet which arrived over the relay is
     * processed already */

    testrun(ov_stun_frame_set_indication(buf, len));

    base->relay = c;
    testrun(deliver_raw(base, data, buf, len, f.port));
    testrun(c == base->relay);
    base->relay = NULL;

    testrun(server_empty(&f));
    testrun(socket_empty(&f, peer, peer_port));

    /* Without the address of the peer, without data, with data of
     * nothing */

    uint8_t tid[13] = "data-indicat";
    uint8_t part[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t size = sizeof(part);
    uint8_t *ptr = part + 20;

    struct sockaddr_storage peer_sa = address("127.0.0.1", peer_port);

    testrun(ov_stun_frame_set_indication(part, size));
    testrun(ov_stun_frame_set_method(part, size, TURN_DATA));
    testrun(ov_stun_frame_set_magic_cookie(part, size));
    testrun(ov_stun_frame_set_transaction_id(part, size, tid));
    testrun(ov_turn_attr_xor_peer_address_encode(ptr, size - (ptr - part), part,
                                                 &ptr, &peer_sa));
    testrun(ov_stun_frame_set_length(part, size, (ptr - part) - 20));
    testrun(deliver_raw(base, data, part, ptr - part, f.port));

    // DATA of 0 octets
    ptr = put_attribute(ptr, TURN_ATTR_DATA, inner, 0);
    testrun(ov_stun_frame_set_length(part, size, (ptr - part) - 20));
    testrun(deliver_raw(base, data, part, ptr - part, f.port));

    ptr = part + 20;
    testrun(ov_turn_attr_data_encode(ptr, size - (ptr - part), &ptr, inner,
                                     inner_len));
    testrun(ov_stun_frame_set_length(part, size, (ptr - part) - 20));
    testrun(deliver_raw(base, data, part, ptr - part, f.port));

    testrun(NULL == base->relay);
    testrun(server_empty(&f));
    testrun(socket_empty(&f, peer, peer_port));

    /* The Data indication of the server: what is within is processed as
     * if it had arrived at the socket, and answered over the relay - a
     * Send indication to the server for the peer, nothing to the peer
     * itself. */

    testrun(deliver_raw(base, data, buf, len, f.port));
    testrun(NULL == base->relay);

    testrun(server_recv(f.server, &r));
    testrun(ov_stun_frame_class_is_indication(r.buf, r.n));
    testrun(TURN_SEND == ov_stun_frame_get_method(r.buf, r.n));

    uint8_t *a =
        ov_stun_attributes_get_type(r.attr, ATTR, TURN_XOR_PEER_ADDRESS);
    testrun(a);

    ov_socket_data to = {0};
    struct sockaddr_storage *sa = &to.sa;
    testrun(ov_turn_attr_xor_peer_address_decode(a, r.n - (a - r.buf), r.buf,
                                                 &sa));
    to = ov_socket_data_from_sockaddr_storage(&to.sa);
    testrun(peer_port == to.port);
    testrun(0 == strcmp("127.0.0.1", to.host));

    a = ov_stun_attributes_get_type(r.attr, ATTR, TURN_ATTR_DATA);
    testrun(a);

    const uint8_t *answer = NULL;
    size_t answer_len = 0;
    testrun(ov_turn_attr_data_decode(a, r.n - (a - r.buf), &answer,
                                     &answer_len));
    testrun(answer_len >= 20);
    testrun(ov_stun_frame_is_valid(answer, answer_len));
    testrun(STUN_BINDING == ov_stun_frame_get_method(answer, answer_len));
    testrun(ov_stun_frame_class_is_error_response(answer, answer_len));
    testrun(0 == memcmp(inner_tid,
                        ov_stun_frame_get_transaction_id(answer, answer_len),
                        12));

    testrun(server_empty(&f));
    testrun(socket_empty(&f, peer, peer_port));

    /* Whatever is within which is neither STUN, DTLS nor RTP is dropped
     */

    uint8_t junk[32] = {0};
    memset(junk, 0x50, sizeof(junk));

    len = data_indication(buf, sizeof(buf), peer_port, junk, sizeof(junk));
    testrun(0 < len);
    testrun(deliver_raw(base, data, buf, len, f.port));
    testrun(NULL == base->relay);
    testrun(server_empty(&f));
    testrun(socket_empty(&f, peer, peer_port));

    /* A peer is no TURN server: a Data indication within is not
     * unwrapped again */

    uint8_t nested[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t nested_len =
        data_indication(nested, sizeof(nested), peer_port, inner, inner_len);
    testrun(0 < nested_len);

    len = data_indication(buf, sizeof(buf), peer_port, nested, nested_len);
    testrun(0 < len);
    testrun(deliver_raw(base, data, buf, len, f.port));
    testrun(NULL == base->relay);
    testrun(server_empty(&f));
    testrun(socket_empty(&f, peer, peer_port));

    close(peer);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_process_data_check(void) {

    /* A connectivity check of the peer which arrives over the relay is
     * a check at the relayed candidate: the peer becomes a remote
     * candidate, paired with the relayed one. */

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    ov_ice_stream *stream = f.stream;
    struct request r;

    uint16_t peer_port = 0;
    int peer = test_socket(&peer_port);

    strcpy(stream->remote.user, "peer");
    strcpy(stream->remote.pass, "peer-password");

    uint8_t inner_tid[13] = "inner-reques";
    uint8_t inner[OV_UDP_PAYLOAD_OCTETS] = {0};

    // from the peer: controlled, we are the one who offered
    size_t inner_len = ov_stun_ice_encode_binding_request(
        inner, sizeof(inner), inner_tid, "peer", stream->uuid,
        stream->local.pass, 1000, false, 1, false);
    testrun(0 < inner_len);

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len =
        data_indication(buf, sizeof(buf), peer_port, inner, inner_len);
    testrun(0 < len);

    testrun(NULL == stream->pairs);
    testrun(NULL == stream->candidates.remote);

    testrun(deliver_raw(base, ov_ice_base_i_turn_process_data, buf, len,
                        f.port));

    testrun(NULL == base->relay);

    ov_ice_candidate *remote = stream->candidates.remote;
    testrun(remote);
    testrun(OV_ICE_PEER_REFLEXIVE == remote->type);
    testrun(peer_port == remote->port);
    testrun(0 == strcmp("127.0.0.1", remote->addr));
    testrun(1000 == remote->priority);

    ov_ice_pair *pair = stream->pairs;
    testrun(pair);
    testrun(1 == ov_node_count(stream->pairs));
    testrun(pair->local == c);
    testrun(pair->remote == remote);

    /* All of it over the server: the permission for the peer, and the
     * answer to its check within a Send indication. Nothing to the peer
     * itself. */

    bool permission = false;
    bool answered = false;

    // read up to what is sent now
    testrun(send_nothing(&f, f.port));

    while (server_recv(f.server, &r)) {

        uint16_t method = ov_stun_frame_get_method(r.buf, r.n);

        if (TURN_CREATE_PERMISSION == method) {

            testrun(ov_stun_frame_class_is_request(r.buf, r.n));
            testrun(request_is_authenticated(&r, f.key, "realm", "nonce1"));
            permission = true;
            continue;
        }

        testrun(TURN_SEND == method);
        testrun(ov_stun_frame_class_is_indication(r.buf, r.n));

        uint8_t *a = ov_stun_attributes_get_type(r.attr, ATTR, TURN_ATTR_DATA);
        testrun(a);

        const uint8_t *answer = NULL;
        size_t answer_len = 0;
        testrun(ov_turn_attr_data_decode(a, r.n - (a - r.buf), &answer,
                                         &answer_len));
        testrun(ov_stun_frame_is_valid(answer, answer_len));
        testrun(STUN_BINDING == ov_stun_frame_get_method(answer, answer_len));

        if (ov_stun_frame_class_is_success_response(answer, answer_len) &&
            (0 == memcmp(inner_tid,
                         ov_stun_frame_get_transaction_id(answer, answer_len),
                         12)))
            answered = true;
    }

    testrun(sizeof(nothing) == (size_t)r.n);
    testrun(0 == memcmp(nothing, r.buf, sizeof(nothing)));
    testrun(permission);
    testrun(answered);
    testrun(socket_empty(&f, peer, peer_port));

    close(peer);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool request_is_deallocate(struct request *r, const uint8_t key[16]) {

    uint32_t lifetime = UINT32_MAX;

    if (!request_is(r, TURN_REFRESH))
        return false;

    if (!request_is_authenticated(r, key, "realm", "nonce1"))
        return false;

    uint8_t *a = ov_stun_attributes_get_type(r->attr, ATTR, TURN_LIFETIME);
    if (!a)
        return false;

    if (!ov_turn_attr_lifetime_decode(a, r->n - (a - r->buf), &lifetime))
        return false;

    return (0 == lifetime);
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_turn_deallocate(void) {

    struct fixture f;
    testrun(fixture_init(&f, true));

    ov_ice_candidate *c = f.c;
    ov_ice_base *base = f.base;
    struct request r;

    /* Nothing to delete: no allocation, no credential. Nothing to send
     * with: no socket. */

    c->gathering = OV_ICE_GATHERING;
    ov_ice_base_i_turn_deallocate(base);
    c->gathering = OV_ICE_GATHERING_FAILED;
    ov_ice_base_i_turn_deallocate(base);
    c->gathering = OV_ICE_GATHERING_SUCCESS;

    c->turn.key_valid = false;
    ov_ice_base_i_turn_deallocate(base);
    c->turn.key_valid = true;

    char *nonce = c->turn.nonce;
    c->turn.nonce = NULL;
    ov_ice_base_i_turn_deallocate(base);
    c->turn.nonce = nonce;

    char *realm = c->turn.realm;
    c->turn.realm = NULL;
    ov_ice_base_i_turn_deallocate(base);
    c->turn.realm = realm;

    int fd = base->socket;
    base->socket = -1;
    ov_ice_base_i_turn_deallocate(base);
    base->socket = fd;

    ov_list *candidates = base->candidates;
    base->candidates = NULL;
    ov_ice_base_i_turn_deallocate(base);
    base->candidates = candidates;

    testrun(server_empty(&f));

    /* A Refresh with a lifetime of 0 for the allocation, and for it only:
     * the host candidate of the base (gathered as well) has none */

    ov_ice_base_i_turn_deallocate(base);

    testrun(server_recv(f.server, &r));
    testrun(request_is_deallocate(&r, f.key));
    testrun(ov_stun_check_fingerprint(r.buf, r.n, r.attr, ATTR, true));
    testrun(NULL == memmem(r.buf, r.n, "secret", 6));
    testrun(server_empty(&f));

    // nobody waits for the answer, and the candidate is as it was
    testrun(is_pending(&f, r.tid, NULL));
    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(c->turn.key_valid);

    /* Each allocation of the base */

    uint16_t port2 = 0;
    int server2 = test_socket(&port2);

    ov_ice_candidate *c2 = server_candidate(base, OV_ICE_RELAYED, port2);
    testrun(c2);
    c2->turn.realm = strdup("realm");
    c2->turn.nonce = strdup("nonce1");
    memcpy(c2->turn.key, f.key, 16);
    c2->turn.key_valid = true;
    c2->gathering = OV_ICE_GATHERING_SUCCESS;

    ov_ice_base_i_turn_deallocate(base);

    testrun(server_recv(f.server, &r));
    testrun(request_is_deallocate(&r, f.key));
    testrun(server_empty(&f));

    testrun(server_recv(server2, &r));
    testrun(request_is_deallocate(&r, f.key));
    testrun(socket_empty(&f, server2, port2));

    /* A base which is freed deletes its allocations, with the socket
     * still open */

    uint16_t port = 0;
    int socket = test_socket(&port);

    ov_ice_base *other = ov_ice_base_create(f.stream, socket);
    testrun(other);

    ov_ice_candidate *c3 = server_candidate(other, OV_ICE_RELAYED, f.port);
    testrun(c3);
    c3->turn.realm = strdup("realm");
    c3->turn.nonce = strdup("nonce1");
    memcpy(c3->turn.key, f.key, 16);
    c3->turn.key_valid = true;
    c3->gathering = OV_ICE_GATHERING_SUCCESS;

    testrun(NULL == ov_ice_base_free(other));
    testrun(-1 == fcntl(socket, F_GETFD));

    struct sockaddr_in from = {0};
    socklen_t from_len = sizeof(from);

    memset(&r, 0, sizeof(r));
    r.n = recvfrom(f.server, r.buf, sizeof(r.buf), 0, (struct sockaddr *)&from,
                   &from_len);
    testrun(r.n >= 20);
    testrun(ov_stun_frame_slice(r.buf, r.n, r.attr, ATTR));
    testrun(request_is_deallocate(&r, f.key));
    testrun(port == ntohs(from.sin_port));
    testrun(server_empty(&f));
    testrun(socket_empty(&f, server2, port2));

    close(server2);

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
    testrun_test(test_ov_ice_base_turn_challenge);
    testrun_test(test_ov_ice_base_send_turn_allocate_request);
    testrun_test(test_ov_ice_base_i_turn_process_null);
    testrun_test(test_ov_ice_base_i_turn_process_allocate_challenge);
    testrun_test(test_ov_ice_base_i_turn_process_allocate_success);
    testrun_test(test_ov_ice_base_i_turn_process_allocate_error);
    testrun_test(test_ov_ice_base_i_turn_process_allocate_candidate);
    testrun_test(test_turn_refresh);
    testrun_test(test_turn_refresh_lost);
    testrun_test(test_ov_ice_base_i_turn_process_refresh);
    testrun_test(test_ov_ice_base_i_turn_process_refresh_stale_nonce);
    testrun_test(test_ov_ice_base_i_turn_process_refresh_error);
    testrun_test(test_ov_ice_base_i_turn_process_create_permission);
    testrun_test(test_ov_ice_base_i_turn_process_create_permission_stale_nonce);
    testrun_test(test_ov_ice_base_i_turn_process_create_permission_error);
    testrun_test(test_ov_ice_base_i_turn_process_data);
    testrun_test(test_ov_ice_base_i_turn_process_data_check);
    testrun_test(test_ov_ice_base_i_turn_deallocate);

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
