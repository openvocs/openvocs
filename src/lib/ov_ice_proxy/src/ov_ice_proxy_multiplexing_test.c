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
        @file           ov_ice_proxy_multiplexing_test.c
        @author         Markus

        @date           2024-07-26


        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_multiplexing.c"
#include <fcntl.h>
#include <ov_test/testrun.h>
#include <poll.h>
#include <sys/resource.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HARNESS
 *
 *      A peer with one UDP socket on the loopback: it answers the checks of
 *      the proxy, checks the proxy itself, runs the DTLS client and SRTP.
 *
 *      ------------------------------------------------------------------------
 */

#define TEST_SDP                                                               \
    "v=0\r\n"                                                                  \
    "o=- 0 0 IN IP4 0.0.0.0\r\n"                                               \
    "s=-\r\n"                                                                  \
    "t=0 0\r\n"                                                                \
    "m=audio 0 UDP/TLS/RTP/SAVPF 100\r\n"                                      \
    "a=rtpmap:100 opus/48000/2\r\n"

#define TEST_UFRAG "abcd"
#define TEST_PASS "0123456789012345678901"
#define TEST_SSRC 12345

typedef struct {

    int drops;
    int completed;
    int failed;
    char last[100];

    // drop the session from within the state callback
    bool drop_in_state;
    ov_ice_proxy_generic *proxy;

    size_t io_bytes;
    int io_count;
    uint8_t io[OV_UDP_PAYLOAD_OCTETS];

} Events;

static Events events = {0};

/*----------------------------------------------------------------------------*/

static void cb_drop(void *userdata, const char *uuid) {

    UNUSED(userdata);
    events.drops++;
    snprintf(events.last, sizeof(events.last), "%s", uuid);
}

/*----------------------------------------------------------------------------*/

static void cb_state(void *userdata, const char *uuid,
                     ov_ice_proxy_generic_state state) {

    UNUSED(userdata);

    if (OV_ICE_PROXY_GENERIC_COMPLETED == state)
        events.completed++;

    if (OV_ICE_PROXY_GENERIC_FAILED == state)
        events.failed++;

    if (events.drop_in_state && events.proxy)
        ov_ice_proxy_generic_drop_session(events.proxy, uuid);
}

/*----------------------------------------------------------------------------*/

static void cb_io(void *userdata, const char *session_id, int stream_id,
                  uint8_t *buffer, size_t size) {

    UNUSED(userdata);
    UNUSED(session_id);
    UNUSED(stream_id);

    events.io_count++;
    events.io_bytes = size;
    if (size <= sizeof(events.io))
        memcpy(events.io, buffer, size);
}

/*----------------------------------------------------------------------------*/

static ov_ice_proxy_generic_config test_config(ov_event_loop *loop) {

    ov_ice_proxy_generic_config c = {0};
    c.loop = loop;
    c.external =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP, .port = 0};
    strcpy(c.config.dtls.cert, OV_TEST_CERT);
    strcpy(c.config.dtls.key, OV_TEST_CERT_KEY);
    c.callbacks.session.drop = cb_drop;
    c.callbacks.session.state = cb_state;
    c.callbacks.stream.io = cb_io;
    return c;
}

/*----------------------------------------------------------------------------*/

static ov_event_loop *test_loop(void) {

    return ov_event_loop_default(ov_event_loop_config_default());
}

/*----------------------------------------------------------------------------*/

static void run(ov_event_loop *loop, uint64_t usecs) { loop->run(loop, usecs); }

/*----------------------------------------------------------------------------*/

typedef struct {

    int socket;
    uint16_t port;

    char ufrag[300];
    char pass[300];

    struct sockaddr_in proxy;

    // what the proxy sent
    int requests;
    int nominations;
    int responses;
    int errors;

    struct {

        bool start;
        SSL_CTX *ctx;
        SSL *ssl;
        BIO *read;
        BIO *write;
        bool done;
        const char *profile;

    } dtls;

    struct {

        bool ready;
        srtp_t session;
        srtp_policy_t out;
        srtp_policy_t in;
        uint8_t out_key[64];
        uint8_t in_key[64];
        uint16_t seq;

    } srtp;

    int rtp_count;
    uint8_t rtp[OV_UDP_PAYLOAD_OCTETS];
    size_t rtp_bytes;

    int other;

} Peer;

/*----------------------------------------------------------------------------*/

static int udp_socket(uint16_t *port) {

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(s, (struct sockaddr *)&a, sizeof(a));
    socklen_t l = sizeof(a);
    getsockname(s, (struct sockaddr *)&a, &l);
    *port = ntohs(a.sin_port);
    fcntl(s, F_SETFL, O_NONBLOCK);
    return s;
}

/*----------------------------------------------------------------------------*/

static bool peer_init(Peer *peer, const ov_sdp_session *offer) {

    memset(peer, 0, sizeof(Peer));

    const ov_sdp_list *a = offer->description->attributes;
    const char *ufrag = ov_sdp_attribute_get(a, OV_ICE_STRING_USER);
    const char *pass = ov_sdp_attribute_get(a, OV_ICE_STRING_PASS);
    if (!ufrag || !pass)
        return false;

    snprintf(peer->ufrag, sizeof(peer->ufrag), "%s", ufrag);
    snprintf(peer->pass, sizeof(peer->pass), "%s", pass);

    peer->proxy = (struct sockaddr_in){.sin_family = AF_INET};
    peer->proxy.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    peer->proxy.sin_port = htons(offer->description->media.port);

    peer->socket = udp_socket(&peer->port);
    return -1 != peer->socket;
}

/*----------------------------------------------------------------------------*/

static void peer_clear(Peer *peer) {

    if (peer->dtls.ssl)
        SSL_free(peer->dtls.ssl);
    if (peer->dtls.ctx)
        SSL_CTX_free(peer->dtls.ctx);
    if (peer->srtp.session)
        srtp_dealloc(peer->srtp.session);
    if (peer->socket > 0)
        close(peer->socket);
    memset(peer, 0, sizeof(Peer));
}

/*----------------------------------------------------------------------------*/

static void peer_send(Peer *peer, const uint8_t *buffer, size_t size) {

    sendto(peer->socket, buffer, size, 0, (struct sockaddr *)&peer->proxy,
           sizeof(peer->proxy));
}

/*----------------------------------------------------------------------------*/

/* A check of ours, as controlled peer */
static size_t stun_request(uint8_t *out, size_t size, const char *user,
                           const char *pass, bool fingerprint) {

    uint8_t tid[13] = {0};
    ov_stun_frame_generate_transaction_id(tid);
    memset(out, 0, size);
    ov_stun_frame_set_request(out, size);
    ov_stun_frame_set_method(out, size, STUN_BINDING);
    ov_stun_frame_set_magic_cookie(out, size);
    ov_stun_frame_set_transaction_id(out, size, tid);
    uint8_t *p = out + 20;
    ov_stun_username_encode(p, size - 20, &p, (uint8_t *)user, strlen(user));
    ov_stun_ice_priority_encode(p, size - (p - out), &p, 1000);
    ov_stun_ice_controlled_encode(p, size - (p - out), &p, 1);
    ov_stun_frame_set_length(out, size, (p - out) - 20);
    ov_stun_add_message_integrity(out, size, p, &p, (uint8_t *)pass,
                                  strlen(pass));
    if (fingerprint)
        ov_stun_add_fingerprint(out, size, p, &p);
    return p - out;
}

/*----------------------------------------------------------------------------*/

/* The answer to a check of the proxy, with the password given */
static size_t stun_response(const uint8_t *request, uint8_t *out, size_t size,
                            const struct sockaddr_storage *mapped,
                            const char *pass) {

    memset(out, 0, size);
    memcpy(out, request, 20);
    ov_stun_frame_set_success_response(out, size);
    uint8_t *p = out + 20;
    ov_stun_xor_mapped_address_encode(p, size - 20, out, &p, mapped);
    ov_stun_frame_set_length(out, size, (p - out) - 20);
    if (pass)
        ov_stun_add_message_integrity(out, size, p, &p, (uint8_t *)pass,
                                      strlen(pass));
    ov_stun_add_fingerprint(out, size, p, &p);
    return p - out;
}

/*----------------------------------------------------------------------------*/

static void peer_check(Peer *peer) {

    uint8_t buffer[512];
    char user[600];
    snprintf(user, sizeof(user), "%s:%s", peer->ufrag, TEST_UFRAG);
    size_t n = stun_request(buffer, sizeof(buffer), user, peer->pass, true);
    peer_send(peer, buffer, n);
}

/*----------------------------------------------------------------------------*/

/* Each write of the SSL is a datagram of its own: a memory BIO keeps no
 * boundaries, and its reads cut records */

static int peer_bio_write(BIO *bio, const char *in, int size) {

    Peer *peer = BIO_get_data(bio);
    if (!peer || size <= 0)
        return -1;

    peer_send(peer, (const uint8_t *)in, size);
    return size;
}

/*----------------------------------------------------------------------------*/

static long peer_bio_ctrl(BIO *bio, int cmd, long num, void *ptr) {

    UNUSED(bio);
    UNUSED(num);
    UNUSED(ptr);

    if (BIO_CTRL_FLUSH == cmd)
        return 1;

    return 0;
}

/*----------------------------------------------------------------------------*/

static int peer_bio_create(BIO *bio) {

    BIO_set_init(bio, 1);
    return 1;
}

/*----------------------------------------------------------------------------*/

static BIO_METHOD *peer_bio_method(void) {

    static BIO_METHOD *method = NULL;

    if (!method) {
        method = BIO_meth_new(BIO_TYPE_BIO, "test peer writer");
        BIO_meth_set_write(method, peer_bio_write);
        BIO_meth_set_ctrl(method, peer_bio_ctrl);
        BIO_meth_set_create(method, peer_bio_create);
    }

    return method;
}

/*----------------------------------------------------------------------------*/

static bool peer_dtls_start(Peer *peer, const char *profiles) {

    peer->dtls.ctx = SSL_CTX_new(DTLS_client_method());
    if (!peer->dtls.ctx)
        return false;

    if (1 != SSL_CTX_use_certificate_chain_file(peer->dtls.ctx, OV_TEST_CERT))
        return false;
    if (1 != SSL_CTX_use_PrivateKey_file(peer->dtls.ctx, OV_TEST_CERT_KEY,
                                         SSL_FILETYPE_PEM))
        return false;
    if (0 != SSL_CTX_set_tlsext_use_srtp(peer->dtls.ctx, profiles))
        return false;

    SSL_CTX_set_verify(peer->dtls.ctx, SSL_VERIFY_NONE, NULL);

    peer->dtls.ssl = SSL_new(peer->dtls.ctx);
    peer->dtls.read = BIO_new(BIO_s_mem());
    peer->dtls.write = BIO_new(peer_bio_method());
    BIO_set_data(peer->dtls.write, peer);
    BIO_set_mem_eof_return(peer->dtls.read, -1);
    SSL_set_bio(peer->dtls.ssl, peer->dtls.read, peer->dtls.write);
    SSL_set_options(peer->dtls.ssl, SSL_OP_NO_QUERY_MTU);
    DTLS_set_link_mtu(peer->dtls.ssl, 1200);
    SSL_set_connect_state(peer->dtls.ssl);
    peer->dtls.start = true;
    return true;
}

/*----------------------------------------------------------------------------*/

static void peer_dtls_flush(Peer *peer) {

    // written right away, see peer_bio_write
    UNUSED(peer);
}

/*----------------------------------------------------------------------------*/

static bool peer_srtp_init(Peer *peer) {

    uint8_t material[2 * 32 + 2 * 14] = {0};

    SRTP_PROTECTION_PROFILE *profile =
        SSL_get_selected_srtp_profile(peer->dtls.ssl);
    if (!profile)
        return false;

    peer->dtls.profile = profile->name;

    size_t key_len = 16;
    size_t salt_len = 14;
    if (SRTP_AEAD_AES_256_GCM == profile->id) {
        key_len = 32;
        salt_len = 12;
    } else if (SRTP_AEAD_AES_128_GCM == profile->id) {
        key_len = 16;
        salt_len = 12;
    }

    size_t mat_len = 2 * (key_len + salt_len);
    if (1 != SSL_export_keying_material(peer->dtls.ssl, material, mat_len,
                                        "EXTRACTOR-dtls_srtp",
                                        strlen("EXTRACTOR-dtls_srtp"), NULL, 0,
                                        0))
        return false;

    // client key, server key, client salt, server salt
    memcpy(peer->srtp.out_key, material, key_len);
    memcpy(peer->srtp.out_key + key_len, material + 2 * key_len, salt_len);
    memcpy(peer->srtp.in_key, material + key_len, key_len);
    memcpy(peer->srtp.in_key + key_len, material + 2 * key_len + salt_len,
           salt_len);

    if (SRTP_AEAD_AES_256_GCM == profile->id) {
        srtp_crypto_policy_set_aes_gcm_256_16_auth(&peer->srtp.out.rtp);
        srtp_crypto_policy_set_aes_gcm_256_16_auth(&peer->srtp.in.rtp);
        srtp_crypto_policy_set_aes_gcm_256_16_auth(&peer->srtp.out.rtcp);
        srtp_crypto_policy_set_aes_gcm_256_16_auth(&peer->srtp.in.rtcp);
    } else if (SRTP_AEAD_AES_128_GCM == profile->id) {
        srtp_crypto_policy_set_aes_gcm_128_16_auth(&peer->srtp.out.rtp);
        srtp_crypto_policy_set_aes_gcm_128_16_auth(&peer->srtp.in.rtp);
        srtp_crypto_policy_set_aes_gcm_128_16_auth(&peer->srtp.out.rtcp);
        srtp_crypto_policy_set_aes_gcm_128_16_auth(&peer->srtp.in.rtcp);
    } else if (SRTP_AES128_CM_SHA1_32 == profile->id) {
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_32(&peer->srtp.out.rtp);
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_32(&peer->srtp.in.rtp);
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&peer->srtp.out.rtcp);
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&peer->srtp.in.rtcp);
    } else {
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&peer->srtp.out.rtp);
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&peer->srtp.in.rtp);
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&peer->srtp.out.rtcp);
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&peer->srtp.in.rtcp);
    }

    // one wildcard stream per session only
    peer->srtp.out.ssrc.type = ssrc_specific;
    peer->srtp.out.ssrc.value = TEST_SSRC;
    peer->srtp.out.key = peer->srtp.out_key;
    peer->srtp.in.ssrc.type = ssrc_any_inbound;
    peer->srtp.in.key = peer->srtp.in_key;

    if (srtp_err_status_ok != srtp_create(&peer->srtp.session, NULL))
        return false;
    if (srtp_err_status_ok !=
        srtp_add_stream(peer->srtp.session, &peer->srtp.out))
        return false;
    if (srtp_err_status_ok !=
        srtp_add_stream(peer->srtp.session, &peer->srtp.in))
        return false;

    peer->srtp.ready = true;
    return true;
}

/*----------------------------------------------------------------------------*/

static void peer_dtls_io(Peer *peer, const uint8_t *buffer, size_t size) {

    if (!peer->dtls.ssl)
        return;

    if (buffer)
        BIO_write(peer->dtls.read, buffer, size);

    if (!SSL_is_init_finished(peer->dtls.ssl)) {

        SSL_do_handshake(peer->dtls.ssl);

        if (SSL_is_init_finished(peer->dtls.ssl)) {
            peer->dtls.done = true;
            peer_srtp_init(peer);
        }

    } else {

        uint8_t out[OV_UDP_PAYLOAD_OCTETS];
        SSL_read(peer->dtls.ssl, out, sizeof(out));
    }

    peer_dtls_flush(peer);
}

/*----------------------------------------------------------------------------*/

static void peer_io(Peer *peer, const char *answer_pass) {

    uint8_t in[OV_UDP_PAYLOAD_OCTETS];
    uint8_t out[512];
    struct sockaddr_storage from = {0};
    socklen_t len = sizeof(from);

    ssize_t n = 0;
    while ((n = recvfrom(peer->socket, in, sizeof(in), 0,
                         (struct sockaddr *)&from, &len)) > 0) {

        len = sizeof(from);

        if (in[0] <= 3) {

            if (ov_stun_frame_class_is_request(in, n)) {

                peer->requests++;

                size_t attr_size = 20;
                uint8_t *attr[20] = {0};
                ov_stun_frame_slice(in, n, attr, attr_size);
                if (ov_stun_attributes_get_type(attr, attr_size,
                                                ICE_USE_CANDIDATE))
                    peer->nominations++;

                // the address of the proxy, as seen by the peer
                size_t r =
                    stun_response(in, out, sizeof(out), &from, answer_pass);
                peer_send(peer, out, r);

            } else if (ov_stun_frame_class_is_success_response(in, n)) {

                peer->responses++;

            } else if (ov_stun_frame_class_is_error_response(in, n)) {

                peer->errors++;
            }

        } else if ((in[0] >= 20) && (in[0] <= 63)) {

            peer_dtls_io(peer, in, n);

        } else if ((in[0] >= 128) && (in[0] <= 191)) {

            int l = n;

            if (peer->srtp.ready &&
                (srtp_err_status_ok ==
                 srtp_unprotect(peer->srtp.session, in, &l))) {

                peer->rtp_count++;
                peer->rtp_bytes = l;
                memcpy(peer->rtp, in, l);
            }
        }
    }
}

/*----------------------------------------------------------------------------*/

static bool peer_send_rtp(Peer *peer, const uint8_t *payload, size_t size) {

    uint8_t packet[OV_UDP_PAYLOAD_OCTETS] = {0};

    packet[0] = 0x80;
    packet[1] = 100;
    uint16_t seq = htons(++peer->srtp.seq);
    memcpy(packet + 2, &seq, 2);
    uint32_t ts = htonl(peer->srtp.seq * 960);
    memcpy(packet + 4, &ts, 4);
    uint32_t ssrc = htonl(TEST_SSRC);
    memcpy(packet + 8, &ssrc, 4);
    memcpy(packet + 12, payload, size);

    int l = 12 + size;
    if (srtp_err_status_ok != srtp_protect(peer->srtp.session, packet, &l))
        return false;

    peer_send(peer, packet, l);
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_sdp_session *answer_sdp(const Peer *peer, const char *fingerprint,
                                  const char *setup, bool end) {

    char sdp[2048];
    snprintf(sdp, sizeof(sdp),
             "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
             "a=ice-options:trickle\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\nc=IN IP4 127.0.0.1\r\n"
             "a=ice-ufrag:" TEST_UFRAG "\r\na=ice-pwd:" TEST_PASS "\r\n"
             "a=setup:%s\r\na=fingerprint:%s\r\n"
             "a=ssrc:%i cname:x\r\n"
             "a=candidate:1 1 UDP 2130706431 127.0.0.1 %u typ host\r\n"
             "%s",
             setup, fingerprint, TEST_SSRC, peer->port,
             end ? "a=end-of-candidates\r\n" : "");

    return ov_sdp_parse(sdp, strlen(sdp));
}

/*----------------------------------------------------------------------------*/

static char *test_fingerprint(void) {

    static char fingerprint[ov_ice_proxy_generic_dtls_FINGERPRINT_MAX] = {0};
    if (!create_fingerprint_cert(OV_TEST_CERT, OV_HASH_SHA256, fingerprint))
        return NULL;
    return fingerprint;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    ov_event_loop *loop;
    ov_ice_proxy_generic *proxy;
    ov_sdp_session *offer;

    // a copy, the id of the proxy goes with the session
    ov_id session;
    Peer peer;

} Setup;

/*----------------------------------------------------------------------------*/

/* The answer started the checks of the proxy (RFC 8445 6.1.4). The tests of
 * this file send and answer them on their own: back to the state before
 * the checks, nothing of them is left at the peer. */
static void checks_undo(ov_ice_proxy *proxy, Session *session, int socket) {

    if (!proxy || !session)
        return;

    if (OV_TIMER_INVALID != session->timer.connectivity)
        ov_event_loop_timer_unset(proxy->public.config.loop,
                                  session->timer.connectivity, NULL);

    session->timer.connectivity = OV_TIMER_INVALID;

    for (Stream *s = session->streams; s; s = ov_node_next(s)) {

        for (Pair *p = s->pairs; p; p = ov_node_next(p)) {

            transactions_drop_pair(proxy, p);
            memset(p->transaction_id, 0, sizeof(p->transaction_id));
            p->state = OV_ICE_PAIR_FROZEN;
            p->progress.started = 0;
            p->progress.last = 0;
        }
    }

    uint8_t in[2048];

    for (int i = 0; (socket >= 0) && (i < 10); i++) {

        // what is under way on the loopback
        usleep(1000);
        while (0 < recv(socket, in, sizeof(in), MSG_DONTWAIT))
            ;
    }
}

/*----------------------------------------------------------------------------*/

static bool setup_session_with_srtp(Setup *t, const char *fingerprint,
                                    const char *setup, bool end,
                                    const char *srtp_profile) {

    memset(&events, 0, sizeof(events));
    memset(t, 0, sizeof(Setup));

    t->loop = test_loop();
    ov_ice_proxy_generic_config cfg = test_config(t->loop);
    if (srtp_profile)
        snprintf(cfg.config.dtls.srtp.profile,
                 sizeof(cfg.config.dtls.srtp.profile), "%s", srtp_profile);
    t->proxy = ov_ice_proxy_multiplexing_create(cfg);
    if (!t->proxy)
        return false;

    t->offer = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    if (!t->offer)
        return false;

    const char *id = ov_ice_proxy_generic_create_session(t->proxy, t->offer);
    if (!id)
        return false;

    ov_id_set(t->session, id);

    if (!peer_init(&t->peer, t->offer))
        return false;

    ov_sdp_session *answer =
        answer_sdp(&t->peer, fingerprint ? fingerprint : test_fingerprint(),
                   setup ? setup : "active", end);

    if (!answer)
        return false;

    size_t attributes = ov_node_count(answer->description->attributes);

    bool result =
        ov_ice_proxy_generic_update_session(t->proxy, t->session, answer);

    /* The head of the attributes was moved behind the last candidate, the
     * SDP of the caller lost them */
    if (attributes != ov_node_count(answer->description->attributes))
        result = false;

    checks_undo(as_ice_proxy(t->proxy),
                ov_dict_get(as_ice_proxy(t->proxy)->sessions, t->session),
                t->peer.socket);

    answer = ov_sdp_session_free(answer);
    return result;
}

static bool setup_session(Setup *t, const char *fingerprint, const char *setup,
                          bool end) {
    return setup_session_with_srtp(t, fingerprint, setup, end, NULL);
}

/*----------------------------------------------------------------------------*/

static void setup_clear(Setup *t) {

    peer_clear(&t->peer);
    t->proxy = ov_ice_proxy_generic_free(t->proxy);
    t->offer = ov_sdp_session_free(t->offer);
    if (t->loop)
        t->loop = ov_event_loop_free(t->loop);
}

/*----------------------------------------------------------------------------*/

/* ICE until the proxy nominated, then DTLS until done */
static void peer_connect(Setup *t, const char *profiles, int rounds) {

    peer_check(&t->peer);

    for (int i = 0; i < rounds; i++) {

        run(t->loop, 10000);
        peer_io(&t->peer, TEST_PASS);

        if (!t->peer.dtls.start && (t->peer.nominations > 0)) {
            peer_dtls_start(&t->peer, profiles);
            peer_dtls_io(&t->peer, NULL, 0);
        }

        if (t->peer.dtls.done && (i % 10 == 0))
            peer_check(&t->peer);

        // retransmissions of the handshake
        if (t->peer.dtls.ssl && !t->peer.dtls.done)
            DTLSv1_handle_timeout(t->peer.dtls.ssl);
    }
}

/*----------------------------------------------------------------------------*/

static Session *get_session(Setup *t) {

    return ov_dict_get(as_ice_proxy(t->proxy)->sessions, t->session);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ice_proxy_multiplexing_create(void) {

    ov_event_loop *loop = test_loop();
    ov_ice_proxy_generic_config config = test_config(loop);

    ov_ice_proxy_generic *proxy = ov_ice_proxy_multiplexing_create(config);
    testrun(proxy);
    testrun(NULL == ov_ice_proxy_generic_free(proxy));

    /* The socket was 0 from calloc: a failed create closed stdin */
    int fd = open("/dev/null", O_RDONLY);
    testrun(fd >= 0);

    config.config.dtls.cert[0] = 0;
    strcpy(config.config.dtls.cert, "/nonexistent/cert.pem");
    testrun(NULL == ov_ice_proxy_multiplexing_create(config));
    testrun(-1 != fcntl(fd, F_GETFD));
    testrun(-1 != fcntl(0, F_GETFD));
    close(fd);

    /* Supported GCM and CM profiles are accepted; unknown/weak profiles refused */
    config = test_config(loop);
    strcpy(config.config.dtls.srtp.profile, "SRTP_NULL_HMAC_SHA1_80");
    testrun(NULL == ov_ice_proxy_multiplexing_create(config));

    strcpy(config.config.dtls.srtp.profile,
           "SRTP_AES128_CM_SHA1_80:SRTP_NULL_HMAC_SHA1_80");
    testrun(NULL == ov_ice_proxy_multiplexing_create(config));

    strcpy(config.config.dtls.srtp.profile, "SRTP_AEAD_AES_256_GCM");
    proxy = ov_ice_proxy_multiplexing_create(config);
    testrun(proxy);
    testrun(NULL == ov_ice_proxy_generic_free(proxy));

    strcpy(config.config.dtls.srtp.profile,
           "SRTP_AEAD_AES_256_GCM:SRTP_AEAD_AES_128_GCM");
    proxy = ov_ice_proxy_multiplexing_create(config);
    testrun(proxy);
    testrun(NULL == ov_ice_proxy_generic_free(proxy));

    strcpy(config.config.dtls.srtp.profile, "SRTP_AES128_CM_SHA1_32");
    testrun(NULL == ov_ice_proxy_multiplexing_create(config));

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_free_timers(void) {

    /* Both timers of the proxy ran after it was freed: the check of the
     * key timer was inverted, the transaction timer was never unset */

    ov_event_loop *loop = test_loop();
    ov_ice_proxy_generic_config config = test_config(loop);
    config.config.dtls.dtls.keys.lifetime_usec = 20000;
    config.config.limits.transaction_lifetime_usecs = 20000;

    ov_ice_proxy_generic *proxy = ov_ice_proxy_multiplexing_create(config);
    testrun(proxy);

    // the timers run while the proxy is alive
    run(loop, 50000);

    testrun(NULL == ov_ice_proxy_generic_free(proxy));
    run(loop, 100000);

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_free_with_sessions(void) {

    ov_event_loop *loop = test_loop();
    memset(&events, 0, sizeof(events));
    ov_ice_proxy_generic *proxy =
        ov_ice_proxy_multiplexing_create(test_config(loop));
    testrun(proxy);

    for (int i = 0; i < 3; i++) {
        ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
        testrun(ov_ice_proxy_generic_create_session(proxy, sdp));
        sdp = ov_sdp_session_free(sdp);
    }

    testrun(NULL == ov_ice_proxy_generic_free(proxy));
    testrun(3 == events.drops);

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_two_proxies(void) {

    /* Freeing a proxy freed the BIO method of all and cleaned OpenSSL of
     * the whole process: the other proxy failed its handshakes */

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, false));

    ov_ice_proxy_generic *other =
        ov_ice_proxy_multiplexing_create(test_config(t.loop));
    testrun(other);
    testrun(NULL == ov_ice_proxy_generic_free(other));

    peer_connect(&t, "SRTP_AES128_CM_SHA1_80", 300);
    testrun(t.peer.dtls.done);
    testrun(t.peer.srtp.ready);

    Session *session = get_session(&t);
    testrun(session);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED ==
            session->streams->state_protocol.srtp);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int media_roundtrip(const char *profile) {

    Setup t = {0};
    testrun(setup_session_with_srtp(
        &t, NULL, NULL, false,
        (0 == strcmp(profile, "SRTP_AES128_CM_SHA1_32")) ? profile : NULL));

    peer_connect(&t, profile, 300);
    testrun(t.peer.dtls.done);
    testrun(t.peer.srtp.ready);
    testrun(0 == strcmp(profile, t.peer.dtls.profile));

#ifdef DTLS1_3_VERSION
    if (ov_pqc_is_supported()) {
        testrun(0 == strcmp("DTLSv1.3", SSL_get_version(t.peer.dtls.ssl)));
        testrun(0 == strcmp("TLS_AES_256_GCM_SHA384",
                            SSL_get_cipher_name(t.peer.dtls.ssl)));
        const char *grp = ov_pqc_get_negotiated_group_name(t.peer.dtls.ssl);
        testrun(grp && ov_pqc_is_group_pqc(grp));
    }
#endif

    // the state is reported from the loop
    run(t.loop, 10000);
    testrun(1 == events.completed);
    testrun(0 == events.failed);

    // peer to proxy
    uint8_t payload[100];
    memset(payload, 0x55, sizeof(payload));

    for (int i = 0; i < 5; i++) {
        testrun(peer_send_rtp(&t.peer, payload, sizeof(payload)));
    }

    run(t.loop, 20000);

    /* The packets of the peer used an 80 bit tag with SHA1_32 as well, and
     * failed authentication */
    testrun(5 == events.io_count);
    testrun(12 + sizeof(payload) == events.io_bytes);
    testrun(0 == memcmp(events.io + 12, payload, sizeof(payload)));

    // the SSRC is the one of the proxy
    uint32_t ssrc = 0;
    memcpy(&ssrc, events.io + 8, 4);
    testrun(ntohl(ssrc) ==
            ov_ice_proxy_generic_stream_get_ssrc(t.proxy, t.session, 0));

    /* Proxy to peer. SRTP appended its tag to the buffer of the caller, with
     * no room for it, here exactly the size of the packet */

    size_t size = 12 + sizeof(payload);
    uint8_t *packet = calloc(1, size);
    packet[0] = 0x80;
    packet[1] = 100;
    memcpy(packet + 12, payload, sizeof(payload));

    for (int i = 0; i < 3; i++) {
        uint16_t seq = htons(i + 1);
        memcpy(packet + 2, &seq, 2);
        testrun(0 < ov_ice_proxy_generic_stream_send(t.proxy, t.session, 0,
                                                     packet, size));
    }

    // the buffer of the caller is not changed
    testrun(0x80 == packet[0]);
    testrun(0 == packet[8]);
    free(packet);

    // too short and too long
    uint8_t small[11] = {0x80};
    testrun(-1 == ov_ice_proxy_generic_stream_send(t.proxy, t.session, 0, small,
                                                   sizeof(small)));

    uint8_t *big = calloc(1, OV_UDP_PAYLOAD_OCTETS + 1);
    big[0] = 0x80;
    testrun(-1 == ov_ice_proxy_generic_stream_send(t.proxy, t.session, 0, big,
                                                   OV_UDP_PAYLOAD_OCTETS + 1));
    free(big);

    run(t.loop, 10000);
    peer_io(&t.peer, TEST_PASS);

    testrun(3 == t.peer.rtp_count);
    testrun(size == t.peer.rtp_bytes);
    testrun(0 == memcmp(t.peer.rtp + 12, payload, sizeof(payload)));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The sequence of the internal sender jumps back (a mixer restarts) and far
 * ahead: libsrtp refused each packet behind its window
 * (srtp_err_status_replay_old), the proxy sends a continuous sequence. */
int test_media_sequence_jump(void) {

    Setup t = {0};
    testrun(setup_session_with_srtp(&t, NULL, NULL, false, NULL));

    peer_connect(&t, "SRTP_AEAD_AES_256_GCM", 300);
    testrun(t.peer.dtls.done);
    testrun(t.peer.srtp.ready);

    run(t.loop, 10000);
    testrun(1 == events.completed);

    uint8_t packet[12 + 40] = {0};
    packet[0] = 0x80;
    packet[1] = 100;

    const uint16_t seqs[] = {20000, 20001, 20002, 20003, 20004,
                             // restart of the sender
                             100, 101, 102, 103, 104,
                             // one packet far ahead, then back
                             30104, 105, 106, 107,
                             // a second sender
                             7, 108, 8, 109};

    size_t count = sizeof(seqs) / sizeof(seqs[0]);
    uint16_t prev = 0;

    for (size_t i = 0; i < count; i++) {

        uint16_t seq = htons(seqs[i]);
        memcpy(packet + 2, &seq, 2);
        uint32_t ts = htonl((uint32_t)seqs[i] * 960);
        memcpy(packet + 4, &ts, 4);

        testrun(0 < ov_ice_proxy_generic_stream_send(t.proxy, t.session, 0,
                                                     packet, sizeof(packet)));

        for (int k = 0; k < 5; k++) {
            run(t.loop, 1000);
            peer_io(&t.peer, TEST_PASS);
        }

        // each packet arrived and authenticated
        testrun((int)(i + 1) == t.peer.rtp_count);

        uint16_t out = 0;
        memcpy(&out, t.peer.rtp + 2, 2);

        /* continuous up to the second sender, from then on (jumps
         * forward of the other one are taken as packets lost) rising */
        if (i < 14) {
            testrun(ntohs(out) == 20000 + i);
        } else {
            testrun(ntohs(out) > prev);
        }

        prev = ntohs(out);
    }

    testrun((int)count == t.peer.rtp_count);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_media_gcm_256(void) { return media_roundtrip("SRTP_AEAD_AES_256_GCM"); }

/*----------------------------------------------------------------------------*/

int test_media_gcm_128(void) { return media_roundtrip("SRTP_AEAD_AES_128_GCM"); }

/*----------------------------------------------------------------------------*/

int test_media_sha1_80(void) { return media_roundtrip("SRTP_AES128_CM_SHA1_80"); }

/*----------------------------------------------------------------------------*/

int test_media_sha1_32(void) {

    /* SRTP_AES128_CM_SHA1_32 (32-bit auth tag) is refused */
    Setup t = {0};
    testrun(!setup_session_with_srtp(&t, NULL, NULL, false,
                                     "SRTP_AES128_CM_SHA1_32"));
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_fingerprint_mismatch(void) {

    /* The fingerprint of the SDP was never compared: any peer completed
     * the handshake and got the keys of the stream */

    Setup t = {0};
    testrun(setup_session(&t,
                          "sha-256 "
                          "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"
                          "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF",
                          NULL, false));

    peer_connect(&t, "SRTP_AES128_CM_SHA1_80", 200);

    Session *session = get_session(&t);
    testrun(session);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED !=
            session->streams->state_protocol.srtp);
    testrun(NULL == session->streams->selected ||
            NULL == session->streams->selected->srtp.profile);

    // nothing of the peer gets through
    if (t.peer.srtp.ready) {
        uint8_t payload[10] = {0};
        peer_send_rtp(&t.peer, payload, sizeof(payload));
        run(t.loop, 10000);
    }
    testrun(0 == events.io_count);

    uint8_t packet[40] = {0x80, 100};
    testrun(-1 == ov_ice_proxy_generic_stream_send(t.proxy, t.session, 0,
                                                   packet, sizeof(packet)));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_dtls_from_unchecked_address(void) {

    /* Addresses were registered with the candidates of the SDP: DTLS was
     * answered for any address announced, before any check */

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, false));

    testrun(peer_dtls_start(&t.peer, "SRTP_AES128_CM_SHA1_80"));
    peer_dtls_io(&t.peer, NULL, 0);

    for (int i = 0; i < 20; i++) {
        run(t.loop, 5000);
        peer_io(&t.peer, NULL);
    }

    // the checks of the proxy are not answered, no hello verify request
    testrun(!t.peer.dtls.done);
    testrun(0 == BIO_ctrl_pending(t.peer.dtls.read));

    Session *session = get_session(&t);
    testrun(NULL == session->streams->pairs->dtls.ssl);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_unauthenticated_response(void) {

    /* Responses were accepted without MESSAGE-INTEGRITY */

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, false));

    // the checks of the proxy start with the first check of the peer
    peer_check(&t.peer);

    for (int i = 0; i < 30; i++) {
        run(t.loop, 10000);
        peer_io(&t.peer, NULL);
    }

    testrun(t.peer.requests > 0);

    Session *session = get_session(&t);
    Pair *pair = session->streams->pairs;
    testrun(pair);
    testrun(OV_ICE_PAIR_SUCCESS != pair->state);
    testrun(0 == pair->success_count);
    testrun(0 == ov_list_count(session->streams->valid));

    // with the wrong password neither
    // wait past OV_ICE_PROXY_PAIR_RETRANSMIT_USECS (500ms) for the next check
    int requests = t.peer.requests;
    for (int i = 0; i < 70 && t.peer.requests == requests; i++) {
        run(t.loop, 10000);
        peer_io(&t.peer, "wrongwrongwrongwrongwrong");
    }
    for (int i = 0; i < 5; i++) {
        run(t.loop, 10000);
        peer_io(&t.peer, "wrongwrongwrongwrongwrong");
    }

    testrun(t.peer.requests > requests);
    testrun(0 == pair->success_count);

    // with the right one (wait past retransmit interval for the next check)
    for (int i = 0; i < 70 && 0 == pair->success_count; i++) {
        run(t.loop, 10000);
        peer_io(&t.peer, TEST_PASS);
    }

    testrun(0 < pair->success_count);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_late_response_after_drop(void) {

    /* Each check is a transaction pointing to the pair, only the latest
     * one was removed with the pair */

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, false));

    peer_check(&t.peer);

    uint8_t first[OV_UDP_PAYLOAD_OCTETS] = {0};
    int requests = 0;

    for (int i = 0; i < 40; i++) {

        run(t.loop, 20000);

        uint8_t in[OV_UDP_PAYLOAD_OCTETS];
        ssize_t n = 0;
        while ((n = recv(t.peer.socket, in, sizeof(in), 0)) > 0) {
            if ((in[0] <= 3) && ov_stun_frame_class_is_request(in, n)) {
                if (0 == requests)
                    memcpy(first, in, n);
                requests++;
            }
        }
    }

    testrun(requests >= 2);
    testrun(0 < ov_dict_count(as_ice_proxy(t.proxy)->transactions));

    testrun(ov_ice_proxy_generic_drop_session(t.proxy, t.session));
    testrun(1 == events.drops);

    // no transaction of the session is left
    testrun(0 == ov_dict_count(as_ice_proxy(t.proxy)->transactions));

    struct sockaddr_storage me = {0};
    memcpy(&me, &t.peer.proxy, sizeof(t.peer.proxy));

    uint8_t response[512];
    size_t n = stun_response(first, response, sizeof(response), &me, TEST_PASS);
    peer_send(&t.peer, response, n);
    run(t.loop, 20000);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ufrag_after_drop(void) {

    /* The stream stayed in the streams of the proxy */

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, false));

    ov_ice_proxy *proxy = as_ice_proxy(t.proxy);
    testrun(1 == ov_dict_count(proxy->streams));

    testrun(ov_ice_proxy_generic_drop_session(t.proxy, t.session));
    testrun(0 == ov_dict_count(proxy->streams));
    testrun(0 == ov_dict_count(proxy->remote));

    peer_check(&t.peer);
    run(t.loop, 20000);
    peer_io(&t.peer, TEST_PASS);

    // unauthorized
    testrun(1 == t.peer.errors);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_get_stream_by_ufrag(void) {

    ov_event_loop *loop = test_loop();
    ov_ice_proxy_generic *generic =
        ov_ice_proxy_multiplexing_create(test_config(loop));
    ov_ice_proxy *proxy = as_ice_proxy(generic);
    testrun(proxy);

    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    const char *id = ov_ice_proxy_generic_create_session(generic, sdp);
    testrun(id);
    Session *session = ov_dict_get(proxy->sessions, id);
    Stream *stream = session->streams;

    /* The ufrag is not terminated within the frame, it was read with
     * "%s" up to the next zero */

    size_t len = strlen(stream->uuid);
    char *ufrag = calloc(1, len);
    memcpy(ufrag, stream->uuid, len);

    testrun(stream == get_stream_by_ufrag(proxy, ufrag, len));
    testrun(NULL == get_stream_by_ufrag(proxy, ufrag, len - 1));
    testrun(NULL == get_stream_by_ufrag(proxy, ufrag, 0));
    testrun(NULL == get_stream_by_ufrag(proxy, ufrag, OV_ICE_UFRAG_MAX));
    free(ufrag);

    sdp = ov_sdp_session_free(sdp);
    testrun(NULL == ov_ice_proxy_generic_free(generic));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_pair_free_lists(void) {

    /* Pairs freed stayed in the lists of their stream */

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, false));

    Session *session = get_session(&t);
    Stream *stream = session->streams;
    Pair *pair = stream->pairs;
    testrun(pair);

    ov_list_push(stream->valid, pair);
    ov_list_queue_push(stream->trigger, pair);
    stream->selected = pair;

    ov_node_unplug((void **)&stream->pairs, pair);
    testrun(NULL == pair_free(pair));

    testrun(0 == ov_list_count(stream->valid));
    testrun(0 == ov_list_count(stream->trigger));
    testrun(NULL == stream->selected);
    testrun(NULL == ov_list_queue_pop(stream->trigger));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_pairs_fail(void) {

    /* progress_count was never counted: pairs without answer stayed in
     * progress, a failure was never reported */

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, true));

    peer_check(&t.peer);

    for (int i = 0; i < 20; i++) {
        run(t.loop, 10000);
        peer_io(&t.peer, NULL);
    }

    Session *session = get_session(&t);
    Pair *pair = session->streams->pairs;
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    // checks without answer are sent again
    int requests = t.peer.requests;
    testrun(requests > 0);

    pair->progress.last -= OV_ICE_PROXY_PAIR_RETRANSMIT_USECS;
    for (int i = 0; i < 5; i++) {
        run(t.loop, 10000);
        peer_io(&t.peer, NULL);
    }
    testrun(t.peer.requests > requests);

    // the timeout of the pair
    pair->progress.started -= OV_ICE_PROXY_PAIR_TIMEOUT_USECS;

    for (int i = 0; i < 10; i++) {
        run(t.loop, 10000);
        peer_io(&t.peer, NULL);
    }

    testrun(OV_ICE_PAIR_FAILED == pair->state);
    testrun(OV_ICE_PROXY_GENERIC_FAILED ==
            session->streams->state_protocol.stun);
    testrun(1 == events.failed);
    testrun(0 == events.completed);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_drop_in_state_callback(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, false));
    events.drop_in_state = true;
    events.proxy = t.proxy;

    peer_connect(&t, "SRTP_AES128_CM_SHA1_80", 300);
    testrun(t.peer.dtls.done);
    run(t.loop, 10000);

    testrun(1 == events.completed);
    testrun(1 == events.drops);
    testrun(NULL == get_session(&t));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_plain_stun(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, false));

    /* A binding request without ICE attributes is answered with the mapped
     * address. It was written into the request, within its length. */

    uint8_t request[20] = {0};
    uint8_t tid[13] = {0};
    ov_stun_frame_generate_transaction_id(tid);
    ov_stun_frame_set_request(request, 20);
    ov_stun_frame_set_method(request, 20, STUN_BINDING);
    ov_stun_frame_set_magic_cookie(request, 20);
    ov_stun_frame_set_transaction_id(request, 20, tid);
    ov_stun_frame_set_length(request, 20, 0);

    /* By default plain STUN binding requests without ICE_PRIORITY are
     * silently dropped (anti-reflection). */
    peer_send(&t.peer, request, sizeof(request));
    run(t.loop, 10000);

    uint8_t in[OV_UDP_PAYLOAD_OCTETS];
    testrun(recv(t.peer.socket, in, sizeof(in), 0) <= 0);

    /* When explicitly enabled, plain STUN responds with XOR-MAPPED-ADDRESS. */
    as_ice_proxy(t.proxy)->public.config.config.limits.allow_plain_stun = true;
    peer_send(&t.peer, request, sizeof(request));
    run(t.loop, 10000);

    ssize_t n = 0;
    bool answered = false;
    while ((n = recv(t.peer.socket, in, sizeof(in), 0)) > 0) {

        if (!ov_stun_frame_class_is_success_response(in, n))
            continue;

        if (0 != memcmp(in + 8, tid, 12))
            continue;

        size_t attr_size = 10;
        uint8_t *attr[10] = {0};
        testrun(ov_stun_frame_slice(in, n, attr, attr_size));
        uint8_t *xmap = ov_stun_attributes_get_type(attr, attr_size,
                                                    STUN_XOR_MAPPED_ADDRESS);
        testrun(xmap);

        struct sockaddr_storage sa = {0};
        struct sockaddr_storage *ptr = &sa;
        testrun(
            ov_stun_xor_mapped_address_decode(xmap, n - (xmap - in), in, &ptr));
        testrun(t.peer.port == ntohs(((struct sockaddr_in *)&sa)->sin_port));
        answered = true;
    }

    testrun(answered);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_candidates_of_others(void) {

    /* A candidate already announced for another stream was refused, i.e.
     * whoever announced an address first owned it */

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, false));

    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    const char *id = ov_ice_proxy_generic_create_session(t.proxy, sdp);
    testrun(id);
    sdp = ov_sdp_session_free(sdp);

    ov_sdp_session *answer =
        answer_sdp(&t.peer, test_fingerprint(), "active", false);
    testrun(ov_ice_proxy_generic_update_session(t.proxy, id, answer));
    answer = ov_sdp_session_free(answer);

    Session *other = ov_dict_get(as_ice_proxy(t.proxy)->sessions, id);
    testrun(other->streams->pairs);

    ov_ice_candidate c = {0};
    strcpy(c.addr, "127.0.0.1");
    c.port = t.peer.port;
    c.priority = 1;
    testrun(
        ov_ice_proxy_generic_stream_candidate_in(t.proxy, t.session, 0, &c));

    // nothing registered before a check
    testrun(0 == ov_dict_count(as_ice_proxy(t.proxy)->remote));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_candidate_of_other_ufrag(void) {

    /* The candidate of another ICE session of the peer (before a restart) was
     * checked with the credentials of this one */

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, false));

    Stream *stream = get_session(&t)->streams;
    testrun(0 != stream->remote.user[0]);
    size_t pairs = ov_node_count(stream->pairs);

    const char *line = "1 1 udp 1000 127.0.0.1 20001 typ host";
    ov_ice_candidate *c = ov_ice_candidate_from_string(line, strlen(line));
    testrun(c);
    testrun(ov_ice_candidate_set_ufrag(c, "other"));
    testrun(ov_ice_proxy_generic_stream_candidate_in(t.proxy, t.session, 0, c));
    testrun(pairs == ov_node_count(stream->pairs));
    c = ov_ice_candidate_free(c);

    c = ov_ice_candidate_from_string(line, strlen(line));
    testrun(c);
    testrun(ov_ice_candidate_set_ufrag(c, stream->remote.user));
    testrun(ov_ice_proxy_generic_stream_candidate_in(t.proxy, t.session, 0, c));
    testrun(pairs + 1 == ov_node_count(stream->pairs));
    c = ov_ice_candidate_free(c);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_candidate_limit(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, NULL, false));

    ov_ice_candidate c = {0};
    strcpy(c.addr, "127.0.0.1");
    c.priority = 1;

    for (int i = 0; i < 2 * OV_ICE_PROXY_PAIRS_MAX; i++) {
        c.port = 20000 + i;
        ov_ice_proxy_generic_stream_candidate_in(t.proxy, t.session, 0, &c);
    }

    Session *session = get_session(&t);
    testrun(OV_ICE_PROXY_PAIRS_MAX == ov_node_count(session->streams->pairs));

    c.port = 30000;
    testrun(
        !ov_ice_proxy_generic_stream_candidate_in(t.proxy, t.session, 0, &c));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_create_session_formats(void) {

    ov_event_loop *loop = test_loop();
    ov_ice_proxy_generic *generic =
        ov_ice_proxy_multiplexing_create(test_config(loop));
    ov_ice_proxy *proxy = as_ice_proxy(generic);
    testrun(proxy);

    const char *two = "v=0\r\n"
                      "o=- 0 0 IN IP4 0.0.0.0\r\n"
                      "s=-\r\n"
                      "t=0 0\r\n"
                      "m=audio 0 UDP/TLS/RTP/SAVPF 100\r\n"
                      "m=audio 0 UDP/TLS/RTP/SAVPF 101\r\n";

    ov_sdp_session *sdp = ov_sdp_parse(two, strlen(two));
    testrun(sdp);
    const char *id = ov_ice_proxy_generic_create_session(generic, sdp);
    testrun(id);

    // the formats of the first description were used for all streams
    Session *session = ov_dict_get(proxy->sessions, id);
    testrun(100 == session->streams->format);
    testrun(101 == ((Stream *)ov_node_next(session->streams))->format);

    // the end of the candidates is written as of RFC 8840
    const ov_sdp_list *attr = sdp->description->attributes;
    testrun(ov_sdp_attribute_is_set(attr, "end-of-candidates"));
    testrun(!ov_sdp_attribute_is_set(attr, "end_of_candidates"));
    sdp = ov_sdp_session_free(sdp);

    // a failed session was left in the sessions
    const char *bad = "v=0\r\n"
                      "o=- 0 0 IN IP4 0.0.0.0\r\n"
                      "s=-\r\n"
                      "t=0 0\r\n"
                      "m=audio 0 UDP/TLS/RTP/SAVPF 100 101\r\n";

    sdp = ov_sdp_parse(bad, strlen(bad));
    testrun(sdp);
    testrun(1 == ov_dict_count(proxy->sessions));
    testrun(NULL == ov_ice_proxy_generic_create_session(generic, sdp));
    testrun(1 == ov_dict_count(proxy->sessions));
    testrun(1 == ov_dict_count(proxy->streams) - 1);
    sdp = ov_sdp_session_free(sdp);

    /* The second description fails, the SDP stays usable without the
     * session */

    const char *second = "v=0\r\n"
                         "o=- 0 0 IN IP4 0.0.0.0\r\n"
                         "s=-\r\n"
                         "t=0 0\r\n"
                         "m=audio 0 UDP/TLS/RTP/SAVPF 100\r\n"
                         "m=audio 0 UDP/TLS/RTP/SAVPF 100 101\r\n";

    sdp = ov_sdp_parse(second, strlen(second));
    testrun(sdp);
    testrun(NULL == ov_ice_proxy_generic_create_session(generic, sdp));
    testrun(1 == ov_dict_count(proxy->sessions));

    const char *ufrag =
        ov_sdp_attribute_get(sdp->description->attributes, "ice-ufrag");
    testrun(ufrag);
    testrun(36 == strlen(ufrag));
    testrun(sdp->name && (36 == strlen(sdp->name)));
    sdp = ov_sdp_session_free(sdp);

    testrun(NULL == ov_ice_proxy_generic_free(generic));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update(void) {

    Setup t = {0};

    // a passive peer and a passive proxy, no side starts DTLS
    testrun(!setup_session(&t, NULL, "passive", false));
    setup_clear(&t);

    testrun(!setup_session(&t, NULL, "actpass", false));
    setup_clear(&t);

    testrun(setup_session(&t, NULL, "active", true));

    // the end of the candidates of the peer
    Session *session = get_session(&t);
    testrun(session->streams->remote.gathered);

    /* ufrag of 256 and more: not terminated */

    char sdp[4096];
    char ufrag[300];
    memset(ufrag, 'u', sizeof(ufrag));
    ufrag[OV_ICE_UFRAG_MAX] = 0;

    snprintf(sdp, sizeof(sdp),
             "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
             "a=ice-options:trickle\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\nc=IN IP4 127.0.0.1\r\n"
             "a=ice-ufrag:%s\r\na=ice-pwd:" TEST_PASS "\r\n"
             "a=setup:active\r\na=fingerprint:%s\r\n"
             "a=ssrc:1 cname:x\r\n",
             ufrag, test_fingerprint());

    ov_sdp_session *answer = ov_sdp_parse(sdp, strlen(sdp));
    testrun(answer);
    testrun(!ov_ice_proxy_generic_update_session(t.proxy, t.session, answer));
    answer = ov_sdp_session_free(answer);

    testrun(0 == strcmp(TEST_UFRAG, session->streams->remote.user));

    ufrag[OV_ICE_UFRAG_MAX - 1] = 0;
    snprintf(sdp, sizeof(sdp),
             "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
             "a=ice-options:trickle\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\nc=IN IP4 127.0.0.1\r\n"
             "a=ice-ufrag:%s\r\na=ice-pwd:" TEST_PASS "\r\n"
             "a=setup:active\r\na=fingerprint:%s\r\n"
             "a=ssrc:1 cname:x\r\n",
             ufrag, test_fingerprint());

    answer = ov_sdp_parse(sdp, strlen(sdp));
    testrun(answer);
    testrun(ov_ice_proxy_generic_update_session(t.proxy, t.session, answer));
    answer = ov_sdp_session_free(answer);
    testrun(OV_ICE_UFRAG_MAX - 1 == strlen(session->streams->remote.user));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

int test_security_regressions(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", true));

    Session *session = get_session(&t);
    testrun(session);

    /* C3: role conflict with tiebreaker >= INT64_MAX / UINT64_MAX must not loop */
    session->controlling = true;
    session->tiebreaker = UINT64_MAX;
    testrun(session_change_role(session, UINT64_MAX));
    testrun(!session->controlling);

    session->tiebreaker = (uint64_t)INT64_MAX;
    testrun(session_change_role(session, (uint64_t)INT64_MAX));
    testrun(session->controlling);

    /* C4: valueless a=candidate attribute in SDP answer must not crash */
    char sdp[2048] = {0};
    snprintf(sdp, sizeof(sdp),
             "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
             "a=ice-options:trickle\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\nc=IN IP4 127.0.0.1\r\n"
             "a=ice-ufrag:" TEST_UFRAG "\r\na=ice-pwd:" TEST_PASS "\r\n"
             "a=setup:active\r\na=fingerprint:%s\r\n"
             "a=ssrc:1 cname:x\r\n"
             "a=candidate\r\n",
             test_fingerprint());

    ov_sdp_session *answer = ov_sdp_parse(sdp, strlen(sdp));
    testrun(answer);
    testrun(ov_ice_proxy_generic_update_session(t.proxy, t.session, answer));
    answer = ov_sdp_session_free(answer);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

int test_create_config(void) {

    ov_event_loop *loop = test_loop();

    ov_ice_proxy_generic_config config = test_config(NULL);
    testrun(NULL == ov_ice_proxy_multiplexing_create(config));

    config = test_config(loop);
    config.external.host[0] = 0;
    testrun(NULL == ov_ice_proxy_multiplexing_create(config));

    config = test_config(loop);
    config.config.dtls.cert[0] = 0;
    testrun(NULL == ov_ice_proxy_multiplexing_create(config));

    config = test_config(loop);
    config.config.dtls.key[0] = 0;
    testrun(NULL == ov_ice_proxy_multiplexing_create(config));

    // a key which does not fit the certificate
    config = test_config(loop);
    strcpy(config.config.dtls.key, "/nonexistent/key.pem");
    testrun(NULL == ov_ice_proxy_multiplexing_create(config));

    // no socket for the host
    config = test_config(loop);
    strcpy(config.external.host, "192.0.2.1");
    testrun(NULL == ov_ice_proxy_multiplexing_create(config));

    // defaults of whatever is not configured, cookie length limited
    config = test_config(loop);
    config.config.dtls.dtls.keys.length = DTLS1_COOKIE_LENGTH + 100;

    ov_ice_proxy_generic *generic = ov_ice_proxy_multiplexing_create(config);
    ov_ice_proxy *proxy = as_ice_proxy(generic);
    testrun(proxy);

    ov_ice_proxy_generic_config *c = &proxy->public.config;
    testrun(OV_ICE_PROXY_TRANSACTIONS_LIFETIME_DEFAULT ==
            c->config.limits.transaction_lifetime_usecs);
    testrun(OV_ICE_PROXY_CONNECTIVITY_PACE_USECS ==
            c->config.timeouts.stun.connectivity_pace_usecs);
    testrun(OV_ICE_PROXY_SESSION_TIMEOUT_USECS ==
            c->config.timeouts.stun.session_timeout_usecs);
    testrun(OV_ICE_PROXY_DTLS_KEYS_QUANTITY_DEFAULT ==
            c->config.dtls.dtls.keys.quantity);
    testrun(DTLS1_COOKIE_LENGTH == c->config.dtls.dtls.keys.length);
    testrun(OV_ICE_PROXY_DTLS_KEYS_LIFETIME_DEFAULT ==
            c->config.dtls.dtls.keys.lifetime_usec);
    testrun(0 == strcmp(ov_ice_proxy_generic_dtls_SRTP_PROFILES,
                        c->config.dtls.srtp.profile));

    // the host candidate of the proxy
    testrun(OV_ICE_HOST == proxy->candidate.type);
    testrun(0 == strcmp("127.0.0.1", proxy->candidate.addr));
    testrun(proxy->local.port == proxy->candidate.port);
    testrun(0 != proxy->candidate.port);
    testrun(proxy->candidate.string);

    // something else than a multiplexing proxy is not freed
    ov_ice_proxy_generic other = {.magic_bytes =
                                      OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x4242};
    testrun(!as_ice_proxy(&other));
    testrun(!as_ice_proxy(NULL));
    testrun(&other == ov_ice_proxy_free(&other));

    testrun(NULL == ov_ice_proxy_generic_free(generic));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_create_session_ipv6(void) {

    ov_event_loop *loop = test_loop();
    ov_ice_proxy_generic_config config = test_config(loop);
    strcpy(config.external.host, "::1");

    ov_ice_proxy_generic *generic = ov_ice_proxy_multiplexing_create(config);
    if (!generic) {
        // no IPv6 loopback on this host
        loop = ov_event_loop_free(loop);
        return testrun_log_success();
    }

    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(sdp);
    testrun(ov_ice_proxy_generic_create_session(generic, sdp));

    ov_sdp_connection *c = sdp->description->connection;
    testrun(c);
    testrun(0 == strcmp("IN", c->nettype));
    testrun(0 == strcmp("IP6", c->addrtype));
    testrun(0 == strcmp("::1", c->address));
    testrun(0 != sdp->description->media.port);

    sdp = ov_sdp_session_free(sdp);
    testrun(NULL == ov_ice_proxy_generic_free(generic));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_create_session_invalid(void) {

    ov_event_loop *loop = test_loop();
    ov_ice_proxy_generic *generic =
        ov_ice_proxy_multiplexing_create(test_config(loop));
    ov_ice_proxy *proxy = as_ice_proxy(generic);
    testrun(proxy);

    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(sdp);

    ov_ice_proxy_generic other = {.magic_bytes =
                                      OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x4242};

    testrun(!ov_ice_proxy_create_session(NULL, sdp));
    testrun(!ov_ice_proxy_create_session(&other, sdp));
    testrun(!ov_ice_proxy_create_session(generic, NULL));
    testrun(0 == ov_dict_count(proxy->sessions));
    sdp = ov_sdp_session_free(sdp);

    // formats which are no RTP payload types
    const char *formats[] = {"128", "abc", "70000", NULL};

    for (size_t i = 0; formats[i]; i++) {

        char buffer[500] = {0};
        snprintf(buffer, sizeof(buffer),
                 "v=0\r\no=- 0 0 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n"
                 "m=audio 0 UDP/TLS/RTP/SAVPF %s\r\n",
                 formats[i]);

        sdp = ov_sdp_parse(buffer, strlen(buffer));
        if (!sdp)
            continue;

        testrun(!ov_ice_proxy_generic_create_session(generic, sdp));
        testrun(0 == ov_dict_count(proxy->sessions));
        testrun(0 == ov_dict_count(proxy->streams));
        sdp = ov_sdp_session_free(sdp);
    }

    // a connection of the offer is replaced by the one of the proxy
    const char *with_connection = "v=0\r\no=- 0 0 IN IP4 0.0.0.0\r\ns=-\r\n"
                                  "t=0 0\r\n"
                                  "m=audio 0 UDP/TLS/RTP/SAVPF 0\r\n"
                                  "c=IN IP4 10.0.0.1\r\n";

    sdp = ov_sdp_parse(with_connection, strlen(with_connection));
    testrun(sdp);
    const char *id = ov_ice_proxy_generic_create_session(generic, sdp);
    testrun(id);
    testrun(0 == strcmp("127.0.0.1", sdp->description->connection->address));
    testrun(proxy->local.port == sdp->description->media.port);

    // the attributes of the proxy
    const ov_sdp_list *attr = sdp->description->attributes;
    testrun(0 == strcmp("passive", ov_sdp_attribute_get(attr, "setup")));
    testrun(ov_sdp_attribute_is_set(attr, "rtcp-mux"));
    testrun(0 == strcmp(proxy->dtls.fingerprint,
                        ov_sdp_attribute_get(attr, "fingerprint")));
    testrun(0 == strcmp(proxy->candidate.string,
                        ov_sdp_attribute_get(attr, "candidate")));
    testrun(0 == strcmp("trickle",
                        ov_sdp_attribute_get(sdp->attributes, "ice-options")));

    Session *session = ov_dict_get(proxy->sessions, id);
    testrun(session);
    testrun(0 == session->streams->format);

    char ssrc[100] = {0};
    snprintf(ssrc, sizeof(ssrc), "%" PRIu32 " cname:%s",
             session->streams->local.ssrc, session->streams->uuid);
    testrun(0 == strcmp(ssrc, ov_sdp_attribute_get(attr, "ssrc")));

    testrun(session->streams->local.ssrc ==
            ov_ice_proxy_generic_stream_get_ssrc(generic, id, 0));
    testrun(0 == ov_ice_proxy_generic_stream_get_ssrc(generic, id, 1));
    testrun(0 == ov_ice_proxy_generic_stream_get_ssrc(generic, "unknown", 0));
    testrun(0 == ov_ice_proxy_stream_get_ssrc(&other, id, 0));

    // drop
    testrun(!ov_ice_proxy_session_drop(NULL, id));
    testrun(!ov_ice_proxy_session_drop(generic, NULL));
    testrun(ov_ice_proxy_generic_drop_session(generic, id));
    testrun(0 == ov_dict_count(proxy->sessions));
    testrun(0 == ov_dict_count(proxy->streams));

    sdp = ov_sdp_session_free(sdp);
    testrun(NULL == ov_ice_proxy_generic_free(generic));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_timeout(void) {

    ov_event_loop *loop = test_loop();
    memset(&events, 0, sizeof(events));

    ov_ice_proxy_generic_config config = test_config(loop);
    config.config.timeouts.stun.session_timeout_usecs = 20000;

    ov_ice_proxy_generic *generic = ov_ice_proxy_multiplexing_create(config);
    ov_ice_proxy *proxy = as_ice_proxy(generic);
    testrun(proxy);

    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    const char *id = ov_ice_proxy_generic_create_session(generic, sdp);
    testrun(id);
    char session[100] = {0};
    snprintf(session, sizeof(session), "%s", id);
    sdp = ov_sdp_session_free(sdp);

    testrun(1 == ov_dict_count(proxy->sessions));

    for (int i = 0; (i < 10) && (0 == events.drops); i++) {
        run(loop, 10000);
    }

    testrun(1 == events.drops);
    testrun(0 == strcmp(session, events.last));
    testrun(0 == ov_dict_count(proxy->sessions));
    testrun(0 == ov_dict_count(proxy->streams));

    testrun(NULL == ov_ice_proxy_generic_free(generic));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool update_with(Setup *t, const char *session_attr,
                        const char *protocol, const char *media_attr) {

    char sdp[4096] = {0};
    snprintf(sdp, sizeof(sdp),
             "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
             "%s"
             "m=audio 9 %s 100\r\nc=IN IP4 127.0.0.1\r\n"
             "%s",
             session_attr, protocol, media_attr);

    ov_sdp_session *answer = ov_sdp_parse(sdp, strlen(sdp));
    if (!answer)
        return false;

    bool result =
        ov_ice_proxy_generic_update_session(t->proxy, t->session, answer);
    answer = ov_sdp_session_free(answer);
    return result;
}

/*----------------------------------------------------------------------------*/

#define TRICKLE "a=ice-options:trickle\r\n"
#define SAVPF "UDP/TLS/RTP/SAVPF"
#define CREDENTIALS "a=ice-ufrag:" TEST_UFRAG "\r\na=ice-pwd:" TEST_PASS "\r\n"
#define SSRC "a=ssrc:1 cname:x\r\n"
#define SETUP "a=setup:active\r\n"

int test_session_update_invalid(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Session *session = get_session(&t);
    Stream *stream = session->streams;

    char fp[1000] = {0};
    snprintf(fp, sizeof(fp), "a=fingerprint:%s\r\n", test_fingerprint());

    char media[2000] = {0};

    // valid, as reference
    snprintf(media, sizeof(media), CREDENTIALS SETUP SSRC "%s", fp);
    testrun(update_with(&t, TRICKLE, SAVPF, media));
    testrun(1 == stream->remote.ssrc);

    // invalid input
    ov_sdp_session *answer = ov_sdp_session_create();
    testrun(!ov_ice_proxy_session_update(NULL, t.session, answer));
    testrun(!ov_ice_proxy_session_update(t.proxy, NULL, answer));
    testrun(!ov_ice_proxy_session_update(t.proxy, t.session, NULL));
    testrun(!ov_ice_proxy_session_update(t.proxy, "unknown", answer));
    // no description
    testrun(!ov_ice_proxy_session_update(t.proxy, t.session, answer));
    answer = ov_sdp_session_free(answer);

    // the profile of the media
    testrun(!update_with(&t, TRICKLE, "RTP/AVP", media));

    // SAVP is accepted
    testrun(update_with(&t, TRICKLE, "UDP/TLS/RTP/SAVP", media));

    // more descriptions than streams
    char two[4000] = {0};
    snprintf(two, sizeof(two), "%sm=audio 9 " SAVPF " 100\r\n%s", media,
             media);
    testrun(!update_with(&t, TRICKLE, SAVPF, two));

    // directions which exclude each other
    const char *directions[] = {"a=sendrecv\r\na=recvonly\r\n",
                                "a=sendrecv\r\na=sendonly\r\n",
                                "a=recvonly\r\na=sendonly\r\n", NULL};

    for (size_t i = 0; directions[i]; i++) {
        snprintf(media, sizeof(media), CREDENTIALS SETUP SSRC "%s%s", fp,
                 directions[i]);
        testrun(!update_with(&t, TRICKLE, SAVPF, media));
    }

    snprintf(media, sizeof(media), CREDENTIALS SETUP SSRC "%sa=sendonly\r\n",
             fp);
    testrun(update_with(&t, TRICKLE, SAVPF, media));

    // trickle is required, of the session or the stream
    snprintf(media, sizeof(media), CREDENTIALS SETUP SSRC "%s", fp);
    testrun(!update_with(&t, "", SAVPF, media));
    testrun(!update_with(&t, "a=ice-options:other\r\n", SAVPF, media));

    snprintf(media, sizeof(media), TRICKLE CREDENTIALS SETUP SSRC "%s", fp);
    testrun(update_with(&t, "", SAVPF, media));

    snprintf(media, sizeof(media),
             "a=ice-options:other\r\n" CREDENTIALS SETUP SSRC "%s", fp);
    testrun(!update_with(&t, "", SAVPF, media));

    snprintf(media, sizeof(media), "a=ice-options\r\n" CREDENTIALS SETUP SSRC
                                   "%s", fp);
    testrun(!update_with(&t, TRICKLE, SAVPF, media));

    /* An SSRC is optional (it is learned from the media then), 0 is one,
     * one given is "<ssrc> cname:<cname>" */
    const char *ssrcs[] = {"a=ssrc\r\n",
                           "a=ssrc:1\r\n",
                           "a=ssrc:abc cname:x\r\n",
                           "a=ssrc:1 cnamex\r\n",
                           "a=ssrc:1 label:x\r\n",
                           NULL};

    for (size_t i = 0; ssrcs[i]; i++) {
        snprintf(media, sizeof(media), CREDENTIALS SETUP "%s%s", ssrcs[i], fp);
        testrun(!update_with(&t, TRICKLE, SAVPF, media));
    }

    const char *ssrcs_ok[] = {"", "a=ssrc:0 cname:x\r\n", NULL};

    for (size_t i = 0; ssrcs_ok[i]; i++) {
        snprintf(media, sizeof(media), CREDENTIALS SETUP "%s%s", ssrcs_ok[i],
                 fp);
        testrun(update_with(&t, TRICKLE, SAVPF, media));
    }

    // credentials of the stream, or of the session
    snprintf(media, sizeof(media), "a=ice-ufrag:" TEST_UFRAG "\r\n" SETUP SSRC
                                   "%s", fp);
    testrun(!update_with(&t, TRICKLE, SAVPF, media));

    snprintf(media, sizeof(media), "a=ice-pwd:" TEST_PASS "\r\n" SETUP SSRC
                                   "%s", fp);
    testrun(!update_with(&t, TRICKLE, SAVPF, media));
    testrun(!update_with(&t, TRICKLE CREDENTIALS, SAVPF, media));

    snprintf(media, sizeof(media), SETUP SSRC "%s", fp);
    testrun(!update_with(&t, TRICKLE, SAVPF, media));
    testrun(!update_with(&t, TRICKLE "a=ice-ufrag:" TEST_UFRAG "\r\n", SAVPF,
                         media));

    snprintf(media, sizeof(media), SETUP "a=ssrc:2 cname:x\r\n%s", fp);
    testrun(update_with(&t, TRICKLE "a=ice-ufrag:sess\r\na=ice-pwd:" TEST_PASS
                                    "\r\n",
                        SAVPF, media));
    testrun(0 == strcmp("sess", stream->remote.user));
    testrun(2 == stream->remote.ssrc);

    // the fingerprint of the stream, or of the session
    snprintf(media, sizeof(media), CREDENTIALS SETUP SSRC);
    testrun(!update_with(&t, TRICKLE, SAVPF, media));

    char session_fp[1100] = {0};
    snprintf(session_fp, sizeof(session_fp), TRICKLE "%s", fp);
    testrun(update_with(&t, session_fp, SAVPF, media));
    testrun(0 == strcmp(test_fingerprint(), stream->remote.fingerprint));

    // setup of the stream, or of the session, or none: active
    snprintf(media, sizeof(media), CREDENTIALS SSRC "%s", fp);
    testrun(!update_with(&t, TRICKLE "a=setup:passive\r\n", SAVPF, media));
    testrun(update_with(&t, TRICKLE SETUP, SAVPF, media));
    testrun(update_with(&t, TRICKLE, SAVPF, media));

    // the lengths of the credentials and the fingerprint
    snprintf(media, sizeof(media),
             "a=ice-ufrag:abc\r\na=ice-pwd:" TEST_PASS "\r\n" SETUP SSRC "%s",
             fp);
    testrun(!update_with(&t, TRICKLE, SAVPF, media));

    snprintf(media, sizeof(media),
             "a=ice-ufrag:" TEST_UFRAG "\r\na=ice-pwd:short\r\n" SETUP SSRC
             "%s",
             fp);
    testrun(!update_with(&t, TRICKLE, SAVPF, media));

    char long_fp[OV_ICE_DTLS_FINGERPRINT_MAX + 10] = {0};
    memset(long_fp, 'f', OV_ICE_DTLS_FINGERPRINT_MAX);
    snprintf(media, sizeof(media),
             CREDENTIALS SETUP SSRC "a=fingerprint:%s\r\n", long_fp);
    testrun(!update_with(&t, TRICKLE, SAVPF, media));

    // the state of the stream was not changed by the failures
    testrun(0 == strcmp(TEST_UFRAG, stream->remote.user));
    testrun(1 == stream->remote.ssrc);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_session_update_candidates(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Session *session = get_session(&t);
    Stream *stream = session->streams;
    testrun(1 == ov_node_count(stream->pairs));
    testrun(!stream->remote.gathered);

    char media[2000] = {0};

    /* Invalid candidates are ignored, known ones are not added again, the
     * old name of the end of the candidates is known */

    snprintf(media, sizeof(media),
             CREDENTIALS SETUP SSRC "a=fingerprint:%s\r\n"
             "a=candidate:invalid\r\n"
             "a=candidate:1 1 UDP 2130706431 127.0.0.1 %u typ host\r\n"
             "a=candidate:2 1 UDP 2130706430 127.0.0.1 %u typ host\r\n"
             "a=end_of_candidates\r\n",
             test_fingerprint(), t.peer.port, t.peer.port + 1);

    testrun(update_with(&t, TRICKLE, SAVPF, media));
    testrun(2 == ov_node_count(stream->pairs));
    testrun(stream->remote.gathered);

    // ordered by priority
    Pair *first = stream->pairs;
    Pair *second = ov_node_next(first);
    testrun(first->priority >= second->priority);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stream_candidate_in(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Stream *stream = get_session(&t)->streams;
    testrun(1 == ov_node_count(stream->pairs));

    ov_ice_candidate c = {.port = 5000, .priority = 1000};
    strcpy((char *)c.addr, "127.0.0.1");

    ov_ice_proxy_generic other = {.magic_bytes =
                                      OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x4242};

    testrun(!ov_ice_proxy_stream_candidate_in(NULL, t.session, 0, &c));
    testrun(!ov_ice_proxy_stream_candidate_in(&other, t.session, 0, &c));
    testrun(!ov_ice_proxy_generic_stream_candidate_in(t.proxy, NULL, 0, &c));
    testrun(
        !ov_ice_proxy_generic_stream_candidate_in(t.proxy, t.session, 0, NULL));
    testrun(!ov_ice_proxy_generic_stream_candidate_in(t.proxy, "unknown", 0,
                                                      &c));
    testrun(
        !ov_ice_proxy_generic_stream_candidate_in(t.proxy, t.session, 1, &c));

    // a candidate without address
    ov_ice_candidate empty = {.port = 1};
    testrun(!ov_ice_proxy_generic_stream_candidate_in(t.proxy, t.session, 0,
                                                      &empty));

    testrun(ov_ice_proxy_generic_stream_candidate_in(t.proxy, t.session, 0, &c));
    testrun(2 == ov_node_count(stream->pairs));

    // known already
    testrun(ov_ice_proxy_generic_stream_candidate_in(t.proxy, t.session, 0, &c));
    testrun(2 == ov_node_count(stream->pairs));

    // end of candidates
    testrun(!ov_ice_proxy_stream_end_of_candidates_in(NULL, t.session, 0));
    testrun(!ov_ice_proxy_stream_end_of_candidates_in(&other, t.session, 0));
    testrun(!ov_ice_proxy_generic_stream_end_of_candidates_in(t.proxy, NULL, 0));
    testrun(!ov_ice_proxy_generic_stream_end_of_candidates_in(t.proxy,
                                                              "unknown", 0));
    testrun(!ov_ice_proxy_generic_stream_end_of_candidates_in(t.proxy,
                                                              t.session, 1));
    testrun(!stream->remote.gathered);
    testrun(ov_ice_proxy_generic_stream_end_of_candidates_in(t.proxy,
                                                             t.session, 0));
    testrun(stream->remote.gathered);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stream_send_invalid(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Stream *stream = get_session(&t)->streams;

    uint8_t rtp[100] = {0x80, 100};
    ov_ice_proxy_generic other = {.magic_bytes =
                                      OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x4242};

    testrun(-1 == ov_ice_proxy_stream_send(NULL, t.session, 0, rtp, 50));
    testrun(-1 == ov_ice_proxy_stream_send(&other, t.session, 0, rtp, 50));
    testrun(-1 == ov_ice_proxy_stream_send(t.proxy, NULL, 0, rtp, 50));
    testrun(-1 == ov_ice_proxy_stream_send(t.proxy, t.session, 0, NULL, 50));
    testrun(-1 == ov_ice_proxy_stream_send(t.proxy, t.session, 0, rtp, 0));

    // shorter than the RTP header, longer than a datagram
    testrun(-1 == ov_ice_proxy_stream_send(t.proxy, t.session, 0, rtp, 11));
    testrun(-1 == ov_ice_proxy_stream_send(t.proxy, t.session, 0, rtp,
                                           OV_UDP_PAYLOAD_OCTETS + 1));

    testrun(-1 == ov_ice_proxy_stream_send(t.proxy, "unknown", 0, rtp, 50));
    testrun(-1 == ov_ice_proxy_stream_send(t.proxy, t.session, 1, rtp, 50));

    // nothing selected yet
    testrun(!stream->selected);
    testrun(-1 == ov_ice_proxy_stream_send(t.proxy, t.session, 0, rtp, 50));

    // selected, without SRTP
    stream->selected = stream->pairs;
    testrun(-1 == ov_ice_proxy_stream_send(t.proxy, t.session, 0, rtp, 50));
    stream->selected = NULL;

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_pair_functions(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Session *session = get_session(&t);
    Stream *stream = session->streams;

    testrun(!pair_create(NULL));
    testrun(!pair_free(NULL));
    testrun(-1 == pair_send(NULL, (uint8_t *)"x", 1));
    testrun(-1 == pair_send(stream->pairs, NULL, 1));
    testrun(-1 == pair_send(stream->pairs, (uint8_t *)"x", 0));
    testrun(!pair_calculate_local_priority(NULL));
    testrun(!pair_calculate_priority(NULL));
    testrun(!get_pair_by_remote(NULL, &(ov_socket_data){0}));
    testrun(!get_pair_by_remote(stream, NULL));
    testrun(!get_pair_by_candidate(NULL, &(ov_ice_candidate){0}));
    testrun(!get_pair_by_candidate(stream, NULL));
    testrun(!register_pair(NULL));
    testrun(!unregister_pair(NULL));

    // the preferences of the candidate types, RFC 8445 5.1.2.2
    testrun(126 == type_preference(OV_ICE_HOST));
    testrun(110 == type_preference(OV_ICE_PEER_REFLEXIVE));
    testrun(100 == type_preference(OV_ICE_SERVER_REFLEXIVE));
    testrun(0 == type_preference(OV_ICE_RELAYED));
    testrun(0 == type_preference(OV_ICE_INVALID));

    Pair *pair = pair_create(stream);
    testrun(pair);
    testrun(pair->stream == stream);

    // a pair without stream or address is not registered
    Stream *s = pair->stream;
    pair->stream = NULL;
    testrun(!register_pair(pair));
    testrun(!unregister_pair(pair));
    pair->stream = s;
    testrun(!register_pair(pair));
    testrun(!unregister_pair(pair));

    // registered for its remote address
    pair->remote.socket = (ov_socket_data){.host = "127.0.0.1", .port = 7};
    testrun(register_pair(pair));
    testrun(register_pair(pair));
    testrun(stream == get_stream_by_remote(session->proxy,
                                           &pair->remote.socket));
    testrun(!get_stream_by_remote(NULL, &pair->remote.socket));
    testrun(!get_stream_by_remote(session->proxy, NULL));

    testrun(pair == get_pair_by_remote(stream, &pair->remote.socket));

    // priorities of RFC 8445 6.1.2.3: 2^32*MIN(G,D) + 2*MAX(G,D) + (G>D?1:0)
    pair->local.priority = 10;
    pair->remote.priority = 20;
    session->controlling = true;
    testrun(pair_calculate_priority(pair));
    testrun(((uint64_t)1 << 32) * 10 + 2 * 20 + 0 == pair->priority);
    session->controlling = false;
    testrun(pair_calculate_priority(pair));
    testrun(((uint64_t)1 << 32) * 10 + 2 * 20 + 1 == pair->priority);

    pair->local.type = OV_ICE_HOST;
    testrun(pair_calculate_local_priority(pair));
    testrun((uint64_t)((1 << 24) * 126 + (1 << 8) * 65535 + 255) ==
            pair->local.priority);

    // the address registered for another stream is left alone
    ov_dict_set(session->proxy->remote, ov_string_dup("127.0.0.1:7"),
                session, NULL);
    testrun(unregister_pair(pair));
    testrun((void *)session ==
            get_stream_by_remote(session->proxy, &pair->remote.socket));
    ov_dict_del(session->proxy->remote, "127.0.0.1:7");

    // pairs up to the maximum
    while (ov_node_count(stream->pairs) < OV_ICE_PROXY_PAIRS_MAX) {
        testrun(pair_create(stream));
    }
    testrun(!pair_create(stream));
    testrun(!stream_add_peer_reflexive_pair(
        stream, &(ov_socket_data){.host = "127.0.0.1", .port = 9}, 1));
    testrun(!stream_add_peer_reflexive_pair(NULL, &pair->remote.socket, 1));
    testrun(!stream_add_peer_reflexive_pair(stream, NULL, 1));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A pair made for a Binding request of host, with an association, not done,
 * our cookie returned to it */
static Pair *cookie_pair(Stream *stream, SSL_CTX *ctx, const char *host,
                         uint16_t port, uint64_t created) {

    Pair *pair = pair_create(stream);
    if (!pair)
        return NULL;

    pair->remote.socket = (ov_socket_data){.port = port};
    snprintf(pair->remote.socket.host, sizeof(pair->remote.socket.host), "%s",
             host);
    pair->local.type = OV_ICE_PEER_REFLEXIVE;
    pair->created = created;

    pair->dtls.type = OV_ICE_PROXY_GENERIC_DTLS_PASSIVE;
    pair->dtls.ssl = SSL_new(ctx);

    if (!pair->dtls.ssl || !ov_dtls_cookie_mark_returned(pair->dtls.ssl))
        return NULL;

    return pair;
}

/*----------------------------------------------------------------------------*/

int test_cookie_protection_bounded(void) {

    /* Whoever receives at many addresses (ports of its host, or hosts)
     * returns our cookie at each one, and starts each association again at
     * its deadline: each pair was kept, the stream was full of them. A
     * returned cookie protects a pair once; in the order the pairs were
     * made, COOKIE_PROTECTED_PER_HOST_MAX of a host and COOKIE_PROTECTED_MAX
     * in all keep it. */

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Stream *stream = get_session(&t)->streams;
    testrun(stream);

    SSL_CTX *ctx = SSL_CTX_new(DTLS_server_method());
    testrun(ctx);

    testrun(2 == COOKIE_PROTECTED_PER_HOST_MAX);
    testrun(4 == COOKIE_PROTECTED_MAX);

    // made in another order than they are listed
    Pair *a3 = cookie_pair(stream, ctx, "192.0.2.1", 3, 103);
    Pair *a1 = cookie_pair(stream, ctx, "192.0.2.1", 1, 101);
    Pair *a2 = cookie_pair(stream, ctx, "192.0.2.1", 2, 102);
    Pair *d1 = cookie_pair(stream, ctx, "192.0.2.4", 6, 106);
    Pair *b1 = cookie_pair(stream, ctx, "192.0.2.2", 4, 104);
    Pair *c1 = cookie_pair(stream, ctx, "192.0.2.3", 5, 105);
    testrun(a1 && a2 && a3 && b1 && c1 && d1);

    // per host: limit - 1, limit, limit + 1
    testrun(!pair_may_make_room(a1));
    testrun(!pair_may_make_room(a2));
    testrun(pair_may_make_room(a3));

    // per stream: the ones beyond the bound of their host do not count
    testrun(!pair_may_make_room(b1));
    testrun(!pair_may_make_room(c1));
    testrun(pair_may_make_room(d1));

    // an answered one is kept, and takes no room of the ones of a cookie
    a1->success_count = 1;
    testrun(!pair_may_make_room(a1));
    testrun(!pair_may_make_room(a3));
    testrun(pair_may_make_room(d1));
    a1->success_count = 0;

    /* Once: an association of a2, not done, is dropped (its deadline, or
     * a ClientHello again), the next one with the cookie returned does not
     * protect it */

    testrun(!a2->dtls.cookie_protection_spent);
    dtls_drop(a2);
    testrun(a2->dtls.cookie_protection_spent);
    testrun(pair_may_make_room(a2));

    a2->dtls.type = OV_ICE_PROXY_GENERIC_DTLS_PASSIVE;
    a2->dtls.ssl = SSL_new(ctx);
    testrun(a2->dtls.ssl);
    testrun(ov_dtls_cookie_mark_returned(a2->dtls.ssl));
    testrun(pair_may_make_room(a2));

    // the place it held goes to the next one of the host
    testrun(!pair_may_make_room(a3));

    // done, it is of the peer
    a2->dtls.handshaked = true;
    testrun(!pair_may_make_room(a2));
    a2->dtls.handshaked = false;

    // an association of an answered pair is not spent when dropped
    testrun(!b1->dtls.cookie_protection_spent);
    b1->success_count = 1;
    dtls_drop(b1);
    testrun(!b1->dtls.cookie_protection_spent);
    b1->success_count = 0;

    // without the cookie returned an association protects nothing
    Pair *blind = pair_create(stream);
    testrun(blind);
    blind->local.type = OV_ICE_PEER_REFLEXIVE;
    blind->dtls.type = OV_ICE_PROXY_GENERIC_DTLS_PASSIVE;
    blind->dtls.ssl = SSL_new(ctx);
    testrun(blind->dtls.ssl);
    testrun(pair_may_make_room(blind));

    SSL_CTX_free(ctx);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stream_order_prune(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Session *session = get_session(&t);
    Stream *stream = session->streams;

    testrun(!stream_order(NULL));
    testrun(!stream_prune(NULL));

    // three more pairs, two of them for the same address
    ov_socket_data a = {.host = "127.0.0.1", .port = 1001};
    ov_socket_data b = {.host = "127.0.0.1", .port = 1002};

    Pair *p1 = pair_create(stream);
    Pair *p2 = pair_create(stream);
    Pair *p3 = pair_create(stream);
    testrun(p1 && p2 && p3);

    p1->remote.socket = a;
    p2->remote.socket = b;
    p3->remote.socket = a;
    p1->priority = 1;
    p2->priority = UINT64_MAX;
    p3->priority = 100;

    testrun(stream_order(stream));

    Pair *pair = stream->pairs;
    uint64_t last = UINT64_MAX;
    while (pair) {
        testrun(pair->priority <= last);
        last = pair->priority;
        pair = ov_node_next(pair);
    }
    testrun(p2 == stream->pairs);

    // the redundant pair of lower priority is dropped, a selected one kept
    size_t count = ov_node_count(stream->pairs);
    stream->selected = p2;
    testrun(stream_prune(stream));
    testrun(count - 1 == ov_node_count(stream->pairs));
    testrun(p3 == get_pair_by_remote(stream, &a));

    // pairs in progress are not pruned
    Pair *p4 = pair_create(stream);
    p4->remote.socket = b;
    p4->state = OV_ICE_PAIR_PROGRESS;
    p2->state = OV_ICE_PAIR_PROGRESS;
    count = ov_node_count(stream->pairs);
    testrun(stream_prune(stream));
    testrun(count == ov_node_count(stream->pairs));
    stream->selected = NULL;

    // peer reflexive pairs succeeded already
    Pair *prflx = stream_add_peer_reflexive_pair(
        stream, &(ov_socket_data){.host = "127.0.0.1", .port = 2000}, 5);
    testrun(prflx);
    testrun(OV_ICE_PAIR_SUCCESS == prflx->state);
    testrun(OV_ICE_PEER_REFLEXIVE == prflx->local.type);

    // the role changes, the priorities of the pairs with it
    bool controlling = session->controlling;
    testrun(!session_change_role(NULL, 0));
    testrun(session_change_role(session, 0));
    testrun(controlling != session->controlling);

    testrun(!change_tie_breaker(NULL, 0, 1));
    testrun(!change_tie_breaker(session, 5, 5));
    session->tiebreaker = 7;
    testrun(change_tie_breaker(session, 7, 8));
    testrun(8 == session->tiebreaker);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_get_stream_by_ufrag_invalid(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    ov_ice_proxy *proxy = as_ice_proxy(t.proxy);
    Stream *stream = get_session(&t)->streams;

    testrun(!get_stream_by_ufrag(NULL, stream->uuid, strlen(stream->uuid)));
    testrun(!get_stream_by_ufrag(proxy, NULL, 4));
    testrun(!get_stream_by_ufrag(proxy, stream->uuid, 0));
    testrun(!get_stream_by_ufrag(proxy, stream->uuid, OV_ICE_UFRAG_MAX));
    testrun(stream ==
            get_stream_by_ufrag(proxy, stream->uuid, strlen(stream->uuid)));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_state_changes(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Session *session = get_session(&t);
    Stream *stream = session->streams;

    // invalid input is ignored
    stream_state_change(NULL);
    session_state_change(NULL);
    testrun(!session_report_state(0, NULL));

    // a session without streams does not change
    Stream *streams = session->streams;
    session->streams = NULL;
    session_state_change(session);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);
    session->streams = streams;

    // running
    stream_state_change(stream);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);

    // all protocols completed
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
    stream->state_protocol.dtls = OV_ICE_PROXY_GENERIC_COMPLETED;
    stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_COMPLETED;
    stream_state_change(stream);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);

    // reported once, from the loop
    testrun(OV_TIMER_INVALID != session->timer.report);
    uint32_t timer = session->timer.report;
    stream_state_change(stream);
    testrun(timer == session->timer.report);

    testrun(0 == events.completed);
    run(t.loop, 10000);
    testrun(1 == events.completed);
    testrun(OV_TIMER_INVALID == session->timer.report);

    // the same state is not reported again
    testrun(session_report_state(0, session));
    testrun(1 == events.completed);

    // one failed protocol fails the stream and the session
    stream->state_protocol.dtls = OV_ICE_PROXY_GENERIC_FAILED;
    stream_state_change(stream);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == session->state);
    run(t.loop, 10000);
    testrun(1 == events.failed);

    // reported directly, without callback
    session->state = OV_ICE_PROXY_GENERIC_COMPLETED;
    ov_ice_proxy *proxy = as_ice_proxy(t.proxy);
    proxy->public.config.callbacks.session.state = NULL;
    testrun(session_report_state(0, session));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->reported);
    testrun(1 == events.completed);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_rtp_ignored(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    ov_ice_proxy *proxy = as_ice_proxy(t.proxy);
    Session *session = get_session(&t);
    Stream *stream = session->streams;

    uint8_t rtp[200] = {0x80, 100};
    ov_socket_data remote = {.host = "127.0.0.1", .port = t.peer.port};

    testrun(!io_external_rtp(NULL, rtp, 100, &remote));
    testrun(!io_external_rtp(proxy, NULL, 100, &remote));
    testrun(!io_external_rtp(proxy, rtp, 0, &remote));
    testrun(!io_external_rtp(proxy, rtp, 100, NULL));

    // ignored: too short, RTCP, unknown remote
    events.io_count = 0;
    testrun(io_external_rtp(proxy, rtp, 11, &remote));
    rtp[1] = 200;
    testrun(io_external_rtp(proxy, rtp, 100, &remote));
    rtp[1] = 100;
    testrun(io_external_rtp(proxy, rtp, 100, &remote));

    // a registered remote, before SRTP
    Pair *pair = stream->pairs;
    pair->remote.socket = remote;
    testrun(register_pair(pair));
    testrun(io_external_rtp(proxy, rtp, 100, &remote));

    // with SRTP, of another SSRC
    stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_COMPLETED;
    stream->remote.ssrc = TEST_SSRC;
    stream->remote.ssrc_known = true;
    testrun(io_external_rtp(proxy, rtp, 100, &remote));

    // of the SSRC, not protected
    uint32_t ssrc = htonl(TEST_SSRC);
    memcpy(rtp + 8, &ssrc, 4);
    testrun(io_external_rtp(proxy, rtp, 100, &remote));

    // without SRTP session
    srtp_t in = session->srtp.in;
    session->srtp.in = NULL;
    testrun(!io_external_rtp(proxy, rtp, 100, &remote));
    session->srtp.in = in;

    stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_INIT;
    testrun(0 == events.io_count);

    // the IO of the socket
    testrun(!io_external(proxy->socket, OV_EVENT_IO_IN, NULL));
    testrun(io_external(proxy->socket, OV_EVENT_IO_CLOSE, proxy));
    testrun(io_external(proxy->socket, OV_EVENT_IO_ERR, proxy));

    // nothing to read (EAGAIN): not an error, the socket stays in use
    uint8_t probe[10] = {0};
    testrun(io_external(proxy->socket, OV_EVENT_IO_IN, proxy));
    testrun(-1 == recv(proxy->socket, probe, sizeof(probe), MSG_DONTWAIT));
    testrun((EAGAIN == errno) || (EWOULDBLOCK == errno));

    // neither STUN, DTLS, nor RTP: ignored
    uint8_t other[20] = {70};
    peer_send(&t.peer, other, sizeof(other));
    run(t.loop, 10000);
    other[0] = 200;
    peer_send(&t.peer, other, sizeof(other));
    run(t.loop, 10000);
    testrun(0 == events.io_count);
    testrun(-1 == recv(t.peer.socket, probe, sizeof(probe), MSG_DONTWAIT));

    // larger than the buffer (a STUN message): read and dropped
    uint8_t big[OV_UDP_PAYLOAD_OCTETS + SRTP_MAX_TRAILER_LEN + 100] = {0};
    peer_send(&t.peer, big, sizeof(big));
    run(t.loop, 10000);

    // consumed by the loop, nothing left: again EAGAIN, handled
    testrun(io_external(proxy->socket, OV_EVENT_IO_IN, proxy));
    testrun(-1 == recv(proxy->socket, probe, sizeof(probe), MSG_DONTWAIT));
    testrun((EAGAIN == errno) || (EWOULDBLOCK == errno));

    // not processed as STUN: no response to the peer, nothing forwarded
    testrun(0 == events.io_count);
    testrun(-1 == recv(t.peer.socket, probe, sizeof(probe), MSG_DONTWAIT));
    testrun((EAGAIN == errno) || (EWOULDBLOCK == errno));
    testrun(0 == events.drops);

    setup_clear(&t);
    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

typedef struct {

    const char *user;
    const char *pass;     // MESSAGE-INTEGRITY if set
    bool priority;
    int role;             // 0 none, 1 controlling, 2 controlled, 3 both
    uint64_t tiebreaker;
    bool use_candidate;
    bool fingerprint;

} Request;

static size_t build_request(uint8_t *out, size_t size, Request r) {

    uint8_t tid[13] = {0};
    ov_stun_frame_generate_transaction_id(tid);
    memset(out, 0, size);
    ov_stun_frame_set_request(out, size);
    ov_stun_frame_set_method(out, size, STUN_BINDING);
    ov_stun_frame_set_magic_cookie(out, size);
    ov_stun_frame_set_transaction_id(out, size, tid);

    uint8_t *p = out + 20;

    if (r.role & 1)
        ov_stun_ice_controlling_encode(p, size - (p - out), &p, r.tiebreaker);
    if (r.role & 2)
        ov_stun_ice_controlled_encode(p, size - (p - out), &p, r.tiebreaker);
    if (r.use_candidate)
        ov_stun_ice_use_candidate_encode(p, size - (p - out), &p);
    if (r.priority)
        ov_stun_ice_priority_encode(p, size - (p - out), &p, 1000);
    if (r.user)
        ov_stun_username_encode(p, size - (p - out), &p, (uint8_t *)r.user,
                                strlen(r.user));

    ov_stun_frame_set_length(out, size, (p - out) - 20);

    if (r.pass)
        ov_stun_add_message_integrity(out, size, p, &p, (uint8_t *)r.pass,
                                      strlen(r.pass));
    if (r.fingerprint)
        ov_stun_add_fingerprint(out, size, p, &p);

    return p - out;
}

/*----------------------------------------------------------------------------*/

/* The answer of the proxy to a request of the peer: 0 for success, the error
 * code for errors, -1 without answer. Requests of the proxy are answered. */
static int peer_answer(Peer *peer, ov_event_loop *loop) {

    uint8_t in[OV_UDP_PAYLOAD_OCTETS];
    uint8_t out[512];

    for (int i = 0; i < 5; i++) {

        run(loop, 5000);

        struct sockaddr_storage from = {0};
        socklen_t len = sizeof(from);

        ssize_t n = 0;
        while ((n = recvfrom(peer->socket, in, sizeof(in), 0,
                             (struct sockaddr *)&from, &len)) > 0) {

            len = sizeof(from);

            if (in[0] > 3)
                continue;

            if (ov_stun_frame_class_is_request(in, n)) {
                peer->requests++;
                size_t r = stun_response(in, out, sizeof(out), &from, TEST_PASS);
                peer_send(peer, out, r);
                continue;
            }

            if (ov_stun_frame_class_is_success_response(in, n))
                return 0;

            if (!ov_stun_frame_class_is_error_response(in, n))
                continue;

            uint8_t *attr[20] = {0};
            ov_stun_frame_slice(in, n, attr, 20);
            uint8_t *code =
                ov_stun_attributes_get_type(attr, 20, STUN_ERROR_CODE);
            if (!code)
                return 1;

            return ov_stun_error_code_decode_code(code, n - (code - in));
        }
    }

    return -1;
}

/*----------------------------------------------------------------------------*/

static int send_request(Setup *t, Request r) {

    uint8_t buffer[1000];
    size_t n = build_request(buffer, sizeof(buffer), r);

    // the peer sends more than one source gets answered: each is here
    ov_ice_proxy *proxy = as_ice_proxy(t->proxy);
    memset(proxy->stun_unauth_source.slot, 0,
           sizeof(proxy->stun_unauth_source.slot));

    peer_send(&t->peer, buffer, n);
    return peer_answer(&t->peer, t->loop);
}

/*----------------------------------------------------------------------------*/

int test_stun_request_errors(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Session *session = get_session(&t);
    char user[600] = {0};
    snprintf(user, sizeof(user), "%s:%s", t.peer.ufrag, TEST_UFRAG);

    Request valid = {.user = user,
                     .pass = t.peer.pass,
                     .priority = true,
                     .role = 2,
                     .tiebreaker = 1,
                     .fingerprint = true};

    testrun(0 == send_request(&t, valid));

    // without PRIORITY: ignored by default (plain STUN disabled)
    Request r = valid;
    r.priority = false;
    testrun(-1 == send_request(&t, r));

    // when allow_plain_stun is enabled, plain STUN succeeds
    as_ice_proxy(t.proxy)->public.config.config.limits.allow_plain_stun = true;
    testrun(0 == send_request(&t, r));
    as_ice_proxy(t.proxy)->public.config.config.limits.allow_plain_stun = false;

    // no USERNAME, no MESSAGE-INTEGRITY, no FINGERPRINT
    r = valid;
    r.user = NULL;
    testrun(400 == send_request(&t, r));

    r = valid;
    r.pass = NULL;
    testrun(400 == send_request(&t, r));

    r = valid;
    r.fingerprint = false;
    testrun(400 == send_request(&t, r));

    // no role, both roles
    r = valid;
    r.role = 0;
    testrun(400 == send_request(&t, r));

    r = valid;
    r.role = 3;
    testrun(400 == send_request(&t, r));

    // USERNAME without colon, without ufrag, of no stream
    r = valid;
    r.user = "nocolon";
    testrun(401 == send_request(&t, r));

    r = valid;
    r.user = ":" TEST_UFRAG;
    testrun(400 == send_request(&t, r));

    r = valid;
    r.user = "unknown:" TEST_UFRAG;
    testrun(401 == send_request(&t, r));

    // the password of another stream
    r = valid;
    r.pass = TEST_PASS;
    testrun(401 == send_request(&t, r));

    // role conflicts (RFC 8445 7.3.1.1), the proxy is controlling
    testrun(session->controlling);
    session->tiebreaker = 1000;

    r = valid;
    r.role = 1;
    r.tiebreaker = 10;
    testrun(487 == send_request(&t, r));
    testrun(session->controlling);

    // a peer with the larger tiebreaker is controlling
    r.tiebreaker = 10000;
    testrun(0 == send_request(&t, r));
    testrun(!session->controlling);

    r.role = 2;
    r.tiebreaker = 1000000;
    testrun(487 == send_request(&t, r));
    testrun(!session->controlling);

    r.tiebreaker = 10;
    testrun(0 == send_request(&t, r));
    testrun(session->controlling);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stun_request_nominate(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Session *session = get_session(&t);
    Stream *stream = session->streams;
    char user[600] = {0};
    snprintf(user, sizeof(user), "%s:%s", t.peer.ufrag, TEST_UFRAG);

    // the peer is controlling
    session->tiebreaker = 1;
    Request r = {.user = user,
                 .pass = t.peer.pass,
                 .priority = true,
                 .role = 1,
                 .tiebreaker = 1000,
                 .use_candidate = true,
                 .fingerprint = true};

    testrun(0 == send_request(&t, r));
    testrun(!session->controlling);

    Pair *pair = get_pair_by_remote(
        stream, &(ov_socket_data){.host = "127.0.0.1", .port = t.peer.port});
    testrun(pair);
    testrun(pair->nominated);

    // nominated, but selected once a check of the pair succeeded
    testrun(!stream->selected);

    // the peer answers the checks of the proxy
    for (int i = 0; i < 10; i++) {
        run(t.loop, 10000);
        peer_io(&t.peer, TEST_PASS);
        if (stream->selected)
            break;
    }

    testrun(stream->selected == pair);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun);

    // another request of the peer for the pair selected
    testrun(0 == send_request(&t, r));
    testrun(stream->selected == pair);

    // a request from an address without candidate: peer reflexive
    uint16_t port = 0;
    int s = udp_socket(&port);
    uint8_t buffer[1000];
    size_t n = build_request(buffer, sizeof(buffer), r);
    sendto(s, buffer, n, 0, (struct sockaddr *)&t.peer.proxy,
           sizeof(t.peer.proxy));
    run(t.loop, 10000);

    Pair *prflx = get_pair_by_remote(
        stream, &(ov_socket_data){.host = "127.0.0.1", .port = port});
    testrun(prflx);
    testrun(OV_ICE_PEER_REFLEXIVE == prflx->local.type);
    close(s);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A response of the peer to the last check of the proxy */
static size_t build_response(const uint8_t *request, uint8_t *out, size_t size,
                             const char *pass, bool fingerprint, bool xmap,
                             bool error, const struct sockaddr_storage *sa) {

    memset(out, 0, size);
    memcpy(out, request, 20);

    if (error) {
        ov_stun_frame_set_error_response(out, size);
    } else {
        ov_stun_frame_set_success_response(out, size);
    }

    uint8_t *p = out + 20;

    if (error)
        ov_stun_error_code_set_bad_request(p, size - 20, &p);

    if (xmap)
        ov_stun_xor_mapped_address_encode(p, size - (p - out), out, &p, sa);

    ov_stun_frame_set_length(out, size, (p - out) - 20);

    if (pass)
        ov_stun_add_message_integrity(out, size, p, &p, (uint8_t *)pass,
                                      strlen(pass));
    if (fingerprint)
        ov_stun_add_fingerprint(out, size, p, &p);

    return p - out;
}

/*----------------------------------------------------------------------------*/

/* A request of the proxy to the peer, as received */
static size_t proxy_request(Setup *t, Pair *pair, uint8_t *out, size_t size) {

    ov_ice_proxy *proxy = as_ice_proxy(t->proxy);

    // drain whatever was sent before
    uint8_t in[OV_UDP_PAYLOAD_OCTETS];
    while (recv(t->peer.socket, in, sizeof(in), 0) > 0)
        ;

    if (!send_stun_binding_request(proxy, pair))
        return 0;

    struct pollfd pfd = {.fd = t->peer.socket, .events = POLLIN};
    for (int i = 0; i < 10; i++) {
        if (1 != poll(&pfd, 1, 50))
            break;
        ssize_t n = recv(t->peer.socket, out, size, 0);
        if ((n > 0) && ov_stun_frame_class_is_request(out, n))
            return n;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

int test_stun_responses(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    ov_ice_proxy *proxy = as_ice_proxy(t.proxy);
    Session *session = get_session(&t);
    Stream *stream = session->streams;
    Pair *pair = stream->pairs;
    testrun(pair);

    // stop the checks of the proxy, the test sends them
    ov_event_loop_timer_unset(t.loop, session->timer.connectivity, NULL);
    session->timer.connectivity = OV_TIMER_INVALID;

    ov_socket_data remote = {.host = "127.0.0.1", .port = t.peer.port};
    ov_socket_fill_sockaddr_storage(&remote.sa, AF_INET, remote.host,
                                    remote.port);

    ov_socket_data other = {.host = "127.0.0.1", .port = t.peer.port + 1};
    ov_socket_fill_sockaddr_storage(&other.sa, AF_INET, other.host,
                                    other.port);

    uint8_t request[1000] = {0};
    uint8_t response[1000] = {0};

    size_t n = proxy_request(&t, pair, request, sizeof(request));
    testrun(n > 0);
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(1 == ov_dict_count(proxy->transactions));

    // invalid input
    testrun(!io_external_stun(NULL, request, n, &remote));
    testrun(!io_external_stun(proxy, NULL, n, &remote));
    testrun(!io_external_stun(proxy, request, 0, &remote));
    testrun(!io_external_stun(proxy, request, n, NULL));

    // not STUN, no magic cookie, a wrong fingerprint
    uint8_t junk[40] = {0};
    testrun(io_external_stun(proxy, junk, sizeof(junk), &remote));

    size_t m = build_response(request, response, sizeof(response), TEST_PASS,
                              true, true, false, &remote.sa);
    response[4] ^= 0xff;
    testrun(io_external_stun(proxy, response, m, &remote));
    response[4] ^= 0xff;
    response[m - 1] ^= 0xff;
    testrun(io_external_stun(proxy, response, m, &remote));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    // other methods, indications
    m = build_response(request, response, sizeof(response), TEST_PASS, true,
                       true, false, &remote.sa);
    ov_stun_frame_set_method(response, m, 0x003);
    testrun(io_external_stun(proxy, response, m, &remote));
    ov_stun_frame_set_method(response, m, STUN_BINDING);
    ov_stun_frame_set_indication(response, m);
    testrun(io_external_stun(proxy, response, m, &remote));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    // responses which are ignored
    m = build_response(request, response, sizeof(response), TEST_PASS, false,
                       true, false, &remote.sa);
    testrun(io_external_stun(proxy, response, m, &remote));

    m = build_response(request, response, sizeof(response), "wrong password",
                       true, true, false, &remote.sa);
    testrun(io_external_stun(proxy, response, m, &remote));

    m = build_response(request, response, sizeof(response), TEST_PASS, true,
                       true, false, &remote.sa);
    testrun(io_external_stun(proxy, response, m, &other));

    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(1 == ov_dict_count(proxy->transactions));

    // without XOR-MAPPED-ADDRESS: the transaction is used up
    m = build_response(request, response, sizeof(response), TEST_PASS, true,
                       false, false, &remote.sa);
    testrun(io_external_stun(proxy, response, m, &remote));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);
    testrun(0 == ov_dict_count(proxy->transactions));

    // an unknown transaction
    m = build_response(request, response, sizeof(response), TEST_PASS, true,
                       true, false, &remote.sa);
    testrun(io_external_stun(proxy, response, m, &remote));
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    // a valid response
    n = proxy_request(&t, pair, request, sizeof(request));
    testrun(n > 0);
    m = build_response(request, response, sizeof(response), TEST_PASS, true,
                       true, false, &remote.sa);
    testrun(io_external_stun(proxy, response, m, &remote));
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);
    testrun(1 == pair->success_count);
    testrun(stream == get_stream_by_remote(proxy, &remote));
    testrun(0 != ov_list_get_pos(stream->valid, pair));

    // errors which are ignored
    n = proxy_request(&t, pair, request, sizeof(request));
    testrun(n > 0);

    m = build_response(request, response, sizeof(response), TEST_PASS, true,
                       false, true, &remote.sa);
    testrun(io_external_stun(proxy, response, m, &other));
    m = build_response(request, response, sizeof(response), NULL, true, false,
                       true, &remote.sa);
    testrun(io_external_stun(proxy, response, m, &remote));
    m = build_response(request, response, sizeof(response), "wrong password",
                       true, false, true, &remote.sa);
    testrun(io_external_stun(proxy, response, m, &remote));
    testrun(OV_ICE_PAIR_SUCCESS == pair->state);

    // an authenticated error of the address checked fails the pair
    m = build_response(request, response, sizeof(response), TEST_PASS, true,
                       false, true, &remote.sa);
    testrun(io_external_stun(proxy, response, m, &remote));
    testrun(OV_ICE_PAIR_FAILED == pair->state);

    // again: the transaction is gone
    testrun(io_external_stun(proxy, response, m, &remote));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stun_transactions(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    ov_ice_proxy *proxy = as_ice_proxy(t.proxy);
    Session *session = get_session(&t);
    Pair *pair = session->streams->pairs;

    ov_event_loop_timer_unset(t.loop, session->timer.connectivity, NULL);
    session->timer.connectivity = OV_TIMER_INVALID;

    testrun(!transaction_free(NULL));
    testrun(!transactions_drop_pair(NULL, pair));
    testrun(!transactions_drop_pair(proxy, NULL));
    testrun(!invalidate_transactions(0, NULL));
    testrun(!send_stun_binding_request(NULL, pair));
    testrun(!send_stun_binding_request(proxy, NULL));

    // each check is a transaction of its own
    testrun(0 == ov_dict_count(proxy->transactions));
    testrun(send_stun_binding_request(proxy, pair));
    testrun(send_stun_binding_request(proxy, pair));
    testrun(2 == ov_dict_count(proxy->transactions));
    char tx_hex[25] = {0};
    for (size_t hi = 0; hi < 12; hi++) {
        snprintf(tx_hex + hi * 2, 3, "%02x",
                 (unsigned char)pair->transaction_id[hi]);
    }
    Transaction *transaction = ov_dict_get(proxy->transactions, tx_hex);
    testrun(transaction);
    testrun(pair == transaction->pair);
    testrun(OV_ICE_PAIR_PROGRESS == pair->state);

    // not expired
    testrun(invalidate_transactions(0, proxy));
    testrun(2 == ov_dict_count(proxy->transactions));
    testrun(OV_TIMER_INVALID != proxy->timer.transactions_invalidate);

    // expired
    proxy->public.config.config.limits.transaction_lifetime_usecs = 0;
    testrun(invalidate_transactions(0, proxy));
    testrun(0 == ov_dict_count(proxy->transactions));

    // all transactions of the pair are dropped with it
    testrun(send_stun_binding_request(proxy, pair));
    testrun(send_stun_binding_request(proxy, pair));
    Pair *other = pair_create(session->streams);
    other->remote.socket = pair->remote.socket;
    testrun(send_stun_binding_request(proxy, other));
    testrun(3 == ov_dict_count(proxy->transactions));
    testrun(transactions_drop_pair(proxy, pair));
    testrun(1 == ov_dict_count(proxy->transactions));

    // not sent is like lost: the timeout of the pair decides
    other->remote.socket = (ov_socket_data){.host = "not an address", .port = 1};
    testrun(send_stun_binding_request(proxy, other));
    testrun(OV_ICE_PAIR_PROGRESS == other->state);
    testrun(1 == ov_dict_count(proxy->transactions));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stun_states(void) {

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Session *session = get_session(&t);
    Stream *stream = session->streams;
    Pair *pair = stream->pairs;

    ov_event_loop_timer_unset(t.loop, session->timer.connectivity, NULL);
    session->timer.connectivity = OV_TIMER_INVALID;

    testrun(!stream_update_stun(NULL));
    testrun(!session_unfreeze(NULL));
    testrun(!session_checklists_run(NULL));
    testrun(!session_update_stun(NULL));

    // the checklists of a session
    session->state = OV_ICE_PROXY_GENERIC_ERROR;
    testrun(!session_checklists_run(session));
    session->state = OV_ICE_PROXY_GENERIC_COMPLETED;
    testrun(session_checklists_run(session));
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    session->state = OV_ICE_PROXY_GENERIC_RUNNING;

    Stream *streams = session->streams;
    session->streams = NULL;
    testrun(session_unfreeze(session));
    testrun(session_checklists_run(session));
    session->streams = streams;

    // frozen pairs are unfrozen
    pair->state = OV_ICE_PAIR_FROZEN;
    testrun(session_unfreeze(session));
    testrun(OV_ICE_PAIR_WAITING == pair->state);

    // the controlling proxy nominates the valid pair of the most successes
    testrun(session->controlling);
    pair->state = OV_ICE_PAIR_SUCCESS;
    pair->success_count = 3;
    testrun(ov_list_push(stream->valid, pair));

    Pair *low = pair_create(stream);
    low->remote.socket = (ov_socket_data){.host = "127.0.0.1", .port = 1};
    low->state = OV_ICE_PAIR_SUCCESS;
    low->success_count = 5;
    low->priority = 0;
    pair->priority = 100;
    testrun(ov_list_push(stream->valid, low));

    testrun(stream_update_stun(stream));
    testrun(pair->nominated);
    testrun(!low->nominated);
    testrun(OV_TIMER_INVALID != stream->timer.nominate);

    // a nominated pair: the others stay, it may never answer
    Pair *waiting = pair_create(stream);
    waiting->state = OV_ICE_PAIR_WAITING;
    size_t count = ov_node_count(stream->pairs);
    testrun(stream_update_stun(stream));
    testrun(count == ov_node_count(stream->pairs));

    // the nomination is sent from the loop
    int requests = t.peer.requests;
    run(t.loop, 60000);
    peer_io(&t.peer, NULL);
    testrun(t.peer.requests > requests);
    testrun(t.peer.nominations > 0);

    // completed STUN stops connectivity checks, but keeps session RUNNING and
    // session_timeout armed until DTLS and SRTP also complete
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
    testrun(stream_update_stun(stream));
    testrun(session_update_stun(session));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED != session->state);
    testrun(OV_TIMER_INVALID == session->timer.connectivity);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);

    // once DTLS and SRTP also complete, session becomes COMPLETED and disarms timeout
    stream->state_protocol.dtls = OV_ICE_PROXY_GENERIC_COMPLETED;
    stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_COMPLETED;
    stream_state_change(stream);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);
    testrun(OV_TIMER_INVALID == session->timer.session_timeout);

    setup_clear(&t);

    // all pairs failed after the end of the candidates
    testrun(setup_session(&t, NULL, "active", true));
    session = get_session(&t);
    stream = session->streams;
    stream->pairs->state = OV_ICE_PAIR_FAILED;
    testrun(stream_update_stun(stream));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.stun);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state);
    testrun(session_update_stun(session));

    setup_clear(&t);
    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      Limit of the sessions, sessions without timer, addresses of other
 *      streams, destination of a pair
 *
 *      ------------------------------------------------------------------------
 */

int test_session_limit(void) {

    /* The sessions of a proxy are limited to 4096
     * (OV_ICE_PROXY_MULTIPLEXING_SESSIONS_MAX) */

    memset(&events, 0, sizeof(events));

    /* Each session holds a timer, and the timers of a loop are limited to
     * the soft limit of open files (ov_event_loop_config_adapt_to_runtime):
     * with the 1024 files which are common on Linux the loop refuses the
     * timer of session 1025 or so. The soft limit is raised for this test,
     * and set back at its end. */

    const rlim_t timers = 5000;

    struct rlimit files = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &files));

    struct rlimit raised = files;
    bool limit_raised = false;

    if ((RLIM_INFINITY != files.rlim_cur) && (files.rlim_cur < timers)) {

        if ((RLIM_INFINITY != files.rlim_max) && (files.rlim_max < timers)) {

            /* nothing this test may do about the hard limit */
            fprintf(stderr,
                    "test_session_limit skipped: hard limit of open files "
                    "%llu is below the %llu timers required\n",
                    (unsigned long long)files.rlim_max,
                    (unsigned long long)timers);
            return testrun_log_success();
        }

        raised.rlim_cur = timers;
        testrun(0 == setrlimit(RLIMIT_NOFILE, &raised));
        limit_raised = true;
    }

    ov_event_loop_config loop_config = ov_event_loop_config_default();
    loop_config.max.timers = (uint32_t)timers;

    ov_event_loop *loop = ov_event_loop_default(loop_config);

    if (limit_raised)
        testrun(0 == setrlimit(RLIMIT_NOFILE, &files));

    testrun(loop);

    ov_ice_proxy_generic *generic =
        ov_ice_proxy_multiplexing_create(test_config(loop));
    ov_ice_proxy *proxy = as_ice_proxy(generic);
    testrun(proxy);

    testrun(!session_create(NULL));

    testrun(4096 == OV_ICE_PROXY_MULTIPLEXING_SESSIONS_MAX);

    Session *session = NULL;
    char first[100] = {0};

    for (int i = 0; i < 4096; i++) {

        session = session_create(proxy);
        testrun(session);

        if (0 == i)
            snprintf(first, sizeof(first), "%s", session->uuid);
    }

    testrun(4096 == ov_dict_count(proxy->sessions));
    testrun(session == ov_dict_get(proxy->sessions, session->uuid));
    testrun(0 == events.drops);

    // one more is refused, nothing is dropped for it
    testrun(!session_create(proxy));
    testrun(4096 == ov_dict_count(proxy->sessions));
    testrun(0 == events.drops);

    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(sdp);
    testrun(NULL == ov_ice_proxy_generic_create_session(generic, sdp));
    testrun(4096 == ov_dict_count(proxy->sessions));
    testrun(0 == ov_dict_count(proxy->streams));

    // with a session dropped there is room for another one
    testrun(ov_ice_proxy_generic_drop_session(generic, first));
    testrun(1 == events.drops);
    testrun(4095 == ov_dict_count(proxy->sessions));

    const char *id = ov_ice_proxy_generic_create_session(generic, sdp);
    testrun(id);
    testrun(4096 == ov_dict_count(proxy->sessions));
    testrun(ov_dict_get(proxy->sessions, id));

    testrun(!session_create(proxy));

    sdp = ov_sdp_session_free(sdp);

    testrun(NULL == ov_ice_proxy_generic_free(generic));
    testrun(4097 == events.drops);

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int timer_failures = 0;

static uint32_t (*timer_set)(ov_event_loop *self, uint64_t relative_usec,
                             void *data,
                             bool (*callback)(uint32_t id, void *data)) = NULL;

/* The loop has no timer left, for the next calls */
static uint32_t failing_timer(ov_event_loop *self, uint64_t relative_usec,
                              void *data,
                              bool (*callback)(uint32_t id, void *data)) {

    if (timer_failures > 0) {
        timer_failures--;
        return OV_TIMER_INVALID;
    }

    return timer_set(self, relative_usec, data, callback);
}

/*----------------------------------------------------------------------------*/

int test_session_without_timeout(void) {

    /* A session whose timeout cannot be set is not created: it was kept
     * without a timeout, for as long as the proxy */

    memset(&events, 0, sizeof(events));

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_ice_proxy_generic *generic =
        ov_ice_proxy_multiplexing_create(test_config(loop));
    ov_ice_proxy *proxy = as_ice_proxy(generic);
    testrun(proxy);

    timer_set = loop->timer.set;
    loop->timer.set = failing_timer;

    timer_failures = 1;
    testrun(!session_create(proxy));
    testrun(0 == timer_failures);
    testrun(0 == ov_dict_count(proxy->sessions));

    // nobody knows the id of that session: no drop is reported
    testrun(0 == events.drops);

    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(sdp);

    timer_failures = 1;
    testrun(NULL == ov_ice_proxy_generic_create_session(generic, sdp));
    testrun(0 == timer_failures);
    testrun(0 == ov_dict_count(proxy->sessions));
    testrun(0 == ov_dict_count(proxy->streams));
    testrun(0 == events.drops);

    /* The same with a session which fails after it was stored: the id was
     * not returned */
    const char *no_format = "v=0\r\no=- 0 0 IN IP4 0.0.0.0\r\ns=-\r\nt=0 0\r\n"
                            "m=audio 0 UDP/TLS/RTP/SAVPF 100 101\r\n";

    ov_sdp_session *invalid = ov_sdp_parse(no_format, strlen(no_format));
    testrun(invalid);
    testrun(NULL == ov_ice_proxy_generic_create_session(generic, invalid));
    testrun(0 == ov_dict_count(proxy->sessions));
    testrun(0 == events.drops);
    invalid = ov_sdp_session_free(invalid);

    // with a timer the session is created, with its timeout
    Session *session = session_create(proxy);
    testrun(session);
    testrun(OV_TIMER_INVALID != session->timer.session_timeout);
    testrun(session == ov_dict_get(proxy->sessions, session->uuid));
    testrun(1 == ov_dict_count(proxy->sessions));

    const char *id = ov_ice_proxy_generic_create_session(generic, sdp);
    testrun(id);
    testrun(2 == ov_dict_count(proxy->sessions));

    loop->timer.set = timer_set;
    sdp = ov_sdp_session_free(sdp);

    // sessions which were created are reported as dropped
    testrun(0 == events.drops);
    testrun(NULL == ov_ice_proxy_generic_free(generic));
    testrun(2 == events.drops);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_register_pair_of_another_stream(void) {

    /* An address is registered for one stream: the pair of another stream
     * with the same address is refused, until the address is free */

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    ov_ice_proxy *proxy = as_ice_proxy(t.proxy);
    Session *session = get_session(&t);
    Stream *stream = session->streams;

    Stream *second = stream_create(session, 1);
    testrun(second);

    ov_socket_data remote = {.host = "127.0.0.1", .port = 4711};
    ov_socket_data other = {.host = "127.0.0.2", .port = 4711};

    Pair *pair = pair_create(stream);
    Pair *pair2 = pair_create(second);
    testrun(pair && pair2);

    pair->remote.socket = remote;
    pair2->remote.socket = remote;

    int64_t registered = ov_dict_count(proxy->remote);

    testrun(register_pair(pair));
    testrun(registered + 1 == ov_dict_count(proxy->remote));
    testrun(stream == get_stream_by_remote(proxy, &remote));

    testrun(!register_pair(pair2));
    testrun(!register_pair(pair2));
    testrun(registered + 1 == ov_dict_count(proxy->remote));
    testrun(stream == get_stream_by_remote(proxy, &remote));

    // the pair refused is found by its address, within its stream only
    testrun(pair2 == get_pair_by_remote(second, &remote));
    testrun(pair == get_pair_by_remote(stream, &remote));

    // the same port of another host is another address
    testrun(NULL == get_pair_by_remote(second, &other));
    testrun(NULL == get_stream_by_remote(proxy, &other));

    ov_ice_candidate candidate = {.port = 4711};
    strcpy(candidate.addr, "127.0.0.2");
    testrun(NULL == get_pair_by_candidate(second, &candidate));
    strcpy(candidate.addr, "127.0.0.1");
    testrun(pair2 == get_pair_by_candidate(second, &candidate));

    pair2->remote.socket = other;
    testrun(register_pair(pair2));
    testrun(second == get_stream_by_remote(proxy, &other));
    testrun(registered + 2 == ov_dict_count(proxy->remote));

    // the pair refused does not take the address of the other stream away
    pair2->remote.socket = remote;
    testrun(unregister_pair(pair2));
    testrun(stream == get_stream_by_remote(proxy, &remote));

    // with the pair of the first stream gone the address is free
    testrun(NULL == pair_free(pair));
    testrun(NULL == get_stream_by_remote(proxy, &remote));

    testrun(register_pair(pair2));
    testrun(second == get_stream_by_remote(proxy, &remote));

    // the stream is gone with its addresses, the other one stays registered
    pair2->remote.socket = other;
    testrun(NULL == stream_free(second));
    testrun(NULL == get_stream_by_remote(proxy, &other));
    testrun(NULL == stream_free(NULL));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_register_pair_answered(void) {

    /* An address registered on requests only (their source may be spoofed)
     * is taken over by the stream whose check was answered at it. One
     * answered at it as well keeps it. */

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    ov_ice_proxy *proxy = as_ice_proxy(t.proxy);
    Session *session = get_session(&t);
    Stream *stream = session->streams;

    Stream *second = stream_create(session, 1);
    testrun(second);

    ov_socket_data remote = {.host = "127.0.0.1", .port = 4712};

    Pair *spoofed = pair_create(stream);
    Pair *owner = pair_create(second);
    testrun(spoofed && owner);

    spoofed->remote.socket = remote;
    owner->remote.socket = remote;

    testrun(!register_pair_answered(NULL));

    // registered by a request
    testrun(register_pair(spoofed));
    testrun(stream == get_stream_by_remote(proxy, &remote));
    testrun(!register_pair(owner));

    // the check of the owner is answered: taken over
    testrun(register_pair_answered(owner));
    testrun(second == get_stream_by_remote(proxy, &remote));
    testrun(register_pair_answered(owner));

    // requests of the other one do not take it back
    testrun(!register_pair(spoofed));
    testrun(second == get_stream_by_remote(proxy, &remote));

    // nor its check answered, once the owner was answered at the address
    owner->success_count = 1;
    testrun(!register_pair_answered(spoofed));
    testrun(second == get_stream_by_remote(proxy, &remote));

    // the address is freed by the owner only
    testrun(NULL == pair_free(spoofed));
    testrun(second == get_stream_by_remote(proxy, &remote));
    testrun(NULL == pair_free(owner));
    testrun(NULL == get_stream_by_remote(proxy, &remote));

    testrun(NULL == stream_free(second));
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ssize_t udp_read(int socket, uint8_t *out, size_t size,
                        uint16_t *from) {

    struct sockaddr_in a = {0};
    socklen_t l = sizeof(a);

    struct pollfd pfd = {.fd = socket, .events = POLLIN};
    if (1 != poll(&pfd, 1, 200))
        return -1;

    ssize_t n = recvfrom(socket, out, size, 0, (struct sockaddr *)&a, &l);
    if (from)
        *from = ntohs(a.sin_port);
    return n;
}

/*----------------------------------------------------------------------------*/

int test_pair_send_destination(void) {

    /* The destination of a pair is prepared once, and again whenever the
     * address of the pair or the socket of the proxy changed */

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    ov_ice_proxy *proxy = as_ice_proxy(t.proxy);
    Stream *stream = get_session(&t)->streams;

    uint16_t port_a = 0;
    uint16_t port_b = 0;
    uint16_t port_proxy = 0;
    int a = udp_socket(&port_a);
    int b = udp_socket(&port_b);
    int another = udp_socket(&port_proxy);
    testrun((-1 != a) && (-1 != b) && (-1 != another));

    Pair *pair = pair_create(stream);
    testrun(pair);
    pair->remote.socket = (ov_socket_data){.host = "127.0.0.1", .port = port_a};
    testrun(!pair->remote.cached_valid);

    uint8_t in[100] = {0};
    uint16_t from = 0;

    testrun(3 == pair_send(pair, (uint8_t *)"one", 3));
    testrun(3 == udp_read(a, in, sizeof(in), &from));
    testrun(0 == memcmp(in, "one", 3));
    testrun(from == proxy->local.port);

    testrun(pair->remote.cached_valid);
    testrun(port_a == pair->remote.cached_port);
    testrun(proxy->socket == pair->remote.cached_socket);
    testrun(0 == strcmp("127.0.0.1", pair->remote.cached_host));

    // another port
    pair->remote.socket.port = port_b;
    testrun(3 == pair_send(pair, (uint8_t *)"two", 3));
    testrun(3 == udp_read(b, in, sizeof(in), NULL));
    testrun(0 == memcmp(in, "two", 3));
    testrun(port_b == pair->remote.cached_port);
    testrun(-1 == udp_read(a, in, sizeof(in), NULL));

    // a host which is no address: nothing is sent, nothing is kept
    strcpy(pair->remote.socket.host, "no address");
    testrun(-1 == pair_send(pair, (uint8_t *)"bad", 3));
    testrun(!pair->remote.cached_valid);

    // another host
    strcpy(pair->remote.socket.host, "127.0.0.1");
    testrun(4 == pair_send(pair, (uint8_t *)"four", 4));
    testrun(4 == udp_read(b, in, sizeof(in), NULL));
    testrun(0 == memcmp(in, "four", 4));
    testrun(pair->remote.cached_valid);

    // another socket of the proxy: sent from that one
    int socket = proxy->socket;
    proxy->socket = another;
    testrun(4 == pair_send(pair, (uint8_t *)"five", 4));
    testrun(4 == udp_read(b, in, sizeof(in), &from));
    testrun(0 == memcmp(in, "five", 4));
    testrun(from == port_proxy);
    testrun(another == pair->remote.cached_socket);

    // no socket at all, and one which is closed
    proxy->socket = -1;
    testrun(-1 == pair_send(pair, (uint8_t *)"six", 3));

    close(another);
    proxy->socket = another;
    pair->remote.cached_valid = false;
    testrun(-1 == pair_send(pair, (uint8_t *)"six", 3));
    testrun(!pair->remote.cached_valid);

    proxy->socket = socket;
    testrun(5 == pair_send(pair, (uint8_t *)"seven", 5));
    testrun(5 == udp_read(b, in, sizeof(in), &from));
    testrun(0 == memcmp(in, "seven", 5));
    testrun(from == proxy->local.port);

    /* RTP of a stream without SRTP session for what goes out is not sent */

    Session *session = get_session(&t);
    uint8_t rtp[100] = {0x80, 100};

    stream->selected = pair;
    stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_COMPLETED;

    srtp_t out = session->srtp.out;
    session->srtp.out = NULL;
    testrun(-1 == ov_ice_proxy_stream_send(t.proxy, t.session, 0, rtp, 50));
    session->srtp.out = out;

    // nor with a session which has no keys for the stream
    testrun(-1 == ov_ice_proxy_stream_send(t.proxy, t.session, 0, rtp, 50));
    testrun(-1 == udp_read(b, in, sizeof(in), NULL));

    stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_INIT;
    stream->selected = NULL;

    // the SSRC of a stream is asked for with the id of its session
    testrun(0 == ov_ice_proxy_stream_get_ssrc(t.proxy, NULL, 0));
    testrun(stream->local.ssrc ==
            ov_ice_proxy_stream_get_ssrc(t.proxy, t.session, 0));

    close(a);
    close(b);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_pair_send_ipv6(void) {

    ov_event_loop *loop = test_loop();
    ov_ice_proxy_generic_config config = test_config(loop);
    strcpy(config.external.host, "::1");

    ov_ice_proxy_generic *generic = ov_ice_proxy_multiplexing_create(config);

    struct sockaddr_in6 a = {.sin6_family = AF_INET6};
    a.sin6_addr = in6addr_loopback;
    socklen_t l = sizeof(a);

    int s = socket(AF_INET6, SOCK_DGRAM, 0);

    if (!generic || (-1 == s) ||
        (0 != bind(s, (struct sockaddr *)&a, sizeof(a)))) {

        // no IPv6 loopback on this host
        if (-1 != s)
            close(s);
        generic = ov_ice_proxy_generic_free(generic);
        loop = ov_event_loop_free(loop);
        return testrun_log_success();
    }

    testrun(0 == getsockname(s, (struct sockaddr *)&a, &l));

    ov_ice_proxy *proxy = as_ice_proxy(generic);
    testrun(proxy);

    Session *session = session_create(proxy);
    testrun(session);
    Stream *stream = stream_create(session, 0);
    testrun(stream);
    Pair *pair = pair_create(stream);
    testrun(pair);

    pair->remote.socket =
        (ov_socket_data){.host = "::1", .port = ntohs(a.sin6_port)};

    testrun(5 == pair_send(pair, (uint8_t *)"hello", 5));
    testrun(pair->remote.cached_valid);
    testrun(sizeof(struct sockaddr_in6) == pair->remote.cached_dest_len);
    testrun(AF_INET6 == pair->remote.cached_dest.ss_family);

    uint8_t in[100] = {0};
    struct sockaddr_in6 from = {0};
    l = sizeof(from);

    struct pollfd pfd = {.fd = s, .events = POLLIN};
    testrun(1 == poll(&pfd, 1, 200));
    testrun(5 == recvfrom(s, in, sizeof(in), 0, (struct sockaddr *)&from, &l));
    testrun(0 == memcmp(in, "hello", 5));
    testrun(ntohs(from.sin6_port) == proxy->local.port);

    // an IPv4 address is no destination of the IPv6 socket
    strcpy(pair->remote.socket.host, "127.0.0.1");
    testrun(-1 == pair_send(pair, (uint8_t *)"hello", 5));
    testrun(!pair->remote.cached_valid);

    close(s);
    testrun(NULL == ov_ice_proxy_generic_free(generic));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_prune_keeps_selected(void) {

    /* A pair selected is kept, whichever pair of its address comes first */

    Setup t = {0};
    testrun(setup_session(&t, NULL, "active", false));

    Stream *stream = get_session(&t)->streams;

    ov_socket_data a = {.host = "127.0.0.1", .port = 1001};

    Pair *first = pair_create(stream);
    Pair *selected = pair_create(stream);
    Pair *last = pair_create(stream);
    testrun(first && selected && last);

    first->remote.socket = a;
    selected->remote.socket = a;
    last->remote.socket = a;
    first->priority = 300;
    selected->priority = 200;
    last->priority = 100;
    first->state = OV_ICE_PAIR_WAITING;
    selected->state = OV_ICE_PAIR_WAITING;
    last->state = OV_ICE_PAIR_WAITING;

    testrun(stream_order(stream));
    stream->selected = selected;

    size_t count = ov_node_count(stream->pairs);
    testrun(stream_prune(stream));

    // the one behind both is redundant
    testrun(count - 1 == ov_node_count(stream->pairs));
    testrun(selected == stream->selected);
    testrun(first == get_pair_by_remote(stream, &a));
    testrun(selected == ov_node_next(first));
    testrun(a.port == selected->remote.socket.port);

    Pair *pair = stream->pairs;
    while (pair) {
        testrun(pair != last);
        pair = ov_node_next(pair);
    }

    stream->selected = NULL;

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_config_values_kept(void) {

    /* Values of the config which are set are not replaced by defaults, and
     * a proxy without callbacks drops its sessions */

    memset(&events, 0, sizeof(events));

    ov_event_loop *loop = test_loop();
    testrun(loop);

    testrun(!init_config(NULL));

    ov_ice_proxy_generic_config config = test_config(loop);
    config.callbacks = (ov_ice_proxy_generic_config){0}.callbacks;
    config.config.limits.transaction_lifetime_usecs = 1234567;
    config.config.timeouts.stun.connectivity_pace_usecs = 23456;
    config.config.timeouts.stun.session_timeout_usecs = 3456789;
    config.config.dtls.dtls.keys.quantity = 7;

    ov_ice_proxy_generic *generic = ov_ice_proxy_multiplexing_create(config);
    ov_ice_proxy *proxy = as_ice_proxy(generic);
    testrun(proxy);

    ov_ice_proxy_generic_config *c = &proxy->public.config;
    testrun(1234567 == c->config.limits.transaction_lifetime_usecs);
    testrun(23456 == c->config.timeouts.stun.connectivity_pace_usecs);
    testrun(3456789 == c->config.timeouts.stun.session_timeout_usecs);
    testrun(7 == c->config.dtls.dtls.keys.quantity);

    // without keepalive the consent checks keep their defaults
    testrun(OV_ICE_PROXY_CONSENT_INTERVAL_MIN_USECS ==
            proxy->consent.interval_min_usecs);
    testrun(OV_ICE_PROXY_CONSENT_INTERVAL_MAX_USECS ==
            proxy->consent.interval_max_usecs);

    // keepalive is the mean time between consent checks, +-20 %
    consent_intervals_from_keepalive(proxy, 2000000);
    testrun(1600000 == proxy->consent.interval_min_usecs);
    testrun(2400000 == proxy->consent.interval_max_usecs);

    // bounded to a third of the consent timeout
    consent_intervals_from_keepalive(proxy, 15000000);
    testrun(8000000 == proxy->consent.interval_min_usecs);
    testrun(12000000 == proxy->consent.interval_max_usecs);

    // and below
    consent_intervals_from_keepalive(proxy, 1);
    testrun(400000 == proxy->consent.interval_min_usecs);
    testrun(600000 == proxy->consent.interval_max_usecs);

    // 0 changes nothing
    consent_intervals_from_keepalive(proxy, 0);
    testrun(400000 == proxy->consent.interval_min_usecs);
    consent_intervals_from_keepalive(NULL, 1000000);

    ov_ice_proxy_generic_config keep = test_config(loop);
    keep.config.timeouts.stun.keepalive_usecs = 3000000;
    ov_ice_proxy_generic *with_keepalive =
        ov_ice_proxy_multiplexing_create(keep);
    testrun(with_keepalive);
    testrun(2400000 ==
            as_ice_proxy(with_keepalive)->consent.interval_min_usecs);
    testrun(3600000 ==
            as_ice_proxy(with_keepalive)->consent.interval_max_usecs);
    with_keepalive = ov_ice_proxy_generic_free(with_keepalive);

    proxy->consent.interval_min_usecs = OV_ICE_PROXY_CONSENT_INTERVAL_MIN_USECS;
    proxy->consent.interval_max_usecs = OV_ICE_PROXY_CONSENT_INTERVAL_MAX_USECS;

    ov_sdp_session *sdp = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    testrun(sdp);

    const char *id = ov_ice_proxy_generic_create_session(generic, sdp);
    testrun(id);
    testrun(1 == ov_dict_count(proxy->sessions));
    testrun(1 == ov_dict_count(proxy->streams));

    char session[100] = {0};
    snprintf(session, sizeof(session), "%s", id);

    testrun(ov_ice_proxy_generic_drop_session(generic, session));
    testrun(0 == ov_dict_count(proxy->sessions));
    testrun(0 == ov_dict_count(proxy->streams));
    testrun(0 == events.drops);

    sdp = ov_sdp_session_free(sdp);
    testrun(NULL == ov_ice_proxy_generic_free(generic));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

/* The peer may be faster than its answer: its handshake is done before the
 * fingerprint is there to check it with */
static int answer_after_handshake(const char *fingerprint, bool media) {

    Setup t = {0};
    memset(&events, 0, sizeof(events));
    t.loop = test_loop();
    t.proxy = ov_ice_proxy_multiplexing_create(test_config(t.loop));
    t.offer = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    const char *id = ov_ice_proxy_generic_create_session(t.proxy, t.offer);
    testrun(id);
    ov_id_set(t.session, id);
    testrun(peer_init(&t.peer, t.offer));

    ov_sdp_session *answer = answer_sdp(&t.peer, fingerprint, "active", true);
    testrun(answer);

    peer_check(&t.peer);
    run(t.loop, 20000);
    peer_io(&t.peer, TEST_PASS);
    peer_dtls_start(&t.peer, "SRTP_AES128_CM_SHA1_80");
    peer_dtls_io(&t.peer, NULL, 0);

    for (int i = 0; (i < 1000) && !t.peer.dtls.done; i++) {
        run(t.loop, 5000);
        peer_io(&t.peer, TEST_PASS);
        DTLSv1_handle_timeout(t.peer.dtls.ssl);
    }

    testrun(t.peer.dtls.done);

    Pair *pair = get_session(&t)->streams->pairs;
    for (int i = 0; (i < 200) && pair && !pair->dtls.handshaked; i++) {
        run(t.loop, 5000);
        peer_io(&t.peer, TEST_PASS);
    }

    // kept without keys, with an end
    testrun(pair && pair->dtls.ssl && pair->dtls.handshaked);
    testrun(!pair->srtp.ready);
    testrun(pair->dtls.waits_for_answer);
    testrun(pair->dtls.handshake_deadline_usec >
            ov_time_get_current_time_usecs() + OV_ICE_PROXY_DTLS_HANDSHAKE_USECS);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);

    /* A forged record: SSL_is_init_finished of OpenSSL 3.0 is false from then
     * on, the association is done nevertheless */
    const uint8_t forged[] = {0x17, 0xfe, 0xfd, 0, 1, 0,    0,
                              0,    0,    1,    2, 0, 1, 0x00};
    testrun(0 < BIO_write(pair->dtls.read, forged, sizeof(forged)));
    uint8_t none[64] = {0};
    SSL_read(pair->dtls.ssl, none, sizeof(none));
    ERR_clear_error();
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED !=
            get_session(&t)->streams->state_protocol.dtls);

    if (!answer->description) return -1;

    testrun(ov_ice_proxy_generic_update_session(t.proxy, t.session, answer));

    for (int i = 0; (i < 400) && (0 == events.completed); i++) {
        if (0 == i % 20) peer_check(&t.peer);
        run(t.loop, 5000);
        peer_io(&t.peer, TEST_PASS);
        if (!media && (100 < i)) break;
    }

    if (media) {

        testrun(1 == events.completed);
        const uint8_t payload[100] = {1};
        for (int i = 0; i < 5; i++)
            peer_send_rtp(&t.peer, payload, sizeof(payload));
        run(t.loop, 50000);
        testrun(5 == events.io_count);

    } else {

        // another certificate than the one of the answer: nothing is used
        testrun(0 == events.completed);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED !=
                get_session(&t)->streams->state_protocol.dtls);
        for (Pair *p = get_session(&t)->streams->pairs; p; p = ov_node_next(p))
            testrun(!p->srtp.ready && !p->dtls.ssl);
    }

    ov_sdp_session_free(answer);
    setup_clear(&t);
    return testrun_log_success();
}

int test_answer_after_handshake(void) {

    testrun(0 <= answer_after_handshake(test_fingerprint(), true));

    char other[OV_ICE_DTLS_FINGERPRINT_MAX] = {0};
    snprintf(other, sizeof(other), "%s", test_fingerprint());
    char *last = other + strlen(other) - 1;
    *last = ('0' == *last) ? '1' : '0';
    testrun(0 <= answer_after_handshake(other, false));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_ice_proxy_multiplexing_create);
    testrun_test(test_free_timers);
    testrun_test(test_free_with_sessions);
    testrun_test(test_two_proxies);
    testrun_test(test_media_gcm_256);
    testrun_test(test_media_gcm_128);
    testrun_test(test_media_sha1_80);
    testrun_test(test_media_sha1_32);
    testrun_test(test_fingerprint_mismatch);
    testrun_test(test_dtls_from_unchecked_address);
    testrun_test(test_unauthenticated_response);
    testrun_test(test_late_response_after_drop);
    testrun_test(test_ufrag_after_drop);
    testrun_test(test_get_stream_by_ufrag);
    testrun_test(test_pair_free_lists);
    testrun_test(test_pairs_fail);
    testrun_test(test_drop_in_state_callback);
    testrun_test(test_plain_stun);
    testrun_test(test_candidates_of_others);
    testrun_test(test_candidate_of_other_ufrag);
    testrun_test(test_candidate_limit);
    testrun_test(test_create_session_formats);
    testrun_test(test_session_update);
    testrun_test(test_security_regressions);
    testrun_test(test_create_config);
    testrun_test(test_create_session_ipv6);
    testrun_test(test_create_session_invalid);
    testrun_test(test_session_timeout);
    testrun_test(test_session_update_invalid);
    testrun_test(test_session_update_candidates);
    testrun_test(test_stream_candidate_in);
    testrun_test(test_stream_send_invalid);
    testrun_test(test_media_sequence_jump);
    testrun_test(test_pair_functions);
    testrun_test(test_cookie_protection_bounded);
    testrun_test(test_stream_order_prune);
    testrun_test(test_get_stream_by_ufrag_invalid);
    testrun_test(test_state_changes);
    testrun_test(test_io_external_rtp_ignored);
    testrun_test(test_stun_request_errors);
    testrun_test(test_stun_request_nominate);
    testrun_test(test_stun_responses);
    testrun_test(test_stun_transactions);
    testrun_test(test_stun_states);
    testrun_test(test_session_limit);
    testrun_test(test_session_without_timeout);
    testrun_test(test_register_pair_of_another_stream);
    testrun_test(test_register_pair_answered);
    testrun_test(test_pair_send_destination);
    testrun_test(test_pair_send_ipv6);
    testrun_test(test_prune_keeps_selected);
    testrun_test(test_config_values_kept);
    testrun_test(test_answer_after_handshake);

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
