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
        @file           fuzz_mux_io.c

        What arrives at the external socket of the multiplexing ICE proxy:
        STUN requests and responses, DTLS, RTP and whatever else, from the
        peer of a session and from someone else.

        The proxy is created once, each input gets a session of its own,
        offered by the proxy and answered by a peer with one host candidate,
        a UDP socket of this fuzzer on the loopback. The input is

            [mode] ([flags] [length, 2 octets] [datagram]) ...

        The first octet of each datagram is what the proxy demultiplexes on
        (RFC 7983): 0..3 STUN, 20..63 DTLS, 128..191 RTP, the rest is
        dropped. mode decides how far the peer got before the datagrams:

            mode & 1    the peer checked the proxy (a request with the
                        credential of the stream): its address is known to
                        the proxy, DTLS from it is processed
            mode & 2    (with 1) the check had USE-CANDIDATE
            mode & 4    the proxy checked the peer: a request is pending
            mode & 8    (with 4) the peer answered it, with the credential:
                        the pair succeeded
            mode & 16   (with 1) the peer ran a DTLS handshake with the
                        proxy (OpenSSL as client, the certificate of the
                        answer)

        A fuzzer does not guess a HMAC, so for a datagram which is a STUN
        frame

            flags & 1   the frame is completed like a peer does it: USERNAME
                        of the stream, MESSAGE-INTEGRITY with the password
                        of the stream (a request) or of the peer (a
                        response), FINGERPRINT
            flags & 2   the transaction id is the one of the last request
                        the proxy sent to the peer (the frame answers it)
            flags & 4   the datagram is sent from a second socket, which is
                        not the candidate of the peer
            flags & 8   (with 1) MESSAGE-INTEGRITY with a wrong password
            flags & 16  (after the handshake of mode 16) the datagram is
                        application data of the DTLS client, the records
                        are sent

        Internal functions of the proxy are used where a timer would be
        waited for otherwise: the check of the proxy is sent at once.

        After each input the session is dropped, no session, stream or
        remote of it may stay registered with the proxy (checked). The RSS
        of a run grows to some 400 MB within the first thousand inputs and
        stays there: that is the quarantine of ASan (256 MB of freed memory
        by default), not state of the proxy; with
        ASAN_OPTIONS=quarantine_size_mb=0 it stays at some 55 MB.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../../../src/lib/ov_ice_proxy/src/ov_ice_proxy_multiplexing_internal.h"

#include <ov_ice/ov_stun_attributes_rfc5245.h>
#include <ov_ice/ov_stun_attributes_rfc5389.h>
#include <ov_ice/ov_stun_frame.h>
#include <ov_ice/ov_stun_xor_mapped_address.h>
#include <ov_ice/ov_ice_string.h>
#include <ov_sdp/ov_sdp.h>

#define PEER_UFRAG "abcd"
#define PEER_PASS "0123456789012345678901"

static const char *OFFER = "v=0\r\n"
                           "o=- 0 0 IN IP4 0.0.0.0\r\n"
                           "s=-\r\n"
                           "t=0 0\r\n"
                           "m=audio 0 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n";

static ov_event_loop *loop = NULL;
static ov_ice_proxy_generic *proxy = NULL;

static int peer = -1;
static int other = -1;
static uint16_t peer_port = 0;

static char fingerprint[ov_ice_proxy_generic_dtls_FINGERPRINT_MAX] = {0};

static SSL_CTX *client = NULL;

/*----------------------------------------------------------------------------*/

static void cb_drop(void *userdata, const char *uuid) {

    (void)userdata;
    (void)uuid;
}

/*----------------------------------------------------------------------------*/

static void cb_state(void *userdata, const char *uuid,
                     ov_ice_proxy_generic_state state) {

    (void)userdata;
    (void)uuid;
    (void)state;
}

/*----------------------------------------------------------------------------*/

static void cb_io(void *userdata, const char *session_id, int stream_id,
                  uint8_t *buffer, size_t size) {

    (void)userdata;
    (void)session_id;
    (void)stream_id;
    (void)buffer;
    (void)size;
}

/*----------------------------------------------------------------------------*/

static int udp_socket(uint16_t *port) {

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    FUZZ_CHECK(-1 < fd);
    int flags = fcntl(fd, F_GETFL, 0);
    FUZZ_CHECK(-1 != flags);
    FUZZ_CHECK(0 == fcntl(fd, F_SETFL, flags | O_NONBLOCK));

    struct sockaddr_in sa = {.sin_family = AF_INET};
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    FUZZ_CHECK(0 == bind(fd, (struct sockaddr *)&sa, sizeof(sa)));

    socklen_t len = sizeof(sa);
    FUZZ_CHECK(0 == getsockname(fd, (struct sockaddr *)&sa, &len));

    *port = ntohs(sa.sin_port);
    return fd;
}

/*----------------------------------------------------------------------------*/

static void setup(void) {

    if (proxy)
        return;

    fuzz_setup();

    loop = ov_event_loop_default(ov_event_loop_config_default());
    FUZZ_CHECK(loop);

    ov_ice_proxy_generic_config config = {0};
    config.loop = loop;
    config.external =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP, .port = 0};
    strcpy(config.config.dtls.cert, OV_TEST_CERT);
    strcpy(config.config.dtls.key, OV_TEST_CERT_KEY);
    config.callbacks.session.drop = cb_drop;
    config.callbacks.session.state = cb_state;
    config.callbacks.stream.io = cb_io;

    proxy = ov_ice_proxy_multiplexing_create(config);
    FUZZ_CHECK(proxy);

    FUZZ_CHECK(
        create_fingerprint_cert(OV_TEST_CERT, OV_HASH_SHA256, fingerprint));

    client = SSL_CTX_new(DTLS_client_method());
    FUZZ_CHECK(client);
    FUZZ_CHECK(1 == SSL_CTX_use_certificate_chain_file(client, OV_TEST_CERT));
    FUZZ_CHECK(1 == SSL_CTX_use_PrivateKey_file(client, OV_TEST_CERT_KEY,
                                                SSL_FILETYPE_PEM));
    // 0 is success here
    FUZZ_CHECK(0 == SSL_CTX_set_tlsext_use_srtp(
                        client, "SRTP_AEAD_AES_128_GCM:SRTP_AES128_CM_SHA1_80"));

    uint16_t port = 0;
    peer = udp_socket(&peer_port);
    other = udp_socket(&port);
}

/*----------------------------------------------------------------------------*/

static bool readable(int fd, int msecs) {

    struct pollfd p = {.fd = fd, .events = POLLIN};
    return 0 < poll(&p, 1, msecs);
}

/*----------------------------------------------------------------------------*/

typedef struct {

    ov_id id;

    struct sockaddr_in to;

    char user[600];
    char pass[300];

    // of the last request of the proxy
    uint8_t transaction[12];
    int requests;

    // the DTLS client of the peer
    struct {

        SSL *ssl;

        // the end of a datagram pair which is not the one of the SSL
        BIO *wire;

    } dtls;

} State;

/*----------------------------------------------------------------------------*/

static Session *session_of(const State *state) {

    return ov_dict_get(as_ice_proxy(proxy)->sessions, state->id);
}

/*----------------------------------------------------------------------------*/

static void read_requests(State *state, int fd) {

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    ssize_t n = 0;

    while (0 < (n = recv(fd, in, sizeof(in), 0))) {

        if ((n >= 20) && ov_stun_frame_is_valid(in, n) &&
            ov_stun_frame_class_is_request(in, n)) {
            memcpy(state->transaction, in + 8, 12);
            state->requests++;
        }

        // DTLS of the proxy, for the client of the peer
        if ((fd == peer) && state->dtls.ssl && (in[0] >= 20) && (in[0] <= 63))
            BIO_write(state->dtls.wire, in, (int)n);
    }
}

/*----------------------------------------------------------------------------*/

static void peer_read(State *state) {

    /* What the proxy sent: the transaction of its last request */

    read_requests(state, other);
    read_requests(state, peer);
}

/*----------------------------------------------------------------------------*/

static uint64_t checks_of(const State *state) {

    /* The transaction ids of the last checks of the pairs: changed if the
     * proxy sent a check */

    uint64_t hash = 14695981039346656037ULL;
    Session *session = session_of(state);

    if (!session)
        return 0;

    for (Stream *stream = session->streams; stream;
         stream = ov_node_next(stream)) {

        for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {

            for (size_t i = 0; i < 12; i++) {
                hash ^= (uint8_t)pair->transaction_id[i];
                hash *= 1099511628211ULL;
            }
        }
    }

    return hash;
}

/*----------------------------------------------------------------------------*/

static void deliver(State *state, int from, const uint8_t *buffer,
                    size_t size) {

    /* The loopback does not always deliver at once: the proxy gets to read
     * the datagram, and a check it sends is waited for. Otherwise an input
     * is not what it is the next time. */

    uint64_t checks = checks_of(state);

    sendto(from, buffer, size, 0, (struct sockaddr *)&state->to,
           sizeof(state->to));

    readable(as_ice_proxy(proxy)->socket, 100);

    loop->run(loop, OV_RUN_ONCE);

    if (checks != checks_of(state)) {

        struct pollfd p[2] = {{.fd = peer, .events = POLLIN},
                              {.fd = other, .events = POLLIN}};
        poll(p, 2, 100);
    }

    peer_read(state);
}

/*----------------------------------------------------------------------------*/

static size_t complete(uint8_t *out, size_t size, const uint8_t *in,
                       size_t length, const char *user, const char *pass) {

    /* The frame without what a peer adds at its end, then that */

    uint8_t *attr[50] = {0};

    if ((length < 20) || (length + 200 > size) ||
        !ov_stun_frame_is_valid(in, length) ||
        !ov_stun_frame_slice(in, length, attr, 50))
        return 0;

    memcpy(out, in, 20);
    uint8_t *ptr = out + 20;

    if (ov_stun_frame_class_is_request(in, length) &&
        !ov_stun_username_encode(ptr, size - (ptr - out), &ptr, (uint8_t *)user,
                                 strlen(user)))
        return 0;

    for (size_t i = 0; (i < 50) && attr[i]; i++) {

        uint16_t type = ov_stun_attribute_get_type(attr[i], 4);

        if ((STUN_USERNAME == type) || (STUN_MESSAGE_INTEGRITY == type) ||
            (STUN_FINGERPRINT == type))
            continue;

        size_t len = 4 + ov_stun_attribute_get_length(attr[i], 4);
        len += (4 - (len % 4)) % 4;

        if ((attr[i] + len > in + length) || (ptr + len > out + size - 100))
            return 0;

        memcpy(ptr, attr[i], len);
        ptr += len;
    }

    size_t len = ptr - out;
    uint8_t *next = NULL;

    if (!ov_stun_frame_set_length(out, size, len - 20) ||
        !ov_stun_add_message_integrity(out, size, out + len, &next,
                                       (uint8_t *)pass, strlen(pass)))
        return 0;

    len = next - out;

    if (!ov_stun_frame_set_length(out, size, len - 20) ||
        !ov_stun_add_fingerprint(out, size, out + len, NULL))
        return 0;

    return len + ov_stun_fingerprint_encoding_length();
}

/*----------------------------------------------------------------------------*/

static size_t frame(uint8_t *out, size_t size, bool request,
                    const uint8_t *transaction) {

    uint8_t id[13] = {0};

    memset(out, 0, size);

    if (request) {
        FUZZ_CHECK(ov_stun_frame_set_request(out, size));
        FUZZ_CHECK(ov_stun_frame_generate_transaction_id(id));
        transaction = id;
    } else {
        FUZZ_CHECK(ov_stun_frame_set_success_response(out, size));
    }

    FUZZ_CHECK(ov_stun_frame_set_method(out, size, STUN_BINDING));
    FUZZ_CHECK(ov_stun_frame_set_magic_cookie(out, size));
    FUZZ_CHECK(ov_stun_frame_set_transaction_id(out, size, transaction));
    return 20;
}

/*----------------------------------------------------------------------------*/

static void prologue(State *state, uint8_t mode) {

    uint8_t buffer[512] = {0};
    uint8_t out[1024] = {0};
    uint8_t *ptr = NULL;
    size_t len = 0;

    if (mode & 1) {

        /* The check of the peer */

        frame(buffer, sizeof(buffer), true, NULL);
        ptr = buffer + 20;
        FUZZ_CHECK(ov_stun_ice_priority_encode(
            ptr, sizeof(buffer) - (ptr - buffer), &ptr, 1000));
        FUZZ_CHECK(ov_stun_ice_controlled_encode(
            ptr, sizeof(buffer) - (ptr - buffer), &ptr, 1));
        if (mode & 2)
            FUZZ_CHECK(ov_stun_ice_use_candidate_encode(
                ptr, sizeof(buffer) - (ptr - buffer), &ptr));
        FUZZ_CHECK(ov_stun_frame_set_length(buffer, sizeof(buffer),
                                            (ptr - buffer) - 20));

        len = complete(out, sizeof(out), buffer, ptr - buffer, state->user,
                       state->pass);
        FUZZ_CHECK(len);
        deliver(state, peer, out, len);
    }

    Session *session = session_of(state);

    if (!(mode & 4) || !session || !session->streams ||
        !session->streams->pairs)
        return;

    /* The check of the proxy, of the pair of the candidate of the peer:
     * what the timer of the checklist does */

    Pair *pair = session->streams->pairs;

    for (Pair *p = pair; p; p = ov_node_next(p)) {
        if (p->remote.socket.port == peer_port)
            pair = p;
    }

    int requests = state->requests;

    send_stun_binding_request(as_ice_proxy(proxy), pair);

    for (size_t i = 0; (i < 10) && (requests == state->requests); i++) {
        readable(peer, 10);
        peer_read(state);
    }

    if (!(mode & 8) || (requests == state->requests))
        return;

    /* Answered */

    struct sockaddr_storage mapped = {0};
    memcpy(&mapped, &state->to, sizeof(state->to));

    frame(buffer, sizeof(buffer), false, state->transaction);
    ptr = buffer + 20;
    FUZZ_CHECK(ov_stun_xor_mapped_address_encode(
        ptr, sizeof(buffer) - 20, buffer, &ptr, &mapped));
    FUZZ_CHECK(
        ov_stun_frame_set_length(buffer, sizeof(buffer), (ptr - buffer) - 20));

    len = complete(out, sizeof(out), buffer, ptr - buffer, state->user,
                   PEER_PASS);
    FUZZ_CHECK(len);
    deliver(state, peer, out, len);
}

/*----------------------------------------------------------------------------*/

static bool dtls_flush(State *state);

static void dtls_handshake(State *state) {

    /* The handshake of a DTLS client of the peer, with the certificate of
     * the fingerprint of the answer. The records are datagrams of the size
     * of the path, what the proxy answers is read back. */

    BIO *ssl_end = NULL;

    state->dtls.ssl = SSL_new(client);
    FUZZ_CHECK(state->dtls.ssl);
#if OPENSSL_VERSION_NUMBER >= 0x30200000L
    FUZZ_CHECK(1 == BIO_new_bio_dgram_pair(&ssl_end, 0, &state->dtls.wire, 0));
#else
    // of a stream: several records are one datagram, if they are read at once
    FUZZ_CHECK(1 == BIO_new_bio_pair(&ssl_end, 0, &state->dtls.wire, 0));
#endif

    SSL_set_bio(state->dtls.ssl, ssl_end, ssl_end);
    SSL_set_options(state->dtls.ssl, SSL_OP_NO_QUERY_MTU);
    SSL_set_mtu(state->dtls.ssl, 1200);
    SSL_set_connect_state(state->dtls.ssl);

    for (size_t i = 0; i < 10; i++) {

        SSL_do_handshake(state->dtls.ssl);

        if (dtls_flush(state))
            continue;

        if (SSL_is_init_finished(state->dtls.ssl))
            break;

        if (readable(peer, 20))
            peer_read(state);
    }
}

/*----------------------------------------------------------------------------*/

static bool dtls_flush(State *state) {

    /* What the client wrote: datagrams to the proxy */

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    bool sent = false;
    int n = 0;

    while (0 < (n = BIO_read(state->dtls.wire, buffer, sizeof(buffer)))) {
        deliver(state, peer, buffer, n);
        sent = true;
    }

    return sent;
}

/*----------------------------------------------------------------------------*/

static bool session_start(State *state) {

    char answer[2048] = {0};

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    FUZZ_CHECK(sdp);

    const char *id = ov_ice_proxy_generic_create_session(proxy, sdp);
    FUZZ_CHECK(id);
    ov_id_set(state->id, id);

    const ov_sdp_list *attributes = sdp->description->attributes;
    const char *ufrag = ov_sdp_attribute_get(attributes, OV_ICE_STRING_USER);
    const char *pass = ov_sdp_attribute_get(attributes, OV_ICE_STRING_PASS);

    FUZZ_CHECK(ufrag && pass);
    FUZZ_CHECK(strlen(pass) < sizeof(state->pass));

    snprintf(state->user, sizeof(state->user), "%s:" PEER_UFRAG, ufrag);
    strcpy(state->pass, pass);

    state->to = (struct sockaddr_in){.sin_family = AF_INET};
    state->to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    state->to.sin_port = htons(sdp->description->media.port);
    FUZZ_CHECK(0 != state->to.sin_port);

    sdp = ov_sdp_session_free(sdp);

    snprintf(answer, sizeof(answer),
             "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
             "a=ice-options:trickle\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\nc=IN IP4 127.0.0.1\r\n"
             "a=ice-ufrag:" PEER_UFRAG "\r\na=ice-pwd:" PEER_PASS "\r\n"
             "a=setup:active\r\na=fingerprint:%s\r\n"
             "a=ssrc:12345 cname:x\r\n"
             "a=candidate:1 1 UDP 2130706431 127.0.0.1 %u typ host\r\n",
             fingerprint, peer_port);

    sdp = ov_sdp_parse(answer, strlen(answer));
    FUZZ_CHECK(sdp);
    FUZZ_CHECK(ov_ice_proxy_generic_update_session(proxy, state->id, sdp));
    sdp = ov_sdp_session_free(sdp);

    return true;
}

/*----------------------------------------------------------------------------*/

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    setup();

    if (size < 1)
        return 0;

    uint8_t mode = data[0];
    data++;
    size--;

    State state = {0};
    FUZZ_CHECK(session_start(&state));

    prologue(&state, mode);

    if ((mode & 1) && (mode & 16))
        dtls_handshake(&state);

    /* The datagrams */

    uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t sent = 0;

    while ((size >= 3) && (sent < 32)) {

        uint8_t flags = data[0];
        size_t length = (data[1] << 8) | data[2];

        data += 3;
        size -= 3;

        if (length > size)
            length = size;

        if (length > sizeof(out) - 300)
            length = sizeof(out) - 300;

        // exactly its size: a read behind it is a read behind the allocation
        uint8_t *datagram = fuzz_copy(data, length);
        const uint8_t *payload = datagram;
        size_t payload_length = length;

        data += length;
        size -= length;

        if ((flags & 2) && (length >= 20))
            memcpy(datagram + 8, state.transaction, 12);

        if ((flags & 16) && state.dtls.ssl &&
            SSL_is_init_finished(state.dtls.ssl)) {

            // application data of the client
            if (0 < length)
                SSL_write(state.dtls.ssl, datagram, (int)length);

            dtls_flush(&state);
            free(datagram);
            sent++;
            continue;
        }

        if (flags & 1) {

            bool request = (length >= 20) &&
                           ov_stun_frame_is_valid(datagram, length) &&
                           ov_stun_frame_class_is_request(datagram, length);

            size_t done = complete(out, sizeof(out), datagram, length,
                                   state.user,
                                   (flags & 8) ? "wrong-password-wrong"
                                   : request   ? state.pass
                                               : PEER_PASS);

            if (done) {
                payload = out;
                payload_length = done;
            }
        }

        deliver(&state, (flags & 4) ? other : peer, payload, payload_length);

        free(datagram);
        sent++;
    }

    /* Media out of the session, whatever state it is in */

    uint8_t rtp[64] = {0x80, 100, 0, 1};
    ov_ice_proxy_generic_stream_send(proxy, state.id, 0, rtp, sizeof(rtp));

    // dropped by an input already, or now
    ov_ice_proxy_generic_drop_session(proxy, state.id);

    loop->run(loop, OV_RUN_ONCE);
    peer_read(&state);

    if (state.dtls.ssl) {
        SSL_free(state.dtls.ssl);
        BIO_free(state.dtls.wire);
    }

    /* Nothing of the session stays behind for the next input */
    ov_ice_proxy *mux = as_ice_proxy(proxy);
    FUZZ_CHECK(0 == ov_dict_count(mux->sessions));
    FUZZ_CHECK(0 == ov_dict_count(mux->streams));
    FUZZ_CHECK(0 == ov_dict_count(mux->remote));

    return 0;
}
