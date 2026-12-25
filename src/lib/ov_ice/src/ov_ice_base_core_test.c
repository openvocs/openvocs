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
        @file           ov_ice_base_core_test.c
        @author         Markus

        @date           2026-12-10

        The socket of an ICE base: what is read from it is STUN, DTLS, RTP or
        RTCP (RFC 7983), from whom it is accepted, and how is answered.

        ------------------------------------------------------------------------
*/
#include "ov_ice_base_core.c"
#include <arpa/inet.h>
#include <fcntl.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <ov_test/testrun.h>
#include <poll.h>
#include <sys/ioctl.h>

#include "../include/ov_ice.h"
#include "../include/ov_stun_error_code.h"
#include "../include/ov_stun_fingerprint.h"
#include "../include/ov_stun_message_integrity.h"
#include "../include/ov_stun_xor_mapped_address.h"
#include <ov_encryption/ov_dtls.h>
#include <ov_encryption/ov_dtls_cookie.h>
#include <ov_encryption/ov_hash.h>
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

    /* What was handed to the user of the stream */

    struct {

        size_t count;
        int stream_id;
        size_t size;
        uint8_t buffer[OV_UDP_PAYLOAD_OCTETS];

    } io;
};

/*----------------------------------------------------------------------------*/

static void cb_io(void *userdata, const char *uuid, int stream_id,
                  uint8_t *buffer, size_t size) {

    struct fixture *f = userdata;
    UNUSED(uuid);

    f->io.count++;
    f->io.stream_id = stream_id;
    f->io.size = size;

    if (size <= sizeof(f->io.buffer))
        memcpy(f->io.buffer, buffer, size);
}

/*----------------------------------------------------------------------------*/

static bool fixture_init(struct fixture *f) {

    /* An ICE core with one interface, and a session of two streams. The
     * peer is known by its credentials, as after its answer. */

    memset(f, 0, sizeof(*f));

    f->loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_ice_config config = {.loop = f->loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);
    config.callbacks.userdata = f;
    config.callbacks.stream.io = cb_io;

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

static ssize_t receive(int fd, uint8_t *buffer, size_t size, uint16_t *port) {

    struct sockaddr_in from = {0};
    socklen_t len = sizeof(from);

    ssize_t n = recvfrom(fd, buffer, size, 0, (struct sockaddr *)&from, &len);

    if (port)
        *port = ntohs(from.sin_port);

    return n;
}

/*----------------------------------------------------------------------------*/

static bool send_to(int fd, uint16_t port, const uint8_t *buffer, size_t size) {

    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(port)};
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    return ((ssize_t)size ==
            sendto(fd, buffer, size, 0, (struct sockaddr *)&to, sizeof(to)));
}

/*----------------------------------------------------------------------------*/

static bool readable(int fd) {

    /* Something arrived at fd, which is a matter of the loopback interface
     * only: not waited for longer than it takes */

    struct pollfd p = {.fd = fd, .events = POLLIN};
    return (1 == poll(&p, 1, 1000));
}

/*----------------------------------------------------------------------------*/

static ov_socket_data address(const char *host, uint16_t port) {

    ov_socket_data data = {0};

    strcpy(data.host, host);
    data.port = port;
    ov_socket_fill_sockaddr_storage(&data.sa, AF_INET, host, port);

    return data;
}

/*----------------------------------------------------------------------------*/

static size_t request_of_peer(const ov_ice_stream *stream, uint8_t *buf,
                              size_t size, const char *tid) {

    /* A check of the peer for stream, as the controlled agent */

    return ov_stun_ice_encode_binding_request(
        buf, size, (const uint8_t *)tid, PEER_UFRAG, stream->uuid,
        stream->local.pass, 0x6e0001ff, false, 1, false);
}

/*----------------------------------------------------------------------------*/

static size_t message_encode(uint8_t *buf, size_t size, uint16_t method,
                             const uint8_t *tid, uint16_t error) {

    /* A request of the method, or an error response if there is an
     * error code, with FINGERPRINT */

    uint8_t *ptr = buf + 20;

    memset(buf, 0, size);

    if (0 == error) {

        if (!ov_stun_frame_set_request(buf, size))
            return 0;

    } else if (!ov_stun_frame_set_error_response(buf, size)) {

        return 0;
    }

    if (!ov_stun_frame_set_method(buf, size, method) ||
        !ov_stun_frame_set_magic_cookie(buf, size) ||
        !ov_stun_frame_set_transaction_id(buf, size, tid))
        return 0;

    if (0 != error &&
        !ov_stun_error_code_encode(ptr, size - (ptr - buf), &ptr, error,
                                   (const uint8_t *)"error", 5))
        return 0;

    if (!ov_stun_frame_set_length(buf, size, (ptr - buf) - 20))
        return 0;

    if (!ov_stun_add_fingerprint(buf, size, ptr, &ptr))
        return 0;

    return ptr - buf;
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

static bool is_send_indication(uint8_t *in, ssize_t n, uint16_t peer_port,
                               const uint8_t **data, size_t *size) {

    /* A Send indication for a TURN server, for the peer at the port */

    uint8_t *attr[ATTR] = {0};

    if ((n < 20) || !ov_stun_frame_is_valid(in, n) ||
        !ov_stun_frame_class_is_indication(in, n) ||
        (TURN_SEND != ov_stun_frame_get_method(in, n)) ||
        !ov_stun_frame_slice(in, n, attr, ATTR))
        return false;

    uint8_t *attr_peer =
        ov_stun_attributes_get_type(attr, ATTR, TURN_XOR_PEER_ADDRESS);
    uint8_t *attr_data =
        ov_stun_attributes_get_type(attr, ATTR, TURN_ATTR_DATA);

    if (!attr_peer || !attr_data)
        return false;

    ov_socket_data peer = {0};
    struct sockaddr_storage *sa = &peer.sa;

    if (!ov_turn_attr_xor_peer_address_decode(attr_peer, n - (attr_peer - in),
                                              in, &sa))
        return false;

    peer = ov_socket_data_from_sockaddr_storage(&peer.sa);

    if ((peer_port != peer.port) || (0 != strcmp("127.0.0.1", peer.host)))
        return false;

    return ov_turn_attr_data_decode(attr_data, n - (attr_data - in), data,
                                    size);
}

/*----------------------------------------------------------------------------*/

static size_t client_hello(uint8_t *out, size_t size) {

    /* The first flight of a DTLS 1.2 client */

    size_t len = 0;

    SSL_CTX *ctx = SSL_CTX_new(DTLS_client_method());
    if (!ctx)
        return 0;

    SSL_CTX_set_max_proto_version(ctx, DTLS1_2_VERSION);

    SSL *ssl = SSL_new(ctx);
    BIO *rd = BIO_new(BIO_s_mem());
    BIO *wr = BIO_new(BIO_s_mem());

    if (!ssl || !rd || !wr) {
        BIO_free(rd);
        BIO_free(wr);
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        return 0;
    }

    // of the SSL from here on
    SSL_set_bio(ssl, rd, wr);
    SSL_set_connect_state(ssl);
    SSL_do_handshake(ssl);

    int n = BIO_read(wr, out, size);
    if (n > 0)
        len = n;

    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ERR_clear_error();

    return len;
}

/*----------------------------------------------------------------------------*/

static bool is_hello_verify_request(const uint8_t *in, ssize_t n) {

    // record: handshake, message: HelloVerifyRequest (RFC 6347 4.2.1)
    return (n > 13) && (22 == in[0]) && (3 == in[13]);
}

/*----------------------------------------------------------------------------*/

static bool no_dtls(ov_ice_stream *stream) {

    for (ov_ice_pair *p = stream->pairs; p; p = ov_node_next(p)) {

        if (p->dtls.ssl || p->dtls.handshaked)
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static uint8_t SRTP_KEY[30] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                               0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10,
                               0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18,
                               0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e};

/*----------------------------------------------------------------------------*/

static bool srtp_setup(struct fixture *f, srtp_t *sender) {

    /* Each stream of the session has SRTP_KEY as the key of its peer, as
     * after DTLS (ov_ice_stream_cb_selected_srtp_ready) with a peer which
     * did not announce an SSRC: what is protected with it is taken with
     * the first SSRC seen. The sender is the peer. */

    srtp_policy_t in = {0};
    srtp_crypto_policy_set_rtp_default(&in.rtp);
    srtp_crypto_policy_set_rtcp_default(&in.rtcp);
    in.ssrc.type = ssrc_any_inbound;
    in.key = SRTP_KEY;

    for (ov_ice_stream *stream = f->session->streams; stream;
         stream = ov_node_next(stream)) {

        stream->local.policy = in;
        stream->srtp = OV_ICE_COMPLETED;
    }

    srtp_policy_t out = in;
    out.ssrc.type = ssrc_any_outbound;

    return (srtp_err_status_ok == srtp_create(sender, &out));
}

/*----------------------------------------------------------------------------*/

#define RTP_PAYLOAD "sixteen bytes ok"

static size_t rtp_packet(srtp_t sender, uint8_t *buf, size_t size,
                         uint32_t ssrc, uint16_t seq) {

    if (size < 12 + sizeof(RTP_PAYLOAD) + SRTP_MAX_TRAILER_LEN)
        return 0;

    memset(buf, 0, size);

    buf[0] = 0x80;
    buf[1] = 100;
    buf[2] = seq >> 8;
    buf[3] = seq & 0xff;
    buf[7] = 1;

    uint32_t u32 = htonl(ssrc);
    memcpy(buf + 8, &u32, 4);
    memcpy(buf + 12, RTP_PAYLOAD, sizeof(RTP_PAYLOAD));

    int len = 12 + sizeof(RTP_PAYLOAD);

    if (srtp_err_status_ok != srtp_protect(sender, buf, &len))
        return 0;

    return len;
}

/*----------------------------------------------------------------------------*/

static size_t rtcp_packet(srtp_t sender, uint8_t *buf, size_t size,
                          uint32_t ssrc) {

    /* An empty receiver report */

    if (size < 8 + SRTP_MAX_TRAILER_LEN + 4)
        return 0;

    memset(buf, 0, size);

    buf[0] = 0x80;
    buf[1] = 201;
    buf[3] = 1;

    uint32_t u32 = htonl(ssrc);
    memcpy(buf + 4, &u32, 4);

    int len = 8;

    if (srtp_err_status_ok != srtp_protect_rtcp(sender, buf, &len))
        return 0;

    return len;
}

/*----------------------------------------------------------------------------*/

static bool delivered(const struct fixture *f, size_t count, int stream_id,
                      uint32_t ssrc) {

    /* The packet of rtp_packet was handed to the user of the stream as
     * packet number count, as RTP of the SSRC */

    uint32_t u32 = 0;
    memcpy(&u32, f->io.buffer + 8, 4);

    return (count == f->io.count) && (stream_id == f->io.stream_id) &&
           (12 + sizeof(RTP_PAYLOAD) == f->io.size) &&
           (0x80 == f->io.buffer[0]) && (100 == f->io.buffer[1]) &&
           (ssrc == ntohl(u32)) &&
           (0 == memcmp(RTP_PAYLOAD, f->io.buffer + 12, sizeof(RTP_PAYLOAD)));
}

/*----------------------------------------------------------------------------*/

static ov_ice_pair *checked_pair(struct fixture *f, ov_ice_stream *stream,
                                 uint16_t port) {

    /* A pair of the host candidate of the stream and the peer at the
     * port, whose connectivity check succeeded: where RTP of a peer
     * without SSRC is taken from */

    ov_ice_candidate *local = stream->candidates.local;
    if (stream == f->stream)
        local = f->host;

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    if (!local || !remote)
        return NULL;

    ov_ice_pair *pair = ov_ice_pair_create(stream, local, remote);
    if (pair)
        pair->state = OV_ICE_PAIR_SUCCESS;

    return pair;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ice_base_i_pair_on_path(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;
    ov_ice_base *other = ((ov_ice_stream *)ov_node_next(stream))->bases;

    ov_ice_candidate *remote = remote_candidate(stream, 40000, 1000);
    ov_ice_candidate *relayed = server_candidate(base, OV_ICE_RELAYED, 3478);
    ov_ice_candidate *reflexive =
        server_candidate(base, OV_ICE_SERVER_REFLEXIVE, 3478);
    testrun(remote && relayed && reflexive);

    ov_ice_pair *of_host = ov_ice_pair_create(stream, f.host, remote);
    ov_ice_pair *of_relay = ov_ice_pair_create(stream, relayed, remote);
    ov_ice_pair *of_reflexive = ov_ice_pair_create(stream, reflexive, remote);
    testrun(of_host && of_relay && of_reflexive);

    ov_ice_pair no_local = {0};

    testrun(!ov_ice_base_i_pair_on_path(NULL, of_host));
    testrun(!ov_ice_base_i_pair_on_path(base, NULL));
    testrun(!ov_ice_base_i_pair_on_path(base, &no_local));

    /* Read from the socket: the pairs which use the socket itself */

    testrun(NULL == base->relay);
    testrun(ov_ice_base_i_pair_on_path(base, of_host));
    testrun(ov_ice_base_i_pair_on_path(base, of_reflexive));
    testrun(!ov_ice_base_i_pair_on_path(base, of_relay));

    testrun(!ov_ice_base_i_pair_on_path(other, of_host));
    testrun(!ov_ice_base_i_pair_on_path(other, of_reflexive));
    testrun(!ov_ice_base_i_pair_on_path(other, of_relay));

    /* Out of a Data indication of the TURN server: the pairs of the
     * relayed candidate */

    base->relay = relayed;
    testrun(!ov_ice_base_i_pair_on_path(base, of_host));
    testrun(!ov_ice_base_i_pair_on_path(base, of_reflexive));
    testrun(ov_ice_base_i_pair_on_path(base, of_relay));

    // of another allocation
    ov_ice_candidate *relayed2 = server_candidate(base, OV_ICE_RELAYED, 3479);
    testrun(relayed2);
    base->relay = relayed2;
    testrun(!ov_ice_base_i_pair_on_path(base, of_relay));

    base->relay = NULL;

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_sender_is_server(void) {

    ov_ice_candidate c = {0};
    c.server.socket.port = 3478;
    strcpy(c.server.socket.host, "192.0.2.1");

    ov_socket_data from = address("192.0.2.1", 3478);
    testrun(ov_ice_base_i_sender_is_server(&c, &from));

    from = address("192.0.2.1", 3479);
    testrun(!ov_ice_base_i_sender_is_server(&c, &from));

    from = address("192.0.2.2", 3478);
    testrun(!ov_ice_base_i_sender_is_server(&c, &from));

    // an address which starts with the one of the server
    from = address("192.0.2.10", 3478);
    testrun(!ov_ice_base_i_sender_is_server(&c, &from));

    // no server
    ov_ice_candidate none = {0};
    from = address("192.0.2.1", 3478);
    testrun(!ov_ice_base_i_sender_is_server(&none, &from));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_response_is_for_base(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_stream *second = ov_node_next(stream);
    ov_ice_base *base = f.base;
    ov_ice_base *other = second->bases;

    ov_socket_data server = address("127.0.0.1", 3478);
    ov_socket_data peer = address("127.0.0.1", 40000);
    ov_socket_data peer_port = address("127.0.0.1", 40001);
    ov_socket_data peer_host = address("127.0.0.2", 40000);

    /* A request of a candidate went to its server */

    ov_ice_candidate *c = server_candidate(base, OV_ICE_SERVER_REFLEXIVE, 3478);
    testrun(c);

    testrun(ov_ice_base_i_response_is_for_base(base, c, &server));
    testrun(!ov_ice_base_i_response_is_for_base(base, c, &peer));
    testrun(!ov_ice_base_i_response_is_for_base(other, c, &server));

    /* A check of a pair went to its remote candidate */

    ov_ice_candidate *remote = remote_candidate(stream, 40000, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);

    testrun(ov_ice_base_i_response_is_for_base(base, pair, &peer));
    testrun(!ov_ice_base_i_response_is_for_base(base, pair, &peer_port));
    testrun(!ov_ice_base_i_response_is_for_base(base, pair, &peer_host));
    testrun(!ov_ice_base_i_response_is_for_base(base, pair, &server));

    // the socket of another stream
    testrun(!ov_ice_base_i_response_is_for_base(other, pair, &peer));

    // over the relay, where the check was not sent
    ov_ice_candidate *relayed = server_candidate(base, OV_ICE_RELAYED, 3478);
    testrun(relayed);
    ov_ice_pair *of_relay = ov_ice_pair_create(stream, relayed, remote);
    testrun(of_relay);

    testrun(!ov_ice_base_i_response_is_for_base(base, of_relay, &peer));

    base->relay = relayed;
    testrun(ov_ice_base_i_response_is_for_base(base, of_relay, &peer));
    testrun(!ov_ice_base_i_response_is_for_base(base, pair, &peer));
    base->relay = NULL;

    // a pair which lost its remote candidate
    ov_ice_pair gone = *pair;
    gone.remote = NULL;
    testrun(!ov_ice_base_i_response_is_for_base(base, &gone, &peer));

    /* Whatever else a transaction is of */

    testrun(!ov_ice_base_i_response_is_for_base(base, NULL, &peer));
    testrun(!ov_ice_base_i_response_is_for_base(base, stream, &peer));
    testrun(!ov_ice_base_i_response_is_for_base(base, base, &peer));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_send_to_server(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int server = test_socket(&port);

    ov_ice_candidate *c = server_candidate(base, OV_ICE_RELAYED, port);
    testrun(c);

    const uint8_t out[] = "to the server";

    testrun(sizeof(out) ==
            ov_ice_base_i_send_to_server(base, c, out, sizeof(out)));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint16_t source = 0;

    testrun(sizeof(out) == receive(server, in, sizeof(in), &source));
    testrun(0 == memcmp(out, in, sizeof(out)));
    testrun(source == base->local.data.port);

    /* Not an address, an address of another IP version: nothing is sent */

    strcpy(c->server.socket.host, "no address");
    testrun(-1 == ov_ice_base_i_send_to_server(base, c, out, sizeof(out)));

    strcpy(c->server.socket.host, "::1");
    testrun(-1 == ov_ice_base_i_send_to_server(base, c, out, sizeof(out)));

    testrun(nothing_pending(server));

    close(server);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_send(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data to = address("127.0.0.1", port);

    uint16_t server_port = 0;
    int server = test_socket(&server_port);

    const uint8_t out[] = "to the peer";

    /* A packet arrived at the socket: the answer is sent from there */

    testrun(sizeof(out) == ov_ice_base_i_send(base, &to, out, sizeof(out)));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint16_t source = 0;

    testrun(sizeof(out) == receive(peer, in, sizeof(in), &source));
    testrun(0 == memcmp(out, in, sizeof(out)));
    testrun(source == base->local.data.port);
    testrun(nothing_pending(server));

    /* It arrived over the TURN server: the answer is a Send indication
     * for the server, the peer gets nothing from the socket itself */

    ov_ice_candidate *relayed =
        server_candidate(base, OV_ICE_RELAYED, server_port);
    testrun(relayed);

    base->relay = relayed;
    testrun(0 < ov_ice_base_i_send(base, &to, out, sizeof(out)));
    base->relay = NULL;

    ssize_t n = receive(server, in, sizeof(in), &source);
    testrun(source == base->local.data.port);

    const uint8_t *data = NULL;
    size_t size = 0;

    testrun(is_send_indication(in, n, port, &data, &size));
    testrun(sizeof(out) == size);
    testrun(0 == memcmp(out, data, size));

    testrun(nothing_pending(peer));
    testrun(nothing_pending(server));

    /* A relay without a server to send to */

    strcpy(relayed->server.socket.host, "no address");
    base->relay = relayed;
    testrun(-1 == ov_ice_base_i_send(base, &to, out, sizeof(out)));
    base->relay = NULL;

    testrun(nothing_pending(peer));
    testrun(nothing_pending(server));

    close(peer);
    close(server);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_i_io_dispatch(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t len = request_of_peer(stream, buf, sizeof(buf), "request-0001");
    testrun(len > 20);

    testrun(!ov_ice_base_i_io_dispatch(NULL, buf, len, &from));
    testrun(!ov_ice_base_i_io_dispatch(base, NULL, len, &from));
    testrun(!ov_ice_base_i_io_dispatch(base, buf, 0, &from));
    testrun(!ov_ice_base_i_io_dispatch(base, buf, len, NULL));

    testrun(NULL == stream->candidates.remote);
    testrun(nothing_pending(peer));

    /* RFC 7983: the first byte says what a packet is. Without an SRTP
     * session RTP is the one thing which fails, so it is seen here what
     * is taken as RTP: 128 - 191, unless the second byte is a packet type
     * of RTCP (RFC 5761 4). Whatever else is not for us, or not from the
     * peer, is dropped. */

    srtp_t srtp = f.session->srtp.session;
    f.session->srtp.session = NULL;

    for (size_t first = 0; first < 256; first++) {

        memset(buf, 0, sizeof(buf));
        buf[0] = first;
        buf[1] = 100;

        bool rtp = (first >= 128) && (first <= 191);

        testrun(rtp != ov_ice_base_i_io_dispatch(base, buf, 32, &from),
                "first byte %zu", first);

        // a single byte is nothing of all that
        testrun(ov_ice_base_i_io_dispatch(base, buf, 1, &from),
                "first byte %zu", first);
    }

    for (size_t second = 0; second < 256; second++) {

        memset(buf, 0, sizeof(buf));
        buf[0] = 0x80;
        buf[1] = second;

        bool rtcp = (second >= 192) && (second <= 223);

        testrun(rtcp == ov_ice_base_i_io_dispatch(base, buf, 32, &from),
                "second byte %zu", second);
    }

    f.session->srtp.session = srtp;

    // nothing of this did anything
    testrun(nothing_pending(peer));
    testrun(0 == f.io.count);
    testrun(NULL == stream->candidates.remote);
    testrun(NULL == stream->pairs);
    testrun(!stream->remote.ssrc_is_seen);

    /* The check of the peer is STUN, and answered */

    len = request_of_peer(stream, buf, sizeof(buf), "request-0001");
    testrun(buf[0] <= 3);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-0001", stream->local.pass, port));

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_stun(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    uint8_t good[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t len = request_of_peer(stream, good, sizeof(good), "request-0001");
    testrun(len > 20);

    testrun(!io_external_stun(NULL, good, len, &from));
    testrun(!io_external_stun(base, NULL, len, &from));
    testrun(!io_external_stun(base, good, 0, &from));
    testrun(!io_external_stun(base, good, len, NULL));

    /* Truncated: a part of the header, the header without what it
     * announces, some bytes missing at the end */

    size_t cuts[] = {1, 2, 19, 20, 21, len - 8, len - 4, len - 1};

    for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); i++) {

        memcpy(buf, good, len);
        testrun(io_external_stun(base, buf, cuts[i], &from), "cut at %zu",
                cuts[i]);
    }

    // more than it announces
    memcpy(buf, good, len);
    testrun(io_external_stun(base, buf, len + 4, &from));

    // a length which is no multiple of 4
    memcpy(buf, good, len);
    buf[3] += 1;
    testrun(io_external_stun(base, buf, len, &from));

    /* Not STUN of RFC 5389: no magic cookie */

    memcpy(buf, good, len);
    buf[4] ^= 0xff;
    testrun(io_external_stun(base, buf, len, &from));

    /* A FINGERPRINT which is not the one of the message: of the last
     * byte, of a byte of the message */

    memcpy(buf, good, len);
    buf[len - 1] ^= 0x01;
    testrun(io_external_stun(base, buf, len, &from));

    memcpy(buf, good, len);
    buf[30] ^= 0x01;
    testrun(io_external_stun(base, buf, len, &from));

    /* Random bytes which start as STUN does */

    for (size_t first = 0; first <= 3; first++) {

        for (size_t i = 0; i < sizeof(buf); i++)
            buf[i] = (uint8_t)(i * 7 + 13);

        buf[0] = first;
        testrun(io_external_stun(base, buf, 100, &from));
        testrun(io_external_stun(base, buf, sizeof(buf), &from));
    }

    /* A method nobody knows, in an otherwise valid message */

    len = message_encode(buf, sizeof(buf), 0x0bb, (uint8_t *)"request-0002",
                         0);
    testrun(len >= 20);
    testrun(io_external_stun(base, buf, len, &from));

    // none of this was answered, or seen as the peer
    testrun(nothing_pending(peer));
    testrun(NULL == stream->candidates.remote);
    testrun(NULL == stream->pairs);
    testrun(0 == base->stun_unauth_refill_usec);

    /* A binding request without credentials is STUN, and rejected as
     * such */

    len = message_encode(buf, sizeof(buf), STUN_BINDING,
                         (uint8_t *)"request-0003", 0);
    testrun(len >= 20);
    testrun(io_external_stun(base, buf, len, &from));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(400 == error_of(in, n, "request-0003"));
    testrun(NULL == stream->candidates.remote);

    /* The request of the peer, as it was sent. FINGERPRINT is checked if
     * it is there, and not asked for. */

    len = request_of_peer(stream, good, sizeof(good), "request-0001");
    testrun(io_external_stun(base, good, len, &from));

    uint16_t source = 0;
    n = receive(peer, in, sizeof(in), &source);
    testrun(is_success_for(in, n, "request-0001", stream->local.pass, port));
    testrun(source == base->local.data.port);
    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(port == stream->candidates.remote->port);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_stun_turn(void) {

    /* The messages of a TURN server are for the candidate which waits
     * for them, when they are read from the socket. What a peer sends
     * over the relay is no message of the server, whatever it looks
     * like. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int server = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    ov_ice_candidate *relayed = server_candidate(base, OV_ICE_RELAYED, port);
    testrun(relayed);
    strcpy(relayed->server.auth.user, "user");
    strcpy(relayed->server.auth.pass, "secret");

    testrun(ov_ice_base_send_turn_allocate_request(base, relayed));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = receive(server, in, sizeof(in), NULL);
    testrun(n >= 20);
    testrun(TURN_ALLOCATE == ov_stun_frame_get_method(in, n));
    testrun(relayed == ov_ice_transaction_peek(f.ice, relayed->transaction_id));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = message_encode(buf, sizeof(buf), TURN_ALLOCATE,
                                relayed->transaction_id, 403);
    testrun(len > 20);

    // some other allocation of the socket, over which a peer sent this
    ov_ice_candidate *other = server_candidate(base, OV_ICE_RELAYED, port + 1);
    testrun(other);
    other->gathering = OV_ICE_GATHERING_SUCCESS;

    base->relay = other;
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    base->relay = NULL;

    testrun(OV_ICE_GATHERING == relayed->gathering);
    testrun(relayed == ov_ice_transaction_peek(f.ice, relayed->transaction_id));

    /* From the socket it is the answer of the server: no allocation */

    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));

    testrun(OV_ICE_GATHERING_FAILED == relayed->gathering);
    testrun(NULL == ov_ice_transaction_peek(f.ice, relayed->transaction_id));

    /* A binding request is of a peer, over the relay as well: answered
     * within a Send indication for the server of the relay */

    strcpy(other->server.socket.host, "127.0.0.1");
    other->server.socket.port = port;

    uint16_t peer_port = 0;
    int peer = test_socket(&peer_port);
    ov_socket_data peer_from = address("127.0.0.1", peer_port);

    len = request_of_peer(f.stream, buf, sizeof(buf), "request-0001");
    testrun(len > 20);

    base->relay = other;
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer_from));
    base->relay = NULL;

    const uint8_t *data = NULL;
    size_t size = 0;

    n = receive(server, in, sizeof(in), NULL);
    testrun(is_send_indication(in, n, peer_port, &data, &size));

    uint8_t answer[OV_UDP_PAYLOAD_OCTETS] = {0};
    testrun(size <= sizeof(answer));
    memcpy(answer, data, size);
    testrun(is_success_for(answer, size, "request-0001",
                           f.stream->local.pass, peer_port));

    // the peer reflexive candidate is paired with the relayed candidate
    testrun(1 == ov_node_count(f.stream->candidates.remote));
    testrun(f.stream->pairs);
    testrun(f.stream->pairs->local == other);
    testrun(peer_port == f.stream->pairs->remote->port);

    testrun(nothing_pending(peer));

    close(peer);
    close(server);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_ssl(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    uint16_t other_port = 0;
    int other = test_socket(&other_port);
    ov_socket_data from_other = address("127.0.0.1", other_port);
    ov_socket_data from_other_host = address("127.0.0.2", port);

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    testrun(remote);
    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);

    uint8_t hello[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = client_hello(hello, sizeof(hello));
    testrun(len > 13);
    testrun((hello[0] >= 20) && (hello[0] <= 63));

    testrun(OV_ICE_DTLS_PASSIVE == stream->type);

    /* DTLS is accepted from the addresses of the remote candidates only:
     * whoever else sends a ClientHello gets no answer, and no state */

    testrun(ov_ice_base_i_io_dispatch(base, hello, len, &from_other));
    testrun(ov_ice_base_i_io_dispatch(base, hello, len, &from_other_host));

    testrun(nothing_pending(other));
    testrun(nothing_pending(peer));
    testrun(no_dtls(stream));

    /* The ClientHello of the peer is answered with a cookie to return,
     * from the socket it arrived at. No state is kept before the peer
     * showed to receive at its address (RFC 6347 4.2.1). */

    testrun(ov_ice_base_i_io_dispatch(base, hello, len, &from));

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint16_t source = 0;

    ssize_t n = receive(peer, in, sizeof(in), &source);
    testrun(is_hello_verify_request(in, n));
    testrun(source == base->local.data.port);
    testrun(nothing_pending(peer));
    testrun(no_dtls(stream));

    /* What is no ClientHello gets nothing */

    uint8_t junk[64] = {0};
    memset(junk, 0x17, sizeof(junk));

    for (size_t first = 20; first <= 63; first++) {

        junk[0] = first;
        testrun(ov_ice_base_i_io_dispatch(base, junk, sizeof(junk), &from));
        testrun(ov_ice_base_i_io_dispatch(base, junk, 1, &from));
    }

    testrun(nothing_pending(peer));
    testrun(no_dtls(stream));

    /* A second socket of the stream, with a pair for the peer as well:
     * each one answers what arrives at it */

    uint16_t port2 = 0;
    int fd2 = test_socket(&port2);

    ov_ice_base *base2 = ov_ice_base_create(stream, fd2);
    testrun(base2);

    ov_ice_candidate *host2 = ov_list_get(base2->candidates, 1);
    testrun(host2);
    ov_ice_pair *pair2 = ov_ice_pair_create(stream, host2, remote);
    testrun(pair2);

    testrun(ov_ice_base_i_io_dispatch(base2, hello, len, &from));
    n = receive(peer, in, sizeof(in), &source);
    testrun(is_hello_verify_request(in, n));
    testrun(source == port2);

    testrun(ov_ice_base_i_io_dispatch(base, hello, len, &from));
    n = receive(peer, in, sizeof(in), &source);
    testrun(is_hello_verify_request(in, n));
    testrun(source == base->local.data.port);

    /* Once a pair is selected it is the one of the stream, wherever the
     * packet of its peer arrived */

    stream->selected = pair;

    testrun(ov_ice_base_i_io_dispatch(base2, hello, len, &from));
    n = receive(peer, in, sizeof(in), &source);
    testrun(is_hello_verify_request(in, n));
    testrun(source == base->local.data.port);

    stream->selected = NULL;

    /* A pair of the relay is not the pair of what was read from the
     * socket, nor the other way round */

    uint16_t server_port = 0;
    int server = test_socket(&server_port);

    ov_ice_candidate *relayed =
        server_candidate(base, OV_ICE_RELAYED, server_port);
    testrun(relayed);
    relayed->gathering = OV_ICE_GATHERING_SUCCESS;

    ov_ice_candidate *remote2 = remote_candidate(stream, other_port, 900);
    testrun(remote2);
    ov_ice_pair *of_relay = ov_ice_pair_create(stream, relayed, remote2);
    testrun(of_relay);

    testrun(ov_ice_base_i_io_dispatch(base, hello, len, &from_other));

    testrun(nothing_pending(other));
    testrun(nothing_pending(server));

    base->relay = relayed;
    testrun(ov_ice_base_i_io_dispatch(base, hello, len, &from));
    base->relay = NULL;

    testrun(nothing_pending(peer));
    testrun(nothing_pending(server));

    // over the relay it is answered over the relay
    base->relay = relayed;
    testrun(ov_ice_base_i_io_dispatch(base, hello, len, &from_other));
    base->relay = NULL;

    const uint8_t *data = NULL;
    size_t size = 0;

    n = receive(server, in, sizeof(in), &source);
    testrun(is_send_indication(in, n, other_port, &data, &size));
    testrun(is_hello_verify_request(data, size));
    testrun(source == base->local.data.port);
    testrun(nothing_pending(other));

    /* As DTLS client the stream waits for the answer to the ClientHello
     * it sends once a pair is selected: nothing to do with one of the
     * peer */

    stream->type = OV_ICE_DTLS_ACTIVE;

    testrun(ov_ice_base_i_io_dispatch(base, hello, len, &from));
    testrun(nothing_pending(peer));
    testrun(no_dtls(stream));

    stream->type = OV_ICE_DTLS_PASSIVE;

    close(server);
    close(other);
    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      A DTLS client of OpenSSL: what it writes is handed to the base as a
 *      datagram of some address, what the stream answers is read from the
 *      sockets of the peer.
 */

struct dtls_client {

    SSL_CTX *ctx;
    SSL *ssl;
    BIO *rbio;
    BIO_METHOD *method;

    // where the datagrams of the client go to, and where they come from
    ov_ice_base *base;
    const ov_socket_data *from;

    // the last datagram the client wrote
    uint8_t last[OV_UDP_PAYLOAD_OCTETS];
    size_t last_size;
};

/*----------------------------------------------------------------------------*/

/* Each write of the SSL is a datagram of its own */
static int dtls_client_write(BIO *bio, const char *in, int size) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};

    struct dtls_client *c = BIO_get_data(bio);

    if (!c || (size <= 0) || ((size_t)size > sizeof(buffer)))
        return -1;

    BIO_clear_retry_flags(bio);

    memcpy(c->last, in, (size_t)size);
    c->last_size = (size_t)size;

    if (c->base && c->from) {
        memcpy(buffer, in, (size_t)size);
        ov_ice_base_i_io_dispatch(c->base, buffer, (size_t)size, c->from);
    }

    return size;
}

/*----------------------------------------------------------------------------*/

static void dtls_client_clear(struct dtls_client *c) {

    if (c->ssl)
        SSL_free(c->ssl);
    if (c->ctx)
        SSL_CTX_free(c->ctx);
    if (c->method)
        BIO_meth_free(c->method);

    memset(c, 0, sizeof(*c));
    ERR_clear_error();
}

/*----------------------------------------------------------------------------*/

static bool dtls_client_init(struct dtls_client *c, const char *cert,
                             const char *key, bool dtls12) {

    memset(c, 0, sizeof(*c));

    c->ctx = SSL_CTX_new(DTLS_client_method());
    if (!c->ctx)
        return false;

    if (dtls12 && (1 != SSL_CTX_set_max_proto_version(c->ctx, DTLS1_2_VERSION)))
        return false;

    if ((1 != SSL_CTX_use_certificate_file(c->ctx, cert, SSL_FILETYPE_PEM)) ||
        (1 != SSL_CTX_use_PrivateKey_file(c->ctx, key, SSL_FILETYPE_PEM)) ||
        (0 != SSL_CTX_set_tlsext_use_srtp(c->ctx, "SRTP_AES128_CM_SHA1_80")))
        return false;

    c->method = ov_dtls_bio_method_create("test client", dtls_client_write);
    if (!c->method)
        return false;

    c->ssl = SSL_new(c->ctx);
    c->rbio = BIO_new(BIO_s_mem());
    BIO *wbio = BIO_new(c->method);

    if (!c->ssl || !c->rbio || !wbio) {
        BIO_free(c->rbio);
        BIO_free(wbio);
        c->rbio = NULL;
        return false;
    }

    BIO_set_data(wbio, c);
    BIO_set_mem_eof_return(c->rbio, -1);

    // of the SSL from here on
    SSL_set_bio(c->ssl, c->rbio, wbio);
    SSL_set_options(c->ssl, SSL_OP_NO_QUERY_MTU);
    DTLS_set_link_mtu(c->ssl, 1200);
    SSL_set_connect_state(c->ssl);
    return true;
}

/*----------------------------------------------------------------------------*/

/* One step of the handshake of the client: what it has to send is handed to
 * the base as datagrams of `from`, the answers which arrive at either
 * socket (fd2 may be -1) are for the client. true once the client is done. */
static bool dtls_client_step(struct dtls_client *c, ov_ice_base *base,
                             const ov_socket_data *from, int fd1, int fd2) {

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    c->base = base;
    c->from = from;

    ERR_clear_error();
    int r = SSL_do_handshake(c->ssl);
    ERR_clear_error();

    c->base = NULL;
    c->from = NULL;

    struct pollfd p[2] = {{.fd = fd1, .events = POLLIN},
                          {.fd = fd2, .events = POLLIN}};
    nfds_t count = (fd2 < 0) ? 1 : 2;

    while (0 < poll(p, count, 20)) {

        for (nfds_t i = 0; i < count; i++) {

            if (!(p[i].revents & POLLIN))
                continue;

            ssize_t m = recv(p[i].fd, in, sizeof(in), MSG_DONTWAIT);
            if ((m > 0) && (in[0] >= 20) && (in[0] <= 63))
                BIO_write(c->rbio, in, (int)m);
        }
    }

    return (1 == r) && (1 == SSL_is_init_finished(c->ssl));
}

/*----------------------------------------------------------------------------*/

/* Starts the handshake of the client, up to an association of the pair
 * which is not done */
static bool dtls_client_start(struct dtls_client *c, ov_ice_base *base,
                              const ov_socket_data *from, int fd,
                              ov_ice_pair *pair) {

    for (int i = 0; (i < 4) && !pair->dtls.ssl; i++)
        if (dtls_client_step(c, base, from, fd, -1))
            return false;

    return (NULL != pair->dtls.ssl) && !pair->dtls.verified;
}

/*----------------------------------------------------------------------------*/

static bool dtls_client_run(struct dtls_client *c, ov_ice_base *base,
                            const ov_socket_data *from, int fd1, int fd2) {

    bool done = false;

    for (int i = 0; (i < 30) && !done; i++)
        done = dtls_client_step(c, base, from, fd1, fd2);

    // what the client sent with its last step, and what is left for it
    dtls_client_step(c, base, from, fd1, fd2);

    return done;
}

/*----------------------------------------------------------------------------*/

static bool has_keys_of(const ov_ice_pair *pair, struct dtls_client *c) {

    uint8_t material[60] = {0};

    if (!pair->dtls.verified || !pair->srtp.ready ||
        (16 != pair->srtp.key_len) || (14 != pair->srtp.salt_len))
        return false;

    if (1 != SSL_export_keying_material(c->ssl, material, sizeof(material),
                                        "EXTRACTOR-dtls_srtp", 19, NULL, 0, 0))
        return false;

    return (0 == memcmp(pair->srtp.client.key, material, 16)) &&
           (0 == memcmp(pair->srtp.server.key, material + 16, 16)) &&
           (0 == memcmp(pair->srtp.client.salt, material + 32, 14)) &&
           (0 == memcmp(pair->srtp.server.salt, material + 46, 14));
}

/*----------------------------------------------------------------------------*/

int test_io_external_ssl_foreign_handshake(void) {

    /* Somebody has a pair of the stream for its own address (a captured
     * Binding request, sent again from there, makes a peer reflexive
     * candidate) and starts a DTLS handshake it does not complete. There
     * was one association for the stream: the ClientHello of the peer was
     * given to that one - before a pair was selected, and after (the
     * selected pair adopted it) - and the handshake of the peer was never
     * done. An association is the one of the address which started it. */

    for (int run = 0; run < 4; run++) {

        bool dtls12 = (0 != (run & 1));
        bool select_first = (0 != (run & 2));

        struct fixture f;
        testrun(fixture_init(&f));

        ov_ice_stream *stream = f.stream;
        ov_ice_base *base = f.base;

        testrun(OV_ICE_DTLS_PASSIVE == stream->type);
        testrun(ov_dtls_cert_file_fingerprint(OV_TEST_CERT_ONE, OV_HASH_SHA256,
                                              stream->remote.fingerprint,
                                              OV_ICE_DTLS_FINGERPRINT_MAX));

        uint16_t port = 0;
        int peer = test_socket(&port);
        ov_socket_data from = address("127.0.0.1", port);

        uint16_t stranger_port = 0;
        int stranger = test_socket(&stranger_port);
        ov_socket_data from_stranger = address("127.0.0.1", stranger_port);

        // the pair of the stranger comes first
        ov_ice_pair *foreign = checked_pair(&f, stream, stranger_port);
        testrun(foreign);
        ov_ice_pair *pair = checked_pair(&f, stream, port);
        testrun(pair);

        struct dtls_client evil = {0};
        testrun(dtls_client_init(&evil, OV_TEST_CERT, OV_TEST_CERT_KEY, dtls12));
        testrun(dtls_client_start(&evil, base, &from_stranger, stranger,
                                  foreign));

        SSL *ssl = foreign->dtls.ssl;
        testrun(NULL == pair->dtls.ssl);

        if (select_first) {

            testrun(ov_ice_stream_select_pair(stream, pair));
            testrun(pair == stream->selected);

            // not adopted
            testrun(NULL == pair->dtls.ssl);
            testrun(ssl == foreign->dtls.ssl);
            testrun(foreign == BIO_get_data(foreign->dtls.write));
        }

        /* The handshake of the peer is one of its own */

        struct dtls_client client = {0};
        testrun(dtls_client_init(&client, OV_TEST_CERT_ONE,
                                 OV_TEST_CERT_ONE_KEY, dtls12));
        testrun(dtls_client_run(&client, base, &from, peer, -1));

        testrun(pair->dtls.ssl);
        testrun(pair->dtls.ssl != ssl);
        testrun(pair->dtls.verified);
        testrun(has_keys_of(pair, &client));
        testrun(OV_ICE_COMPLETED == stream->dtls);

        // nothing of the stranger was touched, nothing of it is in use
        testrun(ssl == foreign->dtls.ssl);
        testrun(!foreign->dtls.verified);
        testrun(!foreign->srtp.ready);

        if (!select_first) {

            testrun(OV_ICE_COMPLETED != stream->srtp);
            testrun(ov_ice_stream_select_pair(stream, pair));
        }

        // the association of the peer is the one in use
        testrun(pair == stream->selected);
        testrun(has_keys_of(pair, &client));
        testrun(OV_ICE_COMPLETED == stream->srtp);
        testrun(ssl == foreign->dtls.ssl);

        SSL *of_peer = pair->dtls.ssl;

        /* The stranger goes on, completes with a certificate which is not
         * the one of the SDP, and starts again: all of it is a matter of
         * its own pair */

        dtls_client_run(&evil, base, &from_stranger, stranger, -1);
        testrun(NULL == foreign->dtls.ssl);
        testrun(!foreign->dtls.verified);

        dtls_client_clear(&evil);
        testrun(dtls_client_init(&evil, OV_TEST_CERT, OV_TEST_CERT_KEY, dtls12));
        testrun(dtls_client_start(&evil, base, &from_stranger, stranger,
                                  foreign));

        testrun(of_peer == pair->dtls.ssl);
        testrun(pair->dtls.verified);
        testrun(has_keys_of(pair, &client));
        testrun(OV_ICE_COMPLETED == stream->dtls);
        testrun(OV_ICE_COMPLETED == stream->srtp);

        dtls_client_clear(&evil);
        dtls_client_clear(&client);
        close(stranger);
        close(peer);

        testrun(fixture_clear(&f));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What the client writes with one step of its handshake, which is not
 * handed to the base: the last datagram of it is in c->last */
static bool dtls_client_hold(struct dtls_client *c) {

    c->base = NULL;
    c->from = NULL;
    c->last_size = 0;

    ERR_clear_error();
    SSL_do_handshake(c->ssl);
    ERR_clear_error();

    return 0 < c->last_size;
}

/*----------------------------------------------------------------------------*/

/* true if the association of the pair is one of the client random given */
static bool pair_has_random(const ov_ice_pair *pair, const uint8_t *random) {

    uint8_t own[OV_DTLS_CLIENT_RANDOM_SIZE] = {0};

    return pair->dtls.ssl &&
           (sizeof(own) ==
            SSL_get_client_random(pair->dtls.ssl, own, sizeof(own))) &&
           (0 == memcmp(own, random, sizeof(own)));
}

/*----------------------------------------------------------------------------*/

int test_io_external_ssl_diverting_handshake(void) {

    /* Somebody who reads along has a pair of its own address (a captured
     * Binding request sent again from there) and a cookie for that address
     * (a cookie is of the address only). It reads the random of the first
     * ClientHello of the peer and starts a handshake of that random at its
     * own pair. The ClientHello of the peer at the selected pair - with the
     * cookie of that pair (DTLS 1.2), or the first one of the peer if the
     * copy of the stranger was there before (DTLS 1.3) - was taken for one
     * of the handshake of the stranger, given to it, and never answered. */

    /* (the DTLS 1.3 case only with an OpenSSL which has DTLS 1.3: without
     * it the first ClientHello is answered with a HelloVerifyRequest and
     * nothing is kept, as in the DTLS 1.2 case) */
#ifdef DTLS1_3_VERSION
    int first_case = 0;
#else
    int first_case = 1;
#endif

    for (int dtls12 = first_case; dtls12 < 2; dtls12++) {

        struct fixture f;
        testrun(fixture_init(&f));

        ov_ice_stream *stream = f.stream;
        ov_ice_base *base = f.base;

        testrun(OV_ICE_DTLS_PASSIVE == stream->type);
        testrun(ov_dtls_cert_file_fingerprint(OV_TEST_CERT_ONE, OV_HASH_SHA256,
                                              stream->remote.fingerprint,
                                              OV_ICE_DTLS_FINGERPRINT_MAX));

        uint16_t port = 0;
        int peer = test_socket(&port);
        ov_socket_data from = address("127.0.0.1", port);

        uint16_t stranger_port = 0;
        int stranger = test_socket(&stranger_port);
        ov_socket_data from_stranger = address("127.0.0.1", stranger_port);

        ov_ice_pair *foreign = checked_pair(&f, stream, stranger_port);
        testrun(foreign);
        ov_ice_pair *pair = checked_pair(&f, stream, port);
        testrun(pair);

        testrun(ov_ice_stream_select_pair(stream, pair));
        testrun(pair == stream->selected);

        struct dtls_client client = {0};
        testrun(dtls_client_init(&client, OV_TEST_CERT_ONE,
                                 OV_TEST_CERT_ONE_KEY, 1 == dtls12));

        // the ClientHello with its key shares in one datagram
        DTLS_set_link_mtu(client.ssl, 2000);

        struct dtls_client evil = {0};
        testrun(dtls_client_init(&evil, OV_TEST_CERT, OV_TEST_CERT_KEY,
                                 1 == dtls12));

        uint8_t first[OV_UDP_PAYLOAD_OCTETS] = {0};
        uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
        uint8_t random[OV_DTLS_CLIENT_RANDOM_SIZE] = {0};

        // the first ClientHello of the peer, read by the stranger
        testrun(dtls_client_hold(&client));
        size_t first_size = client.last_size;
        memcpy(first, client.last, first_size);
        const uint8_t *r = ov_dtls_client_hello_random(first, first_size);
        testrun(r);
        memcpy(random, r, sizeof(random));

        if (dtls12) {

            // the peer gets its HelloVerifyRequest, nothing is kept
            memcpy(buffer, first, first_size);
            testrun(ov_ice_base_i_io_dispatch(base, buffer, first_size, &from));
            testrun(NULL == pair->dtls.ssl);

            /* the stranger gets a cookie for its address, and returns it
             * with the random of the peer */

            testrun(!dtls_client_step(&evil, base, &from_stranger, stranger,
                                      -1));
            testrun(NULL == foreign->dtls.ssl);
            testrun(dtls_client_hold(&evil));
            testrun(NULL != ov_dtls_client_hello_random(evil.last,
                                                        evil.last_size));
            memcpy(buffer, evil.last, evil.last_size);
            memcpy(buffer + 27, random, sizeof(random));
            testrun(ov_ice_base_i_io_dispatch(base, buffer, evil.last_size,
                                              &from_stranger));

        } else {

            // the copy of the stranger is there first
            memcpy(buffer, first, first_size);
            testrun(ov_ice_base_i_io_dispatch(base, buffer, first_size,
                                              &from_stranger));
        }

        // the association of the stranger has the random of the peer
        testrun(pair_has_random(foreign, random));
        testrun(!foreign->dtls.verified);
        SSL *ssl = foreign->dtls.ssl;

        if (!dtls12) {

            memcpy(buffer, first, first_size);
            testrun(ov_ice_base_i_io_dispatch(base, buffer, first_size, &from));
            testrun(pair_has_random(pair, random));
        }

        /* The handshake of the peer is one of the selected pair */

        testrun(dtls_client_run(&client, base, &from, peer, -1));

        testrun(pair->dtls.ssl);
        testrun(pair->dtls.ssl != ssl);
        testrun(pair_has_random(pair, random));
        testrun(pair->dtls.verified);
        testrun(has_keys_of(pair, &client));
        testrun(OV_ICE_COMPLETED == stream->dtls);
        testrun(OV_ICE_COMPLETED == stream->srtp);

        // nothing of the stranger was touched, nothing of it is in use
        testrun(ssl == foreign->dtls.ssl);
        testrun(!foreign->dtls.verified);
        testrun(!foreign->srtp.ready);

        dtls_client_clear(&evil);
        dtls_client_clear(&client);
        close(stranger);
        close(peer);

        testrun(fixture_clear(&f));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_ssl_cookie_of_unchecked_candidate(void) {

    /* The selected pair takes the cookie of the address of another pair of
     * its stream (test_io_external_ssl_straddling_handshake). That address
     * was any signaled candidate, checked or not: whoever has that address
     * (a stranger of the LAN with the private address of the peer) got a
     * cookie there, and returned it from the address of the selected pair
     * (spoofed, it needs no answer). The handshake of the stranger was the
     * one of the selected pair, for its deadline, and the peer was not
     * answered - again and again. Only the cookie of an address whose check
     * succeeded is taken. (DTLS 1.2: a DTLS 1.3 ClientHello without cookie
     * starts a handshake of its own pair.) */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    testrun(OV_ICE_DTLS_PASSIVE == stream->type);
    testrun(ov_dtls_cert_file_fingerprint(OV_TEST_CERT_ONE, OV_HASH_SHA256,
                                          stream->remote.fingerprint,
                                          OV_ICE_DTLS_FINGERPRINT_MAX));

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    uint16_t stranger_port = 0;
    int stranger = test_socket(&stranger_port);
    ov_socket_data from_stranger = address("127.0.0.1", stranger_port);

    // a signaled candidate whose check did not succeed
    ov_ice_candidate *signaled = remote_candidate(stream, stranger_port, 1000);
    testrun(signaled);
    ov_ice_pair *unchecked = ov_ice_pair_create(stream, f.host, signaled);
    testrun(unchecked);
    testrun(OV_ICE_PAIR_SUCCESS != unchecked->state);

    ov_ice_pair *pair = checked_pair(&f, stream, port);
    testrun(pair);
    testrun(ov_ice_stream_select_pair(stream, pair));

    /* The stranger gets its cookie at the address of the signaled
     * candidate, and returns it from the address of the selected pair */

    struct dtls_client evil = {0};
    testrun(dtls_client_init(&evil, OV_TEST_CERT, OV_TEST_CERT_KEY, true));
    testrun(!dtls_client_step(&evil, base, &from_stranger, stranger, -1));
    testrun(NULL == unchecked->dtls.ssl);

    // (what the selected pair sends goes to the peer, not to the stranger)
    testrun(!dtls_client_step(&evil, base, &from, stranger, -1));
    testrun(NULL == pair->dtls.ssl);

    // (the HelloVerifyRequest the peer got for it)
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    testrun(readable(peer));
    testrun(is_hello_verify_request(in, receive(peer, in, sizeof(in), NULL)));
    testrun(nothing_pending(peer));

    /* The peer is answered at the selected pair */

    struct dtls_client client = {0};
    testrun(dtls_client_init(&client, OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY,
                             true));
    testrun(dtls_client_run(&client, base, &from, peer, -1));
    testrun(pair->dtls.verified);
    testrun(has_keys_of(pair, &client));

    dtls_client_clear(&client);
    dtls_client_clear(&evil);
    close(stranger);
    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_ssl_straddling_handshake(void) {

    /* DTLS 1.2: the peer got its HelloVerifyRequest at one pair (the
     * cookie is of that address), the pair of another one of its addresses
     * is selected then, and the peer returns the cookie from there. The
     * cookie is not one of the address of the selected pair: the peer gets
     * a HelloVerifyRequest for that one, and its handshake is the one of
     * the selected pair. With a stranger whose unfinished handshake has the
     * random of the peer (read along, see
     * test_io_external_ssl_diverting_handshake) the ClientHello was given
     * to the stranger, and the peer was never answered: a ClientHello with
     * a cookie is of a handshake of another pair only if the cookie is one
     * of the address of that pair. */

    for (int with_stranger = 0; with_stranger < 2; with_stranger++) {

        struct fixture f;
        testrun(fixture_init(&f));

        ov_ice_stream *stream = f.stream;
        ov_ice_base *base = f.base;

        testrun(OV_ICE_DTLS_PASSIVE == stream->type);
        testrun(ov_dtls_cert_file_fingerprint(OV_TEST_CERT_ONE, OV_HASH_SHA256,
                                              stream->remote.fingerprint,
                                              OV_ICE_DTLS_FINGERPRINT_MAX));

        uint16_t port1 = 0;
        int peer1 = test_socket(&port1);
        ov_socket_data from1 = address("127.0.0.1", port1);

        uint16_t port2 = 0;
        int peer2 = test_socket(&port2);
        ov_socket_data from2 = address("127.0.0.1", port2);

        uint16_t stranger_port = 0;
        int stranger = test_socket(&stranger_port);
        ov_socket_data from_stranger = address("127.0.0.1", stranger_port);

        ov_ice_pair *foreign = checked_pair(&f, stream, stranger_port);
        testrun(foreign);
        ov_ice_pair *first = checked_pair(&f, stream, port1);
        testrun(first);
        ov_ice_pair *pair = checked_pair(&f, stream, port2);
        testrun(pair);

        struct dtls_client client = {0};
        testrun(dtls_client_init(&client, OV_TEST_CERT_ONE,
                                 OV_TEST_CERT_ONE_KEY, true));

        // the first ClientHello of the peer, from its first address
        testrun(!dtls_client_step(&client, base, &from1, peer1, -1));
        testrun(no_dtls(stream));

        const uint8_t *r = ov_dtls_client_hello_random(client.last,
                                                       client.last_size);
        testrun(r);
        uint8_t random[OV_DTLS_CLIENT_RANDOM_SIZE] = {0};
        memcpy(random, r, sizeof(random));

        testrun(ov_ice_stream_select_pair(stream, pair));
        testrun(pair == stream->selected);

        struct dtls_client evil = {0};
        SSL *ssl = NULL;

        if (with_stranger) {

            uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};

            testrun(dtls_client_init(&evil, OV_TEST_CERT, OV_TEST_CERT_KEY,
                                     true));
            testrun(!dtls_client_step(&evil, base, &from_stranger, stranger,
                                      -1));
            testrun(NULL == foreign->dtls.ssl);
            testrun(dtls_client_hold(&evil));
            testrun(NULL !=
                    ov_dtls_client_hello_random(evil.last, evil.last_size));
            memcpy(buffer, evil.last, evil.last_size);
            memcpy(buffer + 27, random, sizeof(random));
            testrun(ov_ice_base_i_io_dispatch(base, buffer, evil.last_size,
                                              &from_stranger));

            testrun(pair_has_random(foreign, random));
            testrun(!foreign->dtls.verified);
            ssl = foreign->dtls.ssl;
        }

        /* The peer goes on from the address of the selected pair, with the
         * cookie of its first address */

        testrun(dtls_client_run(&client, base, &from2, peer2, peer1));

        testrun(pair->dtls.ssl);
        testrun(pair->dtls.ssl != ssl);
        testrun(pair_has_random(pair, random));
        testrun(pair->dtls.verified);
        testrun(has_keys_of(pair, &client));
        testrun(OV_ICE_COMPLETED == stream->dtls);
        testrun(OV_ICE_COMPLETED == stream->srtp);
        testrun(NULL == first->dtls.ssl);

        // nothing of the stranger was touched, nothing of it is in use
        testrun(ssl == foreign->dtls.ssl);
        testrun(!foreign->dtls.verified);
        testrun(!foreign->srtp.ready);

        dtls_client_clear(&evil);
        dtls_client_clear(&client);
        close(stranger);
        close(peer2);
        close(peer1);

        testrun(fixture_clear(&f));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_ssl_selected_while_handshake_runs(void) {

    /* The peer starts its handshake from one of its addresses, the pair of
     * another one is selected while the handshake runs. The handshake is
     * done where it was started, the association is the one of the selected
     * pair then: whether the peer goes on from the address it started at
     * (moved 0), or from the address of the selected pair (moved 1). */

    for (int run = 0; run < 4; run++) {

        bool dtls12 = (0 != (run & 1));
        bool moved = (0 != (run & 2));

        struct fixture f;
        testrun(fixture_init(&f));

        ov_ice_stream *stream = f.stream;
        ov_ice_base *base = f.base;

        testrun(ov_dtls_cert_file_fingerprint(OV_TEST_CERT_ONE, OV_HASH_SHA256,
                                              stream->remote.fingerprint,
                                              OV_ICE_DTLS_FINGERPRINT_MAX));

        uint16_t port = 0;
        int peer = test_socket(&port);
        ov_socket_data from = address("127.0.0.1", port);

        uint16_t port2 = 0;
        int peer2 = test_socket(&port2);
        ov_socket_data from2 = address("127.0.0.1", port2);

        ov_ice_pair *pair2 = checked_pair(&f, stream, port2);
        testrun(pair2);
        ov_ice_pair *pair = checked_pair(&f, stream, port);
        testrun(pair);

        struct dtls_client client = {0};
        testrun(dtls_client_init(&client, OV_TEST_CERT_ONE,
                                 OV_TEST_CERT_ONE_KEY, dtls12));
        testrun(dtls_client_start(&client, base, &from2, peer2, pair2));

        SSL *ssl = pair2->dtls.ssl;

        testrun(ov_ice_stream_select_pair(stream, pair));

        // not done yet: it stays with the pair it was started at
        testrun(pair == stream->selected);
        testrun(NULL == pair->dtls.ssl);
        testrun(ssl == pair2->dtls.ssl);
        testrun(OV_ICE_COMPLETED != stream->dtls);

        testrun(dtls_client_run(&client, base, moved ? &from : &from2, peer,
                                peer2));

        testrun(ssl == pair->dtls.ssl);
        testrun(pair == BIO_get_data(pair->dtls.write));
        testrun(has_keys_of(pair, &client));
        testrun(OV_TIMER_INVALID == pair->timer.handshake);

        testrun(NULL == pair2->dtls.ssl);
        testrun(!pair2->dtls.verified);
        testrun(!pair2->srtp.ready);
        testrun(OV_TIMER_INVALID == pair2->timer.handshake);

        testrun(OV_ICE_COMPLETED == stream->dtls);
        testrun(OV_ICE_COMPLETED == stream->srtp);

        dtls_client_clear(&client);
        close(peer2);
        close(peer);

        testrun(fixture_clear(&f));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* the pair of the remote candidate of stream at the port */
static ov_ice_pair *pair_of_port(ov_ice_stream *stream, uint16_t port) {

    for (ov_ice_pair *p = stream->pairs; p; p = ov_node_next(p))
        if (p->remote && (port == p->remote->port))
            return p;

    return NULL;
}

/*----------------------------------------------------------------------------*/

int test_io_external_ssl_blind_hellos(void) {

    /* A captured Binding request, sent again from as many (spoofed)
     * addresses as a stream has remote candidates, and a DTLS 1.3
     * ClientHello without cookie from each of them: each one started a
     * passive association, which protected its peer reflexive candidate
     * from being dropped for its deadline - and could be renewed without
     * limit. The stream took no candidate any more: the new address of the
     * peer got none. An association protects its candidate only once our
     * cookie was returned to it (the address received). The handshake of
     * the peer which runs at a pair whose check was not answered so far is
     * still kept. (DTLS 1.2 starts no association without cookie.) */

#ifdef DTLS1_3_VERSION

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    testrun(OV_ICE_DTLS_PASSIVE == stream->type);
    testrun(ov_dtls_cert_file_fingerprint(OV_TEST_CERT_ONE, OV_HASH_SHA256,
                                          stream->remote.fingerprint,
                                          OV_ICE_DTLS_FINGERPRINT_MAX));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    char tid[13] = {0};

    // where the answers to the blind ClientHellos would be read from
    uint16_t sink_port = 0;
    int sink = test_socket(&sink_port);

    /* The peer, at a pair of its check, which was not answered so far: its
     * handshake runs, our cookie was returned */

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    size_t len = request_of_peer(stream, buf, sizeof(buf), "request-peer");
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-peer", stream->local.pass, port));

    ov_ice_pair *own = pair_of_port(stream, port);
    testrun(own);
    testrun(OV_ICE_PEER_REFLEXIVE == own->remote->type);
    testrun(0 == own->success_count);

    struct dtls_client client = {0};
    testrun(dtls_client_init(&client, OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY,
                             false));

    for (int i = 0; (i < 4) && !(own->dtls.ssl &&
                                 ov_dtls_cookie_is_returned(own->dtls.ssl));
         i++)
        testrun(!dtls_client_step(&client, base, &from, peer, -1));

    testrun(own->dtls.ssl);
    testrun(ov_dtls_cookie_is_returned(own->dtls.ssl));
    testrun(!own->dtls.verified);
    SSL *ssl = own->dtls.ssl;

    /* The flood: a pair for each address, an association of each */

    for (uint16_t i = 0; i < OV_ICE_REMOTE_CANDIDATES_MAX; i++) {

        /* Reset per-second PRFLX rate counter to exercise candidate eviction */
        stream->prflx.count = 0;
        ov_socket_data bogus = address("127.0.0.1", (uint16_t)(101 + i));

        snprintf(tid, sizeof(tid), "request-%04u", (unsigned)i);
        len = request_of_peer(stream, buf, sizeof(buf), tid);
        testrun(ov_ice_base_i_io_dispatch(base, buf, len, &bogus));

        ov_ice_pair *pair = pair_of_port(stream, bogus.port);
        testrun(pair);

        struct dtls_client evil = {0};
        testrun(dtls_client_init(&evil, OV_TEST_CERT, OV_TEST_CERT_KEY, false));
        testrun(!dtls_client_step(&evil, base, &bogus, sink, -1));
        dtls_client_clear(&evil);

        // an association without cookie returned
        testrun(pair->dtls.ssl);
        testrun(!ov_dtls_cookie_is_returned(pair->dtls.ssl));
    }

    testrun(OV_ICE_REMOTE_CANDIDATES_MAX ==
            ov_node_count(stream->candidates.remote));

    // the handshake of the peer is still there
    testrun(ov_node_is_included(stream->pairs, own));
    testrun(ssl == own->dtls.ssl);

    /* The peer from a new address: answered, with a candidate */

    stream->prflx.count = 0;
    uint16_t port2 = 0;
    int peer2 = test_socket(&port2);
    ov_socket_data from2 = address("127.0.0.1", port2);

    len = request_of_peer(stream, buf, sizeof(buf), "request-new1");
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from2));
    n = receive(peer2, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-new1", stream->local.pass, port2));
    testrun(pair_of_port(stream, port2));
    testrun(ssl == own->dtls.ssl);

    // and the peer completes its handshake where it started it
    testrun(dtls_client_run(&client, base, &from, peer, -1));
    testrun(has_keys_of(own, &client));

    /* A ClientHello with the address of the peer, before the one of the peer:
     * it does not keep the peer out */

    struct dtls_client evil = {0};
    testrun(dtls_client_init(&evil, OV_TEST_CERT, OV_TEST_CERT_KEY, false));
    testrun(!dtls_client_step(&evil, base, &from2, sink, -1));
    testrun(pair_of_port(stream, port2)->dtls.ssl);
    while (0 < recv(peer2, in, sizeof(in), MSG_DONTWAIT)) {
    }

    struct dtls_client client2 = {0};
    testrun(dtls_client_init(&client2, OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY,
                             false));
    testrun(dtls_client_run(&client2, base, &from2, peer2, -1));
    testrun(has_keys_of(pair_of_port(stream, port2), &client2));

    dtls_client_clear(&evil);
    dtls_client_clear(&client2);
    dtls_client_clear(&client);
    close(peer2);
    close(peer);
    close(sink);

    testrun(fixture_clear(&f));
#endif
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_ssl_cookie_flood(void) {

    /* A captured Binding request, sent again from many ports of a host of
     * whoever sent it: it receives there, gets our cookie at each address
     * and returns it. Each association with the cookie returned protected
     * its peer reflexive candidate (the check of none was answered) - the
     * stream was full of them, and the new address of the peer got no
     * candidate. Those protected by a returned cookie only are bounded per
     * host (and per stream): the oldest ones keep it, the handshake of the
     * peer under way among them. (DTLS 1.2: on DTLS 1.3 a cookie is
     * returned the same way, after a HelloRetryRequest.) */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    testrun(OV_ICE_DTLS_PASSIVE == stream->type);
    testrun(ov_dtls_cert_file_fingerprint(OV_TEST_CERT_ONE, OV_HASH_SHA256,
                                          stream->remote.fingerprint,
                                          OV_ICE_DTLS_FINGERPRINT_MAX));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    char tid[13] = {0};

    /* The peer, at a pair of its check, which was not answered so far: its
     * handshake runs, our cookie was returned */

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    size_t len = request_of_peer(stream, buf, sizeof(buf), "request-peer");
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    ssize_t n = receive(peer, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-peer", stream->local.pass, port));

    ov_ice_pair *own = pair_of_port(stream, port);
    testrun(own);
    testrun(OV_ICE_PEER_REFLEXIVE == own->remote->type);
    testrun(0 == own->success_count);

    struct dtls_client client = {0};
    testrun(dtls_client_init(&client, OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY,
                             true));

    for (int i = 0; (i < 4) && !(own->dtls.ssl &&
                                 ov_dtls_cookie_is_returned(own->dtls.ssl));
         i++)
        testrun(!dtls_client_step(&client, base, &from, peer, -1));

    testrun(own->dtls.ssl);
    testrun(ov_dtls_cookie_is_returned(own->dtls.ssl));
    SSL *ssl = own->dtls.ssl;

    /* The flood: a socket of its own for each address, each one returns
     * the cookie it got */

    int evil[OV_ICE_REMOTE_CANDIDATES_MAX] = {0};
    size_t returned = 0;

    for (size_t i = 0; i < OV_ICE_REMOTE_CANDIDATES_MAX; i++) {

        /* Reset per-second PRFLX rate counter to exercise cookie flood eviction */
        stream->prflx.count = 0;
        uint16_t evil_port = 0;
        evil[i] = test_socket(&evil_port);
        testrun(evil[i] >= 0);
        ov_socket_data bogus = address("127.0.0.1", evil_port);

        snprintf(tid, sizeof(tid), "request-%04u", (unsigned)i);
        len = request_of_peer(stream, buf, sizeof(buf), tid);
        testrun(ov_ice_base_i_io_dispatch(base, buf, len, &bogus));

        ov_ice_pair *pair = pair_of_port(stream, evil_port);
        if (!pair)
            continue;

        struct dtls_client hello = {0};
        testrun(dtls_client_init(&hello, OV_TEST_CERT, OV_TEST_CERT_KEY, true));

        for (int k = 0; (k < 4) && !(pair->dtls.ssl &&
                                     ov_dtls_cookie_is_returned(pair->dtls.ssl));
             k++)
            dtls_client_step(&hello, base, &bogus, evil[i], -1);

        dtls_client_clear(&hello);

        if (pair->dtls.ssl && ov_dtls_cookie_is_returned(pair->dtls.ssl))
            returned++;
    }

    // whoever received at its addresses returned the cookies
    testrun(returned > 4);

    // the handshake of the peer is still there
    testrun(ov_node_is_included(stream->pairs, own));
    testrun(ssl == own->dtls.ssl);

    /* The peer from a new address: answered, with a candidate */

    stream->prflx.count = 0;
    uint16_t port2 = 0;
    int peer2 = test_socket(&port2);
    ov_socket_data from2 = address("127.0.0.1", port2);

    len = request_of_peer(stream, buf, sizeof(buf), "request-new1");
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from2));
    n = receive(peer2, in, sizeof(in), NULL);
    testrun(is_success_for(in, n, "request-new1", stream->local.pass, port2));
    testrun(pair_of_port(stream, port2));
    testrun(ssl == own->dtls.ssl);

    // and the peer completes its handshake where it started it
    testrun(dtls_client_run(&client, base, &from, peer, -1));
    testrun(has_keys_of(own, &client));

    dtls_client_clear(&client);

    for (size_t i = 0; i < OV_ICE_REMOTE_CANDIDATES_MAX; i++)
        close(evil[i]);

    close(peer2);
    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#ifdef DTLS1_3_VERSION
/* true if the datagram is a DTLS 1.3 HelloRetryRequest (a ServerHello with
 * the random of RFC 8446 4.1.3) */
static bool is_hello_retry_request(const uint8_t *in, ssize_t n) {

    static const uint8_t hrr[32] = {
        0xCF, 0x21, 0xAD, 0x74, 0xE5, 0x9A, 0x61, 0x11, 0xBE, 0x1D, 0x8C,
        0x02, 0x1E, 0x65, 0xB8, 0x91, 0xC2, 0xA2, 0x11, 0x16, 0x7A, 0xBB,
        0x8C, 0x5E, 0x07, 0x9E, 0x09, 0xE2, 0xC8, 0xA8, 0x33, 0x9C};

    // record header 13, handshake header 12, legacy_version 2, random 32
    if ((n < 13 + 12 + 2 + 32) || (22 != in[0]) || (2 != in[13]))
        return false;

    return 0 == memcmp(in + 13 + 12 + 2, hrr, sizeof(hrr));
}
#endif

/*----------------------------------------------------------------------------*/

int test_io_external_ssl_dtls13_cookie_always(void) {

    /* A DTLS 1.3 association protects its peer reflexive candidate only
     * once our cookie was returned to it (dtls_shows_peer): a handshake
     * of the peer which returned none (no HelloRetryRequest needed: its
     * ClientHello had a key share of the group we take) was not protected
     * until done. The server sends a HelloRetryRequest with a cookie to
     * each ClientHello without one (SSL_OP_COOKIE_EXCHANGE), whatever its
     * key shares: each handshake of the peer returns the cookie before it
     * is done. Here with a client which offers a key share of each group
     * of the server, the first one ours. */

#ifdef DTLS1_3_VERSION

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    testrun(OV_ICE_DTLS_PASSIVE == stream->type);
    testrun(ov_dtls_cert_file_fingerprint(OV_TEST_CERT_ONE, OV_HASH_SHA256,
                                          stream->remote.fingerprint,
                                          OV_ICE_DTLS_FINGERPRINT_MAX));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    char tid[13] = {0};
    size_t done = 0;

    const char *groups[] = {
        // a key share of the first group of the server (if there)
        "X25519MLKEM768:X25519",
        "X25519:P-256",
        "P-256",
    };

    for (size_t g = 0; g < sizeof(groups) / sizeof(groups[0]); g++) {

        // a peer reflexive pair of its own, its check not answered
        uint16_t port = 0;
        int peer = test_socket(&port);
        ov_socket_data from = address("127.0.0.1", port);

        snprintf(tid, sizeof(tid), "request-%04u", (unsigned)g);
        size_t len = request_of_peer(stream, buf, sizeof(buf), tid);
        testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
        ssize_t n = receive(peer, in, sizeof(in), NULL);
        testrun(is_success_for(in, n, tid, stream->local.pass, port));

        ov_ice_pair *own = pair_of_port(stream, port);
        testrun(own);
        testrun(0 == own->success_count);

        struct dtls_client client = {0};
        testrun(dtls_client_init(&client, OV_TEST_CERT_ONE,
                                 OV_TEST_CERT_ONE_KEY, false));

        if (1 != SSL_set1_groups_list(client.ssl, groups[g])) {
            ERR_clear_error();
            dtls_client_clear(&client);
            close(peer);
            continue;
        }

        // the ClientHello, without cookie
        client.base = base;
        client.from = &from;
        ERR_clear_error();
        SSL_do_handshake(client.ssl);
        ERR_clear_error();
        client.base = NULL;
        client.from = NULL;

        // the first answer is a HelloRetryRequest, not marked returned so far
        // (checks of the agent are skipped)
        do {
            n = receive(peer, in, sizeof(in), NULL);
        } while ((n > 0) && ((in[0] < 20) || (in[0] > 63)));

        testrun(is_hello_retry_request(in, n));
        testrun(own->dtls.ssl);
        testrun(!ov_dtls_cookie_is_returned(own->dtls.ssl));
        BIO_write(client.rbio, in, (int)n);

        // the ClientHello which returns the cookie: marked before done
        testrun(!dtls_client_step(&client, base, &from, peer, -1));
        testrun(own->dtls.ssl);
        testrun(!own->dtls.verified);
        testrun(ov_dtls_cookie_is_returned(own->dtls.ssl));

        testrun(dtls_client_run(&client, base, &from, peer, -1));
        testrun(own->dtls.verified);
        testrun(0 == strcmp("DTLSv1.3", SSL_get_version(client.ssl)));

        dtls_client_clear(&client);
        close(peer);
        done++;
    }

    testrun(done >= 2);

    testrun(fixture_clear(&f));
#endif
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_rtp(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    // the peer, at the address its check succeeded for
    ov_socket_data from = address("127.0.0.1", 40000);

    srtp_t sender = NULL;
    testrun(srtp_setup(&f, &sender));

    testrun(checked_pair(&f, stream, 40000));
    testrun(checked_pair(&f, ov_node_next(stream), 40000));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t copy[OV_UDP_PAYLOAD_OCTETS] = {0};

    // the peer did not announce its SSRC
    testrun(0 == stream->remote.ssrc);
    testrun(!stream->remote.ssrc_is_seen);
    testrun(0 != stream->local.ssrc);

    size_t len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 1);
    testrun(len > 12 + sizeof(RTP_PAYLOAD));
    memcpy(copy, buf, len);

    testrun(!io_external_rtp(NULL, buf, len, &from));
    testrun(!io_external_rtp(base, NULL, len, &from));
    testrun(!io_external_rtp(base, buf, 0, &from));
    testrun(!io_external_rtp(base, buf, len, NULL));

    /* Not RTP of the peer: less than a header, a header alone, random
     * bytes, a packet which was changed on its way */

    uint8_t junk[200] = {0};
    for (size_t i = 0; i < sizeof(junk); i++)
        junk[i] = (uint8_t)(i * 11 + 3);
    junk[0] = 0x80;
    junk[1] = 100;

    size_t sizes[] = {1, 2, 11, 12, 13, 22, 100, 200};

    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {

        uint8_t in[200] = {0};
        memcpy(in, junk, sizeof(junk));

        testrun(ov_ice_base_i_io_dispatch(base, in, sizes[i], &from),
                "size %zu", sizes[i]);
    }

    memcpy(buf, copy, len);
    buf[14] ^= 0x01;
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));

    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len - 1, &from));

    testrun(0 == f.io.count);

    // what was not authenticated does not take the place of the peer
    testrun(!stream->remote.ssrc_is_seen);
    testrun(0 == stream->remote.ssrc_seen);

    /* RTP of the peer is handed on as RTP with the SSRC of the stream.
     * Its SSRC is the one of the stream from here on. */

    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));

    testrun(delivered(&f, 1, stream->index, stream->local.ssrc));
    testrun(stream->remote.ssrc_is_seen);
    testrun(0x11223344 == stream->remote.ssrc_seen);
    testrun(0 == stream->remote.ssrc);

    // a packet which was received already is not handed on again
    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(1 == f.io.count);

    /* Another SSRC, with the key of the peer: dropped. (A new SSRC in
     * each packet had grown the states libsrtp keeps for the session
     * without end.) */

    for (uint32_t i = 0; i < 20; i++) {

        len = rtp_packet(sender, buf, sizeof(buf), 0x55667700 + i, 1);
        testrun(len > 12);
        testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    }

    testrun(1 == f.io.count);
    testrun(0x11223344 == stream->remote.ssrc_seen);

    // the next packet of the peer
    len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 2);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(delivered(&f, 2, stream->index, stream->local.ssrc));

    /* The same at the socket of the other stream is of that stream. It
     * did not see an SSRC so far. */

    ov_ice_stream *second = ov_node_next(stream);
    testrun(second->local.ssrc != stream->local.ssrc);
    testrun(!second->remote.ssrc_is_seen);

    len = rtp_packet(sender, buf, sizeof(buf), 0x01020304, 1);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &from));

    testrun(delivered(&f, 3, second->index, second->local.ssrc));
    testrun(second->remote.ssrc_is_seen);
    testrun(0x01020304 == second->remote.ssrc_seen);
    testrun(0x11223344 == stream->remote.ssrc_seen);

    /* A peer which announced its SSRC is not pinned to the first one
     * seen: its policy names the SSRC already */

    f.io.count = 0;
    second->remote.ssrc = 0x0a0b0c0d;

    srtp_policy_t announced = second->local.policy;
    announced.ssrc.type = ssrc_specific;
    announced.ssrc.value = second->remote.ssrc;
    testrun(srtp_err_status_ok ==
            srtp_add_stream(f.session->srtp.session, &announced));

    len = rtp_packet(sender, buf, sizeof(buf), 0x0a0b0c0d, 1);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &from));

    testrun(delivered(&f, 1, second->index, second->local.ssrc));
    testrun(0x01020304 == second->remote.ssrc_seen);

    /* A peer without SSRC again: nothing is taken while the stream has
     * no keys, and an SSRC which is in use within the session (the one of
     * the peer of the first stream) is not taken for another stream */

    second->remote.ssrc = 0;
    second->remote.ssrc_is_seen = false;
    second->remote.ssrc_seen = 0;
    second->srtp = OV_ICE_INIT;

    len = rtp_packet(sender, buf, sizeof(buf), 0x01020305, 1);
    memcpy(copy, buf, len);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &from));
    testrun(1 == f.io.count);
    testrun(!second->remote.ssrc_is_seen);

    second->srtp = OV_ICE_COMPLETED;

    size_t other = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 3);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, other, &from));
    testrun(1 == f.io.count);
    testrun(!second->remote.ssrc_is_seen);

    // the one which was dropped without keys is fine with them
    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &from));
    testrun(delivered(&f, 2, second->index, second->local.ssrc));
    testrun(second->remote.ssrc_is_seen);
    testrun(0x01020305 == second->remote.ssrc_seen);
    f.io.count = 1;

    /* Without an SRTP session there is nothing RTP is for */

    srtp_t srtp = f.session->srtp.session;
    f.session->srtp.session = NULL;

    len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 3);
    testrun(!ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(1 == f.io.count);

    f.session->srtp.session = srtp;

    testrun(srtp_err_status_ok == srtp_dealloc(sender));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_rtp_source(void) {

    /* A peer which did not announce its SSRC is taken with the first SSRC
     * authenticated, and each SSRC tried costs keys added to libsrtp and
     * removed again: that is done for datagrams of an address a
     * connectivity check succeeded for only (or of the pair selected), not
     * for whatever is sent to the port from wherever. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    ov_socket_data peer = address("127.0.0.1", 40000);
    ov_socket_data other_port = address("127.0.0.1", 40001);
    ov_socket_data other_host = address("127.0.0.2", 40000);

    srtp_t sender = NULL;
    testrun(srtp_setup(&f, &sender));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t copy[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 1);
    testrun(len > 12);
    memcpy(copy, buf, len);

    // no pair at all
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer));
    testrun(0 == f.io.count);
    testrun(!stream->remote.ssrc_is_seen);

    /* A pair whose check did not succeed (so far): the address is the one
     * of a candidate of the SDP only, nobody answered from there */

    ov_ice_pair *pair = checked_pair(&f, stream, 40000);
    testrun(pair);

    ov_ice_pair_state states[] = {OV_ICE_PAIR_FROZEN, OV_ICE_PAIR_WAITING,
                                  OV_ICE_PAIR_PROGRESS, OV_ICE_PAIR_FAILED};

    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {

        pair->state = states[i];
        memcpy(buf, copy, len);
        testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer));
        testrun(0 == f.io.count);
        testrun(!stream->remote.ssrc_is_seen);
    }

    /* The check succeeded: not from another port, not from another host */

    pair->state = OV_ICE_PAIR_SUCCESS;

    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &other_port));
    testrun(0 == f.io.count);
    testrun(!stream->remote.ssrc_is_seen);

    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &other_host));
    testrun(0 == f.io.count);
    testrun(!stream->remote.ssrc_is_seen);

    // nothing was left within libsrtp: the SSRC is still to be taken
    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer));
    testrun(delivered(&f, 1, stream->index, stream->local.ssrc));
    testrun(stream->remote.ssrc_is_seen);
    testrun(0x11223344 == stream->remote.ssrc_seen);

    /* Once the SSRC is the one of the stream, SRTP authenticates each
     * packet with keys which are there already: the source is not looked
     * at (the peer may send over another pair) */

    len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 2);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &other_port));
    testrun(delivered(&f, 2, stream->index, stream->local.ssrc));

    /* The pair selected is taken, whatever its state is */

    ov_ice_stream *second = ov_node_next(stream);
    ov_ice_pair *pair2 = checked_pair(&f, second, 40002);
    testrun(pair2);
    pair2->state = OV_ICE_PAIR_WAITING;

    ov_socket_data peer2 = address("127.0.0.1", 40002);

    len = rtp_packet(sender, buf, sizeof(buf), 0x01020304, 1);
    memcpy(copy, buf, len);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &peer2));
    testrun(2 == f.io.count);
    testrun(!second->remote.ssrc_is_seen);

    // the address of the peer of the other stream is not one of this one
    second->selected = pair2;
    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &peer));
    testrun(2 == f.io.count);
    testrun(!second->remote.ssrc_is_seen);

    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &peer2));
    testrun(delivered(&f, 3, second->index, second->local.ssrc));
    testrun(second->remote.ssrc_is_seen);
    second->selected = NULL;

    /* A pair of the relayed candidate is the path over the TURN server:
     * what arrives at the socket itself is not of that pair */

    stream->remote.ssrc_is_seen = false;
    stream->remote.ssrc_seen = 0;
    testrun(srtp_err_status_ok ==
            srtp_remove_stream(f.session->srtp.session, htonl(0x11223344)));
    pair->state = OV_ICE_PAIR_FAILED;

    ov_ice_candidate *relayed = server_candidate(base, OV_ICE_RELAYED, 3478);
    testrun(relayed);
    ov_ice_candidate *remote3 = remote_candidate(stream, 40003, 900);
    testrun(remote3);
    ov_ice_pair *of_relay = ov_ice_pair_create(stream, relayed, remote3);
    testrun(of_relay);
    of_relay->state = OV_ICE_PAIR_SUCCESS;

    ov_socket_data peer3 = address("127.0.0.1", 40003);

    len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 3);
    memcpy(copy, buf, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer3));
    testrun(3 == f.io.count);
    testrun(!stream->remote.ssrc_is_seen);

    // as the data of a Data indication of the server
    base->relay = relayed;
    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer3));
    base->relay = NULL;
    testrun(delivered(&f, 4, stream->index, stream->local.ssrc));
    testrun(stream->remote.ssrc_is_seen);

    testrun(srtp_err_status_ok == srtp_dealloc(sender));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool answer_in(struct fixture *f, const char *ssrc_first) {

    /* The answer of the peer, with an SSRC line for the first stream if
     * given */

    char buffer[2000] = {0};

    snprintf(buffer, sizeof(buffer),
             "v=0\r\n"
             "o=- 1 1 IN IP4 0.0.0.0\r\n"
             "s=-\r\n"
             "t=0 0\r\n"
             "a=ice-options:trickle\r\n"
             "a=ice-ufrag:" PEER_UFRAG "\r\n"
             "a=ice-pwd:" PEER_PASS "\r\n"
             "a=fingerprint:sha-256 "
             "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"
             "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
             "a=rtpmap:100 opus/48000/2\r\n"
             "a=setup:active\r\n"
             "%s"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
             "a=rtpmap:100 opus/48000/2\r\n"
             "a=setup:active\r\n",
             ssrc_first ? ssrc_first : "");

    ov_sdp_session *sdp = ov_sdp_parse(buffer, strlen(buffer));
    if (!sdp)
        return false;

    bool result = ov_ice_session_process_answer_in(f->session, sdp);
    ov_sdp_session_free(sdp);
    return result;
}

/*----------------------------------------------------------------------------*/

int test_io_external_rtp_probe_flood(void) {

    /* The address of the peer is spoofed with a new SSRC in each packet,
     * none with the keys of the stream: libsrtp gets no stream for any of
     * them, and the first packet of the peer after them is taken at once */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;
    srtp_t srtp = f.session->srtp.session;
    uint32_t roc = 0;

    ov_socket_data peer = address("127.0.0.1", 40000);

    testrun(answer_in(&f, NULL));
    testrun(0 == stream->remote.ssrc);

    srtp_t sender = NULL;
    testrun(srtp_setup(&f, &sender));
    testrun(checked_pair(&f, stream, 40000));
    testrun(!stream->remote.ssrc_probe);

    uint8_t key[30] = {0};
    memset(key, 0x55, sizeof(key));
    srtp_policy_t policy = {0};
    srtp_crypto_policy_set_rtp_default(&policy.rtp);
    srtp_crypto_policy_set_rtcp_default(&policy.rtcp);
    policy.ssrc.type = ssrc_any_outbound;
    policy.key = key;
    srtp_t spoofer = NULL;
    testrun(srtp_err_status_ok == srtp_create(&spoofer, &policy));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t len = 0;

    for (uint32_t i = 0; i < 1000; i++) {

        len = rtp_packet(spoofer, buf, sizeof(buf), 0x50000000 + i, 1);
        testrun(len > 12);
        testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer));
    }

    testrun(0 == f.io.count);
    testrun(!stream->remote.ssrc_is_seen);
    testrun(stream->remote.ssrc_probe);
    testrun(srtp_err_status_ok != srtp_get_stream_roc(srtp, 0x50000000, &roc));
    testrun(srtp_err_status_ok != srtp_get_stream_roc(srtp, 0x500003e7, &roc));
    testrun(srtp_err_status_ok !=
            srtp_get_stream_roc(stream->remote.ssrc_probe, 0x50000000, &roc));

    /* The probe is made with the keys it is used with: freed whenever
     * they may change, e.g. with an SSRC of the answer, and made anew */

    testrun(answer_in(&f, "a=ssrc:4321 cname:peer\r\n"));
    testrun(4321 == stream->remote.ssrc);
    testrun(!stream->remote.ssrc_probe);
    testrun(answer_in(&f, NULL));
    testrun(0 == stream->remote.ssrc);

    len = rtp_packet(spoofer, buf, sizeof(buf), 0x50000000, 2);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer));
    testrun(stream->remote.ssrc_probe);
    testrun(0 == f.io.count);

    len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 1);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer));
    testrun(delivered(&f, 1, stream->index, stream->local.ssrc));
    testrun(stream->remote.ssrc_is_seen);
    testrun(0x11223344 == stream->remote.ssrc_seen);
    testrun(!stream->remote.ssrc_probe);
    testrun(srtp_err_status_ok == srtp_get_stream_roc(srtp, 0x11223344, &roc));

    len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 2);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer));
    testrun(delivered(&f, 2, stream->index, stream->local.ssrc));

    testrun(srtp_err_status_ok == srtp_dealloc(spoofer));
    testrun(srtp_err_status_ok == srtp_dealloc(sender));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_rtp_failed_stream(void) {

    /* Keys of a stream whose keys failed are not used, even if some are
     * left within libsrtp */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    ov_socket_data peer = address("127.0.0.1", 40000);

    srtp_t sender = NULL;
    testrun(srtp_setup(&f, &sender));
    testrun(checked_pair(&f, stream, 40000));

    stream->remote.ssrc = 0x0a0b0c0d;
    srtp_policy_t announced = stream->local.policy;
    announced.ssrc.type = ssrc_specific;
    announced.ssrc.value = stream->remote.ssrc;
    testrun(srtp_err_status_ok ==
            srtp_add_stream(f.session->srtp.session, &announced));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t copy[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t len = rtp_packet(sender, buf, sizeof(buf), 0x0a0b0c0d, 1);
    memcpy(copy, buf, len);

    ov_ice_state states[] = {OV_ICE_FAILED, OV_ICE_INIT, OV_ICE_RUNNING};

    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {

        stream->srtp = states[i];
        memcpy(buf, copy, len);
        testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer));
        testrun(0 == f.io.count);
    }

    stream->srtp = OV_ICE_COMPLETED;
    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &peer));
    testrun(delivered(&f, 1, stream->index, stream->local.ssrc));

    testrun(srtp_err_status_ok == srtp_dealloc(sender));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_rtp_answer_again(void) {

    /* The answer of the peer is processed again while media runs (the
     * signaling repeats it, or updates it). A peer without SSRC stays the
     * one it was seen as: its SSRC was forgotten, but not its keys within
     * libsrtp, which were added a second time for the next packet - with
     * a new replay window, so a packet received already was taken again. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;
    srtp_t srtp = f.session->srtp.session;

    ov_socket_data from = address("127.0.0.1", 40000);

    testrun(answer_in(&f, NULL));
    testrun(0 == stream->remote.ssrc);

    srtp_t sender = NULL;
    testrun(srtp_setup(&f, &sender));
    testrun(checked_pair(&f, stream, 40000));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t copy[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 1);
    memcpy(copy, buf, len);

    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(delivered(&f, 1, stream->index, stream->local.ssrc));
    testrun(stream->remote.ssrc_is_seen);

    testrun(answer_in(&f, NULL));

    // the packet received already is not taken again
    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(1 == f.io.count);

    testrun(stream->remote.ssrc_is_seen);
    testrun(0x11223344 == stream->remote.ssrc_seen);

    // the next one is, another SSRC is not
    len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 2);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(delivered(&f, 2, stream->index, stream->local.ssrc));

    len = rtp_packet(sender, buf, sizeof(buf), 0x55667788, 1);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(2 == f.io.count);

    // the keys are within libsrtp once
    testrun(srtp_err_status_ok == srtp_remove_stream(srtp, htonl(0x11223344)));
    testrun(srtp_err_status_ok != srtp_remove_stream(srtp, htonl(0x11223344)));

    srtp_policy_t policy = stream->local.policy;
    policy.ssrc.type = ssrc_specific;
    policy.ssrc.value = 0x11223344;
    testrun(srtp_err_status_ok == srtp_add_stream(srtp, &policy));

    /* The answer announces an SSRC now: the keys of the stream are the
     * keys of that SSRC, the one seen before is gone with its keys */

    testrun(answer_in(&f, "a=ssrc:4321 cname:peer\r\n"));
    testrun(4321 == stream->remote.ssrc);
    testrun(!stream->remote.ssrc_is_seen);
    testrun(0 == stream->remote.ssrc_seen);
    testrun(srtp_err_status_ok != srtp_remove_stream(srtp, htonl(0x11223344)));

    len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 3);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(2 == f.io.count);

    len = rtp_packet(sender, buf, sizeof(buf), 4321, 1);
    memcpy(copy, buf, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(delivered(&f, 3, stream->index, stream->local.ssrc));

    // the same answer again changes nothing
    testrun(answer_in(&f, "a=ssrc:4321 cname:peer\r\n"));

    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(3 == f.io.count);

    len = rtp_packet(sender, buf, sizeof(buf), 4321, 2);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(delivered(&f, 4, stream->index, stream->local.ssrc));

    /* No SSRC any longer: the keys of the one announced are removed, the
     * first SSRC authenticated is taken */

    testrun(answer_in(&f, NULL));
    testrun(0 == stream->remote.ssrc);
    testrun(!stream->remote.ssrc_is_seen);
    testrun(srtp_err_status_ok != srtp_remove_stream(srtp, htonl(4321)));

    len = rtp_packet(sender, buf, sizeof(buf), 0x0a0b0c0d, 1);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(delivered(&f, 5, stream->index, stream->local.ssrc));
    testrun(stream->remote.ssrc_is_seen);
    testrun(0x0a0b0c0d == stream->remote.ssrc_seen);

    testrun(srtp_err_status_ok == srtp_dealloc(sender));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_rtp_answer_seen_ssrc(void) {

    /* The peer is seen with an SSRC first, and announces that one in an
     * answer later on: the keys within libsrtp are kept as they are, with
     * the rollover counter and the replay window of the SSRC. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;
    srtp_t srtp = f.session->srtp.session;
    uint32_t roc = 0;

    ov_socket_data from = address("127.0.0.1", 40000);

    testrun(answer_in(&f, NULL));
    testrun(0 == stream->remote.ssrc);

    srtp_t sender = NULL;
    testrun(srtp_setup(&f, &sender));
    testrun(checked_pair(&f, stream, 40000));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t copy[OV_UDP_PAYLOAD_OCTETS] = {0};

    // the sequence number wraps: rollover counter 1
    uint16_t seq[] = {65534, 65535, 0, 1};
    size_t len = 0;

    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {

        len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, seq[i]);
        testrun(len > 12);
        memcpy(copy, buf, len);
        testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
        testrun(delivered(&f, i + 1, stream->index, stream->local.ssrc));
    }

    testrun(stream->remote.ssrc_is_seen);
    testrun(0x11223344 == stream->remote.ssrc_seen);
    testrun(srtp_err_status_ok == srtp_get_stream_roc(srtp, 0x11223344, &roc));
    testrun(1 == roc);

    char line[100] = {0};
    snprintf(line, sizeof(line), "a=ssrc:%u cname:peer\r\n", 0x11223344u);
    testrun(answer_in(&f, line));
    testrun(0x11223344 == stream->remote.ssrc);
    testrun(!stream->remote.ssrc_is_seen);
    testrun(0 == stream->remote.ssrc_seen);
    testrun(ssrc_specific == stream->local.policy.ssrc.type);
    testrun(0x11223344 == stream->local.policy.ssrc.value);

    roc = 0;
    testrun(srtp_err_status_ok == srtp_get_stream_roc(srtp, 0x11223344, &roc));
    testrun(1 == roc);

    // the packet received last is not taken again
    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(4 == f.io.count);

    // the next one is, with rollover counter 1
    len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 2);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(delivered(&f, 5, stream->index, stream->local.ssrc));

    // the same answer again changes nothing
    testrun(answer_in(&f, line));
    len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 3);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(delivered(&f, 6, stream->index, stream->local.ssrc));

    // the keys are within libsrtp once
    testrun(srtp_err_status_ok == srtp_remove_stream(srtp, htonl(0x11223344)));
    testrun(srtp_err_status_ok != srtp_remove_stream(srtp, htonl(0x11223344)));

    testrun(srtp_err_status_ok == srtp_dealloc(sender));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_rtp_answer_ssrc_in_use(void) {

    /* An answer announces, for one stream, an SSRC which is in use within
     * the session: the one of the peer of another stream, or the one this
     * side sends with. libsrtp has one set of keys for an SSRC, so none
     * were added - but the SSRC was noted as the one of the stream, and
     * the next answer removed "its" keys: the ones of the other stream,
     * or the ones for sending. Such an SSRC is not the one of the stream. */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_stream *second = ov_node_next(stream);
    testrun(second);
    testrun(second->bases);

    srtp_t srtp = f.session->srtp.session;

    ov_socket_data from2 = address("127.0.0.1", 40001);

    testrun(answer_in(&f, NULL));

    srtp_t sender = NULL;
    testrun(srtp_setup(&f, &sender));
    testrun(checked_pair(&f, second, 40001));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    char line[100] = {0};

    // the peer of the second stream is seen with its SSRC
    size_t len = rtp_packet(sender, buf, sizeof(buf), 0x22220000, 1);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &from2));
    testrun(delivered(&f, 1, second->index, second->local.ssrc));
    testrun(second->remote.ssrc_is_seen);
    testrun(0x22220000 == second->remote.ssrc_seen);

    // the keys the first stream sends with, as after DTLS
    srtp_policy_t out = stream->local.policy;
    out.ssrc.type = ssrc_specific;
    out.ssrc.value = stream->local.ssrc;
    out.next = NULL;
    testrun(srtp_err_status_ok == srtp_add_stream(srtp, &out));

    /* The SSRC of the peer of the second stream, announced for the first
     * one: not taken. The stream is one without SSRC announced. */

    snprintf(line, sizeof(line), "a=ssrc:%u cname:peer\r\n", 0x22220000u);
    testrun(answer_in(&f, line));
    testrun(0 == stream->remote.ssrc);
    testrun(!stream->remote.ssrc_is_seen);
    testrun(ssrc_any_inbound == stream->local.policy.ssrc.type);

    // the next answer, with an SSRC which is free
    testrun(answer_in(&f, "a=ssrc:4321 cname:peer\r\n"));
    testrun(4321 == stream->remote.ssrc);

    // the second stream still has its keys
    testrun(second->remote.ssrc_is_seen);
    len = rtp_packet(sender, buf, sizeof(buf), 0x22220000, 2);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &from2));
    testrun(delivered(&f, 2, second->index, second->local.ssrc));

    /* The SSRC this side sends with: the same. The keys of the SSRC
     * announced before are gone, the ones for sending are not. */

    snprintf(line, sizeof(line), "a=ssrc:%u cname:peer\r\n",
             stream->local.ssrc);
    testrun(answer_in(&f, line));
    testrun(0 == stream->remote.ssrc);
    testrun(srtp_err_status_ok != srtp_remove_stream(srtp, htonl(4321)));

    testrun(answer_in(&f, "a=ssrc:4321 cname:peer\r\n"));
    testrun(4321 == stream->remote.ssrc);

    // ... and the SSRC the second stream sends with
    snprintf(line, sizeof(line), "a=ssrc:%u cname:peer\r\n",
             second->local.ssrc);
    testrun(answer_in(&f, line));
    testrun(0 == stream->remote.ssrc);
    testrun(answer_in(&f, NULL));

    testrun(srtp_err_status_ok ==
            srtp_remove_stream(srtp, htonl(stream->local.ssrc)));

    len = rtp_packet(sender, buf, sizeof(buf), 0x22220000, 3);
    testrun(ov_ice_base_i_io_dispatch(second->bases, buf, len, &from2));
    testrun(delivered(&f, 3, second->index, second->local.ssrc));

    testrun(srtp_err_status_ok == srtp_dealloc(sender));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_rtcp(void) {

    g_rtcp_unprotect_calls = 0;

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;

    ov_socket_data from = address("127.0.0.1", 40000);

    srtp_t sender = NULL;
    testrun(srtp_setup(&f, &sender));
    testrun(checked_pair(&f, stream, 40000));

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t copy[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t len = rtcp_packet(sender, buf, sizeof(buf), 0x11223344);
    testrun(len >= 16);
    testrun(0x80 == buf[0]);
    testrun(201 == buf[1]);
    memcpy(copy, buf, len);

    testrun(!io_external_rtcp(NULL, buf, len, &from));
    testrun(!io_external_rtcp(base, NULL, len, &from));
    testrun(!io_external_rtcp(base, buf, len, NULL));

    /* RTCP from an unchecked foreign address is ignored before reaching
     * srtp_unprotect_rtcp, so it cannot decrypt or mutate replay state. */
    ov_socket_data foreign = address("127.0.0.1", 40001);
    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &foreign));
    testrun(0 == memcmp(buf, copy, len));

    /* RTCP shares the port with RTP. It is taken as what it is: nothing
     * of it is handed on as RTP, and its SSRC is not the one RTP is
     * pinned to - neither of the peer, nor of whoever else, nor
     * truncated */

    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));

    // again, and changed on its way
    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));

    memcpy(buf, copy, len);
    buf[len - 1] ^= 0x01;
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));

    for (size_t size = 2; size < len; size++) {

        memcpy(buf, copy, len);
        testrun(ov_ice_base_i_io_dispatch(base, buf, size, &from), "size %zu",
                size);
    }

    // each packet type of RTCP
    for (size_t type = 192; type <= 223; type++) {

        memset(buf, 0x5a, 64);
        buf[0] = 0x80;
        buf[1] = type;
        testrun(ov_ice_base_i_io_dispatch(base, buf, 64, &from));
    }

    testrun(0 == f.io.count);
    testrun(!stream->remote.ssrc_is_seen);
    testrun(0 == stream->remote.ssrc_seen);

    /* No SSRC of the peer learned yet: each RTCP packet was dropped before
     * it reached the session-wide srtp_t */
    testrun(0 == g_rtcp_unprotect_calls);

    /* RTP of the peer still is RTP */

    len = rtp_packet(sender, buf, sizeof(buf), 0x11223344, 1);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(delivered(&f, 1, stream->index, stream->local.ssrc));
    testrun(stream->remote.ssrc_is_seen);
    testrun(0x11223344 == stream->remote.ssrc_seen);

    /* The SSRC learned: its RTCP is unprotected, the one of an unknown SSRC
     * is dropped before srtp_unprotect_rtcp */
    uint8_t rtcp[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t rtcp_len = rtcp_packet(sender, rtcp, sizeof(rtcp), 0x11223344);
    testrun(rtcp_len >= 16);
    testrun(ov_ice_base_i_io_dispatch(base, rtcp, rtcp_len, &from));
    testrun(1 == g_rtcp_unprotect_calls);

    rtcp_len = rtcp_packet(sender, rtcp, sizeof(rtcp), 0x55667788);
    testrun(rtcp_len >= 16);
    testrun(ov_ice_base_i_io_dispatch(base, rtcp, rtcp_len, &from));
    testrun(1 == g_rtcp_unprotect_calls);

    // an SSRC of the peer configured: the one taken, the one seen is not
    stream->remote.ssrc = 0x55667788;
    rtcp_len = rtcp_packet(sender, rtcp, sizeof(rtcp), 0x11223344);
    testrun(ov_ice_base_i_io_dispatch(base, rtcp, rtcp_len, &from));
    testrun(1 == g_rtcp_unprotect_calls);
    rtcp_len = rtcp_packet(sender, rtcp, sizeof(rtcp), 0x55667788);
    testrun(ov_ice_base_i_io_dispatch(base, rtcp, rtcp_len, &from));
    testrun(2 == g_rtcp_unprotect_calls);
    stream->remote.ssrc = 0;
    testrun(1 == f.io.count);

    /* No SRTP session: nothing to do, which is no error */

    srtp_t srtp = f.session->srtp.session;
    f.session->srtp.session = NULL;

    memcpy(buf, copy, len);
    testrun(ov_ice_base_i_io_dispatch(base, buf, len, &from));
    testrun(1 == f.io.count);

    f.session->srtp.session = srtp;

    testrun(srtp_err_status_ok == srtp_dealloc(sender));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external(void) {

    /* What arrives at the socket, read by the base itself */

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;
    uint16_t base_port = base->local.data.port;

    uint16_t port = 0;
    int peer = test_socket(&port);

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    // not a base
    testrun(!io_external(base->socket, OV_EVENT_IO_IN, NULL));
    testrun(!io_external(base->socket, OV_EVENT_IO_IN, stream));

    // nothing to read: the socket does not block
    testrun(O_NONBLOCK & fcntl(base->socket, F_GETFL));
    testrun(!io_external(base->socket, OV_EVENT_IO_IN, base));

    /* A request without credentials: the answer goes to where the
     * datagram came from */

    size_t len = message_encode(buf, sizeof(buf), STUN_BINDING,
                                (uint8_t *)"request-0001", 0);
    testrun(send_to(peer, base_port, buf, len));
    testrun(readable(base->socket));

    // whatever was left of a packet over a relay is gone
    base->relay = f.host;

    testrun(io_external(base->socket, OV_EVENT_IO_IN, base));
    testrun(NULL == base->relay);

    uint16_t source = 0;
    ssize_t n = receive(peer, in, sizeof(in), &source);
    testrun(400 == error_of(in, n, "request-0001"));
    testrun(source == base_port);

    // read, and nothing else is there
    testrun(!io_external(base->socket, OV_EVENT_IO_IN, base));

    /* The check of the peer: its address is the one the datagram has */

    len = request_of_peer(stream, buf, sizeof(buf), "request-0002");
    testrun(send_to(peer, base_port, buf, len));
    testrun(readable(base->socket));
    testrun(io_external(base->socket, OV_EVENT_IO_IN, base));

    n = receive(peer, in, sizeof(in), &source);
    testrun(is_success_for(in, n, "request-0002", stream->local.pass, port));
    testrun(source == base_port);

    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(port == stream->candidates.remote->port);
    testrun(0 == strcmp("127.0.0.1", stream->candidates.remote->addr));
    testrun(OV_ICE_PEER_REFLEXIVE == stream->candidates.remote->type);

    // (the check which was triggered by it)
    n = receive(peer, in, sizeof(in), NULL);
    testrun(n > 20);
    testrun(ov_stun_frame_class_is_request(in, n));

    /* Datagrams which are nothing: each one is read, none is answered,
     * and the base is there for the next */

    const struct {

        uint8_t bytes[16];
        size_t size;

    } junk[] = {{{0x00}, 1},
                {{0x01, 0x01, 0x00, 0x00}, 4},
                {{0x16, 0xfe, 0xfd, 0x00}, 4},
                {{0x40, 0x00, 0x00, 0x04}, 8},
                {{0x80, 0x64, 0x00, 0x01}, 16},
                {{0x80, 0xc8, 0x00, 0x01}, 16},
                {{0xff, 0xff, 0xff, 0xff}, 4}};

    for (size_t i = 0; i < sizeof(junk) / sizeof(junk[0]); i++) {

        testrun(send_to(peer, base_port, junk[i].bytes, junk[i].size));
        testrun(readable(base->socket));
        testrun(io_external(base->socket, OV_EVENT_IO_IN, base), "junk %zu",
                i);
        testrun(!io_external(base->socket, OV_EVENT_IO_IN, base));
    }

    // an empty datagram is read as well
    testrun(send_to(peer, base_port, buf, 0));
    testrun(readable(base->socket));
    testrun(!io_external(base->socket, OV_EVENT_IO_IN, base));

    /* A datagram larger than the buffer is dropped, not processed cut: a
     * request without credentials in front of it is not answered */

    uint8_t *large = calloc(1, OV_UDP_PAYLOAD_OCTETS + 1000);
    testrun(large);
    len = message_encode(large, OV_UDP_PAYLOAD_OCTETS + 1000, STUN_BINDING,
                         (uint8_t *)"request-trnc", 0);
    testrun(len > 0);
    testrun(send_to(peer, base_port, large, OV_UDP_PAYLOAD_OCTETS + 1000));
    free(large);
    testrun(readable(base->socket));
    testrun(io_external(base->socket, OV_EVENT_IO_IN, base));
    testrun(!io_external(base->socket, OV_EVENT_IO_IN, base));

    int pending = -1;
    testrun(0 == ioctl(base->socket, FIONREAD, &pending));
    testrun(0 == pending);

    testrun(nothing_pending(peer));
    testrun(0 == f.io.count);
    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(ov_ice_base_cast(base));
    testrun(base == stream->bases);

    /* The loop calls it for the socket: the base registered itself */

    len = message_encode(buf, sizeof(buf), STUN_BINDING,
                         (uint8_t *)"request-0003", 0);
    testrun(send_to(peer, base_port, buf, len));
    testrun(readable(base->socket));

    for (size_t i = 0; i < 100; i++) {

        f.loop->run(f.loop, 5 * 1000);

        pending = -1;
        testrun(0 == ioctl(base->socket, FIONREAD, &pending));

        if (0 == pending)
            break;
    }

    testrun(0 == pending);

    // (checks of the session MAY have been sent meanwhile)
    bool answered = false;

    for (size_t i = 0; i < 100; i++) {

        n = receive(peer, in, sizeof(in), NULL);
        testrun(n >= 20);

        if (400 == error_of(in, n, "request-0003")) {
            answered = true;
            break;
        }
    }

    testrun(answered);

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_close(void) {

    /* A socket which is closed or failed: its base is gone, with its
     * candidates and their pairs */

    struct fixture f;
    testrun(fixture_init(&f));

    uint8_t events[] = {OV_EVENT_IO_CLOSE, OV_EVENT_IO_ERR,
                        OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE};

    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); i++) {

        ov_ice_stream *stream = f.stream;

        uint16_t port = 0;
        int fd = test_socket(&port);

        ov_ice_base *base = ov_ice_base_create(stream, fd);
        testrun(base);
        testrun(2 == ov_node_count(stream->bases));
        testrun(2 == ov_node_count(stream->candidates.local));

        ov_ice_candidate *host = ov_list_get(base->candidates, 1);
        ov_ice_candidate *remote = remote_candidate(stream, 40000 + i, 1000);
        testrun(host && remote);

        ov_ice_pair *pair = ov_ice_pair_create(stream, host, remote);
        testrun(pair);
        testrun(ov_ice_pair_create(stream, f.host, remote));
        testrun(2 == ov_node_count(stream->pairs));

        // the last one is the pair in use: the session failed with it
        const bool in_use = (i + 1 == sizeof(events) / sizeof(events[0]));
        if (in_use) stream->selected = pair;
        testrun(!stream->session->drop_pending);

        ov_ice_candidate *c =
            server_candidate(base, OV_ICE_SERVER_REFLEXIVE, 3478);
        testrun(c);
        testrun(ov_ice_transaction_create(f.ice, c->transaction_id, 13, c));

        uint8_t tid[13] = {0};
        memcpy(tid, c->transaction_id, 12);

        testrun(io_external(fd, events[i], base));
        testrun(NULL == stream->selected);
        testrun(in_use == stream->session->drop_pending);
        testrun(in_use == (OV_ICE_FAILED == stream->session->state));

        testrun(-1 == fcntl(fd, F_GETFD));
        testrun(1 == ov_node_count(stream->bases));
        testrun(f.base == stream->bases);
        testrun(1 == ov_node_count(stream->candidates.local));
        testrun(f.host == stream->candidates.local);
        testrun(1 == ov_node_count(stream->pairs));
        testrun(f.host == stream->pairs->local);
        testrun(NULL == ov_ice_transaction_peek(f.ice, tid));

        // the candidates of the peer are not of the base
        testrun(1 == ov_node_count(stream->candidates.remote));
        testrun(NULL == ov_ice_candidate_free(remote));
        testrun(NULL == stream->pairs);
    }

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_create(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_stream *second = ov_node_next(stream);

    /* The base of the fixture: the socket gathered for the interface */

    ov_ice_base *base = f.base;

    testrun(ov_ice_base_cast(base));
    testrun(base->stream == stream);
    testrun(base->socket >= 0);
    testrun(0 != base->uuid[0]);
    testrun(0 == strcmp("127.0.0.1", base->local.data.host));
    testrun(0 != base->local.data.port);
    testrun(AF_INET == base->local.data.sa.ss_family);
    testrun(NULL == base->relay);
    testrun(0 == base->stun_unauth_tokens);

    testrun(1 == ov_list_count(base->candidates));
    testrun(f.host == stream->candidates.local);
    testrun(OV_ICE_HOST == f.host->type);
    testrun(UDP == f.host->transport);
    testrun(1 == f.host->component_id);
    testrun(f.host->base == base);
    testrun(f.host->stream == stream);
    testrun(base->local.data.port == f.host->port);
    testrun(0 == strcmp("127.0.0.1", f.host->addr));
    testrun(OV_ICE_GATHERING_SUCCESS == f.host->gathering);
    testrun(OV_TIMER_INVALID == f.host->server.timer.keepalive);
    testrun(0 != f.host->priority);
    testrun(32 == strlen((char *)f.host->foundation));

    /* Nothing to create a base of */

    uint16_t port = 0;
    int fd = test_socket(&port);

    testrun(NULL == ov_ice_base_create(NULL, fd));
    testrun(NULL == ov_ice_base_create(stream, -1));
    testrun(NULL == ov_ice_base_create(NULL, -1));

    // not a socket
    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));
    testrun(NULL == ov_ice_base_create(stream, fds[0]));

    // still open, and of the caller
    testrun(-1 != fcntl(fds[0], F_GETFD));
    testrun(-1 != fcntl(fd, F_GETFD));
    close(fds[0]);
    close(fds[1]);

    testrun(1 == ov_node_count(stream->bases));
    testrun(1 == ov_node_count(stream->candidates.local));

    /* A second socket for the stream: a base of its own, with a host
     * candidate of the same foundation - the same type, address and
     * protocol (RFC 8445 5.1.1.3). So it is for the other stream. */

    ov_ice_base *base2 = ov_ice_base_create(stream, fd);
    testrun(base2);
    testrun(base2 != base);
    testrun(fd == base2->socket);
    testrun(port == base2->local.data.port);
    testrun(base2->stream == stream);
    testrun(0 != strcmp(base->uuid, base2->uuid));

    testrun(2 == ov_node_count(stream->bases));
    testrun(2 == ov_node_count(stream->candidates.local));
    testrun(1 == ov_node_count(second->bases));

    ov_ice_candidate *host2 = ov_list_get(base2->candidates, 1);
    testrun(host2);
    testrun(host2 != f.host);
    testrun(host2->base == base2);
    testrun(port == host2->port);
    testrun(OV_ICE_GATHERING_SUCCESS == host2->gathering);
    testrun(0 == memcmp(host2->foundation, f.host->foundation, 32));

    ov_ice_candidate *host3 = ov_list_get(second->bases->candidates, 1);
    testrun(host3);
    testrun(0 == memcmp(host3->foundation, f.host->foundation, 32));

    // the socket does not block whoever reads it
    testrun(O_NONBLOCK & fcntl(fd, F_GETFL));

    /* What is sent to the socket is read once the loop runs */

    uint16_t peer_port = 0;
    int peer = test_socket(&peer_port);

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = message_encode(buf, sizeof(buf), STUN_BINDING,
                                (uint8_t *)"request-0001", 0);
    testrun(send_to(peer, port, buf, len));
    testrun(readable(fd));

    int pending = -1;

    for (size_t i = 0; i < 100; i++) {

        f.loop->run(f.loop, 5 * 1000);

        testrun(0 == ioctl(fd, FIONREAD, &pending));

        if (0 == pending)
            break;
    }

    testrun(0 == pending);

    /* Freed: the loop does not read the socket any longer, which is
     * closed. (A socket of the test with the same number is not read
     * by the base which is gone.) */

    testrun(NULL == ov_ice_base_free(base2));
    testrun(-1 == fcntl(fd, F_GETFD));
    testrun(1 == ov_node_count(stream->bases));
    testrun(1 == ov_node_count(stream->candidates.local));

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_cast(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    testrun(NULL == ov_ice_base_cast(NULL));
    testrun(NULL == ov_ice_base_cast(f.ice));
    testrun(NULL == ov_ice_base_cast(f.session));
    testrun(NULL == ov_ice_base_cast(f.stream));
    testrun(NULL == ov_ice_base_cast(f.host));
    testrun(f.base == ov_ice_base_cast(f.base));

    ov_node node = {.type = OV_ICE_BASE_MAGIC_BYTES};
    testrun((void *)&node == ov_ice_base_cast(&node));

    node.type = OV_ICE_BASE_MAGIC_BYTES + 1;
    testrun(NULL == ov_ice_base_cast(&node));

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_free(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;
    int fd = base->socket;

    // what is no base is not freed
    testrun(NULL == ov_ice_base_free(NULL));
    testrun(stream == ov_ice_base_free(stream));
    testrun(f.host == ov_ice_base_free(f.host));
    testrun(ov_ice_stream_cast(stream));
    testrun(ov_ice_candidate_cast(f.host));
    testrun(-1 != fcntl(fd, F_GETFD));

    /* Whatever points to the base or its candidates is gone with it:
     * pairs, checks which are triggered or valid, transactions which
     * wait for an answer, and the relay which was used last */

    uint16_t port = 0;
    int server = test_socket(&port);

    ov_ice_candidate *remote = remote_candidate(stream, 40000, 1000);
    ov_ice_candidate *reflexive =
        server_candidate(base, OV_ICE_SERVER_REFLEXIVE, port);
    ov_ice_candidate *relayed = server_candidate(base, OV_ICE_RELAYED, port);
    testrun(remote && reflexive && relayed);

    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);
    testrun(ov_list_push(stream->valid, pair));
    testrun(ov_list_queue_push(stream->trigger, pair));

    testrun(ov_ice_transaction_create(f.ice, pair->transaction_id, 13, pair));
    testrun(ov_ice_base_send_stun_binding_request(base, reflexive));

    uint8_t tid_pair[13] = {0};
    uint8_t tid_candidate[13] = {0};
    memcpy(tid_pair, pair->transaction_id, 12);
    memcpy(tid_candidate, reflexive->transaction_id, 12);

    base->relay = relayed;

    testrun(3 == ov_list_count(base->candidates));
    testrun(3 == ov_node_count(stream->candidates.local));

    testrun(NULL == ov_ice_base_free(base));

    testrun(-1 == fcntl(fd, F_GETFD));
    testrun(NULL == stream->bases);
    testrun(NULL == stream->candidates.local);
    testrun(NULL == stream->pairs);
    testrun(0 == ov_list_count(stream->valid));
    testrun(0 == ov_list_count(stream->trigger));
    testrun(NULL == ov_ice_transaction_peek(f.ice, tid_pair));
    testrun(NULL == ov_ice_transaction_peek(f.ice, tid_candidate));

    // of the peer, and of the stream
    testrun(remote == stream->candidates.remote);

    /* No allocation at the server: the request which was sent before
     * is all it got */

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = receive(server, in, sizeof(in), NULL);
    testrun(20 == n);
    testrun(STUN_BINDING == ov_stun_frame_get_method(in, n));
    testrun(nothing_pending(server));

    // the other stream is as it was
    ov_ice_stream *second = ov_node_next(stream);
    testrun(1 == ov_node_count(second->bases));
    testrun(1 == ov_node_count(second->candidates.local));

    close(server);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_edge_states(void) {

    struct fixture f;
    testrun(fixture_init(&f));

    ov_ice_stream *stream = f.stream;
    ov_ice_base *base = f.base;
    int fd = base->socket;

    uint16_t port = 0;
    int peer = test_socket(&port);
    ov_socket_data from = address("127.0.0.1", port);

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    /* A socket which is writable is nothing to act on: the base stays */

    testrun(io_external(fd, OV_EVENT_IO_OUT, base));
    testrun(base == stream->bases);
    testrun(-1 != fcntl(fd, F_GETFD));

    /* No socket, nothing to read */

    base->socket = -1;
    testrun(!io_external(-1, OV_EVENT_IO_IN, base));
    base->socket = fd;
    testrun(base == stream->bases);

    /* Something which claims to be longer than any packet is ignored
     * before it is read */

    uint8_t packet[64] = {0x80, 100};

    testrun(io_external_rtp(base, packet, (size_t)INT_MAX + 1, &from));
    testrun(io_external_rtcp(base, packet, (size_t)INT_MAX + 1, &from));
    testrun(0 == f.io.count);

    /* DTLS: pairs which lost a candidate are no pairs of the sender. The
     * ClientHello is answered over the pair which has both. */

    testrun(ov_ice_set_debug_dtls(f.ice, true));

    ov_ice_candidate *remote = remote_candidate(stream, port, 1000);
    ov_ice_candidate *remote2 = remote_candidate(stream, port, 900);
    ov_ice_candidate *remote3 = remote_candidate(stream, port, 800);
    testrun(remote && remote2 && remote3);

    ov_ice_pair *broken = ov_ice_pair_create(stream, f.host, remote2);
    ov_ice_pair *broken2 = ov_ice_pair_create(stream, f.host, remote3);
    testrun(broken && broken2);

    broken->remote = NULL;
    broken2->local = NULL;

    uint8_t hello[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t len = client_hello(hello, sizeof(hello));
    testrun(len > 13);

    // nobody with both candidates: not answered
    testrun(ov_ice_base_i_io_dispatch(base, hello, len, &from));
    testrun(nothing_pending(peer));
    testrun(NULL == broken->dtls.ssl);
    testrun(NULL == broken2->dtls.ssl);

    ov_ice_pair *pair = ov_ice_pair_create(stream, f.host, remote);
    testrun(pair);

    testrun(ov_ice_base_i_io_dispatch(base, hello, len, &from));

    uint16_t source = 0;
    ssize_t n = receive(peer, in, sizeof(in), &source);
    testrun(is_hello_verify_request(in, n));
    testrun(source == base->local.data.port);
    testrun(nothing_pending(peer));

    broken->remote = remote2;
    broken2->local = f.host;

    testrun(no_dtls(stream));
    testrun(ov_ice_set_debug_dtls(f.ice, false));

    /* A base without stream, session or ICE core is freed with its
     * socket */

    ov_ice_session session = {0};
    ov_ice_stream lone_stream = {0};
    session.node.type = OV_ICE_SESSION_MAGIC_BYTES;
    lone_stream.node.type = OV_ICE_STREAM_MAGIC_BYTES;

    for (size_t i = 0; i < 3; i++) {

        uint16_t lone_port = 0;
        int lone_fd = test_socket(&lone_port);
        testrun(-1 < lone_fd);

        ov_ice_base *lone = calloc(1, sizeof(ov_ice_base));
        testrun(lone);
        lone->node.type = OV_ICE_BASE_MAGIC_BYTES;
        lone->socket = lone_fd;

        switch (i) {

        case 0:
            break;

        case 1:
            // a stream without session
            lone_stream.session = NULL;
            lone->stream = &lone_stream;
            testrun(ov_node_push((void **)&lone_stream.bases, lone));
            break;

        default:
            // a session without ICE core
            lone_stream.session = &session;
            lone->stream = &lone_stream;
            testrun(ov_node_push((void **)&lone_stream.bases, lone));
            break;
        }

        testrun(ov_ice_base_cast(lone));
        testrun(NULL == ov_ice_base_free(lone));
        testrun(-1 == fcntl(lone_fd, F_GETFD));
        testrun(NULL == lone_stream.bases);
    }

    // the base of the fixture is as it was
    testrun(base == stream->bases);
    testrun(-1 != fcntl(fd, F_GETFD));

    close(peer);

    testrun(fixture_clear(&f));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_base_dtls_fragmented_client_hello(void) {

    /* A ClientHello which does not fit into one datagram (a post quantum key
     * share, a long list of ALPN, a small MTU): each fragment is a record of
     * its own, the cookie is asked for and returned nevertheless. */

    static const int mtus[] = {1200, 700, 256};

    for (int i = 0; i < 12; i++) {

        const int mtu = mtus[i % 3];
        const bool dtls12 = (0 != (i / 3) % 2);
        const bool reflexive = (0 != i / 6);

        struct fixture f;
        testrun(fixture_init(&f));

        ov_ice_stream *stream = f.stream;

        testrun(ov_dtls_cert_file_fingerprint(OV_TEST_CERT_ONE, OV_HASH_SHA256,
                                              stream->remote.fingerprint,
                                              OV_ICE_DTLS_FINGERPRINT_MAX));

        uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
        uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

        uint16_t port = 0;
        int peer = test_socket(&port);
        ov_socket_data from = address("127.0.0.1", port);
        ov_ice_pair *pair = NULL;

        if (reflexive) {

            size_t len =
                request_of_peer(stream, buf, sizeof(buf), "request-peer");
            testrun(ov_ice_base_i_io_dispatch(f.base, buf, len, &from));
            receive(peer, in, sizeof(in), NULL);
            pair = pair_of_port(stream, port);

        } else {

            pair = checked_pair(&f, stream, port);
        }

        testrun(pair);

        struct dtls_client c = {0};
        testrun(dtls_client_init(&c, OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY,
                                 dtls12));
        testrun(0 != DTLS_set_link_mtu(c.ssl, mtu));

        // 6 names of 99 octets
        uint8_t alpn[600] = {0};

        for (int k = 0; k < 6; k++) {
            alpn[k * 100] = 99;
            memset(alpn + k * 100 + 1, 'a' + k, 99);
        }

        testrun(0 == SSL_set_alpn_protos(c.ssl, alpn, sizeof(alpn)));

        testrun(dtls_client_run(&c, f.base, &from, peer, -1));
        testrun(has_keys_of(pair, &c));

        dtls_client_clear(&c);
        close(peer);
        testrun(fixture_clear(&f));
    }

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
    testrun_test(test_ov_ice_base_i_pair_on_path);
    testrun_test(test_ov_ice_base_i_sender_is_server);
    testrun_test(test_ov_ice_base_i_response_is_for_base);
    testrun_test(test_ov_ice_base_i_send_to_server);
    testrun_test(test_ov_ice_base_i_send);
    testrun_test(test_ov_ice_base_i_io_dispatch);
    testrun_test(test_io_external_stun);
    testrun_test(test_io_external_stun_turn);
    testrun_test(test_io_external_ssl);
    testrun_test(test_io_external_ssl_foreign_handshake);
    testrun_test(test_io_external_ssl_selected_while_handshake_runs);
    testrun_test(test_io_external_ssl_diverting_handshake);
    testrun_test(test_io_external_ssl_cookie_of_unchecked_candidate);
    testrun_test(test_io_external_ssl_straddling_handshake);
    testrun_test(test_io_external_ssl_blind_hellos);
    testrun_test(test_io_external_ssl_cookie_flood);
    testrun_test(test_io_external_ssl_dtls13_cookie_always);
    testrun_test(test_io_external_rtp);
    testrun_test(test_io_external_rtp_source);
    testrun_test(test_io_external_rtp_probe_flood);
    testrun_test(test_io_external_rtp_failed_stream);
    testrun_test(test_io_external_rtp_answer_again);
    testrun_test(test_io_external_rtp_answer_seen_ssrc);
    testrun_test(test_io_external_rtp_answer_ssrc_in_use);
    testrun_test(test_io_external_rtcp);
    testrun_test(test_io_external);
    testrun_test(test_io_external_close);
    testrun_test(test_ov_ice_base_create);
    testrun_test(test_ov_ice_base_cast);
    testrun_test(test_ov_ice_base_free);
    testrun_test(test_ov_ice_base_edge_states);
    testrun_test(test_ov_ice_base_dtls_fragmented_client_hello);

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
