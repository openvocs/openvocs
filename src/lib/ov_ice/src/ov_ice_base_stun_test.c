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
        @file           ov_ice_base_stun_test.c
        @author         Markus

        @date           2026-12-10

        STUN binding requests and responses at an ICE base: what is answered
        to whom, and what an answer does to candidates, pairs and session.

        ------------------------------------------------------------------------
*/
#include "ov_ice_base_stun.c"
#include <arpa/inet.h>
#include <ov_test/testrun.h>

#include "../include/ov_ice.h"
#include "../include/ov_stun_error_code.h"
#include "../include/ov_stun_fingerprint.h"
#include "../include/ov_stun_message_integrity.h"
#include "../include/ov_stun_username.h"
#include "../include/ov_stun_xor_mapped_address.h"
#include <ov_encryption/ov_dtls_cookie.h>
#include <ov_sdp/ov_sdp.h>

static const char *OFFER = "v=0\r\n"
                           "o=- 1 1 IN IP4 0.0.0.0\r\n"
                           "s=-\r\n"
                           "t=0 0\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n";

#define PEER_UFRAG "peer"
#define PEER_PASS "the-password-of-the-peer"

#define ATTR IMPL_STUN_ATTR_FRAMES

/*----------------------------------------------------------------------------*/

struct fixture {

    ov_event_loop *loop;
    ov_ice *ice;
    ov_ice_session *session;

    // the first stream of the session and its base
    ov_ice_stream *stream;
    ov_ice_base *base;
    ov_ice_candidate *host;

    struct {

        size_t count;
        ov_ice_state last;

    } state;
};

/*----------------------------------------------------------------------------*/

static void cb_state(void *userdata, const char *uuid, ov_ice_state state) {

    struct fixture *f = userdata;
    UNUSED(uuid);

    f->state.count++;
    f->state.last = state;
}

/*----------------------------------------------------------------------------*/

/* limits.deny_private_candidates of the next fixture */
static bool g_deny_private = false;

/* The interface of the next fixture, and the family of the addresses */
static const char *g_interface = "127.0.0.1";
static sa_family_t g_family = AF_INET;

static bool fixture_init(struct fixture *f) {

    /* An ICE core with one interface, and a session of two streams. The
     * peer is known by its credentials, as after its answer. */

    memset(f, 0, sizeof(*f));

    f->loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_ice_config config = {.loop = f->loop};
    config.limits.deny_private_candidates = g_deny_private;
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);
    config.callbacks.userdata = f;
    config.callbacks.session.state = cb_state;

    f->ice = ov_ice_create(&config);

    if (!f->ice || !ov_ice_add_interface(f->ice, g_interface))
        return false;

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    // of the test, not of the core
    f->session = ov_ice_session_create_offer(f->ice, sdp);
    ov_sdp_session_free(sdp);

    if (!f->session || !f->session->streams ||
        (2 != ov_node_count(f->session->streams)))
        return false;

    for (ov_ice_stream *s = f->session->streams; s; s = ov_node_next(s)) {
        strcpy(s->remote.user, PEER_UFRAG);
        strcpy(s->remote.pass, PEER_PASS);
    }

    f->stream = f->session->streams;
    f->base = f->stream->bases;

    if (!f->base || (1 != ov_node_count(f->stream->bases)))
        return false;

    f->host = ov_list_get(f->base->candidates, 1);

    return (NULL != f->host) && (OV_ICE_HOST == f->host->type);
}

/*----------------------------------------------------------------------------*/

static bool fixture_clear(struct fixture *f) {

    f->session = ov_ice_session_free(f->session);
    f->ice = ov_ice_free(f->ice);
    f->loop = ov_event_loop_free(f->loop);
    return (NULL == f->ice) && (NULL == f->loop);
}

/*----------------------------------------------------------------------------*/

static void checks_idle(struct fixture *f) {

    /* No check is scheduled: the next run of the checklists sends one */

    if (OV_TIMER_INVALID == f->session->timer.connectivity)
        return;

    f->loop->timer.unset(f->loop, f->session->timer.connectivity, NULL);
    f->session->timer.connectivity = OV_TIMER_INVALID;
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

    ov_list_push(base->candidates, c);
    ov_node_push((void **)&base->stream->candidates.local, c);

    return c;
}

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

static bool nothing_pending(int fd) {

    /* Nothing was sent to fd. What is sent over the loopback interface is
     * not there yet when sendto returns, but it arrives in order: a
     * datagram sent now is the next one to arrive if, and only if,
     * nothing was sent before. */

    static const char mark[] = "nothing was sent before this";

    struct sockaddr_in sa = {0};
    socklen_t len = sizeof(sa);

    if (0 != getsockname(fd, (struct sockaddr *)&sa, &len))
        return false;

    int out = socket(AF_INET, SOCK_DGRAM, 0);
    if (out < 0)
        return false;

    ssize_t n = sendto(out, mark, sizeof(mark), 0, (struct sockaddr *)&sa,
                       sizeof(sa));
    close(out);

    if (n != (ssize_t)sizeof(mark))
        return false;

    char in[OV_UDP_PAYLOAD_OCTETS] = {0};
    n = recv(fd, in, sizeof(in), 0);

    return (n == (ssize_t)sizeof(mark)) && (0 == memcmp(mark, in, n));
}

/*----------------------------------------------------------------------------*/

static bool drain(int fd) {

    /* Drop whatever was sent to fd so far */

    for (size_t i = 0; i < 100; i++) {

        if (nothing_pending(fd))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static ssize_t receive(int fd, uint8_t *buffer, size_t size, uint16_t *port) {

    struct sockaddr_in from = {0};
    socklen_t len = sizeof(from);

    ssize_t n = recvfrom(fd, buffer, size, 0, (struct sockaddr *)&from, &len);

    if (port)
        *port = ntohs(from.sin_port);

    return n;
}

/*----------------------------------------------------------------------------*/

static ov_socket_data address(const char *host, uint16_t port) {

    ov_socket_data data = {0};

    strcpy(data.host, host);
    data.port = port;
    ov_socket_fill_sockaddr_storage(&data.sa, g_family, host, port);

    return data;
}

/*----------------------------------------------------------------------------*/

struct request {

    const char *username; // NULL: no USERNAME
    const char *key;      // NULL: no MESSAGE-INTEGRITY
    bool priority;
    uint32_t priority_value;
    bool controlling;
    bool controlled;
    uint64_t tiebreaker;
    bool use_candidate;
};

/*----------------------------------------------------------------------------*/

static size_t request_encode(uint8_t *buf, size_t size, const char *tid,
                             struct request r) {

    uint8_t *ptr = buf + 20;

    memset(buf, 0, size);

    if (!ov_stun_frame_set_request(buf, size) ||
        !ov_stun_frame_set_method(buf, size, STUN_BINDING) ||
        !ov_stun_frame_set_magic_cookie(buf, size) ||
        !ov_stun_frame_set_transaction_id(buf, size, (const uint8_t *)tid))
        return 0;

    if (r.controlling && !ov_stun_ice_controlling_encode(
                             ptr, size - (ptr - buf), &ptr, r.tiebreaker))
        return 0;

    if (r.controlled && !ov_stun_ice_controlled_encode(
                            ptr, size - (ptr - buf), &ptr, r.tiebreaker))
        return 0;

    if (r.use_candidate &&
        !ov_stun_ice_use_candidate_encode(ptr, size - (ptr - buf), &ptr))
        return 0;

    if (r.priority && !ov_stun_ice_priority_encode(ptr, size - (ptr - buf),
                                                   &ptr, r.priority_value))
        return 0;

    if (r.username &&
        !ov_stun_username_encode(ptr, size - (ptr - buf), &ptr,
                                 (const uint8_t *)r.username,
                                 strlen(r.username)))
        return 0;

    if (!ov_stun_frame_set_length(buf, size, (ptr - buf) - 20))
        return 0;

    if (r.key &&
        !ov_stun_add_message_integrity(buf, size, ptr, &ptr,
                                       (const uint8_t *)r.key, strlen(r.key)))
        return 0;

    if (!ov_stun_add_fingerprint(buf, size, ptr, &ptr))
        return 0;

    return ptr - buf;
}

/*----------------------------------------------------------------------------*/

static struct request request_of_peer(const struct fixture *f,
                                      char *username, size_t size) {

    /* What the peer of the fixture sends to the first stream, as the
     * controlled agent */

    snprintf(username, size, "%s:%s", f->stream->uuid, PEER_UFRAG);

    return (struct request){.username = username,
                            .key = f->stream->local.pass,
                            .priority = true,
                            .priority_value = 0x6e0001ff,
                            .controlled = true,
                            .tiebreaker = 1};
}

/*----------------------------------------------------------------------------*/

static size_t response_encode(uint8_t *buf, size_t size, const uint8_t *tid,
                              uint16_t error, const char *mapped_host,
                              uint16_t mapped_port, const char *key) {

    /* error 0: success. No address without mapped_host, no
     * MESSAGE-INTEGRITY without key. */

    uint8_t *ptr = buf + 20;

    memset(buf, 0, size);

    if (0 == error) {

        if (!ov_stun_frame_set_success_response(buf, size))
            return 0;

    } else if (!ov_stun_frame_set_error_response(buf, size)) {

        return 0;
    }

    if (!ov_stun_frame_set_method(buf, size, STUN_BINDING) ||
        !ov_stun_frame_set_magic_cookie(buf, size) ||
        !ov_stun_frame_set_transaction_id(buf, size, tid))
        return 0;

    if (0 != error &&
        !ov_stun_error_code_encode(ptr, size - (ptr - buf), &ptr, error,
                                   (const uint8_t *)"error", 5))
        return 0;

    if (mapped_host) {

        struct sockaddr_storage sa = {0};

        if (!ov_socket_fill_sockaddr_storage(&sa, g_family, mapped_host,
                                             mapped_port))
            return 0;

        if (!ov_stun_xor_mapped_address_encode(ptr, size - (ptr - buf), buf,
                                               &ptr, &sa))
            return 0;
    }

    if (!ov_stun_frame_set_length(buf, size, (ptr - buf) - 20))
        return 0;

    if (key &&
        !ov_stun_add_message_integrity(buf, size, ptr, &ptr,
                                       (const uint8_t *)key, strlen(key)))
        return 0;

    if (!ov_stun_add_fingerprint(buf, size, ptr, &ptr))
        return 0;

    return ptr - buf;
}

/*----------------------------------------------------------------------------*/

static bool process(ov_ice_base *base, const ov_socket_data *from,
                    uint8_t *buf, size_t len) {

    uint8_t *attr[ATTR] = {0};

    if (!ov_stun_frame_slice(buf, len, attr, ATTR))
        return false;

    return ov_ice_base_i_stun_process(base, from, buf, len, attr, ATTR);
}

/*----------------------------------------------------------------------------*/

static bool is_response_to(uint8_t *in, ssize_t n, const char *tid) {

    uint8_t *attr[ATTR] = {0};

    return (n >= 20) && ov_stun_frame_is_valid(in, n) &&
           ov_stun_frame_has_magic_cookie(in, n) &&
           (STUN_BINDING == ov_stun_frame_get_method(in, n)) &&
           (0 == memcmp(tid, ov_stun_frame_get_transaction_id(in, n), 12)) &&
           ov_stun_frame_slice(in, n, attr, ATTR) &&
           ov_stun_check_fingerprint(in, n, attr, ATTR, true);
}

/*----------------------------------------------------------------------------*/

static uint16_t error_of(uint8_t *in, ssize_t n, const char *tid) {

    /* The code of an error response to tid, 0 if it is something else */

    uint8_t *attr[ATTR] = {0};

    if (!is_response_to(in, n, tid) ||
        !ov_stun_frame_class_is_error_response(in, n))
        return 0;

    if (!ov_stun_frame_slice(in, n, attr, ATTR))
        return 0;

    uint8_t *code = ov_stun_attributes_get_type(attr, ATTR, STUN_ERROR_CODE);
    if (!code)
        return 0;

    return ov_stun_error_code_decode_code(code, n - (code - in));
}

/*----------------------------------------------------------------------------*/

static bool is_success_for(uint8_t *in, ssize_t n, const char *tid,
                           const char *pass, uint16_t mapped_port) {

    /* A success response to tid, signed with pass, which tells the sender
     * of the request its address */

    uint8_t *attr[ATTR] = {0};

    if (!is_response_to(in, n, tid) ||
        !ov_stun_frame_class_is_success_response(in, n))
        return false;

    if (!ov_stun_frame_slice(in, n, attr, ATTR))
        return false;

    if (!ov_stun_check_message_integrity(in, n, attr, ATTR, (uint8_t *)pass,
                                         strlen(pass), true))
        return false;

    uint8_t *xmap =
        ov_stun_attributes_get_type(attr, ATTR, STUN_XOR_MAPPED_ADDRESS);
    if (!xmap)
        return false;

    ov_socket_data mapped = {0};
    struct sockaddr_storage *sa = &mapped.sa;

    if (!ov_stun_xor_mapped_address_decode(xmap, n - (xmap - in), in, &sa))
        return false;

    mapped = ov_socket_data_from_sockaddr_storage(&mapped.sa);

    return (mapped_port == mapped.port) &&
           (0 == strcmp("127.0.0.1", mapped.host));
}

/*----------------------------------------------------------------------------*/

static bool connectivity_dummy(uint32_t id, void *data) {

    /* Stands for a check which is scheduled, never called */

    UNUSED(id);
    UNUSED(data);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool receive_both(int fd, uint8_t *response, ssize_t *response_len,
                         uint8_t *request, ssize_t *request_len) {

    /* A response and a request, in whatever order they were sent */

    *response_len = 0;
    *request_len = 0;

    for (size_t i = 0; i < 2; i++) {

        uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
        ssize_t n = receive(fd, in, sizeof(in), NULL);

        if (n < 20)
            return false;

        if (ov_stun_frame_class_is_request(in, n)) {
            memcpy(request, in, n);
            *request_len = n;
        } else {
            memcpy(response, in, n);
            *response_len = n;
        }
    }

    return (0 != *response_len) && (0 != *request_len);
}

/*----------------------------------------------------------------------------*/

static bool pair_waits_for_response(struct fixture *f, ov_ice_pair *pair) {

    /* As after a check was sent */

    ov_ice_transaction_drop(f->ice, pair);
    pair->state = OV_ICE_PAIR_PROGRESS;

    // sent with the role of the session
    return ov_ice_transaction_create(f->ice, pair->transaction_id, 13, pair) &&
           ov_ice_transaction_set_controlling(f->ice, pair->transaction_id,
                                              f->session->controlling);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_set_unique_remote_foundation(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    testrun(remote_candidate(f.stream, 1000, 1));

    /* For a candidate which is about to be added to the stream */

    ov_ice_candidate *a = ov_ice_candidate_create(f.stream);
    ov_ice_candidate *b = ov_ice_candidate_create(f.stream);
    testrun(a && b);

    testrun(set_unique_remote_foundation(a, f.stream));
    testrun(32 == strlen((char *)a->foundation));
    testrun(0 != memcmp(a->foundation, f.stream->candidates.remote->foundation,
                        32));
    testrun(ov_node_push((void **)&f.stream->candidates.remote, a));

    testrun(set_unique_remote_foundation(b, f.stream));
    testrun(32 == strlen((char *)b->foundation));
    testrun(0 != memcmp(a->foundation, b->foundation, 32));
    testrun(ov_node_push((void **)&f.stream->candidates.remote, b));

    testrun(3 == ov_node_count(f.stream->candidates.remote));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ice_base_auth_lookup(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_stun_ice_auth_credentials out = {0};
    size_t len = strlen(stream->uuid);

    testrun(!ice_base_auth_lookup(NULL, stream->uuid, len, &out));
    testrun(!ice_base_auth_lookup(stream, stream->uuid, len, NULL));

    // part of the ufrag, more than the ufrag, another one
    testrun(!ice_base_auth_lookup(stream, stream->uuid, len - 1, &out));
    testrun(!ice_base_auth_lookup(stream, stream->uuid, len + 1, &out));

    ov_ice_stream *second = ov_node_next(stream);
    testrun(strlen(second->uuid) == len);
    testrun(!ice_base_auth_lookup(stream, second->uuid, len, &out));
    testrun(NULL == out.local_pass);

    f.session->controlling = true;
    f.session->tiebreaker = 4711;

    testrun(ice_base_auth_lookup(stream, stream->uuid, len, &out));
    testrun(out.local_pass == stream->local.pass);
    testrun(out.controlling);
    testrun(4711 == out.tiebreaker);

    f.session->controlling = false;
    testrun(ice_base_auth_lookup(stream, stream->uuid, len, &out));
    testrun(!out.controlling);

    // a stream without ufrag matches nothing
    char first = stream->uuid[0];
    stream->uuid[0] = 0;
    testrun(!ice_base_auth_lookup(stream, "", 0, &out));
    stream->uuid[0] = first;

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ice_stun_unauth_allow(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_base *base = f.base;

    testrun(!ice_stun_unauth_allow(NULL, NULL));

    /* The first one fills the bucket */

    testrun(0 == base->stun_unauth_refill_usec);
    testrun(ice_stun_unauth_allow(base, NULL));
    testrun(0 != base->stun_unauth_refill_usec);
    testrun(ICE_STUN_UNAUTH_BURST - 1 == base->stun_unauth_tokens);

    /* Empty, and no time passed (the last refill is in the future): no
     * more */

    base->stun_unauth_refill_usec = UINT64_MAX;
    base->stun_unauth_tokens = 2;

    testrun(ice_stun_unauth_allow(base, NULL));
    testrun(ice_stun_unauth_allow(base, NULL));
    testrun(0 == base->stun_unauth_tokens);
    testrun(!ice_stun_unauth_allow(base, NULL));
    testrun(!ice_stun_unauth_allow(base, NULL));
    testrun(0 == base->stun_unauth_tokens);
    testrun(UINT64_MAX == base->stun_unauth_refill_usec);

    /* One token for each interval which passed, used at once */

    uint64_t now = ov_time_get_current_time_usecs();

    base->stun_unauth_refill_usec = now - 3 * ICE_STUN_UNAUTH_REFILL_USEC;
    base->stun_unauth_tokens = 0;

    testrun(ice_stun_unauth_allow(base, NULL));
    testrun(base->stun_unauth_tokens >= 2);
    testrun(base->stun_unauth_tokens < ICE_STUN_UNAUTH_BURST);
    testrun(base->stun_unauth_refill_usec >= now);

    /* Never more than the burst, however long nothing arrived */

    base->stun_unauth_refill_usec = 1;
    base->stun_unauth_tokens = 10;

    testrun(ice_stun_unauth_allow(base, NULL));
    testrun(ICE_STUN_UNAUTH_BURST - 1 == base->stun_unauth_tokens);

    /* One source gets ICE_STUN_UNAUTH_SOURCE_BURST of them, another one its
     * own (the slots of a secret hash; two may share one, rarely) */

    ov_socket_data one = {0}, other = {0};
    one.sa.ss_family = AF_INET;
    ((struct sockaddr_in *)&one.sa)->sin_addr.s_addr = inet_addr("192.0.2.1");
    other.sa.ss_family = AF_INET;
    ((struct sockaddr_in *)&other.sa)->sin_addr.s_addr = inet_addr("192.0.2.2");

    ov_ice *ice = base->stream->session->ice;
    if (stun_unauth_source_slot(ice, &one) == stun_unauth_source_slot(ice, &other))
        ((struct sockaddr_in *)&other.sa)->sin_addr.s_addr = inet_addr("192.0.2.3");

    base->stun_unauth_refill_usec = 0;
    ice->stun_unauth.last_refill_usec = 0;

    for (size_t i = 0; i < ICE_STUN_UNAUTH_SOURCE_BURST; i++)
        testrun(ice_stun_unauth_allow(base, &one));

    const uint32_t left = base->stun_unauth_tokens;
    testrun(!ice_stun_unauth_allow(base, &one));
    testrun(left == base->stun_unauth_tokens); // nothing taken of the others
    testrun(ice_stun_unauth_allow(base, &other));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_stun_process(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *attr[ATTR] = {0};

    size_t len = request_encode(buf, sizeof(buf), "abcdefghijkl", r);
    testrun(len > 20);
    testrun(ov_stun_frame_slice(buf, len, attr, ATTR));

    testrun(!ov_ice_base_i_stun_process(NULL, &from, buf, len, attr, ATTR));
    testrun(!ov_ice_base_i_stun_process(f.base, NULL, buf, len, attr, ATTR));
    testrun(!ov_ice_base_i_stun_process(f.base, &from, NULL, len, attr, ATTR));
    testrun(!ov_ice_base_i_stun_process(f.base, &from, buf, 0, attr, ATTR));
    testrun(!ov_ice_base_i_stun_process(f.base, &from, buf, len, NULL, ATTR));
    testrun(!ov_ice_base_i_stun_process(f.base, &from, buf, len, attr, 0));

    testrun(nothing_pending(peer));
    testrun(NULL == f.stream->candidates.remote);
    testrun(NULL == f.stream->pairs);

    /* Not a binding: not for this module */

    testrun(ov_stun_frame_set_method(buf, len, TURN_ALLOCATE));
    testrun(ov_ice_base_i_stun_process(f.base, &from, buf, len, attr, ATTR));
    testrun(nothing_pending(peer));
    testrun(NULL == f.stream->candidates.remote);

    /* An indication (the keepalive of a peer) is not answered, whatever
     * it contains */

    len = request_encode(buf, sizeof(buf), "abcdefghijkl", r);
    testrun(ov_stun_frame_set_indication(buf, len));
    testrun(ov_ice_base_i_stun_process(f.base, &from, buf, len, attr, ATTR));
    testrun(nothing_pending(peer));
    testrun(NULL == f.stream->candidates.remote);
    testrun(NULL == f.stream->pairs);

    /* The very same content as a request is answered */

    len = request_encode(buf, sizeof(buf), "abcdefghijkl", r);
    testrun(process(f.base, &from, buf, len));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "abcdefghijkl", f.stream->local.pass, port));

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_of_remote_candidate(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);

    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);
    testrun(OV_ICE_PAIR_FROZEN == pair->state);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = request_encode(buf, sizeof(buf), "request-0001", r);
    testrun(len > 20);

    checks_idle(&f);
    testrun(process(f.base, &from, buf, len));

    /* Answered from the socket the request arrived at, with the address
     * of the sender, signed with the password of the stream */

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint16_t source = 0;

    ssize_t n = receive(peer, in, sizeof(in), &source);
    testrun(is_success_for(in, n, "request-0001", stream->local.pass, port));
    testrun(source == f.base->local.data.port);

    /* No new candidate, no new pair: the request is of the pair which
     * was there. It triggered a check of that pair, which was sent as no
     * other check was scheduled. */

    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(1 == ov_node_count(stream->pairs));
    testrun(pair == stream->pairs);

    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(1 == pair->progress_count);
    testrun(0 == ov_list_count(stream->trigger));
    testrun(OV_TIMER_INVALID != f.session->timer.connectivity);
    testrun(!pair->nominated);
    testrun(NULL == stream->selected);
    testrun(OV_ICE_RUNNING == f.session->state);

    n = receive(peer, in, sizeof(in), &source);
    testrun(n > 20);
    testrun(source == f.base->local.data.port);
    testrun(ov_stun_frame_is_valid(in, n));
    testrun(ov_stun_frame_class_is_request(in, n));
    testrun(STUN_BINDING == ov_stun_frame_get_method(in, n));
    testrun(0 == memcmp(pair->transaction_id,
                        ov_stun_frame_get_transaction_id(in, n), 12));
    testrun(pair == ov_ice_transaction_peek(f.ice, pair->transaction_id));

    uint8_t *attr[ATTR] = {0};
    testrun(ov_stun_frame_slice(in, n, attr, ATTR));
    testrun(ov_stun_check_fingerprint(in, n, attr, ATTR, true));

    // the ufrag of the peer first
    uint8_t *name = NULL;
    size_t name_len = 0;
    uint8_t *a = ov_stun_attributes_get_type(attr, ATTR, STUN_USERNAME);
    testrun(a);
    testrun(ov_stun_username_decode(a, n - (a - in), &name, &name_len));

    char expect[OV_ICE_STUN_USER_MAX] = {0};
    snprintf(expect, sizeof(expect), "%s:%s", PEER_UFRAG, stream->uuid);
    testrun(strlen(expect) == name_len);
    testrun(0 == memcmp(expect, name, name_len));

    testrun(ov_stun_attributes_get_type(attr, ATTR, ICE_PRIORITY));
    testrun(ov_stun_attributes_get_type(attr, ATTR, ICE_CONTROLLING));
    testrun(!ov_stun_attributes_get_type(attr, ATTR, ICE_CONTROLLED));
    testrun(!ov_stun_attributes_get_type(attr, ATTR, ICE_USE_CANDIDATE));

    testrun(ov_stun_check_message_integrity(in, n, attr, ATTR,
                                            (uint8_t *)PEER_PASS,
                                            strlen(PEER_PASS), true));

    testrun(nothing_pending(peer));

    /* The next request while a check is scheduled: answered, and the
     * check of the pair waits in the queue of triggered checks - once */

    testrun(OV_TIMER_INVALID != f.session->timer.connectivity);

    for (size_t i = 0; i < 2; i++) {

        len = request_encode(buf, sizeof(buf), "request-0002", r);
        testrun(process(f.base, &from, buf, len));

        n = receive(peer, in, sizeof(in), NULL);
        testrun(
            is_success_for(in, n, "request-0002", stream->local.pass, port));
        testrun(nothing_pending(peer));

        testrun(OV_ICE_PAIR_WAITING == pair->state);
        testrun(1 == ov_list_count(stream->trigger));
        testrun(1 == ov_list_get_pos(stream->trigger, pair));
        testrun(1 == pair->progress_count);
    }

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_of_new_peer(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));
    r.priority_value = 0x6e00aabb;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = request_encode(buf, sizeof(buf), "request-0001", r);

    testrun(NULL == stream->candidates.remote);
    testrun(NULL == stream->pairs);

    checks_idle(&f);
    testrun(process(f.base, &from, buf, len));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0001", stream->local.pass, port));

    /* An address which is no candidate, with the credentials of the
     * stream: a peer reflexive candidate with the priority of the request
     * (RFC 8445 7.3.1.3), and a pair of it and the host candidate of the
     * socket */

    ov_ice_candidate *prflx = stream->candidates.remote;
    testrun(prflx);
    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(OV_ICE_PEER_REFLEXIVE == prflx->type);
    testrun(0x6e00aabb == prflx->priority);
    testrun(port == prflx->port);
    testrun(0 == strcmp("127.0.0.1", prflx->addr));
    testrun(1 == prflx->component_id);
    testrun(UDP == prflx->transport);
    testrun(32 == strlen((char *)prflx->foundation));

    ov_ice_pair *pair = stream->pairs;
    testrun(pair);
    testrun(1 == ov_node_count(stream->pairs));
    testrun(pair->local == f.host);
    testrun(pair->remote == prflx);

    // its check was triggered, and sent
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(1 == pair->progress_count);

    n = receive(peer, in, sizeof(in), NULL);
    testrun(n > 20);
    testrun(ov_stun_frame_class_is_request(in, n));
    testrun(0 == memcmp(pair->transaction_id,
                        ov_stun_frame_get_transaction_id(in, n), 12));

    /* Once more from there: the candidate is known by now */

    len = request_encode(buf, sizeof(buf), "request-0002", r);
    testrun(process(f.base, &from, buf, len));

    n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0002", stream->local.pass, port));
    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(1 == ov_node_count(stream->pairs));

    /* The requests of the second stream are not answered by the first
     * one with a candidate: they are not authenticated there */

    ov_ice_stream *second = ov_node_next(stream);
    testrun(NULL == second->candidates.remote);

    snprintf(username, sizeof(username), "%s:%s", second->uuid, PEER_UFRAG);
    r.key = second->local.pass;
    len = request_encode(buf, sizeof(buf), "request-0003", r);

    uint16_t other_port = 0;
    int other = test_socket(&other_port);
    ov_socket_data other_from = address("127.0.0.1", other_port);

    testrun(process(f.base, &other_from, buf, len));
    n = receive(other, in, sizeof(in), NULL);
    testrun(401 == error_of(in, n, "request-0003"));
    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(NULL == second->candidates.remote);

    // at its own base it is
    testrun(process(second->bases, &other_from, buf, len));
    n = receive(other, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0003", second->local.pass,
                           other_port));
    testrun(1 == ov_node_count(second->candidates.remote));
    testrun(other_port == second->candidates.remote->port);

    close(other);
    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_of_new_peer_limit(void) {

    /* No more remote candidates than OV_ICE_REMOTE_CANDIDATES_MAX: whoever
     * knows the credentials is not able to add candidates without end. No
     * pair, no answer. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    for (size_t i = 0; i < OV_ICE_REMOTE_CANDIDATES_MAX; i++)
        testrun(remote_candidate(stream, 1000 + i, 1));

    testrun(NULL == stream->pairs);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = request_encode(buf, sizeof(buf), "request-0001", r);

    testrun(process(f.base, &from, buf, len));

    testrun(nothing_pending(peer));
    testrun(OV_ICE_REMOTE_CANDIDATES_MAX ==
            ov_node_count(stream->candidates.remote));
    testrun(NULL == stream->pairs);

    /* With room for one more there is one */

    testrun(NULL == ov_ice_candidate_free(stream->candidates.remote));

    testrun(process(f.base, &from, buf, len));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0001", stream->local.pass, port));
    testrun(OV_ICE_REMOTE_CANDIDATES_MAX ==
            ov_node_count(stream->candidates.remote));
    testrun(1 == ov_node_count(stream->pairs));
    testrun(port == stream->pairs->remote->port);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_of_new_peer_replayed(void) {

    /* A Binding request is not protected against being sent again: a
     * captured one, sent again from OV_ICE_REMOTE_CANDIDATES_MAX addresses,
     * made as many peer reflexive candidates, and the stream took none any
     * more for as long as it lived: not for an address the peer moved to,
     * not for one signaled later. The oldest peer reflexive candidate none
     * of whose pairs was answered, is selected or has a DTLS association
     * which shows the peer makes room. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = 0;

    // (ports nobody listens at)
    for (uint16_t i = 0; i < OV_ICE_REMOTE_CANDIDATES_MAX; i++) {

        /* Reset per-second PRFLX rate counter to exercise candidate eviction */
        stream->prflx.count = 0;
        ov_socket_data bogus = address("127.0.0.1", (uint16_t)(101 + i));
        len = request_encode(buf, sizeof(buf), "request-0001", r);
        checks_idle(&f);
        testrun(process(f.base, &bogus, buf, len));
    }

    testrun(OV_ICE_REMOTE_CANDIDATES_MAX ==
            ov_node_count(stream->candidates.remote));

    ov_ice_pair *pairs[4] = {0};

    for (ov_ice_pair *p = stream->pairs; p; p = ov_node_next(p)) {

        testrun(OV_ICE_PEER_REFLEXIVE == p->remote->type);
        testrun(0 == p->success_count);

        if ((p->remote->port >= 101) && (p->remote->port <= 104))
            pairs[p->remote->port - 101] = p;
    }

    testrun(pairs[0] && pairs[1] && pairs[2] && pairs[3]);

    /* The oldest three: answered, with an association our cookie was
     * returned to, selected. The fourth has an association nobody returned
     * a cookie to (a DTLS 1.3 ClientHello without cookie, sent by anybody
     * from any address): it does not keep the candidate. */
    pairs[0]->success_count = 1;
    pairs[1]->dtls.ssl = SSL_new(ov_ice_get_dtls_ctx(f.ice));
    testrun(pairs[1]->dtls.ssl);
    testrun(ov_dtls_cookie_mark_returned(pairs[1]->dtls.ssl));
    stream->selected = pairs[2];
    pairs[3]->dtls.ssl = SSL_new(ov_ice_get_dtls_ctx(f.ice));
    testrun(pairs[3]->dtls.ssl);
    pairs[3]->dtls.type = OV_ICE_DTLS_PASSIVE;

    /* (by its port: the memory of the candidate gone may be reused) */
    const uint16_t gone = pairs[3]->remote->port;

    /* The peer sends from an address of its own: it gets its answer and a
     * candidate, the oldest one which may go made room */

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    len = request_encode(buf, sizeof(buf), "request-0002", r);
    checks_idle(&f);
    testrun(process(f.base, &from, buf, len));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0002", stream->local.pass, port));

    testrun(OV_ICE_REMOTE_CANDIDATES_MAX ==
            ov_node_count(stream->candidates.remote));

    bool found = false;
    for (ov_ice_candidate *c = stream->candidates.remote; c;
         c = ov_node_next(c)) {

        testrun(c->port != gone);
        if (port == c->port)
            found = true;
    }

    testrun(found);
    testrun(ov_node_is_included(stream->pairs, pairs[0]));
    testrun(ov_node_is_included(stream->pairs, pairs[1]));
    testrun(ov_node_is_included(stream->pairs, pairs[2]));
    testrun(pairs[2] == stream->selected);

    /* A candidate signaled now gets room as well */

    ov_ice_candidate *signaled = ov_ice_candidate_create(stream);
    testrun(signaled);
    signaled->type = OV_ICE_HOST;
    signaled->transport = UDP;
    signaled->component_id = 1;
    signaled->priority = 1;
    signaled->port = 99;
    strcpy(signaled->addr, "127.0.0.1");
    strcpy((char *)signaled->foundation, "signaled");

    testrun(ov_ice_stream_candidate(stream, signaled));
    signaled = ov_ice_candidate_free(signaled);

    found = false;
    for (ov_ice_candidate *c = stream->candidates.remote; c;
         c = ov_node_next(c))
        if (99 == c->port)
            found = true;

    testrun(found);
    testrun(OV_ICE_REMOTE_CANDIDATES_MAX ==
            ov_node_count(stream->candidates.remote));

    /* None left to go: the signaled ones, and the ones kept */

    for (ov_ice_candidate *c = stream->candidates.remote; c;
         c = ov_node_next(c)) {

        for (ov_ice_pair *p = stream->pairs; p; p = ov_node_next(p))
            if (p->remote == c)
                p->success_count++;
    }

    ov_socket_data last = address("127.0.0.1", 98);
    len = request_encode(buf, sizeof(buf), "request-0003", r);
    checks_idle(&f);
    testrun(process(f.base, &last, buf, len));
    testrun(OV_ICE_REMOTE_CANDIDATES_MAX ==
            ov_node_count(stream->candidates.remote));

    for (ov_ice_candidate *c = stream->candidates.remote; c;
         c = ov_node_next(c))
        testrun(98 != c->port);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_rejected(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    char unknown[OV_ICE_STUN_USER_MAX] = {0};
    char no_colon[OV_ICE_STUN_USER_MAX] = {0};
    char no_ufrag[OV_ICE_STUN_USER_MAX] = {0};

    const struct request good =
        request_of_peer(&f, username, sizeof(username));

    snprintf(unknown, sizeof(unknown), "x%s:%s", stream->uuid + 1, PEER_UFRAG);
    snprintf(no_colon, sizeof(no_colon), "%s", stream->uuid);
    snprintf(no_ufrag, sizeof(no_ufrag), ":%s", PEER_UFRAG);

    struct {

        const char *what;
        struct request request;
        uint16_t code;

    } cases[10] = {0};

    size_t count = 0;

    cases[count].what = "no MESSAGE-INTEGRITY";
    cases[count].request = good;
    cases[count].request.key = NULL;
    cases[count++].code = 400;

    cases[count].what = "MESSAGE-INTEGRITY of another password";
    cases[count].request = good;
    cases[count].request.key = PEER_PASS;
    cases[count++].code = 401;

    cases[count].what = "no PRIORITY";
    cases[count].request = good;
    cases[count].request.priority = false;
    cases[count++].code = 400;

    cases[count].what = "no USERNAME";
    cases[count].request = good;
    cases[count].request.username = NULL;
    cases[count++].code = 400;

    cases[count].what = "USERNAME of no stream";
    cases[count].request = good;
    cases[count].request.username = unknown;
    cases[count++].code = 401;

    cases[count].what = "USERNAME without colon";
    cases[count].request = good;
    cases[count].request.username = no_colon;
    cases[count++].code = 401;

    cases[count].what = "USERNAME without local ufrag";
    cases[count].request = good;
    cases[count].request.username = no_ufrag;
    cases[count++].code = 400;

    cases[count].what = "no role";
    cases[count].request = good;
    cases[count].request.controlled = false;
    cases[count++].code = 400;

    cases[count].what = "both roles";
    cases[count].request = good;
    cases[count].request.controlling = true;
    cases[count++].code = 400;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    for (size_t i = 0; i < count; i++) {

        size_t len =
            request_encode(buf, sizeof(buf), "request-0001", cases[i].request);
        testrun(len >= 20, "%s", cases[i].what);

        checks_idle(&f);

        // (each case of the same source: within the limit of one source)
        memset(&f.base->stream->session->ice->stun_unauth_source, 0,
               sizeof(f.base->stream->session->ice->stun_unauth_source));

        testrun(process(f.base, &from, buf, len), "%s", cases[i].what);

        uint16_t source = 0;
        ssize_t n = receive(peer, in, sizeof(in), &source);

        testrun(cases[i].code == error_of(in, n, "request-0001"), "%s",
                cases[i].what);
        testrun(source == f.base->local.data.port);
        testrun(nothing_pending(peer), "%s", cases[i].what);

        /* Nothing of the session is touched by what is not of the peer */

        testrun(1 == ov_node_count(stream->candidates.remote));
        testrun(1 == ov_node_count(stream->pairs));
        testrun(OV_ICE_PAIR_FROZEN == pair->state, "%s", cases[i].what);
        testrun(0 == pair->progress_count);
        testrun(0 == ov_list_count(stream->trigger));
        testrun(OV_TIMER_INVALID == f.session->timer.connectivity);
        testrun(f.session->controlling);
        testrun(OV_ICE_RUNNING == f.session->state);
    }

    /* A stream without password authenticates nobody */

    char pass[OV_ICE_STUN_PASS_MAX] = {0};
    strcpy(pass, stream->local.pass);
    stream->local.pass[0] = 0;

    // signed with what was the password
    struct request signed_before = good;
    signed_before.key = pass;

    size_t len =
        request_encode(buf, sizeof(buf), "request-0002", signed_before);
    testrun(len > 20);
    testrun(process(f.base, &from, buf, len));

    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(401 == error_of(in, n, "request-0002"));
    testrun(OV_ICE_PAIR_FROZEN == pair->state);

    strcpy(stream->local.pass, pass);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_role_conflict_of_denied_source(void) {

    /* A request with the credentials, of an address which gets no answer
     * (no candidate, deny_private_candidates): it changes no role */

    g_deny_private = true;
    struct fixture f;
    testrun(fixture_init(&f));
    g_deny_private = false;

    ov_ice_session *session = f.session;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));
    r.controlled = false;
    r.controlling = true;
    r.tiebreaker = 1001;

    session->controlling = true;
    session->tiebreaker = 1000;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = request_encode(buf, sizeof(buf), "request-0001", r);

    testrun(process(f.base, &from, buf, len));
    testrun(nothing_pending(peer));

    testrun(session->controlling);
    testrun(1000 == session->tiebreaker);
    testrun(NULL == f.stream->candidates.remote);

    close(peer);
    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_role_conflict(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_session *session = f.session;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    testrun(remote_candidate(stream, port, 1000));
    testrun(ov_ice_pair_create(stream, f.host, stream->candidates.remote));

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));
    r.controlled = false;
    r.controlling = true;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* Both control, our tiebreaker is at least the one of the peer: the
     * peer is to change (RFC 8445 7.3.1.1) */

    session->controlling = true;
    session->tiebreaker = 1000;

    uint64_t tiebreakers[] = {999, 1000};

    for (size_t i = 0; i < 2; i++) {

        r.tiebreaker = tiebreakers[i];
        size_t len = request_encode(buf, sizeof(buf), "request-0001", r);

        checks_idle(&f);
        testrun(process(f.base, &from, buf, len));

        ssize_t n = receive(peer, in, sizeof(in), NULL);
        testrun(ICE_ROLE_CONFLICT == error_of(in, n, "request-0001"));
        testrun(nothing_pending(peer));

        testrun(session->controlling);
        testrun(1000 == session->tiebreaker);
        testrun(OV_ICE_PAIR_FROZEN == stream->pairs->state);
        testrun(0 == ov_list_count(stream->trigger));
    }

    /* The tiebreaker of the peer is larger: we change, and answer */

    r.tiebreaker = 1001;
    size_t len = request_encode(buf, sizeof(buf), "request-0002", r);

    checks_idle(&f);
    testrun(process(f.base, &from, buf, len));

    /* The request is answered, and the checks started again, as
     * controlled agent */

    uint8_t check[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = 0;
    ssize_t c = 0;

    testrun(receive_both(peer, in, &n, check, &c));
    testrun(is_success_for(in, n, "request-0002", stream->local.pass, port));

    testrun(!session->controlling);
    testrun(session->tiebreaker <= 1001);
    testrun(OV_ICE_RUNNING == session->state);

    // the pairs were created anew, for the candidates which were there
    testrun(1 == ov_node_count(stream->pairs));
    testrun(stream->pairs->local == f.host);
    testrun(stream->pairs->remote == stream->candidates.remote);
    testrun(1 == ov_node_count(stream->candidates.remote));

    uint8_t *attr[ATTR] = {0};
    testrun(ov_stun_frame_slice(check, c, attr, ATTR));
    testrun(ov_stun_attributes_get_type(attr, ATTR, ICE_CONTROLLED));
    testrun(!ov_stun_attributes_get_type(attr, ATTR, ICE_CONTROLLING));

    testrun(drain(peer));

    /* Both are controlled, our tiebreaker is smaller than the one of the
     * peer: the peer is to change */

    r.controlling = false;
    r.controlled = true;

    session->controlling = false;
    session->tiebreaker = 1000;

    r.tiebreaker = 1001;
    len = request_encode(buf, sizeof(buf), "request-0003", r);

    testrun(process(f.base, &from, buf, len));

    n = receive(peer, in, sizeof(in), NULL);
    testrun(ICE_ROLE_CONFLICT == error_of(in, n, "request-0003"));
    testrun(nothing_pending(peer));
    testrun(!session->controlling);
    testrun(1000 == session->tiebreaker);

    /* Ours is at least the one of the peer: we control from now on */

    r.tiebreaker = 1000;
    len = request_encode(buf, sizeof(buf), "request-0004", r);

    checks_idle(&f);
    testrun(process(f.base, &from, buf, len));

    testrun(receive_both(peer, in, &n, check, &c));
    testrun(is_success_for(in, n, "request-0004", stream->local.pass, port));
    testrun(session->controlling);
    testrun(session->tiebreaker >= 1000);
    testrun(1 == ov_node_count(stream->pairs));

    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(check, c, attr, ATTR));
    testrun(ov_stun_attributes_get_type(attr, ATTR, ICE_CONTROLLING));

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_rate_limit(void) {

    /* What is not authenticated is answered with an error, but not
     * without limit: the socket is no amplifier for whoever writes a
     * source address into its packets. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request good = request_of_peer(&f, username, sizeof(username));
    struct request bad = good;
    bad.key = PEER_PASS;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    // the first one fills the bucket
    size_t len = request_encode(buf, sizeof(buf), "request-0001", bad);
    testrun(process(base, &from, buf, len));
    testrun(ICE_STUN_UNAUTH_BURST - 1 == base->stun_unauth_tokens);

    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(401 == error_of(in, n, "request-0001"));

    /* Two are left, and no time passes */

    base->stun_unauth_refill_usec = UINT64_MAX;
    base->stun_unauth_tokens = 2;

    for (size_t i = 0; i < 5; i++) {

        len = request_encode(buf, sizeof(buf), "request-0002", bad);
        testrun(process(base, &from, buf, len));
    }

    n = receive(peer, in, sizeof(in), NULL);
    testrun(401 == error_of(in, n, "request-0002"));
    n = receive(peer, in, sizeof(in), NULL);
    testrun(401 == error_of(in, n, "request-0002"));
    testrun(nothing_pending(peer));
    testrun(0 == base->stun_unauth_tokens);

    // malformed ones are counted the same way
    bad = good;
    bad.priority = false;
    len = request_encode(buf, sizeof(buf), "request-0003", bad);
    testrun(process(base, &from, buf, len));
    testrun(nothing_pending(peer));

    testrun(NULL == stream->candidates.remote);
    testrun(NULL == stream->pairs);

    /* The peer is answered nevertheless, and uses nothing up */

    len = request_encode(buf, sizeof(buf), "request-0004", good);
    testrun(process(base, &from, buf, len));

    n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0004", stream->local.pass, port));
    testrun(0 == base->stun_unauth_tokens);
    testrun(UINT64_MAX == base->stun_unauth_refill_usec);

    /* The limit is the one of the socket: the base of the other stream
     * has its own */

    ov_ice_stream *second = ov_node_next(stream);
    testrun(0 == second->bases->stun_unauth_refill_usec);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_use_candidate(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_session *session = f.session;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    uint16_t port2 = 0;
    int peer2 = test_socket(&port2);
    ov_socket_data from2 = address("127.0.0.1", port2);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    ov_ice_candidate *remote2 = remote_candidate(stream, port2, 2000);
    testrun(remote && remote2);

    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    ov_ice_pair *pair2 = ov_ice_pair_create(stream, f.host, remote2);
    testrun(pair && pair2);

    /* The peer controls and nominates */

    session->controlling = false;
    session->tiebreaker = 1000;

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));
    r.controlled = false;
    r.controlling = true;
    r.tiebreaker = 5;
    r.use_candidate = true;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* A pair whose check did not succeed so far: nominated, selected once
     * it does (RFC 8445 7.3.1.5) */

    size_t len = request_encode(buf, sizeof(buf), "request-0001", r);

    checks_idle(&f);
    testrun(process(f.base, &from, buf, len));

    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0001", stream->local.pass, port));

    testrun(pair->nominated);
    testrun(!pair2->nominated);
    testrun(NULL == stream->selected);
    testrun(OV_ICE_COMPLETED != stream->stun);
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(!session->controlling);

    // the triggered check, without USE-CANDIDATE: we do not nominate
    n = receive(peer, in, sizeof(in), NULL);
    testrun(n > 20);
    testrun(ov_stun_frame_class_is_request(in, n));

    uint8_t *attr[ATTR] = {0};
    testrun(ov_stun_frame_slice(in, n, attr, ATTR));
    testrun(ov_stun_attributes_get_type(attr, ATTR, ICE_CONTROLLED));
    testrun(!ov_stun_attributes_get_type(attr, ATTR, ICE_USE_CANDIDATE));

    /* A pair whose check succeeded: selected at once */

    pair2->state = OV_ICE_PAIR_SUCCESS;
    pair2->progress_count = 3;

    len = request_encode(buf, sizeof(buf), "request-0002", r);
    testrun(process(f.base, &from2, buf, len));

    n = receive(peer2, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0002", stream->local.pass, port2));

    testrun(pair2->nominated);
    testrun(pair2 == stream->selected);
    testrun(OV_ICE_COMPLETED == stream->stun);
    testrun(OV_ICE_PAIR_SUCCESS == pair2->state);

    // a request is no answer to our checks
    testrun(3 == pair2->progress_count);
    testrun(0 == ov_list_get_pos(stream->trigger, pair2));

    // DTLS is still to be done
    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_RUNNING == session->state);

    /* Without USE-CANDIDATE nothing is nominated */

    ov_ice_stream *second = ov_node_next(stream);
    ov_ice_candidate *host2 = ov_list_get(second->bases->candidates, 1);
    ov_ice_candidate *remote3 = remote_candidate(second, port, 1000);
    testrun(host2 && remote3);
    ov_ice_pair *pair3 = ov_ice_pair_create(second, host2, remote3);
    testrun(pair3);
    pair3->state = OV_ICE_PAIR_SUCCESS;

    snprintf(username, sizeof(username), "%s:%s", second->uuid, PEER_UFRAG);
    r.key = second->local.pass;
    r.use_candidate = false;

    len = request_encode(buf, sizeof(buf), "request-0003", r);
    testrun(process(second->bases, &from, buf, len));

    testrun(drain(peer));

    testrun(!pair3->nominated);
    testrun(NULL == second->selected);
    testrun(OV_ICE_PAIR_SUCCESS == pair3->state);

    close(peer);
    close(peer2);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_use_candidate_controlling(void) {

    /* USE-CANDIDATE is of the controlling agent. Whoever controls does
     * not have its pairs nominated by the peer. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);
    pair->state = OV_ICE_PAIR_SUCCESS;

    testrun(f.session->controlling);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));
    r.use_candidate = true;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t len = request_encode(buf, sizeof(buf), "request-0001", r);
    testrun(process(f.base, &from, buf, len));

    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0001", stream->local.pass, port));

    testrun(f.session->controlling);
    testrun(!pair->nominated);
    testrun(NULL == stream->selected);
    testrun(OV_ICE_COMPLETED != stream->stun);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_pair_states(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* A check is scheduled already in all of this: what is triggered
     * stays in the queue */

    checks_idle(&f);
    f.session->timer.connectivity =
        f.loop->timer.set(f.loop, 60 * 1000 * 1000, stream,
                          connectivity_dummy);
    testrun(OV_TIMER_INVALID != f.session->timer.connectivity);

    ov_ice_pair_state states[] = {OV_ICE_PAIR_FROZEN, OV_ICE_PAIR_WAITING,
                                  OV_ICE_PAIR_PROGRESS, OV_ICE_PAIR_FAILED};

    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {

        ov_list_clear(stream->trigger);
        pair->state = states[i];
        pair->progress_count = 7;

        size_t len = request_encode(buf, sizeof(buf), "request-0001", r);
        testrun(process(f.base, &from, buf, len));

        ssize_t n = receive(peer, in, sizeof(in), NULL);
        testrun(
            is_success_for(in, n, "request-0001", stream->local.pass, port));
        testrun(nothing_pending(peer));

        testrun(OV_ICE_PAIR_WAITING == pair->state);
        testrun(1 == ov_list_get_pos(stream->trigger, pair));
        testrun(1 == ov_list_count(stream->trigger));
        testrun(7 == pair->progress_count);
        testrun(OV_ICE_RUNNING == stream->state);
    }

    /* The peer is there: a stream which failed runs again */

    ov_list_clear(stream->trigger);
    pair->state = OV_ICE_PAIR_FAILED;
    stream->state = OV_ICE_FAILED;

    size_t len = request_encode(buf, sizeof(buf), "request-0002", r);
    testrun(process(f.base, &from, buf, len));

    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0002", stream->local.pass, port));

    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_RUNNING == f.session->state);
    testrun(OV_ICE_PAIR_WAITING == pair->state);
    testrun(0 == f.state.count);

    /* A pair which succeeded is not checked again because of a request,
     * which is no answer to our checks */

    ov_list_clear(stream->trigger);
    pair->state = OV_ICE_PAIR_SUCCESS;
    pair->progress_count = 7;

    len = request_encode(buf, sizeof(buf), "request-0003", r);
    testrun(process(f.base, &from, buf, len));

    n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0003", stream->local.pass, port));
    testrun(nothing_pending(peer));

    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(7 == pair->progress_count);
    testrun(0 == ov_list_count(stream->trigger));

    f.loop->timer.unset(f.loop, f.session->timer.connectivity, NULL);
    f.session->timer.connectivity = OV_TIMER_INVALID;

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_response_of_pair(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);
    ov_socket_data elsewhere = address("127.0.0.1", port + 1);
    ov_socket_data other_host = address("127.0.0.2", port);

    const char *host = base->local.data.host;
    uint16_t host_port = base->local.data.port;

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* A transaction nobody waits for */

    size_t len = response_encode(buf, sizeof(buf), (uint8_t *)"unknown-0001",
                                 0, host, host_port, PEER_PASS);
    testrun(len > 20);

    pair->state = OV_ICE_PAIR_PROGRESS;
    testrun(process(base, &from, buf, len));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 == pair->success_count);
    testrun(0 == ov_list_count(stream->valid));

    /* Not from where the request went to: ignored, and the response of
     * the peer is still waited for */

    testrun(pair_waits_for_response(&f, pair));

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0, host,
                          host_port, PEER_PASS);

    testrun(process(base, &elsewhere, buf, len));
    testrun(process(base, &other_host, buf, len));

    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 == pair->success_count);
    testrun(pair == ov_ice_transaction_peek(f.ice, pair->transaction_id));

    /* At the socket of another stream */

    ov_ice_stream *second = ov_node_next(stream);

    testrun(process(second->bases, &from, buf, len));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(pair == ov_ice_transaction_peek(f.ice, pair->transaction_id));

    /* Not signed, signed by somebody else: the same */

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0, host,
                          host_port, NULL);
    testrun(process(base, &from, buf, len));

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0, host,
                          host_port, stream->local.pass);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 == pair->success_count);
    testrun(0 == ov_list_count(stream->valid));
    testrun(pair == ov_ice_transaction_peek(f.ice, pair->transaction_id));

    /* The peer without password (no answer so far) signs nothing */

    stream->remote.pass[0] = 0;
    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0, host,
                          host_port, PEER_PASS);
    testrun(process(base, &from, buf, len));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(pair == ov_ice_transaction_peek(f.ice, pair->transaction_id));
    strcpy(stream->remote.pass, PEER_PASS);

    /* Of the peer, without XOR-MAPPED-ADDRESS: this was the answer, and
     * it is of no use */

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0, NULL, 0,
                          PEER_PASS);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 == pair->success_count);
    testrun(NULL == ov_ice_transaction_peek(f.ice, pair->transaction_id));

    /* The answer of the peer */

    ov_ice_candidate *remote2 = remote_candidate(stream, port + 1, 500);
    testrun(remote2);
    ov_ice_pair *frozen = ov_ice_pair_create(stream, f.host, remote2);
    testrun(frozen);
    testrun(OV_ICE_PAIR_FROZEN == frozen->state);

    testrun(pair_waits_for_response(&f, pair));
    pair->progress_count = 4;

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0, host,
                          host_port, PEER_PASS);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(1 == pair->success_count);
    testrun(0 == pair->progress_count);
    testrun(NULL == ov_ice_transaction_peek(f.ice, pair->transaction_id));

    testrun(1 == ov_list_count(stream->valid));
    testrun(1 == ov_list_get_pos(stream->valid, pair));

    // checked again, to count what succeeded
    testrun(0 != ov_list_get_pos(stream->trigger, pair));

    // the pairs of the foundation are of use now
    testrun(OV_ICE_PAIR_WAITING == frozen->state);

    // not nominated: not selected
    testrun(NULL == stream->selected);
    testrun(OV_ICE_COMPLETED != stream->stun);

    // nothing was added
    testrun(2 == ov_node_count(stream->pairs));
    testrun(1 == ov_node_count(stream->candidates.local));
    testrun(1 == ov_list_count(base->candidates));

    /* Again: in the valid list once, counted twice */

    testrun(pair_waits_for_response(&f, pair));
    pair->state = OV_ICE_PAIR_SUCCESS;

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0, host,
                          host_port, PEER_PASS);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(2 == pair->success_count);
    testrun(1 == ov_list_count(stream->valid));
    testrun(NULL == stream->selected);

    /* A nominated pair whose check succeeds is the selected one */

    testrun(pair_waits_for_response(&f, pair));
    pair->nominated = true;

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0, host,
                          host_port, PEER_PASS);
    testrun(process(base, &from, buf, len));

    testrun(3 == pair->success_count);
    testrun(pair == stream->selected);
    testrun(OV_ICE_COMPLETED == stream->stun);
    testrun(OV_ICE_RUNNING == f.session->state);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An IPv6 candidate is the address its packets come from, however the peer
 * spells it: each response was ignored but with the spelling of inet_ntop */
int test_response_of_ipv6_candidate(void) {

    const char *spelled[] = {"::1", "0:0:0:0:0:0:0:1", "::0001",
                             "0000:0000:0000:0000:0000:0000:0000:0001"};

    g_interface = "::1";
    g_family = AF_INET6;

    for (size_t i = 0; i < sizeof(spelled) / sizeof(spelled[0]); i++) {

        struct fixture f;

        if (!fixture_init(&f)) {
            testrun_log("no IPv6 loopback: not tested");
            fixture_clear(&f);
            break;
        }

        ov_ice_candidate c = {.type = OV_ICE_HOST,
                              .transport = UDP,
                              .component_id = 1,
                              .priority = 1000,
                              .port = 40000};
        strcpy(c.addr, spelled[i]);
        strcpy(c.raddr, spelled[i]);
        strcpy((char *)c.foundation, "1");

        testrun(ov_ice_stream_candidate(f.stream, &c));
        ov_ice_pair *pair = f.stream->pairs;
        testrun(pair && pair->remote);
        testrun(0 == strcmp("::1", pair->remote->addr));

        // another spelling is no other candidate
        for (size_t k = 0; k < sizeof(spelled) / sizeof(spelled[0]); k++) {
            strcpy(c.addr, spelled[k]);
            strcpy(c.raddr, spelled[k]);
            testrun(ov_ice_stream_candidate(f.stream, &c));
        }
        testrun(1 == ov_node_count(f.stream->candidates.remote));
        testrun(1 == ov_node_count(f.stream->pairs));

        uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
        ov_socket_data from = address("::1", 40000);

        testrun(pair_waits_for_response(&f, pair));
        size_t len = response_encode(
            buf, sizeof(buf), pair->transaction_id, 0, f.base->local.data.host,
            f.base->local.data.port, PEER_PASS);
        testrun(len > 20);
        testrun(process(f.base, &from, buf, len));
        testrun(1 == pair->success_count);
        testrun(NULL == ov_ice_transaction_peek(f.ice, pair->transaction_id));

        // the filter of private addresses sees them all
        g_deny_private = true;
        struct fixture denied;
        testrun(fixture_init(&denied));
        g_deny_private = false;
        strcpy(c.addr, spelled[i]);
        testrun(ov_ice_stream_candidate(denied.stream, &c));
        testrun(NULL == denied.stream->candidates.remote);
        testrun(fixture_clear(&denied));

        testrun(fixture_clear(&f));
    }

    g_interface = "127.0.0.1";
    g_family = AF_INET;
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_response_of_pair_peer_reflexive(void) {

    /* The peer saw the request from another address than the one of the
     * local candidate (a NAT in between): a local peer reflexive
     * candidate, and the pair which is valid is the one of it (RFC 8445
     * 7.2.5.3.1) */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);
    testrun(pair_waits_for_response(&f, pair));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t len = response_encode(buf, sizeof(buf), pair->transaction_id, 0,
                                 "192.0.2.1", 40404, PEER_PASS);
    testrun(len > 20);
    testrun(process(base, &from, buf, len));

    testrun(2 == ov_node_count(stream->candidates.local));
    testrun(2 == ov_list_count(base->candidates));

    ov_ice_candidate *prflx = NULL;

    for (ov_ice_candidate *c = stream->candidates.local; c;
         c = ov_node_next(c)) {

        if (OV_ICE_PEER_REFLEXIVE == c->type)
            prflx = c;
    }

    testrun(prflx);
    testrun(prflx != f.host);
    testrun(prflx->base == base);
    testrun(40404 == prflx->port);
    testrun(0 == strcmp("192.0.2.1", prflx->addr));
    testrun(base->local.data.port == prflx->rport);
    testrun(0 == strcmp(base->local.data.host, prflx->raddr));
    testrun(OV_ICE_GATHERING_SUCCESS == prflx->gathering);
    testrun(1 == prflx->component_id);
    testrun(0 != prflx->priority);
    testrun(0 != prflx->foundation[0]);
    testrun(0 != memcmp(prflx->foundation, f.host->foundation, 32));

    /* The new pair is the valid one. The one the check was sent for is
     * as it was, its transaction is done. */

    testrun(2 == ov_node_count(stream->pairs));

    ov_ice_pair *valid = ov_list_get(stream->valid, 1);
    testrun(valid);
    testrun(valid != pair);
    testrun(1 == ov_list_count(stream->valid));
    testrun(valid->local == prflx);
    testrun(valid->remote == remote);
    testrun(OV_ICE_PAIR_SUCCESS == valid->state);
    testrun(1 == valid->success_count);
    testrun(1 == ov_list_count(stream->trigger));
    testrun(1 == ov_list_get_pos(stream->trigger, valid));

    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 == pair->success_count);
    testrun(NULL == ov_ice_transaction_peek(f.ice, pair->transaction_id));

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_response_of_pair_relayed(void) {

    /* The peer saw a request sent by the TURN server from another address than
     * the one relayed (the server is behind a NAT): the pair checked is the
     * valid one, there is no candidate of our socket for that address */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);
    testrun(pair_waits_for_response(&f, pair));

    const ov_ice_candidate_type type = f.host->type;
    f.host->type = OV_ICE_RELAYED;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = response_encode(buf, sizeof(buf), pair->transaction_id, 0,
                                 "192.0.2.1", 40404, PEER_PASS);
    testrun(len > 20);

    // (as handed over by the data of the TURN server)
    uint8_t *attr[ATTR] = {0};
    testrun(ov_stun_frame_slice(buf, len, attr, ATTR));
    testrun(io_process_stun_pair_success_response(base, pair, &from, buf, len,
                                                  attr, ATTR));
    f.host->type = type;

    testrun(1 == ov_node_count(stream->candidates.local));
    testrun(1 == ov_node_count(stream->pairs));
    testrun(1 == ov_list_count(stream->valid));
    testrun(pair == ov_list_get(stream->valid, 1));
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(1 == pair->success_count);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_error_response_of_pair(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_session *session = f.session;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);
    ov_socket_data elsewhere = address("127.0.0.1", port + 1);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* Whoever is not the peer does not fail a pair: no signature, the
     * signature of somebody else, another source */

    testrun(pair_waits_for_response(&f, pair));
    pair->nominated = true;

    size_t len = response_encode(buf, sizeof(buf), pair->transaction_id, 400,
                                 NULL, 0, NULL);
    testrun(len > 20);
    testrun(process(base, &from, buf, len));

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 400, NULL, 0,
                          stream->local.pass);
    testrun(process(base, &from, buf, len));

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 400, NULL, 0,
                          PEER_PASS);
    testrun(process(base, &elsewhere, buf, len));

    len = response_encode(buf, sizeof(buf), pair->transaction_id,
                          ICE_ROLE_CONFLICT, NULL, 0, NULL);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(pair->nominated);
    testrun(session->controlling);
    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_RUNNING == session->state);
    testrun(pair == ov_ice_transaction_peek(f.ice, pair->transaction_id));
    testrun(0 == f.state.count);

    /* An error of the peer for a pair which is not nominated: the pair
     * failed, the stream has others */

    pair->nominated = false;

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 400, NULL, 0,
                          PEER_PASS);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(NULL == ov_ice_transaction_peek(f.ice, pair->transaction_id));
    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_RUNNING == session->state);
    testrun(0 == f.state.count);

    /* A signed response without ERROR-CODE says nothing */

    testrun(pair_waits_for_response(&f, pair));

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 400, NULL, 0,
                          PEER_PASS);

    // the type of the only attribute before MESSAGE-INTEGRITY: unknown
    testrun(STUN_ERROR_CODE == ((buf[20] << 8) | buf[21]));
    buf[20] = 0x7f;
    buf[21] = 0x00;

    // signed again
    uint8_t *ptr = buf + len - ov_stun_fingerprint_encoding_length() -
                   ov_stun_message_integrity_encoding_length();
    testrun(ov_stun_frame_set_length(buf, sizeof(buf), (ptr - buf) - 20));
    testrun(ov_stun_add_message_integrity(buf, sizeof(buf), ptr, &ptr,
                                          (uint8_t *)PEER_PASS,
                                          strlen(PEER_PASS)));
    testrun(ov_stun_add_fingerprint(buf, sizeof(buf), ptr, &ptr));
    testrun(len == (size_t)(ptr - buf));

    testrun(process(base, &from, buf, len));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(NULL == ov_ice_transaction_peek(f.ice, pair->transaction_id));

    /* The pair we nominated failed: so did the stream, and with it the
     * session, which is to be dropped */

    testrun(pair_waits_for_response(&f, pair));
    pair->nominated = true;
    testrun(session->controlling);

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 400, NULL, 0,
                          PEER_PASS);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(!pair->nominated);
    testrun(OV_ICE_FAILED == stream->state);
    testrun(OV_ICE_FAILED == session->state);
    testrun(session->drop_pending);
    testrun(1 == f.state.count);
    testrun(OV_ICE_FAILED == f.state.last);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_error_response_role_conflict(void) {

    /* 487 of the peer (RFC 8445 7.2.5.1): the role is changed, the
     * checks start again */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_session *session = f.session;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);
    testrun(pair_waits_for_response(&f, pair));

    testrun(session->controlling);
    uint64_t tiebreaker = session->tiebreaker;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t tid[13] = {0};
    memcpy(tid, pair->transaction_id, 12);

    size_t len = response_encode(buf, sizeof(buf), tid, ICE_ROLE_CONFLICT,
                                 NULL, 0, PEER_PASS);
    testrun(len > 20);

    checks_idle(&f);
    testrun(process(f.base, &from, buf, len));

    // (the pairs of the session are other ones from here on)
    pair = NULL;

    testrun(!session->controlling);
    testrun(session->tiebreaker <= tiebreaker);
    testrun(NULL == ov_ice_transaction_peek(f.ice, tid));
    testrun(OV_ICE_RUNNING == stream->state);
    testrun(OV_ICE_RUNNING == session->state);
    testrun(0 == f.state.count);

    testrun(1 == ov_node_count(stream->pairs));
    testrun(stream->pairs->local == f.host);
    testrun(stream->pairs->remote == remote);
    testrun(OV_ICE_PAIR_FAILED != stream->pairs->state);

    /* The check which is sent next is the one of a controlled agent */

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(n > 20);
    testrun(ov_stun_frame_class_is_request(in, n));

    uint8_t *attr[ATTR] = {0};
    testrun(ov_stun_frame_slice(in, n, attr, ATTR));
    testrun(ov_stun_attributes_get_type(attr, ATTR, ICE_CONTROLLED));
    testrun(!ov_stun_attributes_get_type(attr, ATTR, ICE_CONTROLLING));

    /* The 487 of a check sent before the switch, as controlling: the role
     * is the controlled one already, it is not switched back into the
     * conflict. The pair is checked again. */

    pair = stream->pairs;
    testrun(ov_ice_transaction_create(f.ice, tid, 13, pair));
    testrun(ov_ice_transaction_set_controlling(f.ice, tid, true));
    testrun(1 == ov_ice_transaction_controlling(f.ice, tid));

    len = response_encode(buf, sizeof(buf), tid, ICE_ROLE_CONFLICT, NULL, 0,
                          PEER_PASS);
    testrun(len > 20);

    checks_idle(&f);
    testrun(process(f.base, &from, buf, len));

    testrun(!session->controlling);
    testrun(pair == stream->pairs);
    testrun(NULL == ov_ice_transaction_peek(f.ice, tid));
    testrun(0 != ov_list_get_pos(stream->trigger, pair));
    testrun(OV_ICE_RUNNING == session->state);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_response_of_server(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int server = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);
    ov_socket_data elsewhere = address("127.0.0.1", port + 1);

    // a candidate of the peer which is known already
    ov_ice_candidate *remote = remote_candidate(stream, 40000, 1000);
    testrun(remote);

    ov_ice_candidate *c =
        server_candidate(base, OV_ICE_SERVER_REFLEXIVE, port);
    testrun(c);
    testrun(ov_ice_session_set_foundation(f.session, c));

    testrun(ov_ice_base_send_stun_binding_request(base, c));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = receive(server, in, sizeof(in), NULL);
    testrun(n >= 20);
    testrun(c == ov_ice_transaction_peek(f.ice, c->transaction_id));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* Not of the server: ignored, the answer of the server is still
     * waited for */

    size_t len = response_encode(buf, sizeof(buf), c->transaction_id, 0,
                                 "192.0.2.7", 50505, NULL);
    testrun(len > 20);

    testrun(process(base, &elsewhere, buf, len));

    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(0 == c->port);
    testrun(c == ov_ice_transaction_peek(f.ice, c->transaction_id));

    // at another socket
    ov_ice_stream *second = ov_node_next(stream);
    testrun(process(second->bases, &from, buf, len));
    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(c == ov_ice_transaction_peek(f.ice, c->transaction_id));

    /* Of the server, without an address: of no use */

    len = response_encode(buf, sizeof(buf), c->transaction_id, 0, NULL, 0,
                          NULL);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(0 == c->port);
    testrun(OV_TIMER_INVALID == c->server.timer.keepalive);
    testrun(NULL == ov_ice_transaction_peek(f.ice, c->transaction_id));
    testrun(NULL == stream->pairs);

    /* The address the server saw: the server reflexive candidate */

    testrun(ov_ice_base_send_stun_binding_request(base, c));
    n = receive(server, in, sizeof(in), NULL);
    testrun(n >= 20);

    len = response_encode(buf, sizeof(buf), c->transaction_id, 0, "192.0.2.7",
                          50505, NULL);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(50505 == c->port);
    testrun(0 == strcmp("192.0.2.7", c->addr));
    testrun(base->local.data.port == c->rport);
    testrun(0 == strcmp(base->local.data.host, c->raddr));
    testrun(NULL == ov_ice_transaction_peek(f.ice, c->transaction_id));

    // the binding at the server is kept alive
    uint32_t keepalive = c->server.timer.keepalive;
    testrun(OV_TIMER_INVALID != keepalive);

    // paired with what is known of the peer
    testrun(1 == ov_node_count(stream->pairs));
    testrun(stream->pairs->local == c);
    testrun(stream->pairs->remote == remote);
    testrun(OV_ICE_PAIR_FAILED != stream->pairs->state);

    /* The answer to a keepalive changes nothing */

    testrun(ov_ice_base_send_stun_binding_request(base, c));
    n = receive(server, in, sizeof(in), NULL);
    testrun(n >= 20);

    len = response_encode(buf, sizeof(buf), c->transaction_id, 0, "192.0.2.8",
                          50506, NULL);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(50505 == c->port);
    testrun(0 == strcmp("192.0.2.7", c->addr));
    testrun(keepalive == c->server.timer.keepalive);
    testrun(1 == ov_node_count(stream->pairs));
    testrun(NULL == ov_ice_transaction_peek(f.ice, c->transaction_id));

    /* A binding response is nothing a relayed candidate waits for */

    ov_ice_candidate *relayed = server_candidate(base, OV_ICE_RELAYED, port);
    testrun(relayed);
    testrun(ov_ice_transaction_create(f.ice, relayed->transaction_id, 13,
                                      relayed));

    len = response_encode(buf, sizeof(buf), relayed->transaction_id, 0,
                          "192.0.2.9", 50507, NULL);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_GATHERING == relayed->gathering);
    testrun(0 == relayed->port);
    testrun(0 == relayed->addr[0]);

    close(server);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_error_response_of_server(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int server = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);
    ov_socket_data elsewhere = address("127.0.0.1", port + 1);

    ov_ice_candidate *c =
        server_candidate(base, OV_ICE_SERVER_REFLEXIVE, port);
    testrun(c);

    testrun(ov_ice_base_send_stun_binding_request(base, c));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    testrun(20 <= receive(server, in, sizeof(in), NULL));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = response_encode(buf, sizeof(buf), c->transaction_id, 500,
                                 NULL, 0, NULL);
    testrun(len > 20);

    // not of the server
    testrun(process(base, &elsewhere, buf, len));
    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(c == ov_ice_transaction_peek(f.ice, c->transaction_id));

    // unknown transaction
    uint8_t tid[13] = "unknown-0001";
    len = response_encode(buf, sizeof(buf), tid, 500, NULL, 0, NULL);
    testrun(process(base, &from, buf, len));
    testrun(OV_ICE_GATHERING == c->gathering);

    /* The server does not serve: no candidate */

    len = response_encode(buf, sizeof(buf), c->transaction_id, 500, NULL, 0,
                          NULL);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_GATHERING_FAILED == c->gathering);
    testrun(NULL == ov_ice_transaction_peek(f.ice, c->transaction_id));
    testrun(OV_TIMER_INVALID == c->server.timer.keepalive);
    testrun(NULL == f.stream->pairs);

    close(server);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_send_keepalive_to_server(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int server = test_socket(&port);

    ov_ice_candidate *c =
        server_candidate(base, OV_ICE_SERVER_REFLEXIVE, port);
    testrun(c);
    c->gathering = OV_ICE_GATHERING_SUCCESS;

    testrun(!send_keepalive_to_server(0, NULL));
    testrun(!send_keepalive_to_server(0, base));
    testrun(nothing_pending(server));

    /* A binding request to the server, and the next one is scheduled:
     * with the interval of the candidate, or the default without one */

    uint64_t intervals[] = {0, 20 * 1000 * 1000};

    for (size_t i = 0; i < 2; i++) {

        c->server.limits.keepalive_time_usecs = intervals[i];
        c->server.timer.keepalive = OV_TIMER_INVALID;

        testrun(send_keepalive_to_server(0, c));

        uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
        uint16_t source = 0;
        ssize_t n = receive(server, in, sizeof(in), &source);

        testrun(n >= 20);
        testrun(source == base->local.data.port);
        testrun(ov_stun_frame_is_valid(in, n));
        testrun(ov_stun_frame_class_is_request(in, n));
        testrun(STUN_BINDING == ov_stun_frame_get_method(in, n));
        testrun(0 == memcmp(c->transaction_id,
                            ov_stun_frame_get_transaction_id(in, n), 12));
        testrun(nothing_pending(server));

        testrun(c == ov_ice_transaction_peek(f.ice, c->transaction_id));
        testrun(OV_TIMER_INVALID != c->server.timer.keepalive);

        // not sent by the test: unset, as the timer which fired is
        testrun(f.loop->timer.unset(f.loop, c->server.timer.keepalive, NULL));
        testrun(ov_ice_transaction_drop(f.ice, c));
    }

    /* A request which cannot be sent: the next one may be */

    c->server.timer.keepalive = OV_TIMER_INVALID;

    /* The timer could not be set (all of the loop are taken): set with the
     * next answer. There was no keepalive any more. */

    server_keepalive_ensure(c);
    uint32_t keepalive = c->server.timer.keepalive;
    testrun(OV_TIMER_INVALID != keepalive);
    server_keepalive_ensure(c);
    testrun(keepalive == c->server.timer.keepalive);
    testrun(f.loop->timer.unset(f.loop, keepalive, NULL));
    c->server.timer.keepalive = OV_TIMER_INVALID;

    ov_socket_data remote = {0};
    uint8_t answer[20] = {0};
    uint8_t *attr[1] = {NULL};
    testrun(io_process_stun_candidate_success_response(
        base, c, &remote, answer, sizeof(answer), attr, 1));
    testrun(OV_TIMER_INVALID != c->server.timer.keepalive);
    testrun(f.loop->timer.unset(f.loop, c->server.timer.keepalive, NULL));
    c->server.timer.keepalive = OV_TIMER_INVALID;

    strcpy(c->server.socket.host, "no address");

    testrun(!send_keepalive_to_server(0, c));
    testrun(OV_TIMER_INVALID != c->server.timer.keepalive);
    testrun(f.loop->timer.unset(f.loop, c->server.timer.keepalive, NULL));
    c->server.timer.keepalive = OV_TIMER_INVALID;
    testrun(NULL == ov_ice_transaction_peek(f.ice, c->transaction_id));
    testrun(nothing_pending(server));

    close(server);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_send_stun_binding_request(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_base *base = f.base;
    ov_ice_base *other = ((ov_ice_stream *)ov_node_next(f.stream))->bases;

    uint16_t port = 0;
    int server = test_socket(&port);

    ov_ice_candidate *c =
        server_candidate(base, OV_ICE_SERVER_REFLEXIVE, port);
    testrun(c);

    testrun(!ov_ice_base_send_stun_binding_request(NULL, NULL));
    testrun(!ov_ice_base_send_stun_binding_request(NULL, c));
    testrun(!ov_ice_base_send_stun_binding_request(base, NULL));
    testrun(!ov_ice_base_send_stun_binding_request(other, c));

    testrun(0 == c->transaction_id[0]);
    testrun(nothing_pending(server));

    /* A plain binding request (RFC 8489): a header, nothing the server
     * is to know of us */

    testrun(ov_ice_base_send_stun_binding_request(base, c));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint16_t source = 0;
    ssize_t n = receive(server, in, sizeof(in), &source);

    testrun(20 == n);
    testrun(source == base->local.data.port);
    testrun(ov_stun_frame_is_valid(in, n));
    testrun(ov_stun_frame_has_magic_cookie(in, n));
    testrun(ov_stun_frame_class_is_request(in, n));
    testrun(STUN_BINDING == ov_stun_frame_get_method(in, n));

    // an id which is usable as key: 12 bytes, none of them 0
    testrun(12 == strlen((char *)c->transaction_id));
    testrun(0 == memcmp(c->transaction_id,
                        ov_stun_frame_get_transaction_id(in, n), 12));
    testrun(c == ov_ice_transaction_peek(f.ice, c->transaction_id));

    /* Each request has its own transaction */

    uint8_t first[13] = {0};
    memcpy(first, c->transaction_id, 12);

    testrun(ov_ice_base_send_stun_binding_request(base, c));
    testrun(20 == receive(server, in, sizeof(in), NULL));
    testrun(0 != memcmp(first, c->transaction_id, 12));
    testrun(c == ov_ice_transaction_peek(f.ice, first));
    testrun(c == ov_ice_transaction_peek(f.ice, c->transaction_id));

    /* Nothing waits for what was not sent: a server of another IP
     * version than the socket */

    testrun(ov_ice_transaction_drop(f.ice, c));
    strcpy(c->server.socket.host, "::1");

    testrun(!ov_ice_base_send_stun_binding_request(base, c));
    testrun(NULL == ov_ice_transaction_peek(f.ice, c->transaction_id));
    testrun(nothing_pending(server));

    close(server);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_handlers_missing_input(void) {

    /* Each handler of a message refuses to work without one of its
     * arguments, and nothing is changed by that */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);

    ov_ice_candidate *c =
        server_candidate(base, OV_ICE_SERVER_REFLEXIVE, port);
    testrun(c);

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *attr[ATTR] = {0};

    /* (1) a request of the peer */

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));

    size_t len = request_encode(buf, sizeof(buf), "abcdefghijkl", r);
    testrun(len > 20);
    testrun(ov_stun_frame_slice(buf, len, attr, ATTR));

    testrun(!io_process_stun_request(NULL, &from, buf, len, attr, ATTR));
    testrun(!io_process_stun_request(base, NULL, buf, len, attr, ATTR));
    testrun(!io_process_stun_request(base, &from, NULL, len, attr, ATTR));
    testrun(!io_process_stun_request(base, &from, buf, 0, attr, ATTR));
    testrun(!io_process_stun_request(base, &from, buf, len, NULL, ATTR));
    testrun(!io_process_stun_request(base, &from, buf, len, attr, 0));

    testrun(nothing_pending(peer));
    testrun(OV_ICE_PAIR_FROZEN == pair->state);
    testrun(ov_list_is_empty(stream->trigger));

    /* (2) a success response for the pair */

    testrun(pair_waits_for_response(&f, pair));

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0,
                          base->local.data.host, base->local.data.port,
                          PEER_PASS);
    testrun(len > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, ATTR));

    testrun(!io_process_stun_success_response(NULL, &from, buf, len, attr,
                                              ATTR));
    testrun(!io_process_stun_success_response(base, NULL, buf, len, attr,
                                              ATTR));
    testrun(!io_process_stun_success_response(base, &from, NULL, len, attr,
                                              ATTR));
    testrun(!io_process_stun_success_response(base, &from, buf, 0, attr, ATTR));
    testrun(!io_process_stun_success_response(base, &from, buf, len, NULL,
                                              ATTR));
    testrun(!io_process_stun_success_response(base, &from, buf, len, attr, 0));

    testrun(!io_process_stun_pair_success_response(base, NULL, &from, buf, len,
                                                   attr, ATTR));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    /* (with a pair, the pair failed: its response cannot be processed) */

    testrun(!io_process_stun_pair_success_response(NULL, pair, &from, buf, len,
                                                   attr, ATTR));
    testrun(OV_ICE_PAIR_FAILED == pair->state);
    pair->state = OV_ICE_PAIR_PROGRESS;

    testrun(!io_process_stun_pair_success_response(base, pair, NULL, buf, len,
                                                   attr, ATTR));
    testrun(OV_ICE_PAIR_FAILED == pair->state);
    pair->state = OV_ICE_PAIR_PROGRESS;

    testrun(!io_process_stun_pair_success_response(base, pair, &from, NULL,
                                                   len, attr, ATTR));
    testrun(!io_process_stun_pair_success_response(base, pair, &from, buf, 0,
                                                   attr, ATTR));
    testrun(!io_process_stun_pair_success_response(base, pair, &from, buf, len,
                                                   NULL, ATTR));
    testrun(!io_process_stun_pair_success_response(base, pair, &from, buf, len,
                                                   attr, 0));

    // not a success, and still waited for
    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(0 == pair->success_count);
    testrun(ov_list_is_empty(stream->valid));
    testrun(pair == ov_ice_transaction_peek(f.ice, pair->transaction_id));

    /* (3) an error response for the pair */

    pair->state = OV_ICE_PAIR_PROGRESS;

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 400, NULL, 0,
                          PEER_PASS);
    testrun(len > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, ATTR));

    testrun(!io_process_stun_error_response(NULL, &from, buf, len, attr, ATTR));
    testrun(!io_process_stun_error_response(base, NULL, buf, len, attr, ATTR));
    testrun(!io_process_stun_error_response(base, &from, NULL, len, attr,
                                            ATTR));
    testrun(!io_process_stun_error_response(base, &from, buf, 0, attr, ATTR));
    testrun(!io_process_stun_error_response(base, &from, buf, len, NULL, ATTR));
    testrun(!io_process_stun_error_response(base, &from, buf, len, attr, 0));

    testrun(!io_process_stun_pair_error_response(NULL, pair, &from, buf, len,
                                                 attr, ATTR));
    testrun(!io_process_stun_pair_error_response(base, NULL, &from, buf, len,
                                                 attr, ATTR));
    testrun(!io_process_stun_pair_error_response(base, pair, NULL, buf, len,
                                                 attr, ATTR));
    testrun(!io_process_stun_pair_error_response(base, pair, &from, NULL, len,
                                                 attr, ATTR));
    testrun(!io_process_stun_pair_error_response(base, pair, &from, buf, 0,
                                                 attr, ATTR));
    testrun(!io_process_stun_pair_error_response(base, pair, &from, buf, len,
                                                 NULL, ATTR));
    testrun(!io_process_stun_pair_error_response(base, pair, &from, buf, len,
                                                 attr, 0));

    // not failed, and still waited for
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(pair == ov_ice_transaction_peek(f.ice, pair->transaction_id));
    testrun(OV_ICE_RUNNING == stream->state);

    /* (4) responses of a server for a candidate */

    len = response_encode(buf, sizeof(buf), (uint8_t *)"server-00001", 0,
                          "192.0.2.7", 50505, NULL);
    testrun(len > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, ATTR));

    testrun(!io_process_stun_candidate_success_response(NULL, c, &from, buf,
                                                        len, attr, ATTR));
    testrun(!io_process_stun_candidate_success_response(base, NULL, &from, buf,
                                                        len, attr, ATTR));
    testrun(!io_process_stun_candidate_success_response(base, c, NULL, buf, len,
                                                        attr, ATTR));
    testrun(!io_process_stun_candidate_success_response(base, c, &from, NULL,
                                                        len, attr, ATTR));
    testrun(!io_process_stun_candidate_success_response(base, c, &from, buf, 0,
                                                        attr, ATTR));
    testrun(!io_process_stun_candidate_success_response(base, c, &from, buf,
                                                        len, NULL, ATTR));
    testrun(!io_process_stun_candidate_success_response(base, c, &from, buf,
                                                        len, attr, 0));

    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(0 == c->port);
    testrun(0 == c->addr[0]);
    testrun(OV_TIMER_INVALID == c->server.timer.keepalive);

    testrun(!io_process_stun_candidate_error_response(NULL, c, &from, buf, len,
                                                      attr, ATTR));
    testrun(!io_process_stun_candidate_error_response(base, NULL, &from, buf,
                                                      len, attr, ATTR));
    testrun(!io_process_stun_candidate_error_response(base, c, NULL, buf, len,
                                                      attr, ATTR));
    testrun(!io_process_stun_candidate_error_response(base, c, &from, NULL,
                                                      len, attr, ATTR));
    testrun(!io_process_stun_candidate_error_response(base, c, &from, buf, 0,
                                                      attr, ATTR));
    testrun(!io_process_stun_candidate_error_response(base, c, &from, buf, len,
                                                      NULL, ATTR));
    testrun(!io_process_stun_candidate_error_response(base, c, &from, buf, len,
                                                      attr, 0));

    testrun(OV_ICE_GATHERING == c->gathering);

    /* With all of it: the candidate is gathered / failed */

    testrun(io_process_stun_candidate_error_response(base, c, &from, buf, len,
                                                     attr, ATTR));
    testrun(OV_ICE_GATHERING_FAILED == c->gathering);
    c->gathering = OV_ICE_GATHERING;

    testrun(io_process_stun_candidate_success_response(base, c, &from, buf, len,
                                                       attr, ATTR));
    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(50505 == c->port);
    testrun(0 == strcmp("192.0.2.7", c->addr));

    // an error behind the success changes nothing
    testrun(io_process_stun_candidate_error_response(base, c, &from, buf, len,
                                                     attr, ATTR));
    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);

    testrun(nothing_pending(peer));

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_response_of_server_unusable(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int server = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    ov_ice_candidate *c =
        server_candidate(base, OV_ICE_SERVER_REFLEXIVE, port);
    testrun(c);
    testrun(ov_ice_session_set_foundation(f.session, c));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* An address of a family which is none: not the address of the
     * candidate. That was the answer of the server. */

    testrun(ov_ice_base_send_stun_binding_request(base, c));
    testrun(20 <= receive(server, in, sizeof(in), NULL));

    size_t len = response_encode(buf, sizeof(buf), c->transaction_id, 0,
                                 "192.0.2.7", 50505, NULL);
    testrun(len > 20);

    // XOR-MAPPED-ADDRESS is the first attribute, its family the 2. byte
    testrun(STUN_XOR_MAPPED_ADDRESS == ((buf[20] << 8) | buf[21]));
    testrun(0x01 == buf[25]);
    buf[25] = 0x03;

    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(0 == c->port);
    testrun(0 == c->addr[0]);
    testrun(OV_TIMER_INVALID == c->server.timer.keepalive);
    testrun(NULL == ov_ice_transaction_peek(f.ice, c->transaction_id));

    /* A response for a relayed candidate is not a mapped address of it */

    c->type = OV_ICE_RELAYED;
    testrun(ov_ice_base_send_stun_binding_request(base, c));
    testrun(20 <= receive(server, in, sizeof(in), NULL));

    len = response_encode(buf, sizeof(buf), c->transaction_id, 0, "192.0.2.7",
                          50505, NULL);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_GATHERING == c->gathering);
    testrun(0 == c->port);
    testrun(0 == c->addr[0]);
    c->type = OV_ICE_SERVER_REFLEXIVE;

    /* The keepalive of a candidate is started once: a timer which is
     * there is kept */

    uint32_t timer = f.loop->timer.set(f.loop, 60 * 1000 * 1000, NULL,
                                       connectivity_dummy);
    testrun(OV_TIMER_INVALID != timer);
    c->server.timer.keepalive = timer;

    testrun(ov_ice_base_send_stun_binding_request(base, c));
    testrun(20 <= receive(server, in, sizeof(in), NULL));

    len = response_encode(buf, sizeof(buf), c->transaction_id, 0, "192.0.2.7",
                          50505, NULL);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_GATHERING_SUCCESS == c->gathering);
    testrun(50505 == c->port);
    testrun(0 == strcmp("192.0.2.7", c->addr));
    testrun(0 == strcmp(base->local.data.host, c->raddr));
    testrun(base->local.data.port == c->rport);
    testrun(timer == c->server.timer.keepalive);

    /* Gathered: another response changes nothing */

    testrun(ov_ice_base_send_stun_binding_request(base, c));
    testrun(20 <= receive(server, in, sizeof(in), NULL));

    len = response_encode(buf, sizeof(buf), c->transaction_id, 0, "192.0.2.9",
                          60606, NULL);
    testrun(process(base, &from, buf, len));

    testrun(50505 == c->port);
    testrun(0 == strcmp("192.0.2.7", c->addr));
    testrun(NULL == ov_ice_transaction_peek(f.ice, c->transaction_id));

    /* A server which cannot be an address of the socket: nothing is sent,
     * nothing is waited for */

    testrun(ov_ice_transaction_drop(f.ice, c));
    strcpy(c->server.socket.host, "256.1.1.1");
    testrun(!ov_ice_base_send_stun_binding_request(base, c));
    testrun(NULL == ov_ice_transaction_peek(f.ice, c->transaction_id));
    testrun(nothing_pending(server));

    close(server);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_error_response_of_pair_controlled(void) {

    /* The controlled agent does not nominate: an error for a pair the
     * peer nominated fails the pair, not the stream */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_session *session = f.session;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);

    session->controlling = false;

    testrun(pair_waits_for_response(&f, pair));
    pair->nominated = true;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = response_encode(buf, sizeof(buf), pair->transaction_id, 400,
                                 NULL, 0, PEER_PASS);
    testrun(len > 20);
    testrun(process(base, &from, buf, len));

    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(pair->nominated);
    testrun(!session->controlling);
    testrun(NULL == ov_ice_transaction_peek(f.ice, pair->transaction_id));
    testrun(OV_ICE_FAILED != stream->state);
    testrun(OV_ICE_FAILED != session->state);
    testrun(!session->drop_pending);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_process_with_debug(void) {

    /* The debug output of STUN changes nothing of what is done: a
     * request is answered, its pair is checked, the response and the
     * error of the peer are used */

    struct fixture f;
    testrun(fixture_init(&f));

    testrun(ov_ice_set_debug_stun(f.ice, true));
    testrun(ov_ice_debug_stun(f.ice));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);
    ov_socket_data elsewhere = address("127.0.0.1", port + 1);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* A request of an address which is no candidate so far */

    size_t len = request_encode(buf, sizeof(buf), "abcdefghijkl", r);
    testrun(len > 20);
    testrun(process(base, &from, buf, len));

    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "abcdefghijkl", stream->local.pass, port));

    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(OV_ICE_PEER_REFLEXIVE == stream->candidates.remote->type);
    testrun(port == stream->candidates.remote->port);
    testrun(r.priority_value == stream->candidates.remote->priority);

    ov_ice_pair *pair = stream->pairs;
    testrun(pair);
    testrun(pair->remote == stream->candidates.remote);

    testrun(drain(peer));

    /* Its response: not from the peer, of an unknown transaction, of the
     * peer */

    testrun(pair_waits_for_response(&f, pair));

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0,
                          base->local.data.host, base->local.data.port,
                          PEER_PASS);
    testrun(process(base, &elsewhere, buf, len));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    len = response_encode(buf, sizeof(buf), (uint8_t *)"unknown-0001", 0,
                          base->local.data.host, base->local.data.port,
                          PEER_PASS);
    testrun(process(base, &from, buf, len));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0,
                          base->local.data.host, base->local.data.port,
                          PEER_PASS);
    testrun(process(base, &from, buf, len));
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(1 == pair->success_count);
    testrun(0 != ov_list_get_pos(stream->valid, pair));
    testrun(NULL == ov_ice_transaction_peek(f.ice, pair->transaction_id));

    /* A response which says we are seen at another address: a peer
     * reflexive candidate of ours, with a pair of its own */

    size_t locals = ov_node_count(stream->candidates.local);

    testrun(pair_waits_for_response(&f, pair));
    len = response_encode(buf, sizeof(buf), pair->transaction_id, 0,
                          "192.0.2.33", 3333, PEER_PASS);
    testrun(process(base, &from, buf, len));

    testrun(locals + 1 == ov_node_count(stream->candidates.local));

    ov_ice_candidate *prflx = NULL;
    for (ov_ice_candidate *c = stream->candidates.local; c;
         c = ov_node_next(c))
        if (OV_ICE_PEER_REFLEXIVE == c->type)
            prflx = c;

    testrun(prflx);
    testrun(3333 == prflx->port);
    testrun(0 == strcmp("192.0.2.33", prflx->addr));
    testrun(base == prflx->base);

    /* An error response: not from the peer, of an unknown transaction,
     * of the peer */

    testrun(pair_waits_for_response(&f, pair));

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 400, NULL, 0,
                          PEER_PASS);
    testrun(process(base, &elsewhere, buf, len));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    len = response_encode(buf, sizeof(buf), (uint8_t *)"unknown-0001", 400,
                          NULL, 0, PEER_PASS);
    testrun(process(base, &from, buf, len));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    len = response_encode(buf, sizeof(buf), pair->transaction_id, 400, NULL, 0,
                          PEER_PASS);
    testrun(process(base, &from, buf, len));
    testrun(OV_ICE_PAIR_FAILED == pair->state);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_prflx_rate_limit_and_global_stun_bucket(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;
    ov_ice *ice = f.ice;

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));
    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* Per-second PRFLX limit: at most OV_ICE_PRFLX_PAIRS_PER_SECOND created */
    for (uint16_t i = 0; i < OV_ICE_PRFLX_PAIRS_PER_SECOND + 4; i++) {
        ov_socket_data bogus = address("127.0.0.1", (uint16_t)(2000 + i));
        size_t len = request_encode(buf, sizeof(buf), "request-prfx", r);
        checks_idle(&f);
        testrun(process(base, &bogus, buf, len));
    }

    testrun(OV_ICE_PRFLX_PAIRS_PER_SECOND ==
            ov_node_count(stream->candidates.remote));

    /* Global unauthenticated STUN bucket bounds responses across all bases */
    ov_ice_stream *second = ov_node_next(stream);
    testrun(second && second->bases);

    ice->stun_unauth.last_refill_usec = UINT64_MAX;
    ice->stun_unauth.tokens = 1;
    base->stun_unauth_refill_usec = UINT64_MAX;
    base->stun_unauth_tokens = 10;
    second->bases->stun_unauth_refill_usec = UINT64_MAX;
    second->bases->stun_unauth_tokens = 10;

    testrun(ice_stun_unauth_allow(base, NULL));
    testrun(0 == ice->stun_unauth.tokens);
    /* Second base is blocked even though its per-base bucket has tokens */
    testrun(!ice_stun_unauth_allow(second->bases, NULL));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The datagrams sent to fd so far, see nothing_pending */
static int count_pending(int fd) {

    static const char mark[] = "nothing was sent after this";

    struct sockaddr_in sa = {0};
    socklen_t len = sizeof(sa);

    if (0 != getsockname(fd, (struct sockaddr *)&sa, &len))
        return -1;

    int out = socket(AF_INET, SOCK_DGRAM, 0);
    if (out < 0)
        return -1;

    ssize_t n = sendto(out, mark, sizeof(mark), 0, (struct sockaddr *)&sa,
                       sizeof(sa));
    close(out);

    if (n != (ssize_t)sizeof(mark))
        return -1;

    char in[OV_UDP_PAYLOAD_OCTETS] = {0};

    for (int count = 0; count < 10000; count++) {

        n = recv(fd, in, sizeof(in), 0);
        if (n <= 0)
            return -1;

        if ((n == (ssize_t)sizeof(mark)) && (0 == memcmp(mark, in, n)))
            return count;
    }

    return -1;
}

/*----------------------------------------------------------------------------*/

int test_request_role_conflict_of_denied_source_not_answered(void) {

    /* A request with the credentials which ends in a 487 Role Conflict, of
     * an address deny_private_candidates refuses: no answer (the source may
     * be spoofed, the request a captured one sent again), also not while
     * the unauthenticated buckets are empty. */

    g_deny_private = true;
    struct fixture f;
    testrun(fixture_init(&f));
    g_deny_private = false;

    ov_ice_session *session = f.session;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));
    r.controlled = false;
    r.controlling = true;
    r.tiebreaker = 999;

    // both controlling, ours is larger: 487 to an allowed source
    session->controlling = true;
    session->tiebreaker = 1000;

    f.base->stun_unauth_refill_usec = UINT64_MAX;
    f.base->stun_unauth_tokens = 0;
    f.ice->stun_unauth.last_refill_usec = UINT64_MAX;
    f.ice->stun_unauth.tokens = 0;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    for (int i = 0; i < 20; i++) {

        char tid[13] = {0};
        snprintf(tid, sizeof(tid), "req-%08d", i);
        size_t len = request_encode(buf, sizeof(buf), tid, r);
        testrun(process(f.base, &from, buf, len));
    }

    testrun(0 == count_pending(peer));
    testrun(session->controlling);
    testrun(1000 == session->tiebreaker);

    close(peer);
    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_role_conflict_limited_per_source(void) {

    /* 487 Role Conflict is sent to an allowed source within the limit of
     * the source address only: a captured request sent again with the
     * address of a victim gets no more answers than an unauthenticated
     * one. The empty buckets of the base and of the instance (whoever
     * floods them) do not keep the 487 from the peer. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_session *session = f.session;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));
    r.controlled = false;
    r.controlling = true;
    r.tiebreaker = 999;

    session->controlling = true;
    session->tiebreaker = 1000;

    f.base->stun_unauth_refill_usec = UINT64_MAX;
    f.base->stun_unauth_tokens = 0;
    f.ice->stun_unauth.last_refill_usec = UINT64_MAX;
    f.ice->stun_unauth.tokens = 0;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    for (int i = 0; i < 50; i++) {

        char tid[13] = {0};
        snprintf(tid, sizeof(tid), "req-%08d", i);
        size_t len = request_encode(buf, sizeof(buf), tid, r);
        testrun(process(f.base, &from, buf, len));
    }

    int got = count_pending(peer);

    // the burst of the source, and what was refilled meanwhile
    testrun(got >= 1);
    testrun(got <= (int)ICE_STUN_UNAUTH_SOURCE_BURST + 2);
    testrun(session->controlling);
    testrun(1000 == session->tiebreaker);

    close(peer);
    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_request_of_new_peer_replayed_from_other_hosts(void) {

    /* A captured request, sent again from OV_ICE_PRFLX_PAIRS_PER_SECOND
     * (spoofed) addresses of other hosts at the start of a second, used up
     * the bound of peer reflexive pairs of the stream: the address the peer
     * moved to (a new port of its NAT) got no pair and no answer. A host the
     * peer was seen at has a bound of its own. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;

    char username[OV_ICE_STUN_USER_MAX] = {0};
    struct request r = request_of_peer(&f, username, sizeof(username));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = 0;

    // the peer at 127.0.0.1, its check answered
    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data seen = address("127.0.0.1", port);

    len = request_encode(buf, sizeof(buf), "request-0001", r);
    checks_idle(&f);
    testrun(process(f.base, &seen, buf, len));
    testrun(1 == ov_node_count(stream->pairs));
    stream->pairs->success_count = 1;
    testrun(drain(peer));
    close(peer);

    // replayed from other hosts (ports nobody listens at)
    stream->prflx.count = 0;
    stream->prflx.known = 0;
    uint64_t second = stream->prflx.second;

    for (uint16_t i = 0; i < OV_ICE_PRFLX_PAIRS_PER_SECOND; i++) {

        char host[OV_HOST_NAME_MAX] = {0};
        snprintf(host, sizeof(host), "127.0.0.%u", (unsigned)(2 + i));
        ov_socket_data bogus = address(host, (uint16_t)(3000 + i));
        len = request_encode(buf, sizeof(buf), "request-0001", r);
        checks_idle(&f);
        testrun(process(f.base, &bogus, buf, len));
    }

    size_t pairs = ov_node_count(stream->pairs);

    if (second == stream->prflx.second) {

        // one more of another host: none
        testrun(OV_ICE_PRFLX_PAIRS_PER_SECOND == stream->prflx.count);
        ov_socket_data other = address("127.0.0.100", 4000);
        len = request_encode(buf, sizeof(buf), "request-0001", r);
        checks_idle(&f);
        testrun(process(f.base, &other, buf, len));
        if (second == stream->prflx.second)
            testrun(pairs == ov_node_count(stream->pairs));
    }

    // the new port of the peer at its host: answered, with a pair
    peer = test_socket(&port);
    ov_socket_data moved = address("127.0.0.1", port);
    len = request_encode(buf, sizeof(buf), "genuine-0001", r);
    checks_idle(&f);
    testrun(process(f.base, &moved, buf, len));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "genuine-0001", stream->local.pass, port));

    bool found = false;
    for (ov_ice_pair *p = stream->pairs; p; p = ov_node_next(p)) {
        if ((port == p->remote->port) &&
            (0 == strcmp("127.0.0.1", p->remote->addr)))
            found = true;
    }
    testrun(found);

    close(peer);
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
    testrun_test(test_set_unique_remote_foundation);
    testrun_test(test_ice_base_auth_lookup);
    testrun_test(test_ice_stun_unauth_allow);
    testrun_test(test_ov_ice_base_i_stun_process);
    testrun_test(test_request_of_remote_candidate);
    testrun_test(test_request_of_new_peer);
    testrun_test(test_request_of_new_peer_limit);
    testrun_test(test_request_of_new_peer_replayed);
    testrun_test(test_request_rejected);
    testrun_test(test_request_role_conflict);
    testrun_test(test_request_role_conflict_of_denied_source);
    testrun_test(test_request_role_conflict_of_denied_source_not_answered);
    testrun_test(test_request_role_conflict_limited_per_source);
    testrun_test(test_request_of_new_peer_replayed_from_other_hosts);
    testrun_test(test_request_rate_limit);
    testrun_test(test_request_use_candidate);
    testrun_test(test_request_use_candidate_controlling);
    testrun_test(test_request_pair_states);
    testrun_test(test_response_of_pair);
    testrun_test(test_response_of_ipv6_candidate);
    testrun_test(test_response_of_pair_peer_reflexive);
    testrun_test(test_response_of_pair_relayed);
    testrun_test(test_error_response_of_pair);
    testrun_test(test_error_response_role_conflict);
    testrun_test(test_response_of_server);
    testrun_test(test_error_response_of_server);
    testrun_test(test_send_keepalive_to_server);
    testrun_test(test_ov_ice_base_send_stun_binding_request);
    testrun_test(test_handlers_missing_input);
    testrun_test(test_response_of_server_unusable);
    testrun_test(test_error_response_of_pair_controlled);
    testrun_test(test_process_with_debug);
    testrun_test(test_prflx_rate_limit_and_global_stun_bucket);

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
