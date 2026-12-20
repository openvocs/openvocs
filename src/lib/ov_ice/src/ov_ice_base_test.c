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
        @file           ov_ice_base_test.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "ov_ice_base_internal.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <ov_test/testrun.h>
#include <sys/ioctl.h>

#include "../include/ov_ice.h"
#include <ov_sdp/ov_sdp.h>

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* declared by string.h with _GNU_SOURCE only, which the build does not set */
void *memmem(const void *haystack, size_t haystack_length, const void *needle,
             size_t needle_length);
#endif

static const char *OFFER = "v=0\r\n"
                           "o=- 1 1 IN IP4 0.0.0.0\r\n"
                           "s=-\r\n"
                           "t=0 0\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n";

/*----------------------------------------------------------------------------*/

struct fixture {

    ov_event_loop *loop;
    ov_ice *ice;
    ov_ice_session *session;
};

/*----------------------------------------------------------------------------*/

static bool fixture_init(struct fixture *f) {

    /* An ICE core with one interface, and a session of two streams */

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

    return (f->session && f->session->streams &&
            (2 == ov_node_count(f->session->streams)));
}

/*----------------------------------------------------------------------------*/

static bool fixture_clear(struct fixture *f) {

    f->session = ov_ice_session_free(f->session);
    f->ice = ov_ice_free(f->ice);
    f->loop = ov_event_loop_free(f->loop);
    return (NULL == f->ice) && (NULL == f->loop);
}

/*----------------------------------------------------------------------------*/

__attribute__((unused)) static ov_ice_candidate *
remote_candidate(ov_ice_stream *stream, uint16_t port, uint32_t priority) {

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

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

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

int test_ov_ice_base_create(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;

    uint16_t port = 0;
    int fd = test_socket(&port);

    testrun(NULL == ov_ice_base_create(NULL, fd));
    testrun(NULL == ov_ice_base_create(stream, -1));

    // still the socket of the caller
    testrun(0 == fcntl(fd, F_GETFD));

    ov_ice_base *base = ov_ice_base_create(stream, fd);
    testrun(base);
    testrun(ov_ice_base_cast(base));
    testrun(NULL == ov_ice_base_cast(stream));
    testrun(NULL == ov_ice_base_cast(NULL));

    testrun(fd == base->socket);
    testrun(stream == base->stream);
    testrun(port == base->local.data.port);
    testrun(0 == strcmp("127.0.0.1", base->local.data.host));
    testrun(2 == ov_node_count(stream->bases));
    testrun(NULL == base->relay);

    /* A host candidate for the socket, of the base and of the stream */

    testrun(1 == ov_list_count(base->candidates));
    ov_ice_candidate *host = ov_list_get(base->candidates, 1);
    testrun(host);
    testrun(OV_ICE_HOST == host->type);
    testrun(port == host->port);
    testrun(host->base == base);
    testrun(OV_ICE_GATHERING_SUCCESS == host->gathering);
    testrun(0 != host->priority);
    testrun(0 != host->foundation[0]);
    testrun(2 == ov_node_count(stream->candidates.local));

    /* What arrives at the socket is read by the base */

    uint16_t my = 0;
    int peer = test_socket(&my);

    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(port)};
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    testrun(4 ==
            sendto(peer, "junk", 4, 0, (struct sockaddr *)&to, sizeof(to)));
    f.loop->run(f.loop, 20 * 1000);

    int pending = -1;
    testrun(0 == ioctl(fd, FIONREAD, &pending));
    testrun(0 == pending);

    /* Freed with its socket and its candidates, and with the pairs of
     * them. (The socket had stayed open, and in the loop.) */

    ov_ice_candidate c = {.type = OV_ICE_HOST,
                          .transport = UDP,
                          .component_id = 1,
                          .priority = 1000,
                          .port = my};
    strcpy(c.addr, "127.0.0.1");
    strcpy((char *)c.foundation, "1");

    testrun(ov_ice_stream_candidate(stream, &c));
    testrun(2 == ov_node_count(stream->pairs));

    testrun(NULL == ov_ice_base_free(base));
    testrun(-1 == fcntl(fd, F_GETFD));
    testrun(1 == ov_node_count(stream->bases));
    testrun(1 == ov_node_count(stream->candidates.local));
    testrun(1 == ov_node_count(stream->pairs));
    testrun(stream->pairs->local->base == stream->bases);

    testrun(stream == ov_ice_base_free(stream));

    close(peer);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_send_stun_binding_request(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_base *base = stream->bases;

    uint16_t port = 0;
    int server = test_socket(&port);

    ov_ice_candidate *c = server_candidate(base, OV_ICE_SERVER_REFLEXIVE, port);
    testrun(c);

    testrun(!ov_ice_base_send_stun_binding_request(NULL, c));
    testrun(!ov_ice_base_send_stun_binding_request(base, NULL));

    // a candidate of another base
    ov_ice_stream *second = ov_node_next(stream);
    testrun(!ov_ice_base_send_stun_binding_request(second->bases, c));
    testrun(NULL == ov_ice_transaction_get(f.ice, c->transaction_id));

    testrun(ov_ice_base_send_stun_binding_request(base, c));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    struct sockaddr_in from = {0};
    socklen_t len = sizeof(from);

    ssize_t n =
        recvfrom(server, in, sizeof(in), 0, (struct sockaddr *)&from, &len);

    testrun(n >= 20);
    testrun(ov_stun_frame_is_valid(in, n));
    testrun(ov_stun_frame_class_is_request(in, n));
    testrun(STUN_BINDING == ov_stun_frame_get_method(in, n));
    testrun(base->local.data.port == ntohs(from.sin_port));
    testrun(0 == memcmp(c->transaction_id,
                        ov_stun_frame_get_transaction_id(in, n), 12));

    // the candidate waits for the answer
    testrun(c == ov_ice_transaction_get(f.ice, c->transaction_id));

    /* A server which is no address: no request, and nothing waits */

    ov_ice_transaction_drop(f.ice, c);
    strcpy(c->server.socket.host, "no address");

    testrun(!ov_ice_base_send_stun_binding_request(base, c));
    testrun(NULL == ov_ice_transaction_get(f.ice, c->transaction_id));

    close(server);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t challenge(uint8_t *out, size_t size, const char *realm,
                        size_t realm_len, const char *nonce, size_t nonce_len) {

    uint8_t *ptr = out + 20;
    uint8_t tid[13] = "abcdefghijkl";

    memset(out, 0, size);
    ov_stun_frame_set_error_response(out, size);
    ov_stun_frame_set_method(out, size, TURN_ALLOCATE);
    ov_stun_frame_set_magic_cookie(out, size);
    ov_stun_frame_set_transaction_id(out, size, tid);

    ov_stun_error_code_encode(ptr, size - (ptr - out), &ptr, 401,
                              (uint8_t *)"unauthorized", 12);

    if (realm)
        ov_stun_realm_encode(ptr, size - (ptr - out), &ptr, (uint8_t *)realm,
                             realm_len);

    if (nonce)
        ov_stun_nonce_encode(ptr, size - (ptr - out), &ptr, (uint8_t *)nonce,
                             nonce_len);

    ov_stun_frame_set_length(out, size, (ptr - out) - 20);
    return ptr - out;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_turn_challenge(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_base *base = f.session->streams->bases;

    uint16_t port = 0;
    int server = test_socket(&port);

    ov_ice_candidate *c = server_candidate(base, OV_ICE_RELAYED, port);
    testrun(c);

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *attr[20] = {0};

    size_t len = challenge(buf, sizeof(buf), "realm", 5, "nonce1", 6);
    testrun(ov_stun_frame_slice(buf, len, attr, 20));

    testrun(!ov_ice_base_turn_challenge(NULL, buf, len, attr, 20));
    testrun(!ov_ice_base_turn_challenge(c, NULL, len, attr, 20));
    testrun(!ov_ice_base_turn_challenge(c, buf, len, NULL, 20));
    testrun(!c->turn.key_valid);

    testrun(ov_ice_base_turn_challenge(c, buf, len, attr, 20));
    testrun(c->turn.key_valid);
    testrun(0 == strcmp("realm", c->turn.realm));
    testrun(0 == strcmp("nonce1", c->turn.nonce));

    /* key = MD5("user:realm:secret") (RFC 5389 15.4) */

    const uint8_t expect[16] = {0};
    unsigned char md[EVP_MAX_MD_SIZE] = {0};
    unsigned int md_len = 0;

    testrun(1 ==
            EVP_Digest("user:realm:secret", 17, md, &md_len, EVP_md5(), NULL));
    testrun(16 == md_len);
    testrun(0 == memcmp(md, c->turn.key, 16));
    testrun(0 != memcmp(expect, c->turn.key, 16));

    /* Another realm: another key. Another nonce: the same one. */

    len = challenge(buf, sizeof(buf), "realm", 5, "nonce2", 6);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, 20));
    testrun(ov_ice_base_turn_challenge(c, buf, len, attr, 20));
    testrun(0 == strcmp("nonce2", c->turn.nonce));
    testrun(0 == memcmp(md, c->turn.key, 16));

    len = challenge(buf, sizeof(buf), "other", 5, "nonce2", 6);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, 20));
    testrun(ov_ice_base_turn_challenge(c, buf, len, attr, 20));
    testrun(0 == strcmp("other", c->turn.realm));
    testrun(0 != memcmp(md, c->turn.key, 16));

    /* What is no challenge leaves no key: realm or nonce missing, empty
     * or with a 0 within (they are used as strings) */

    struct {
        const char *realm;
        size_t realm_len;
        const char *nonce;
        size_t nonce_len;
    } bad[] = {{NULL, 0, "nonce", 5},
               {"realm", 5, NULL, 0},
               {"re\0lm", 5, "nonce", 5},
               {"realm", 5, "no\0ce", 5}};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        testrun(ov_ice_base_turn_challenge(c, buf, len, attr, 20));
        testrun(c->turn.key_valid);

        uint8_t other[OV_UDP_PAYLOAD_OCTETS] = {0};
        uint8_t *other_attr[20] = {0};

        size_t l = challenge(other, sizeof(other), bad[i].realm,
                             bad[i].realm_len, bad[i].nonce, bad[i].nonce_len);

        testrun(ov_stun_frame_slice(other, l, other_attr, 20));
        testrun(!ov_ice_base_turn_challenge(c, other, l, other_attr, 20));
    }

    /* The Allocate request: without credential as long as there is no
     * challenge, with it afterwards */

    c->turn.key_valid = false;

    testrun(!ov_ice_base_send_turn_allocate_request(NULL, c));
    testrun(!ov_ice_base_send_turn_allocate_request(base, NULL));

    testrun(ov_ice_base_send_turn_allocate_request(base, c));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = recv(server, in, sizeof(in), 0);
    testrun(n >= 20);

    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_is_valid(in, n));
    testrun(ov_stun_frame_slice(in, n, attr, 20));
    testrun(ov_stun_frame_class_is_request(in, n));
    testrun(TURN_ALLOCATE == ov_stun_frame_get_method(in, n));
    testrun(NULL ==
            ov_stun_attributes_get_type(attr, 20, STUN_MESSAGE_INTEGRITY));
    testrun(NULL == ov_stun_attributes_get_type(attr, 20, STUN_USERNAME));
    testrun(c == ov_ice_transaction_get(f.ice, c->transaction_id));

    len = challenge(buf, sizeof(buf), "realm", 5, "nonce1", 6);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, 20));
    testrun(ov_ice_base_turn_challenge(c, buf, len, attr, 20));

    testrun(ov_ice_base_send_turn_allocate_request(base, c));

    n = recv(server, in, sizeof(in), 0);
    testrun(n >= 20);

    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(in, n, attr, 20));
    testrun(TURN_ALLOCATE == ov_stun_frame_get_method(in, n));
    testrun(ov_stun_check_message_integrity(in, n, attr, 20, md, 16, true));

    uint8_t *name = NULL;
    size_t name_len = 0;
    uint8_t *a = ov_stun_attributes_get_type(attr, 20, STUN_USERNAME);
    testrun(a);
    testrun(ov_stun_username_decode(a, n - (a - in), &name, &name_len));
    testrun((4 == name_len) && (0 == memcmp("user", name, 4)));

    a = ov_stun_attributes_get_type(attr, 20, STUN_REALM);
    testrun(a);
    testrun(ov_stun_realm_decode(a, n - (a - in), &name, &name_len));
    testrun((5 == name_len) && (0 == memcmp("realm", name, 5)));

    a = ov_stun_attributes_get_type(attr, 20, STUN_NONCE);
    testrun(a);
    testrun(ov_stun_nonce_decode(a, n - (a - in), &name, &name_len));
    testrun((6 == name_len) && (0 == memcmp("nonce1", name, 6)));

    // the password itself is not sent
    testrun(NULL == memmem(in, n, "secret", 6));

    close(server);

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

int test_ov_ice_base_success_response_after_integrity(void) {

    /* What follows MESSAGE-INTEGRITY is not signed and ignored (RFC 8489
     * 14.5). The answer to a check took PRIORITY and XOR-MAPPED-ADDRESS
     * before the check: a PRIORITY appended to a signed answer (with a new
     * FINGERPRINT, a CRC only) was used - here a broken one, which made the
     * real answer be ignored. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_base *base = stream->bases;
    strcpy(stream->remote.pass, "peer-password");

    ov_ice_candidate *local = ov_ice_candidate_create(stream);
    testrun(local);
    local->type = OV_ICE_HOST;
    local->transport = UDP;
    local->component_id = 1;
    local->base = base;
    local->port = base->local.data.port;
    strcpy(local->addr, base->local.data.host);
    ov_list_push(base->candidates, local);
    ov_node_push((void **)&stream->candidates.local, local);

    ov_ice_candidate *remote = remote_candidate(stream, 40000, 100);
    testrun(remote);

    ov_ice_pair *pair = ov_ice_pair_create(stream, local, remote);
    testrun(pair);
    pair->state = OV_ICE_PAIR_PROGRESS;

    uint8_t tid[12] = {0};
    testrun(ov_ice_transaction_create(f.ice, tid, sizeof(tid), pair));

    uint8_t buf[512] = {0};
    size_t size = sizeof(buf);
    testrun(ov_stun_frame_set_success_response(buf, size));
    testrun(ov_stun_frame_set_method(buf, size, STUN_BINDING));
    testrun(ov_stun_frame_set_magic_cookie(buf, size));
    testrun(ov_stun_frame_set_transaction_id(buf, size, tid));

    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_port = htons(local->port)};
    testrun(1 == inet_pton(AF_INET, local->addr, &sa.sin_addr));
    struct sockaddr_storage mapped = {0};
    memcpy(&mapped, &sa, sizeof(sa));

    uint8_t *ptr = buf + 20;
    testrun(ov_stun_xor_mapped_address_encode(ptr, size - (ptr - buf), buf,
                                              &ptr, &mapped));
    testrun(ov_stun_frame_set_length(buf, size, (ptr - buf) - 20));
    testrun(ov_stun_add_message_integrity(
        buf, size, ptr, &ptr, (uint8_t *)stream->remote.pass,
        strlen(stream->remote.pass)));

    // appended: PRIORITY of 2 bytes, no valid priority
    ptr[0] = 0x00;
    ptr[1] = 0x24;
    ptr[2] = 0x00;
    ptr[3] = 0x02;
    ptr[4] = 0xff;
    ptr[5] = 0xff;
    ptr += 8;
    testrun(ov_stun_frame_set_length(buf, size, (ptr - buf) - 20));
    testrun(ov_stun_add_fingerprint(buf, size, ptr, &ptr));
    size_t length = ptr - buf;

    uint8_t *attr[IMPL_STUN_ATTR_FRAMES] = {0};
    testrun(ov_stun_frame_slice(buf, length, attr, IMPL_STUN_ATTR_FRAMES));

    ov_socket_data from = {.port = remote->port};
    strcpy(from.host, remote->addr);

    testrun(ov_ice_base_i_stun_process(base, &from, buf, length, attr,
                                       IMPL_STUN_ATTR_FRAMES));

    // the signed answer is the one used
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(1 == pair->success_count);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_ice_base_create);
    testrun_test(test_ov_ice_base_send_stun_binding_request);
    testrun_test(test_ov_ice_base_turn_challenge);
    testrun_test(test_ov_ice_base_success_response_after_integrity);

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
