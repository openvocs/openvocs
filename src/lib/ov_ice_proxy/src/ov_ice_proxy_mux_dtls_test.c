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
        @file           ov_ice_proxy_mux_dtls_test.c
        @author         Markus

        @date           2026-12-10

        Tests of the DTLS part of the multiplexing ICE proxy: the handshake
        of the passive side, the fingerprint of the peer, the SRTP keys of a
        pair and of a stream.

        ------------------------------------------------------------------------
*/
#include "ov_ice_proxy_mux_dtls.c"

#include <ov_ice/ov_stun_ice_auth.h>
#include <fcntl.h>
#include <ov_test/testrun.h>
#include <ov_encryption/ov_dtls_cookie.h>
#include <poll.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HARNESS
 *
 *      A proxy with one session of one stream, and peers with a UDP socket on
 *      the loopback and a DTLS client of OpenSSL. Datagrams of a peer are
 *      handed to io_external_ssl directly, with the address of the peer: the
 *      event loop is not needed. Whatever the proxy sends is read from the
 *      socket of the peer.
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

#define TEST_PROFILES                                                          \
    "SRTP_AEAD_AES_256_GCM:SRTP_AEAD_AES_128_GCM:SRTP_AES128_CM_SHA1_80"

/* Milliseconds to wait for a packet which is expected, and for one which is
 * not */
#define WAIT_SOME 200
#define WAIT_NONE 10

/* Deadline for what is to happen, nothing but a defect reaches it: a machine
 * with too much to do lets the process stand still for seconds */
#define WAIT_MAX_USECS (60ULL * 1000 * 1000)

typedef struct {

    int drops;
    int completed;
    int failed;

} Events;

static Events events = {0};

/*----------------------------------------------------------------------------*/

static void cb_drop(void *userdata, const char *uuid) {

    UNUSED(userdata);
    UNUSED(uuid);
    events.drops++;
}

/*----------------------------------------------------------------------------*/

static void cb_state(void *userdata, const char *uuid,
                     ov_ice_proxy_generic_state state) {

    UNUSED(userdata);
    UNUSED(uuid);

    if (OV_ICE_PROXY_GENERIC_COMPLETED == state)
        events.completed++;

    if (OV_ICE_PROXY_GENERIC_FAILED == state)
        events.failed++;
}

/*----------------------------------------------------------------------------*/

typedef struct Setup Setup;

typedef struct {

    Setup *setup;

    int socket;
    ov_socket_data addr;

    SSL_CTX *ctx;
    SSL *ssl;
    BIO *read;

    // datagrams of the peer are kept, not handed to the proxy
    bool hold;

    // datagrams written, and the last one
    int sent;
    uint8_t last[4096];
    size_t last_size;

    // datagrams of the proxy, and the first bytes of the last one
    int received;
    uint8_t head[32];

} Peer;

struct Setup {

    ov_event_loop *loop;
    ov_ice_proxy_generic *generic;
    ov_ice_proxy *proxy;
    ov_sdp_session *offer;

    // a copy, the id of the proxy goes with the session
    ov_id id;

    Session *session;
    Stream *stream;

    // the peer of the candidate of the stream, and the pair of the candidate
    Peer peer;
    Pair *pair;
};

/*----------------------------------------------------------------------------*/

/* The fingerprint of a certificate, by OpenSSL only */
static const char *fingerprint_of(const char *path, const EVP_MD *md,
                                  const char *name, bool lower) {

    static char out[400] = {0};
    unsigned char digest[EVP_MAX_MD_SIZE] = {0};
    unsigned int size = 0;

    FILE *fp = fopen(path, "r");
    if (!fp)
        return NULL;

    X509 *x = PEM_read_X509(fp, NULL, NULL, NULL);
    fclose(fp);
    if (!x)
        return NULL;

    int r = X509_digest(x, md, digest, &size);
    X509_free(x);
    if (1 != r)
        return NULL;

    memset(out, 0, sizeof(out));
    size_t len = snprintf(out, sizeof(out), "%s ", name);

    for (unsigned int i = 0; i < size; i++)
        len += snprintf(out + len, sizeof(out) - len,
                        lower ? "%s%02x" : "%s%02X", i ? ":" : "", digest[i]);

    return out;
}

/*----------------------------------------------------------------------------*/

static const char *fingerprint_of_test_cert(void) {

    static char fingerprint[400] = {0};

    const char *f = fingerprint_of(OV_TEST_CERT, EVP_sha256(), "sha-256", false);
    if (!f)
        return NULL;

    snprintf(fingerprint, sizeof(fingerprint), "%s", f);
    return fingerprint;
}

/*----------------------------------------------------------------------------*/

static bool peer_open(Peer *peer, Setup *t) {

    memset(peer, 0, sizeof(Peer));
    peer->setup = t;

    peer->socket = socket(AF_INET, SOCK_DGRAM, 0);
    if (-1 == peer->socket)
        return false;

    struct sockaddr_in a = {.sin_family = AF_INET};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t l = sizeof(a);

    if ((0 != bind(peer->socket, (struct sockaddr *)&a, sizeof(a))) ||
        (0 != getsockname(peer->socket, (struct sockaddr *)&a, &l)) ||
        (-1 == fcntl(peer->socket, F_SETFL, O_NONBLOCK))) {
        close(peer->socket);
        peer->socket = -1;
        return false;
    }

    strcpy(peer->addr.host, "127.0.0.1");
    peer->addr.port = ntohs(a.sin_port);
    memcpy(&peer->addr.sa, &a, sizeof(a));
    return true;
}

/*----------------------------------------------------------------------------*/

static void peer_dtls_close(Peer *peer) {

    if (peer->ssl)
        SSL_free(peer->ssl);
    if (peer->ctx)
        SSL_CTX_free(peer->ctx);

    peer->ssl = NULL;
    peer->ctx = NULL;
    peer->read = NULL;
    peer->hold = false;
    peer->sent = 0;
    peer->last_size = 0;
}

/*----------------------------------------------------------------------------*/

static void peer_close(Peer *peer) {

    peer_dtls_close(peer);

    if (peer->socket > 0)
        close(peer->socket);

    memset(peer, 0, sizeof(Peer));
    peer->socket = -1;
}

/*----------------------------------------------------------------------------*/

/* Each write of the SSL is a datagram of its own. It is the IO of the proxy
 * for a datagram of the address of the peer. */

static int peer_bio_write(BIO *bio, const char *in, int size) {

    uint8_t buffer[4096] = {0};

    Peer *peer = BIO_get_data(bio);
    if (!peer || (size <= 0) || ((size_t)size > sizeof(buffer)))
        return -1;

    peer->sent++;
    memcpy(peer->last, in, size);
    peer->last_size = size;

    if (peer->hold)
        return size;

    memcpy(buffer, in, size);
    io_external_ssl(peer->setup->proxy, buffer, size, &peer->addr);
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

static BIO_METHOD *peer_bio = NULL;

static BIO_METHOD *peer_bio_method(void) {

    if (!peer_bio) {
        peer_bio = BIO_meth_new(BIO_TYPE_BIO, "test peer writer");
        BIO_meth_set_write(peer_bio, peer_bio_write);
        BIO_meth_set_ctrl(peer_bio, peer_bio_ctrl);
        BIO_meth_set_create(peer_bio, peer_bio_create);
    }

    return peer_bio;
}

/*----------------------------------------------------------------------------*/

/* No time a test takes makes the client send a flight again on its own (after
 * 1 second by default): the tests count and hold what it sends, and nothing
 * between it and the proxy is lost. */
static unsigned int peer_dtls_timer(SSL *ssl, unsigned int usecs) {

    UNUSED(ssl);
    UNUSED(usecs);
    return 1000U * 1000 * 1000;
}

/*----------------------------------------------------------------------------*/

/* A DTLS client for the socket of the peer. Without certificate if cert is
 * NULL, limited to DTLS 1.2 if asked for. */
static bool peer_dtls(Peer *peer, const char *profiles, const char *cert,
                      const char *key, bool dtls12) {

    /* What is left for the client before is not for this one: the proxy sends
     * its flight again after a second, if the process was held up */
    if (peer->ssl) {

        uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
        while (0 < recv(peer->socket, in, sizeof(in), MSG_DONTWAIT))
            ;
    }

    peer_dtls_close(peer);

    peer->ctx = SSL_CTX_new(DTLS_client_method());
    if (!peer->ctx)
        return false;

    if (cert) {

        if (1 != SSL_CTX_use_certificate_chain_file(peer->ctx, cert))
            return false;
        if (1 !=
            SSL_CTX_use_PrivateKey_file(peer->ctx, key, SSL_FILETYPE_PEM))
            return false;
    }

    if (profiles && (0 != SSL_CTX_set_tlsext_use_srtp(peer->ctx, profiles)))
        return false;

    if (dtls12 &&
        (1 != SSL_CTX_set_max_proto_version(peer->ctx, DTLS1_2_VERSION)))
        return false;

    SSL_CTX_set_verify(peer->ctx, SSL_VERIFY_NONE, NULL);

    peer->ssl = SSL_new(peer->ctx);
    peer->read = BIO_new(BIO_s_mem());
    BIO *write = BIO_new(peer_bio_method());

    if (!peer->ssl || !peer->read || !write)
        return false;

    BIO_set_data(write, peer);
    BIO_set_mem_eof_return(peer->read, -1);
    SSL_set_bio(peer->ssl, peer->read, write);
    SSL_set_options(peer->ssl, SSL_OP_NO_QUERY_MTU);
    DTLS_set_link_mtu(peer->ssl, 1200);
    DTLS_set_timer_cb(peer->ssl, peer_dtls_timer);
    SSL_set_connect_state(peer->ssl);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Reads the datagrams of the proxy: waits for the ones expected, and shortly
 * for ones which are not. DTLS is given to the client, if there is one. */
static int peer_read(Peer *peer, int expected) {

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    int count = 0;

    struct pollfd pfd = {.fd = peer->socket, .events = POLLIN};

    while (1 == poll(&pfd, 1, (count < expected) ? WAIT_SOME : WAIT_NONE)) {

        ssize_t n = recv(peer->socket, in, sizeof(in), 0);
        if (n <= 0)
            break;

        count++;
        peer->received++;

        memset(peer->head, 0, sizeof(peer->head));
        memcpy(peer->head, in,
               ((size_t)n < sizeof(peer->head)) ? (size_t)n
                                                : sizeof(peer->head));

        if (peer->read && (in[0] >= 20) && (in[0] <= 63))
            BIO_write(peer->read, in, n);
    }

    return count;
}

/*----------------------------------------------------------------------------*/

/* Runs the handshake of the client. true once it is done for the client:
 * whatever the proxy got up to then is processed, its IO is synchronous. */
static bool peer_handshake(Peer *peer, int rounds) {

    for (int i = 0; i < rounds; i++) {

        ERR_clear_error();
        int r = SSL_do_handshake(peer->ssl);

        if (1 == r)
            break;

        int err = SSL_get_error(peer->ssl, r);
        if ((SSL_ERROR_WANT_READ != err) && (SSL_ERROR_WANT_WRITE != err))
            break;

        peer_read(peer, 1);
    }

    ERR_clear_error();
    return 1 == SSL_is_init_finished(peer->ssl);
}

/*----------------------------------------------------------------------------*/

/* Reads whatever is left of the proxy (e.g. tickets, alerts) */
static int peer_drain(Peer *peer) {

    uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};

    int count = peer_read(peer, 0);

    if (peer->ssl) {
        ERR_clear_error();
        for (int i = 0; i < 8; i++)
            if (SSL_read(peer->ssl, out, sizeof(out)) <= 0)
                break;
        ERR_clear_error();
    }

    return count;
}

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

// the answer of setup announces no SSRC
static bool setup_without_ssrc = false;

static bool setup_config(Setup *t, const char *fingerprint,
                         const char *profiles) {

    char sdp[2048] = {0};
    char ssrc[64] = {0};

    memset(&events, 0, sizeof(events));
    memset(t, 0, sizeof(Setup));
    t->peer.socket = -1;

    t->loop = ov_event_loop_default(ov_event_loop_config_default());
    if (!t->loop)
        return false;

    ov_ice_proxy_generic_config c = {0};
    c.loop = t->loop;
    c.external =
        (ov_socket_configuration){.host = "127.0.0.1", .type = UDP, .port = 0};
    strcpy(c.config.dtls.cert, OV_TEST_CERT);
    strcpy(c.config.dtls.key, OV_TEST_CERT_KEY);
    if (profiles)
        snprintf(c.config.dtls.srtp.profile, sizeof(c.config.dtls.srtp.profile),
                 "%s", profiles);
    c.callbacks.session.drop = cb_drop;
    c.callbacks.session.state = cb_state;

    t->generic = ov_ice_proxy_multiplexing_create(c);
    t->proxy = as_ice_proxy(t->generic);
    if (!t->proxy)
        return false;

    t->offer = ov_sdp_parse(TEST_SDP, strlen(TEST_SDP));
    if (!t->offer)
        return false;

    const char *id = ov_ice_proxy_generic_create_session(t->generic, t->offer);
    if (!id)
        return false;

    ov_id_set(t->id, id);

    if (!peer_open(&t->peer, t))
        return false;

    if (!fingerprint)
        fingerprint = fingerprint_of_test_cert();

    if (!fingerprint)
        return false;

    if (!setup_without_ssrc)
        snprintf(ssrc, sizeof(ssrc), "a=ssrc:%i cname:x\r\n", TEST_SSRC);

    snprintf(sdp, sizeof(sdp),
             "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
             "a=ice-options:trickle\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\nc=IN IP4 127.0.0.1\r\n"
             "a=ice-ufrag:" TEST_UFRAG "\r\na=ice-pwd:" TEST_PASS "\r\n"
             "a=setup:active\r\na=fingerprint:%s\r\n"
             "%s"
             "a=candidate:1 1 UDP 2130706431 127.0.0.1 %u typ host\r\n",
             fingerprint, ssrc, t->peer.addr.port);

    ov_sdp_session *answer = ov_sdp_parse(sdp, strlen(sdp));
    if (!answer)
        return false;

    bool result = ov_ice_proxy_generic_update_session(t->generic, t->id, answer);
    answer = ov_sdp_session_free(answer);

    if (!result)
        return false;

    t->session = ov_dict_get(t->proxy->sessions, t->id);
    if (!t->session || !t->session->streams || !t->session->streams->pairs)
        return false;

    checks_undo(t->proxy, t->session, t->peer.socket);

    t->stream = t->session->streams;
    t->pair = t->stream->pairs;

    return 0 == strcmp(fingerprint, t->stream->remote.fingerprint);
}

/*----------------------------------------------------------------------------*/

static bool setup(Setup *t) { return setup_config(t, NULL, NULL); }

/*----------------------------------------------------------------------------*/

static void setup_clear(Setup *t) {

    peer_close(&t->peer);

    t->generic = ov_ice_proxy_generic_free(t->generic);
    t->offer = ov_sdp_session_free(t->offer);
    if (t->loop)
        t->loop = ov_event_loop_free(t->loop);

    memset(t, 0, sizeof(Setup));
    t->peer.socket = -1;
}

/*----------------------------------------------------------------------------*/

/* A pair of the stream for the address of a peer */
static Pair *add_pair(Setup *t, const Peer *peer) {

    Pair *pair = pair_create(t->stream);
    if (!pair)
        return NULL;

    pair->remote.socket = peer->addr;
    return pair;
}

/*----------------------------------------------------------------------------*/

/* STUN selected the pair: as done by the success of the check nominated */
static void select_pair(Setup *t, Pair *pair) {

    t->stream->selected = pair;
    t->stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
}

/*----------------------------------------------------------------------------*/

static bool is_zero(const uint8_t *buffer, size_t size) {

    for (size_t i = 0; i < size; i++)
        if (0 != buffer[i])
            return false;

    return true;
}

/*----------------------------------------------------------------------------*/

/* A pair without DTLS: no SSL, no timer, no keys */
static bool pair_is_clear(const Pair *pair) {

    return (NULL == pair->dtls.ssl) && (NULL == pair->dtls.read) &&
           (NULL == pair->dtls.write) && !pair->dtls.handshaked &&
           (OV_TIMER_INVALID == pair->dtls.timer) && !pair->srtp.ready &&
           (NULL == pair->srtp.profile) &&
           is_zero(pair->srtp.server.key, OV_ICE_PROXY_SRTP_KEY_MAX) &&
           is_zero(pair->srtp.client.key, OV_ICE_PROXY_SRTP_KEY_MAX) &&
           is_zero(pair->srtp.server.salt, OV_ICE_PROXY_SRTP_SALT_MAX) &&
           is_zero(pair->srtp.client.salt, OV_ICE_PROXY_SRTP_SALT_MAX);
}

/*----------------------------------------------------------------------------*/

/* A stream without SRTP keys */
static bool stream_has_no_keys(const Stream *stream) {

    return is_zero(stream->local.key, OV_ICE_PROXY_SRTP_KEY_MAX) &&
           is_zero(stream->remote.key, OV_ICE_PROXY_SRTP_KEY_MAX);
}

/*----------------------------------------------------------------------------*/

typedef struct {

    const char *profile;
    uint32_t key_len;
    uint32_t salt_len;

    uint8_t client_key[32];
    uint8_t server_key[32];
    uint8_t client_salt[14];
    uint8_t server_salt[14];

} Keys;

/*----------------------------------------------------------------------------*/

/* The keys of the association of the client (RFC 5764 4.2) */
static bool peer_keys(Peer *peer, Keys *keys) {

    uint8_t material[2 * 32 + 2 * 14] = {0};

    memset(keys, 0, sizeof(Keys));

    SRTP_PROTECTION_PROFILE *profile = SSL_get_selected_srtp_profile(peer->ssl);
    if (!profile)
        return false;

    keys->profile = profile->name;
    keys->key_len = 16;
    keys->salt_len = 14;

    if (SRTP_AEAD_AES_256_GCM == profile->id) {
        keys->key_len = 32;
        keys->salt_len = 12;
    } else if (SRTP_AEAD_AES_128_GCM == profile->id) {
        keys->salt_len = 12;
    }

    size_t k = keys->key_len;
    size_t s = keys->salt_len;

    if (1 != SSL_export_keying_material(peer->ssl, material, 2 * (k + s),
                                        "EXTRACTOR-dtls_srtp",
                                        strlen("EXTRACTOR-dtls_srtp"), NULL, 0,
                                        0))
        return false;

    memcpy(keys->client_key, material, k);
    memcpy(keys->server_key, material + k, k);
    memcpy(keys->client_salt, material + 2 * k, s);
    memcpy(keys->server_salt, material + 2 * k + s, s);
    return true;
}

/*----------------------------------------------------------------------------*/

/* The keys of the pair are the ones of the client */
static bool pair_has_keys(const Pair *pair, const Keys *keys) {

    if (!pair->srtp.ready || !pair->srtp.profile)
        return false;

    if (0 != strcmp(keys->profile, pair->srtp.profile))
        return false;

    if ((keys->key_len != pair->srtp.key_len) ||
        (keys->salt_len != pair->srtp.salt_len))
        return false;

    return (0 == memcmp(keys->client_key, pair->srtp.client.key,
                        keys->key_len)) &&
           (0 == memcmp(keys->server_key, pair->srtp.server.key,
                        keys->key_len)) &&
           (0 == memcmp(keys->client_salt, pair->srtp.client.salt,
                        keys->salt_len)) &&
           (0 == memcmp(keys->server_salt, pair->srtp.server.salt,
                        keys->salt_len)) &&
           !is_zero(pair->srtp.client.key, keys->key_len) &&
           !is_zero(pair->srtp.server.key, keys->key_len);
}

/*----------------------------------------------------------------------------*/

/* The keys of the stream of the passive proxy: what comes in is protected
 * with the key of the client, what goes out with the key of the server */
static bool stream_has_keys(const Stream *stream, const Keys *keys) {

    size_t k = keys->key_len;
    size_t s = keys->salt_len;

    return (0 == memcmp(stream->local.key, keys->client_key, k)) &&
           (0 == memcmp(stream->local.key + k, keys->client_salt, s)) &&
           (0 == memcmp(stream->remote.key, keys->server_key, k)) &&
           (0 == memcmp(stream->remote.key + k, keys->server_salt, s));
}

/*----------------------------------------------------------------------------*/

static bool srtp_policy(const char *profile, srtp_policy_t *policy) {

    if (0 == strcmp(profile, "SRTP_AEAD_AES_256_GCM")) {
        srtp_crypto_policy_set_aes_gcm_256_16_auth(&policy->rtp);
        srtp_crypto_policy_set_aes_gcm_256_16_auth(&policy->rtcp);
    } else if (0 == strcmp(profile, "SRTP_AEAD_AES_128_GCM")) {
        srtp_crypto_policy_set_aes_gcm_128_16_auth(&policy->rtp);
        srtp_crypto_policy_set_aes_gcm_128_16_auth(&policy->rtcp);
    } else if (0 == strcmp(profile, "SRTP_AES128_CM_SHA1_80")) {
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&policy->rtp);
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&policy->rtcp);
    } else if (0 == strcmp(profile, "SRTP_AES128_CM_SHA1_32")) {
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_32(&policy->rtp);
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&policy->rtcp);
    } else {
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Media in both directions with the keys given, as the active peer: RTP of
 * the stream is unprotected with the key of the server, RTP for the stream
 * is protected with the key of the client. */
static bool media_roundtrip(Setup *t, Peer *peer, const Keys *keys) {

    uint8_t in_key[64] = {0};
    uint8_t out_key[64] = {0};
    uint8_t packet[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};

    srtp_t srtp = NULL;
    srtp_policy_t policy_in = {0};
    srtp_policy_t policy_out = {0};
    bool result = false;

    // a sequence number is used once per SRTP session: count over the calls
    static uint8_t sequence = 0;
    sequence++;

    if (!srtp_policy(keys->profile, &policy_in) ||
        !srtp_policy(keys->profile, &policy_out))
        return false;

    memcpy(in_key, keys->server_key, keys->key_len);
    memcpy(in_key + keys->key_len, keys->server_salt, keys->salt_len);
    memcpy(out_key, keys->client_key, keys->key_len);
    memcpy(out_key + keys->key_len, keys->client_salt, keys->salt_len);

    policy_in.ssrc.type = ssrc_any_inbound;
    policy_in.key = in_key;
    policy_out.ssrc.type = ssrc_specific;
    policy_out.ssrc.value = TEST_SSRC;
    policy_out.key = out_key;

    if (srtp_err_status_ok != srtp_create(&srtp, NULL))
        return false;

    if ((srtp_err_status_ok != srtp_add_stream(srtp, &policy_in)) ||
        (srtp_err_status_ok != srtp_add_stream(srtp, &policy_out)))
        goto done;

    /* Out of the proxy, to the socket of the peer */

    peer_drain(peer);

    packet[0] = 0x80;
    packet[3] = sequence;
    memset(packet + 12, 0xab, 100);

    if (0 >= ov_ice_proxy_generic_stream_send(t->generic, t->id, 0, packet, 112))
        goto done;

    struct pollfd pfd = {.fd = peer->socket, .events = POLLIN};
    if (1 != poll(&pfd, 1, WAIT_SOME))
        goto done;

    int n = recv(peer->socket, in, sizeof(in), 0);
    if (n <= 112)
        goto done;

    // protected
    if (0 == memcmp(in + 12, packet + 12, 100))
        goto done;

    if (srtp_err_status_ok != srtp_unprotect(srtp, in, &n))
        goto done;

    if ((112 != n) || (0 != memcmp(in + 12, packet + 12, 100)))
        goto done;

    // with the SSRC of the stream
    uint32_t ssrc = 0;
    memcpy(&ssrc, in + 8, 4);
    if (ntohl(ssrc) != t->stream->local.ssrc)
        goto done;

    /* Into the proxy: unprotected with the SRTP session of the stream */

    memset(packet, 0, sizeof(packet));
    packet[0] = 0x80;
    packet[1] = 100;
    packet[3] = sequence;
    ssrc = htonl(TEST_SSRC);
    memcpy(packet + 8, &ssrc, 4);
    memset(packet + 12, 0xcd, 100);

    n = 112;
    if (srtp_err_status_ok != srtp_protect(srtp, packet, &n))
        goto done;

    if (srtp_err_status_ok != srtp_unprotect(t->session->srtp.in, packet, &n))
        goto done;

    if ((112 != n) || (0xcd != packet[12]) || (0xcd != packet[111]))
        goto done;

    result = true;

done:
    srtp_dealloc(srtp);
    return result;
}

/*----------------------------------------------------------------------------*/

/* Runs the event loop until the session reported a state, shortly */
static void run_for_report(Setup *t) {

    for (int i = 0;
         (i < 100) && (0 == events.completed) && (0 == events.failed); i++)
        t->loop->run(t->loop, 2000);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_srtp_profiles_supported(void) {

    testrun(!srtp_profiles_supported(NULL));
    testrun(!srtp_profiles_supported(""));

    testrun(srtp_profiles_supported("SRTP_AEAD_AES_256_GCM"));
    testrun(srtp_profiles_supported("SRTP_AEAD_AES_128_GCM"));
    testrun(srtp_profiles_supported("SRTP_AES128_CM_SHA1_80"));
    testrun(!srtp_profiles_supported("SRTP_AES128_CM_SHA1_32"));

    testrun(srtp_profiles_supported(ov_ice_proxy_generic_dtls_SRTP_PROFILES));
    testrun(srtp_profiles_supported(TEST_PROFILES));
    testrun(!srtp_profiles_supported(
        "SRTP_AES128_CM_SHA1_32:SRTP_AES128_CM_SHA1_32"));

    // profiles of OpenSSL without SRTP policy of the proxy
    testrun(!srtp_profiles_supported("SRTP_NULL_SHA1_80"));
    testrun(!srtp_profiles_supported("SRTP_AES256_CM_SHA1_80"));
    testrun(!srtp_profiles_supported(
        "SRTP_AES128_CM_SHA1_80:SRTP_NULL_SHA1_80"));
    testrun(!srtp_profiles_supported(
        "SRTP_NULL_SHA1_80:SRTP_AES128_CM_SHA1_80"));
    testrun(!srtp_profiles_supported(
        "SRTP_AEAD_AES_256_GCM:SRTP_AES256_CM_SHA1_80:SRTP_AEAD_AES_128_GCM"));

    // names must match as a whole
    testrun(!srtp_profiles_supported("SRTP_AES128_CM_SHA1_8"));
    testrun(!srtp_profiles_supported("SRTP_AES128_CM_SHA1_800"));
    testrun(!srtp_profiles_supported("SRTP_AEAD_AES_256_GC"));
    testrun(!srtp_profiles_supported("XSRTP_AEAD_AES_256_GCM"));
    testrun(!srtp_profiles_supported("srtp_aead_aes_256_gcm"));
    testrun(!srtp_profiles_supported(" SRTP_AEAD_AES_256_GCM"));
    testrun(!srtp_profiles_supported("SRTP_AEAD_AES_256_GCM "));
    testrun(!srtp_profiles_supported(
        "SRTP_AEAD_AES_256_GCM, SRTP_AES128_CM_SHA1_80"));

    // empty items of the list
    testrun(!srtp_profiles_supported(":"));
    testrun(!srtp_profiles_supported("SRTP_AEAD_AES_256_GCM:"));
    testrun(!srtp_profiles_supported(":SRTP_AEAD_AES_256_GCM"));
    testrun(!srtp_profiles_supported(
        "SRTP_AEAD_AES_256_GCM::SRTP_AES128_CM_SHA1_80"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_create_fingerprint_cert(void) {

    char out[ov_ice_proxy_generic_dtls_FINGERPRINT_MAX] = {0};

    testrun(!create_fingerprint_cert(NULL, OV_HASH_SHA256, out));
    testrun(!create_fingerprint_cert(OV_TEST_CERT, OV_HASH_SHA256, NULL));
    testrun(!create_fingerprint_cert("/no/such/certificate.crt",
                                     OV_HASH_SHA256, out));

    // a key is no certificate
    testrun(!create_fingerprint_cert(OV_TEST_CERT_KEY, OV_HASH_SHA256, out));

    testrun(!create_fingerprint_cert(OV_TEST_CERT, OV_HASH_UNSPEC, out));

    /* "<hash of RFC 8122> <digest of the certificate, hex in upper case>" */

    testrun(create_fingerprint_cert(OV_TEST_CERT, OV_HASH_SHA256, out));
    testrun(strlen("sha-256 ") + 32 * 3 - 1 == strlen(out));

    const char *expect =
        fingerprint_of(OV_TEST_CERT, EVP_sha256(), "sha-256", false);
    testrun(expect);
    testrun(0 == strcmp(expect, out));

    testrun(create_fingerprint_cert(OV_TEST_CERT, OV_HASH_SHA512, out));
    expect = fingerprint_of(OV_TEST_CERT, EVP_sha512(), "sha-512", false);
    testrun(expect);
    testrun(0 == strcmp(expect, out));
    testrun(strlen(out) < sizeof(out));

    testrun(create_fingerprint_cert(OV_TEST_CERT, OV_HASH_SHA384, out));
    expect = fingerprint_of(OV_TEST_CERT, EVP_sha384(), "sha-384", false);
    testrun(expect);
    testrun(0 == strcmp(expect, out));

    // of the certificate given
    testrun(create_fingerprint_cert(OV_TEST_CERT_ONE, OV_HASH_SHA256, out));
    expect = fingerprint_of(OV_TEST_CERT_ONE, EVP_sha256(), "sha-256", false);
    testrun(expect);
    testrun(0 == strcmp(expect, out));
    testrun(0 != strcmp(fingerprint_of_test_cert(), out));

    /* The fingerprint of the proxy is the SHA-256 one of its certificate,
     * as announced with the SDP of a session */

    Setup t = {0};
    testrun(setup(&t));

    testrun(0 == strcmp(fingerprint_of_test_cert(), t.proxy->dtls.fingerprint));

    const char *announced = ov_sdp_attribute_get(
        t.offer->description->attributes, OV_KEY_FINGERPRINT);
    testrun(announced);
    testrun(0 == strcmp(fingerprint_of_test_cert(), announced));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_dtls_filter(void) {

    // no proxy yet: no method, no BIO
    testrun(0 == g_mux_dtls_filter.users);
    testrun(NULL == g_mux_dtls_filter.method);
    testrun(NULL == dtls_filter_pair_bio_create(NULL));

    Setup t = {0};
    testrun(setup(&t));

    // the proxy is a user of the filter
    testrun(t.proxy->dtls_filter);
    testrun(1 == g_mux_dtls_filter.users);
    testrun(NULL != g_mux_dtls_filter.method);

    testrun(dtls_filter_init());
    testrun(2 == g_mux_dtls_filter.users);

    BIO_METHOD *method = g_mux_dtls_filter.method;
    dtls_filter_deinit();
    testrun(1 == g_mux_dtls_filter.users);
    testrun(method == g_mux_dtls_filter.method);

    /* The BIO of a pair: each write is a datagram to the address of the
     * pair */

    BIO *bio = dtls_filter_pair_bio_create(t.pair);
    testrun(bio);
    testrun(1 == g_mux_dtls_filter.active_bios);
    testrun(t.pair == BIO_get_data(bio));

    uint8_t data[300] = {0};
    for (size_t i = 0; i < sizeof(data); i++)
        data[i] = (uint8_t)i;

    testrun(-1 == dtls_bio_write(NULL, (char *)data, 10));
    testrun(-1 == dtls_bio_write(bio, NULL, 10));
    testrun(-1 == dtls_bio_write(bio, (char *)data, 0));
    testrun(-1 == dtls_bio_write(bio, (char *)data, -1));
    testrun(0 == peer_read(&t.peer, 0));

    testrun(sizeof(data) == (size_t)BIO_write(bio, data, sizeof(data)));
    testrun(10 == BIO_write(bio, data, 10));

    uint8_t in[1000] = {0};
    struct pollfd pfd = {.fd = t.peer.socket, .events = POLLIN};

    testrun(1 == poll(&pfd, 1, WAIT_SOME));
    testrun(sizeof(data) == (size_t)recv(t.peer.socket, in, sizeof(in), 0));
    testrun(0 == memcmp(in, data, sizeof(data)));

    testrun(1 == poll(&pfd, 1, WAIT_SOME));
    testrun(10 == recv(t.peer.socket, in, sizeof(in), 0));
    testrun(0 == memcmp(in, data, 10));

    // a pair which cannot be sent to
    Pair *broken = pair_create(t.stream);
    testrun(broken);
    broken->remote.socket =
        (ov_socket_data){.host = "not an address", .port = 1};
    BIO_set_data(bio, broken);
    testrun(-1 == dtls_bio_write(bio, (char *)data, 10));

    /* Nothing was sent, for a reason which is not of the socket: whatever
     * errno was left by an earlier call (EAGAIN of the last read of the
     * event loop) does not make it a write to be repeated */
    errno = EAGAIN;
    testrun(-1 == dtls_bio_write(bio, (char *)data, 10));
    testrun(!BIO_should_retry(bio));

    // no pair at all
    BIO_set_data(bio, NULL);
    testrun(-1 == dtls_bio_write(bio, (char *)data, 10));
    testrun(0 == peer_read(&t.peer, 0));

    testrun(1 == BIO_free(bio));
    testrun(0 == g_mux_dtls_filter.active_bios);

    setup_clear(&t);

    // gone with its last user
    testrun(0 == g_mux_dtls_filter.users);
    testrun(NULL == g_mux_dtls_filter.method);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_srtp_unset_data(void) {

    Setup t = {0};
    testrun(setup(&t));

    Pair *pair = t.pair;

    testrun(!srtp_unset_data(NULL));

    pair->srtp.ready = true;
    pair->srtp.profile = strdup("SRTP_AES128_CM_SHA1_80");
    pair->srtp.key_len = 16;
    pair->srtp.salt_len = 14;
    memset(pair->srtp.server.key, 1, OV_ICE_PROXY_SRTP_KEY_MAX);
    memset(pair->srtp.client.key, 2, OV_ICE_PROXY_SRTP_KEY_MAX);
    memset(pair->srtp.server.salt, 3, OV_ICE_PROXY_SRTP_SALT_MAX);
    memset(pair->srtp.client.salt, 4, OV_ICE_PROXY_SRTP_SALT_MAX);

    testrun(srtp_unset_data(pair));

    testrun(!pair->srtp.ready);
    testrun(NULL == pair->srtp.profile);
    testrun(is_zero(pair->srtp.server.key, OV_ICE_PROXY_SRTP_KEY_MAX));
    testrun(is_zero(pair->srtp.client.key, OV_ICE_PROXY_SRTP_KEY_MAX));
    testrun(is_zero(pair->srtp.server.salt, OV_ICE_PROXY_SRTP_SALT_MAX));
    testrun(is_zero(pair->srtp.client.salt, OV_ICE_PROXY_SRTP_SALT_MAX));

    // the sizes of the buffers, for the next export of keys
    testrun(OV_ICE_PROXY_SRTP_KEY_MAX == pair->srtp.key_len);
    testrun(OV_ICE_PROXY_SRTP_SALT_MAX == pair->srtp.salt_len);

    // again
    testrun(srtp_unset_data(pair));
    testrun(NULL == pair->srtp.profile);

    /* dtls_drop of a pair without DTLS */

    dtls_drop(NULL);
    dtls_drop(pair);
    testrun(pair_is_clear(pair));

    testrun(!get_profile(NULL));
    testrun(!get_profile(pair));
    testrun(pair_is_clear(pair));
    testrun(OV_ICE_PROXY_GENERIC_INIT == t.stream->state_protocol.dtls);

    testrun(!dtls_retransmit_timer(0, NULL));
    testrun(dtls_retransmit_timer(0, pair));
    testrun(OV_TIMER_INVALID == pair->dtls.timer);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_configure_dtls(void) {

    Setup t = {0};
    testrun(setup(&t));

    ov_ice_proxy *proxy = t.proxy;
    ov_ice_proxy_generic_config *config = &proxy->public.config;

    // configured with the proxy
    testrun(proxy->dtls.ctx);
    testrun(proxy->dtls.cookies);
    testrun(OV_TIMER_INVALID != proxy->timer.dtls_key_renew);

    // a peer MUST present a certificate, its fingerprint is checked
    testrun((SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT) ==
            SSL_CTX_get_verify_mode(proxy->dtls.ctx));

    // again: the context and the cookies are kept, the timer is not leaked
    SSL_CTX *ctx = proxy->dtls.ctx;
    ov_ice_proxy_generic_dtls_cookie_store *cookies = proxy->dtls.cookies;

    testrun(configure_dtls(proxy));
    testrun(ctx == proxy->dtls.ctx);
    testrun(cookies == proxy->dtls.cookies);
    testrun(OV_TIMER_INVALID != proxy->timer.dtls_key_renew);

    /* Without certificate, or key */

    char cert[PATH_MAX] = {0};
    char key[PATH_MAX] = {0};
    char profile[OV_ICE_SRTP_PROFILE_MAX] = {0};
    snprintf(cert, sizeof(cert), "%s", config->config.dtls.cert);
    snprintf(key, sizeof(key), "%s", config->config.dtls.key);
    snprintf(profile, sizeof(profile), "%s", config->config.dtls.srtp.profile);

    strcpy(config->config.dtls.cert, "/no/such/certificate.crt");
    testrun(!configure_dtls(proxy));
    testrun(OV_TIMER_INVALID == proxy->timer.dtls_key_renew);

    strcpy(config->config.dtls.cert, cert);
    strcpy(config->config.dtls.key, "/no/such/certificate.key");
    testrun(!configure_dtls(proxy));
    testrun(OV_TIMER_INVALID == proxy->timer.dtls_key_renew);

    // a key of another certificate
    strcpy(config->config.dtls.key, OV_TEST_CERT_ONE_KEY);
    testrun(!configure_dtls(proxy));
    testrun(OV_TIMER_INVALID == proxy->timer.dtls_key_renew);

    strcpy(config->config.dtls.key, key);

    /* With SRTP profiles unknown to OpenSSL */

    strcpy(config->config.dtls.srtp.profile, "SRTP_UNKNOWN");
    testrun(!configure_dtls(proxy));

    strcpy(config->config.dtls.srtp.profile, profile);
    testrun(configure_dtls(proxy));
    testrun(ctx == proxy->dtls.ctx);
    testrun(OV_TIMER_INVALID != proxy->timer.dtls_key_renew);

    /* The keys of the cookies are renewed by a timer, which is set again */

    ov_ice_proxy_generic other = {.magic_bytes =
                                      OV_ICE_PROXY_GENERIC_MAGIC_BYTES,
                                  .type = 0x4242};

    testrun(!renew_dtls_keys(0, NULL));
    testrun(!renew_dtls_keys(0, &other));

    // the timer of the proxy is called by the test
    testrun(ov_event_loop_timer_unset(t.loop, proxy->timer.dtls_key_renew,
                                      NULL));
    testrun(renew_dtls_keys(0, proxy));
    testrun(OV_TIMER_INVALID != proxy->timer.dtls_key_renew);
    testrun(cookies == proxy->dtls.cookies);

    // the proxy configured again still works
    testrun(register_pair(t.pair));
    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&t.peer, 20));
    testrun(t.pair->dtls.handshaked);
    testrun(t.pair->srtp.ready);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_io_external_ssl_ignored(void) {

    Setup t = {0};
    testrun(setup(&t));

    ov_ice_proxy *proxy = t.proxy;
    Pair *pair = t.pair;

    // the ClientHello of the peer, kept
    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));
    t.peer.hold = true;
    testrun(!peer_handshake(&t.peer, 1));
    testrun(1 == t.peer.sent);
    testrun(22 == t.peer.last[0]);

    uint8_t hello[4096] = {0};
    size_t size = t.peer.last_size;

    memcpy(hello, t.peer.last, size);
    testrun(!io_external_ssl(NULL, hello, size, &t.peer.addr));
    testrun(!io_external_ssl(proxy, NULL, size, &t.peer.addr));
    testrun(!io_external_ssl(proxy, hello, 0, &t.peer.addr));
    testrun(!io_external_ssl(proxy, hello, size, NULL));

    /* The address is a candidate of the stream, but no STUN check was
     * authenticated for it: DTLS is not answered, nothing is kept */

    testrun(NULL == get_stream_by_remote(proxy, &t.peer.addr));
    testrun(pair == get_pair_by_remote(t.stream, &t.peer.addr));

    for (int i = 0; i < 3; i++) {
        memcpy(hello, t.peer.last, size);
        testrun(io_external_ssl(proxy, hello, size, &t.peer.addr));
    }

    testrun(0 == peer_read(&t.peer, 0));
    testrun(pair_is_clear(pair));
    testrun(OV_ICE_PROXY_GENERIC_INIT == t.stream->state_protocol.dtls);

    /* An address registered for the stream, but of no pair of it */

    Peer other = {0};
    testrun(peer_open(&other, &t));

    Pair *pair2 = add_pair(&t, &other);
    testrun(pair2);
    testrun(register_pair(pair2));
    testrun(t.stream == get_stream_by_remote(proxy, &other.addr));

    pair2->remote.socket.port++;
    testrun(NULL == get_pair_by_remote(t.stream, &other.addr));

    memcpy(hello, t.peer.last, size);
    testrun(io_external_ssl(proxy, hello, size, &other.addr));
    testrun(0 == peer_read(&other, 0));
    testrun(pair_is_clear(pair2));

    pair2->remote.socket.port--;

    // the address of the candidate still gets no answer
    memcpy(hello, t.peer.last, size);
    testrun(io_external_ssl(proxy, hello, size, &t.peer.addr));
    testrun(0 == peer_read(&t.peer, 0));
    testrun(pair_is_clear(pair));

    /* With the address registered the ClientHello is answered: with a
     * HelloVerifyRequest, and without any state kept for it */

    testrun(register_pair(pair));

    memcpy(hello, t.peer.last, size);
    testrun(io_external_ssl(proxy, hello, size, &t.peer.addr));

    t.peer.read = NULL;
    testrun(1 == peer_read(&t.peer, 1));
    testrun(22 == t.peer.head[0]);
    testrun(3 == t.peer.head[13]);
    testrun(pair_is_clear(pair));
    testrun(0 == peer_read(&other, 0));

    peer_close(&other);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cookie_exchange(void) {

    /* DTLS 1.2: the handshake starts once the peer returned the cookie of
     * the proxy (RFC 6347 4.2.1), nothing is kept for a peer before */

    Setup t = {0};
    testrun(setup(&t));

    ov_ice_proxy *proxy = t.proxy;
    Pair *pair = t.pair;

    testrun(register_pair(pair));

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));

    /* ClientHello without cookie: HelloVerifyRequest */

    testrun(!peer_handshake(&t.peer, 1));
    testrun(1 == t.peer.sent);
    testrun(1 == t.peer.received);
    testrun(22 == t.peer.head[0]);
    testrun(3 == t.peer.head[13]);

    testrun(pair_is_clear(pair));
    testrun(OV_ICE_PROXY_GENERIC_INIT == t.stream->state_protocol.dtls);

    /* ClientHello with the cookie: the handshake starts, the first flight
     * of the proxy is sent */

    testrun(!peer_handshake(&t.peer, 1));
    testrun(2 == t.peer.sent);
    testrun(1 < t.peer.received);

    testrun(NULL != pair->dtls.ssl);
    testrun(NULL != pair->dtls.read);
    testrun(NULL != pair->dtls.write);
    testrun(OV_ICE_PROXY_GENERIC_DTLS_PASSIVE == pair->dtls.type);
    testrun(1 == SSL_is_server(pair->dtls.ssl));
    testrun(!pair->dtls.handshaked);
    testrun(!pair->srtp.ready);
    testrun(NULL == pair->srtp.profile);
    testrun(OV_ICE_PROXY_GENERIC_INIT == t.stream->state_protocol.dtls);

    // lost flights are sent again by a timer
    testrun(OV_TIMER_INVALID != pair->dtls.timer);

    // no keys before the handshake is done
    testrun(!get_profile(pair));
    testrun(NULL != pair->dtls.ssl);
    testrun(!pair->srtp.ready);

    /* The cookie is valid for the address of the peer only: the same
     * ClientHello of another address is not accepted */

    uint8_t hello[4096] = {0};
    size_t size = t.peer.last_size;
    memcpy(hello, t.peer.last, size);
    testrun(22 == hello[0]);
    testrun(1 == hello[13]);

    Peer other = {0};
    testrun(peer_open(&other, &t));

    Pair *pair2 = add_pair(&t, &other);
    testrun(pair2);
    testrun(register_pair(pair2));

    testrun(io_external_ssl(proxy, hello, size, &other.addr));

    testrun(1 == peer_read(&other, 1));
    testrun(22 == other.head[0]);
    testrun(3 == other.head[13]);
    testrun(pair_is_clear(pair2));
    testrun(NULL != pair->dtls.ssl);

    /* The timer of the flights: nothing timed out yet, the timer is set
     * again */

    SSL *ssl = pair->dtls.ssl;
    uint32_t timer = pair->dtls.timer;
    testrun(ov_event_loop_timer_unset(t.loop, timer, NULL));
    testrun(dtls_retransmit_timer(timer, pair));
    testrun(ssl == pair->dtls.ssl);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);

    /* The handshake of the peer goes on */

    testrun(peer_handshake(&t.peer, 20));

    testrun(ssl == pair->dtls.ssl);
    testrun(pair->dtls.handshaked);
    testrun(0 == strcmp("DTLSv1.2", SSL_get_version(pair->dtls.ssl)));
    testrun(pair->srtp.ready);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == t.stream->state_protocol.dtls);

    // nothing to send again
    testrun(OV_TIMER_INVALID == pair->dtls.timer);
    testrun(dtls_retransmit_timer(0, pair));
    testrun(OV_TIMER_INVALID == pair->dtls.timer);
    testrun(ssl == pair->dtls.ssl);

    /* dtls_drop: of a handshake done */

    dtls_drop(pair);
    testrun(pair_is_clear(pair));

    // the keys of the pair are gone, the state of the stream is kept
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == t.stream->state_protocol.dtls);

    peer_close(&other);
    setup_clear(&t);

    /* dtls_drop: of a handshake in progress, with its timer */

    testrun(setup(&t));
    pair = t.pair;
    testrun(register_pair(pair));

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));
    testrun(!peer_handshake(&t.peer, 2));
    testrun(NULL != pair->dtls.ssl);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);

    dtls_drop(pair);
    testrun(pair_is_clear(pair));
    dtls_drop(pair);
    testrun(pair_is_clear(pair));

    // the loop has no timer left for the pair
    t.loop->run(t.loop, 2000);
    testrun(pair_is_clear(pair));
    testrun(OV_ICE_PROXY_GENERIC_INIT == t.stream->state_protocol.dtls);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cookie_keys_renewed(void) {

    /* The keys of the cookies are renewed while handshakes are on their way:
     * a cookie of the keys before is accepted, an older one is not, the peer
     * is asked again then. */

    for (int renewals = 1; renewals <= 2; renewals++) {

        Setup t = {0};
        testrun(setup(&t));

        Pair *pair = t.pair;
        testrun(register_pair(pair));

        testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, true));

        testrun(!peer_handshake(&t.peer, 1));
        testrun(3 == t.peer.head[13]);

        // the ClientHello with the cookie is kept
        t.peer.hold = true;
        ERR_clear_error();
        testrun(1 != SSL_do_handshake(t.peer.ssl));
        testrun(2 == t.peer.sent);
        t.peer.hold = false;

        for (int i = 0; i < renewals; i++) {
            testrun(ov_event_loop_timer_unset(
                t.loop, t.proxy->timer.dtls_key_renew, NULL));
            testrun(renew_dtls_keys(0, t.proxy));
            testrun(OV_TIMER_INVALID != t.proxy->timer.dtls_key_renew);
        }

        uint8_t hello[4096] = {0};
        memcpy(hello, t.peer.last, t.peer.last_size);
        testrun(
            io_external_ssl(t.proxy, hello, t.peer.last_size, &t.peer.addr));

        if (1 == renewals) {

            // accepted: the handshake started
            testrun(NULL != pair->dtls.ssl);
            testrun(1 < peer_read(&t.peer, 2));

        } else {

            // another HelloVerifyRequest, nothing kept
            testrun(pair_is_clear(pair));
            testrun(1 == peer_read(&t.peer, 1));
            testrun(22 == t.peer.head[0]);
            testrun(3 == t.peer.head[13]);

            // a handshake started anew gets a cookie of the new keys
            testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT,
                              OV_TEST_CERT_KEY, true));
        }

        testrun(peer_handshake(&t.peer, 20));
        testrun(pair->dtls.handshaked);
        testrun(pair->srtp.ready);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED ==
                t.stream->state_protocol.dtls);

        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_handshake(void) {

    Setup t = {0};
    testrun(setup(&t));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    testrun(pair_is_clear(pair));
    testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.srtp);

    // a STUN check of the address was authenticated
    testrun(register_pair(pair));

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&t.peer, 20));

    /* The association of the pair: the proxy is the server */

    testrun(NULL != pair->dtls.ssl);
    testrun(pair->dtls.handshaked);
    testrun(1 == SSL_is_init_finished(pair->dtls.ssl));
    testrun(1 == SSL_is_server(pair->dtls.ssl));
    testrun(OV_ICE_PROXY_GENERIC_DTLS_PASSIVE == pair->dtls.type);
    testrun(OV_TIMER_INVALID == pair->dtls.timer);
    testrun(0 == strcmp(SSL_get_version(t.peer.ssl),
                        SSL_get_version(pair->dtls.ssl)));

    // the peer presented its certificate
    X509 *cert = SSL_get_peer_certificate(pair->dtls.ssl);
    testrun(cert);
    X509_free(cert);

    /* The SRTP keys of the pair are the ones of the peer, of the first
     * profile of the proxy the peer offers */

    Keys keys = {0};
    testrun(peer_keys(&t.peer, &keys));
    testrun(0 == strcmp("SRTP_AEAD_AES_256_GCM", keys.profile));
    testrun(pair_has_keys(pair, &keys));
    testrun(32 == pair->srtp.key_len);
    testrun(12 == pair->srtp.salt_len);
    testrun(0 != memcmp(pair->srtp.client.key, pair->srtp.server.key, 32));

    /* DTLS of the stream is completed. No pair is selected by STUN yet:
     * the stream has no SRTP keys, and is not completed */

    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);
    testrun(NULL == stream->selected);
    testrun(stream_has_no_keys(stream));
    testrun(OV_TIMER_INVALID == session->timer.report);

    uint8_t packet[112] = {0x80, 100};
    testrun(-1 == ov_ice_proxy_generic_stream_send(t.generic, t.id, 0, packet,
                                                   sizeof(packet)));

    /* STUN selects the pair: the keys of the pair are the keys of the
     * stream, the stream is completed */

    select_pair(&t, pair);
    testrun(stream_callback_selected_ready(stream));

    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);
    testrun(stream_has_keys(stream, &keys));
    testrun(media_roundtrip(&t, &t.peer, &keys));

    run_for_report(&t);
    testrun(1 == events.completed);
    testrun(0 == events.failed);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_handshake_of_selected_pair(void) {

    /* STUN is done first: the stream is completed with the handshake */

    Setup t = {0};
    testrun(setup(&t));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    testrun(register_pair(pair));
    select_pair(&t, pair);

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&t.peer, 20));

    Keys keys = {0};
    testrun(peer_keys(&t.peer, &keys));
    testrun(pair_has_keys(pair, &keys));

    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);

    /* The SRTP policies of the stream: the SSRC of the peer comes in, the
     * SSRC of the stream goes out */

    testrun(stream_has_keys(stream, &keys));
    testrun(ssrc_specific == stream->local.policy.ssrc.type);
    testrun(TEST_SSRC == stream->local.policy.ssrc.value);
    testrun(stream->local.key == stream->local.policy.key);
    testrun(ssrc_specific == stream->remote.policy.ssrc.type);
    testrun(stream->local.ssrc == stream->remote.policy.ssrc.value);
    testrun(stream->remote.key == stream->remote.policy.key);

    testrun(media_roundtrip(&t, &t.peer, &keys));

    // reported once, from the event loop
    testrun(0 == events.completed);
    run_for_report(&t);
    t.loop->run(t.loop, 2000);
    testrun(1 == events.completed);
    testrun(0 == events.failed);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_handshake_profiles(void) {

    struct {

        const char *proxy; // NULL for the default
        const char *peer;
        const char *expect; // NULL if none
        uint32_t key_len;
        uint32_t salt_len;

    } tests[] = {

        {NULL, "SRTP_AEAD_AES_256_GCM", "SRTP_AEAD_AES_256_GCM", 32, 12},
        {NULL, "SRTP_AEAD_AES_128_GCM", "SRTP_AEAD_AES_128_GCM", 16, 12},
        {NULL, "SRTP_AES128_CM_SHA1_80", "SRTP_AES128_CM_SHA1_80", 16, 14},

        // the order of the proxy counts
        {NULL, "SRTP_AES128_CM_SHA1_80:SRTP_AEAD_AES_128_GCM",
         "SRTP_AEAD_AES_128_GCM", 16, 12},
        {"SRTP_AES128_CM_SHA1_80:SRTP_AEAD_AES_256_GCM", TEST_PROFILES,
         "SRTP_AES128_CM_SHA1_80", 16, 14},

        // no profile in common: no SRTP
        {NULL, "SRTP_AES128_CM_SHA1_32", NULL, 0, 0},
        {"SRTP_AEAD_AES_256_GCM", "SRTP_AES128_CM_SHA1_80", NULL, 0, 0},
    };

    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {

        Setup t = {0};
        testrun(setup_config(&t, NULL, tests[i].proxy));

        Stream *stream = t.stream;
        Pair *pair = t.pair;

        testrun(register_pair(pair));
        select_pair(&t, pair);

        testrun(peer_dtls(&t.peer, tests[i].peer, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, false));

        peer_handshake(&t.peer, 20);

        if (tests[i].expect) {

            Keys keys = {0};
            testrun(1 == SSL_is_init_finished(t.peer.ssl));
            testrun(peer_keys(&t.peer, &keys));
            testrun(0 == strcmp(tests[i].expect, keys.profile));
            testrun(pair_has_keys(pair, &keys));
            testrun(tests[i].key_len == pair->srtp.key_len);
            testrun(tests[i].salt_len == pair->srtp.salt_len);

            testrun(OV_ICE_PROXY_GENERIC_COMPLETED ==
                    stream->state_protocol.dtls);
            testrun(OV_ICE_PROXY_GENERIC_COMPLETED ==
                    stream->state_protocol.srtp);
            testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
            testrun(stream_has_keys(stream, &keys));
            testrun(media_roundtrip(&t, &t.peer, &keys));

        } else {

            // without keys there is no media
            testrun(!pair->srtp.ready);
            testrun(NULL == pair->srtp.profile);
            testrun(OV_ICE_PROXY_GENERIC_COMPLETED !=
                    stream->state_protocol.srtp);
            testrun(OV_ICE_PROXY_GENERIC_COMPLETED != stream->state);
            testrun(stream_has_no_keys(stream));

            uint8_t packet[112] = {0x80, 100};
            testrun(-1 == ov_ice_proxy_generic_stream_send(
                              t.generic, t.id, 0, packet, sizeof(packet)));
        }

        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A failed DTLS of a pair of the stream of the setup: nothing of the peer is
 * kept, the stream has no keys, no media is sent. The stream itself did not
 * fail: it waits for the peer of the SDP, up to the timeout of the session. */
static bool dtls_failed(Setup *t, Pair *pair) {

    uint8_t packet[112] = {0x80, 100};

    return pair_is_clear(pair) &&
           (OV_ICE_PROXY_GENERIC_INIT == t->stream->state_protocol.dtls) &&
           (OV_ICE_PROXY_GENERIC_COMPLETED != t->stream->state_protocol.srtp) &&
           (OV_ICE_PROXY_GENERIC_RUNNING == t->stream->state) &&
           (OV_ICE_PROXY_GENERIC_RUNNING == t->session->state) &&
           stream_has_no_keys(t->stream) &&
           (-1 == ov_ice_proxy_generic_stream_send(t->generic, t->id, 0, packet,
                                                   sizeof(packet)));
}

/*----------------------------------------------------------------------------*/

typedef struct {

    const char *name;
    char fingerprint[400]; // of the SDP
    const char *cert;      // of the peer
    const char *key;
    bool ok;

} FingerprintTest;

/*----------------------------------------------------------------------------*/

static FingerprintTest fingerprint_test(const char *name, const char *fp,
                                        bool other_cert, bool ok) {

    FingerprintTest test = {.name = name, .ok = ok};

    snprintf(test.fingerprint, sizeof(test.fingerprint), "%s", fp ? fp : "");
    test.cert = other_cert ? OV_TEST_CERT_ONE : OV_TEST_CERT;
    test.key = other_cert ? OV_TEST_CERT_ONE_KEY : OV_TEST_CERT_KEY;
    return test;
}

/*----------------------------------------------------------------------------*/

int test_fingerprint(void) {

    /* The certificate of the peer is self signed: the peer is the one of
     * the SDP only if the certificate of the handshake has the fingerprint
     * of the SDP (RFC 8122, RFC 5763 5). Otherwise the association is
     * dropped, and no SRTP keys are exported. */

    const char *cert = OV_TEST_CERT;

    FingerprintTest tests[20] = {0};
    size_t count = 0;

    /* Accepted */

    tests[count++] = fingerprint_test(
        "sha-256", fingerprint_of(cert, EVP_sha256(), "sha-256", false), false,
        true);

    tests[count++] = fingerprint_test(
        "sha-256, lower case",
        fingerprint_of(cert, EVP_sha256(), "sha-256", true), false, true);

    tests[count++] = fingerprint_test(
        "SHA-256", fingerprint_of(cert, EVP_sha256(), "SHA-256", false), false,
        true);

    tests[count++] = fingerprint_test(
        "sha-224", fingerprint_of(cert, EVP_sha224(), "sha-224", false), false,
        false);

    tests[count++] = fingerprint_test(
        "sha-384", fingerprint_of(cert, EVP_sha384(), "sha-384", false), false,
        true);

    tests[count++] = fingerprint_test(
        "sha-512", fingerprint_of(cert, EVP_sha512(), "sha-512", false), false,
        true);

    tests[count++] = fingerprint_test(
        "the other certificate",
        fingerprint_of(OV_TEST_CERT_ONE, EVP_sha256(), "sha-256", false), true,
        true);

    /* Refused */

    // the fingerprint of the SDP is of another certificate
    tests[count++] = fingerprint_test(
        "certificate of someone else",
        fingerprint_of(cert, EVP_sha256(), "sha-256", false), true, false);

    tests[count++] = fingerprint_test(
        "fingerprint of someone else",
        fingerprint_of(OV_TEST_CERT_ONE, EVP_sha512(), "sha-512", false), false,
        false);

    tests[count++] = fingerprint_test(
        "some fingerprint",
        "sha-256 "
        "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"
        "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF",
        false, false);

    // weak hashes are not accepted, even with the right digest (RFC 8122 5)
    tests[count++] = fingerprint_test(
        "sha-1", fingerprint_of(cert, EVP_sha1(), "sha-1", false), false,
        false);

    tests[count++] = fingerprint_test(
        "md5", fingerprint_of(cert, EVP_md5(), "md5", false), false, false);

    // the digest of one hash, named as another
    tests[count++] = fingerprint_test(
        "sha-256 named sha-512",
        fingerprint_of(cert, EVP_sha256(), "sha-512", false), false, false);

    tests[count++] = fingerprint_test(
        "sha-1 named sha-256",
        fingerprint_of(cert, EVP_sha1(), "sha-256", false), false, false);

    tests[count++] = fingerprint_test(
        "unknown hash", fingerprint_of(cert, EVP_sha256(), "sha-257", false),
        false, false);

    // part of the digest
    FingerprintTest part = fingerprint_test(
        "part of the digest",
        fingerprint_of(cert, EVP_sha256(), "sha-256", false), false, false);
    part.fingerprint[strlen(part.fingerprint) - 3] = 0;
    tests[count++] = part;

    // one bit of the digest
    FingerprintTest bit = fingerprint_test(
        "one bit flipped", fingerprint_of(cert, EVP_sha256(), "sha-256", false),
        false, false);
    char *last = bit.fingerprint + strlen(bit.fingerprint) - 1;
    *last = ('0' == *last) ? '1' : '0';
    tests[count++] = bit;

    // not of the form "<hash> <digest>"
    tests[count++] = fingerprint_test("no digest", "sha-256", false, false);

    FingerprintTest nospace = fingerprint_test(
        "no hash", fingerprint_of(cert, EVP_sha256(), "sha-256", false) + 8,
        false, false);
    tests[count++] = nospace;

    testrun(count <= sizeof(tests) / sizeof(tests[0]));

    for (size_t i = 0; i < count; i++) {

        Setup t = {0};
        testrun(0 != tests[i].fingerprint[0]);
        testrun(setup_config(&t, tests[i].fingerprint, NULL));

        Stream *stream = t.stream;
        Pair *pair = t.pair;

        // ICE is done for the pair
        testrun(register_pair(pair));
        select_pair(&t, pair);

        testrun(peer_dtls(&t.peer, TEST_PROFILES, tests[i].cert, tests[i].key,
                          false));

        /* The handshake itself is done either way: the certificate is
         * checked with the last message of the peer */

        peer_handshake(&t.peer, 20);
        peer_drain(&t.peer);

        bool ok = false;

        if (tests[i].ok) {

            Keys keys = {0};

            ok = (1 == SSL_is_init_finished(t.peer.ssl)) &&
                 peer_keys(&t.peer, &keys) && pair->dtls.handshaked &&
                 pair_has_keys(pair, &keys) &&
                 (OV_ICE_PROXY_GENERIC_COMPLETED ==
                  stream->state_protocol.dtls) &&
                 (OV_ICE_PROXY_GENERIC_COMPLETED ==
                  stream->state_protocol.srtp) &&
                 (OV_ICE_PROXY_GENERIC_COMPLETED == stream->state) &&
                 stream_has_keys(stream, &keys) &&
                 media_roundtrip(&t, &t.peer, &keys);

        } else {

            ok = dtls_failed(&t, pair);

            // STUN is not undone, the pair stays what it is
            ok = ok && (pair == stream->selected) &&
                 (OV_ICE_PROXY_GENERIC_COMPLETED ==
                  stream->state_protocol.stun);
        }

        if (!ok)
            testrun_log_failure("fingerprint %s", tests[i].name);

        testrun(ok);

        // the session reports its completion, a refused handshake is none
        if (tests[i].ok)
            run_for_report(&t);
        else
            t.loop->run(t.loop, 5000);

        testrun((tests[i].ok ? 1 : 0) == events.completed);
        testrun(0 == events.failed);

        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_fingerprint_dtls12(void) {

    /* As test_fingerprint, with the handshake of DTLS 1.2: the proxy sends
     * the last message there */

    struct {

        const char *cert;
        const char *key;
        bool ok;

    } tests[] = {{OV_TEST_CERT, OV_TEST_CERT_KEY, true},
                 {OV_TEST_CERT_ONE, OV_TEST_CERT_ONE_KEY, false}};

    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {

        Setup t = {0};
        testrun(setup(&t));

        Pair *pair = t.pair;

        testrun(register_pair(pair));
        select_pair(&t, pair);

        testrun(peer_dtls(&t.peer, TEST_PROFILES, tests[i].cert, tests[i].key,
                          true));

        peer_handshake(&t.peer, 20);
        peer_drain(&t.peer);

        if (tests[i].ok) {

            Keys keys = {0};
            testrun(peer_keys(&t.peer, &keys));
            testrun(0 == strcmp("DTLSv1.2", SSL_get_version(pair->dtls.ssl)));
            testrun(pair_has_keys(pair, &keys));
            testrun(stream_has_keys(t.stream, &keys));
            testrun(OV_ICE_PROXY_GENERIC_COMPLETED == t.stream->state);
            testrun(media_roundtrip(&t, &t.peer, &keys));

        } else {

            testrun(dtls_failed(&t, pair));
        }

        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_peer_without_certificate(void) {

    /* Without certificate there is no fingerprint to compare: the proxy
     * asks for one, and a peer which has none gets no keys */

    for (int dtls12 = 0; dtls12 < 2; dtls12++) {

        Setup t = {0};
        testrun(setup(&t));

        Stream *stream = t.stream;
        Pair *pair = t.pair;

        testrun(register_pair(pair));
        select_pair(&t, pair);

        testrun(peer_dtls(&t.peer, TEST_PROFILES, NULL, NULL, 1 == dtls12));

        peer_handshake(&t.peer, 20);
        peer_drain(&t.peer);

        testrun(pair_is_clear(pair));
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED != stream->state_protocol.dtls);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED != stream->state_protocol.srtp);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED != stream->state);
        testrun(stream_has_no_keys(stream));

        uint8_t packet[112] = {0x80, 100};
        testrun(-1 == ov_ice_proxy_generic_stream_send(t.generic, t.id, 0,
                                                       packet, sizeof(packet)));

        run_for_report(&t);
        testrun(0 == events.completed);

        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_foreign_certificate_of_another_pair(void) {

    /* The stream is completed with the pair selected. Another address got
     * a pair of the stream (e.g. a Binding request captured and sent again
     * from there), and a handshake with some certificate is done from it:
     * that association is dropped, the stream of the peer is not touched. */

    for (int dtls12 = 0; dtls12 < 2; dtls12++) {

        Setup t = {0};
        testrun(setup(&t));

        Session *session = t.session;
        Stream *stream = t.stream;
        Pair *pair = t.pair;

        testrun(register_pair(pair));
        select_pair(&t, pair);

        testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, false));
        testrun(peer_handshake(&t.peer, 20));

        Keys keys = {0};
        testrun(peer_keys(&t.peer, &keys));
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
        testrun(media_roundtrip(&t, &t.peer, &keys));

        Peer other = {0};
        testrun(peer_open(&other, &t));

        Pair *pair2 = add_pair(&t, &other);
        testrun(pair2);
        testrun(register_pair(pair2));

        testrun(peer_dtls(&other, TEST_PROFILES, OV_TEST_CERT_ONE,
                          OV_TEST_CERT_ONE_KEY, 1 == dtls12));
        peer_handshake(&other, 20);
        peer_drain(&other);

        // nothing of the other address is kept
        testrun(pair_is_clear(pair2));

        // the stream is what it was
        testrun(pair == stream->selected);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);
        testrun(pair_has_keys(pair, &keys));
        testrun(stream_has_keys(stream, &keys));
        testrun(media_roundtrip(&t, &t.peer, &keys));

        run_for_report(&t);
        t.loop->run(t.loop, 2000);
        testrun(1 == events.completed);
        testrun(0 == events.failed);

        peer_close(&other);
        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_foreign_certificate_before_completion(void) {

    /* As test_foreign_certificate_of_another_pair, while the stream is set
     * up: the handshake of some certificate from another address of the
     * stream is the failure of that pair, not of the stream. The peer of
     * the SDP completes its handshake afterwards. */

    for (int dtls12 = 0; dtls12 < 2; dtls12++) {

        Setup t = {0};
        testrun(setup(&t));

        Session *session = t.session;
        Stream *stream = t.stream;
        Pair *pair = t.pair;

        testrun(register_pair(pair));
        select_pair(&t, pair);

        Peer other = {0};
        testrun(peer_open(&other, &t));

        Pair *pair2 = add_pair(&t, &other);
        testrun(pair2);
        testrun(register_pair(pair2));

        testrun(peer_dtls(&other, TEST_PROFILES, OV_TEST_CERT_ONE,
                          OV_TEST_CERT_ONE_KEY, 1 == dtls12));
        peer_handshake(&other, 20);
        peer_drain(&other);

        // nothing of the other address is kept, nothing failed
        testrun(pair_is_clear(pair2));
        testrun(stream_has_no_keys(stream));
        testrun(OV_ICE_PROXY_GENERIC_FAILED != stream->state_protocol.dtls);
        testrun(OV_ICE_PROXY_GENERIC_FAILED != stream->state);
        testrun(OV_ICE_PROXY_GENERIC_RUNNING == session->state);

        t.loop->run(t.loop, 5000);
        testrun(0 == events.failed);

        // the peer of the SDP
        testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, false));
        testrun(peer_handshake(&t.peer, 20));

        Keys keys = {0};
        testrun(peer_keys(&t.peer, &keys));
        testrun(pair == stream->selected);
        testrun(pair_has_keys(pair, &keys));
        testrun(stream_has_keys(stream, &keys));
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);
        testrun(media_roundtrip(&t, &t.peer, &keys));

        run_for_report(&t);
        t.loop->run(t.loop, 2000);
        testrun(1 == events.completed);
        testrun(0 == events.failed);

        peer_close(&other);
        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_dtls_restart_of_another_pair(void) {

    /* The stream is completed with the pair selected. The peer starts a
     * new DTLS association (RFC 5763 6.6, e.g. after a restart) from
     * another address it was authenticated for: its certificate has the
     * fingerprint of the SDP, so its keys are the keys of the stream from
     * there on. The old ones are gone with the association of the peer. */

    for (int dtls12 = 0; dtls12 < 2; dtls12++) {

        Setup t = {0};
        testrun(setup(&t));

        Session *session = t.session;
        Stream *stream = t.stream;
        Pair *pair = t.pair;

        testrun(register_pair(pair));
        select_pair(&t, pair);

        testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, false));
        testrun(peer_handshake(&t.peer, 20));

        Keys keys = {0};
        testrun(peer_keys(&t.peer, &keys));
        testrun(stream_has_keys(stream, &keys));
        testrun(media_roundtrip(&t, &t.peer, &keys));

        Peer other = {0};
        testrun(peer_open(&other, &t));

        Pair *pair2 = add_pair(&t, &other);
        testrun(pair2);
        testrun(register_pair(pair2));

        testrun(peer_dtls(&other, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, 1 == dtls12));
        testrun(peer_handshake(&other, 20));
        peer_drain(&other);

        Keys keys2 = {0};
        testrun(peer_keys(&other, &keys2));
        testrun(0 != memcmp(keys.client_key, keys2.client_key, keys.key_len));

        // STUN is not undone: the association moved to the pair selected
        testrun(pair == stream->selected);
        testrun(pair_has_keys(pair, &keys2));
        testrun(pair_is_clear(pair2));
        testrun(stream_has_keys(stream, &keys2));

        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);

        // media with the new keys, over the path STUN selected
        testrun(media_roundtrip(&t, &t.peer, &keys2));
        testrun(!media_roundtrip(&t, &t.peer, &keys));

        run_for_report(&t);
        t.loop->run(t.loop, 2000);
        testrun(1 == events.completed);
        testrun(0 == events.failed);

        peer_close(&other);
        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_dtls_of_another_pair(void) {

    /* STUN selected one pair, the DTLS handshake is done for another one:
     * all pairs of the stream belong to the one DTLS association of the
     * peer (RFC 8842 6), the association and its keys move to the pair
     * selected, as they do when STUN selects after DTLS */

    Setup t = {0};
    testrun(setup(&t));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    // another address of the peer, authenticated as well
    Peer other = {0};
    testrun(peer_open(&other, &t));

    Pair *pair2 = add_pair(&t, &other);
    testrun(pair2);

    testrun(register_pair(pair));
    testrun(register_pair(pair2));
    select_pair(&t, pair);

    testrun(peer_dtls(&other, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&other, 20));

    // the handshake of the other pair is the one of the pair selected
    Keys keys = {0};
    testrun(peer_keys(&other, &keys));
    testrun(pair->dtls.handshaked);
    testrun(pair_has_keys(pair, &keys));
    testrun(pair_is_clear(pair2));

    testrun(pair == stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);
    testrun(stream_has_keys(stream, &keys));

    // the media takes the path STUN selected, with the keys of the peer
    peer_drain(&other);
    testrun(media_roundtrip(&t, &t.peer, &keys));
    testrun(0 == peer_read(&other, 0));

    uint8_t packet[112] = {0x80, 100};

    run_for_report(&t);
    testrun(0 == events.failed);
    testrun(1 == events.completed);

    peer_close(&other);
    setup_clear(&t);

    /* DTLS is done first, for a pair STUN does not select afterwards: the
     * pair selected has no keys */

    testrun(setup(&t));

    stream = t.stream;
    pair = t.pair;

    testrun(peer_open(&other, &t));
    pair2 = add_pair(&t, &other);
    testrun(pair2);

    testrun(register_pair(pair));
    testrun(register_pair(pair2));

    testrun(peer_dtls(&other, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&other, 20));
    testrun(pair2->srtp.ready);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.srtp);

    select_pair(&t, pair);
    testrun(!stream_callback_selected_ready(stream));

    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state);
    testrun(stream_has_no_keys(stream));
    testrun(-1 == ov_ice_proxy_generic_stream_send(t.generic, t.id, 0, packet,
                                                   sizeof(packet)));

    peer_close(&other);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A datagram which is no DTLS of the association, routed to DTLS by its
 * first byte (RFC 7983) */
static bool garbage_in(Setup *t, const Peer *peer, uint8_t first, size_t size,
                       uint8_t fill) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};

    if (size > sizeof(buffer))
        return false;

    memset(buffer, fill, size);
    buffer[0] = first;

    return io_external_ssl(t->proxy, buffer, size, &peer->addr);
}

/*----------------------------------------------------------------------------*/

int test_garbage_before_handshake(void) {

    Setup t = {0};
    testrun(setup(&t));

    Pair *pair = t.pair;
    testrun(register_pair(pair));

    /* Whatever is no ClientHello gets no answer, and starts nothing */

    uint8_t first[] = {20, 21, 22, 23, 25, 63};
    size_t sizes[] = {1, 12, 13, 14, 60, 200, 1400};
    uint8_t fill[] = {0x00, 0xff, 0x01, 0xfe};

    for (size_t i = 0; i < sizeof(first); i++) {
        for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
            for (size_t f = 0; f < sizeof(fill); f++) {

                testrun(garbage_in(&t, &t.peer, first[i], sizes[k], fill[f]));
                testrun(pair_is_clear(pair));
            }
        }
    }

    testrun(0 == peer_read(&t.peer, 0));
    testrun(OV_ICE_PROXY_GENERIC_INIT == t.stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == t.stream->state);

    /* A ClientHello cut, and one changed */

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));
    t.peer.hold = true;
    testrun(!peer_handshake(&t.peer, 1));
    t.peer.hold = false;

    uint8_t hello[4096] = {0};
    size_t size = t.peer.last_size;
    testrun(size > 60);

    memcpy(hello, t.peer.last, size);
    testrun(io_external_ssl(t.proxy, hello, size / 2, &t.peer.addr));
    testrun(pair_is_clear(pair));

    memcpy(hello, t.peer.last, size);
    testrun(io_external_ssl(t.proxy, hello, 25, &t.peer.addr));
    testrun(pair_is_clear(pair));

    memcpy(hello, t.peer.last, size);
    hello[13] = 2;
    testrun(io_external_ssl(t.proxy, hello, size, &t.peer.addr));

    testrun(pair_is_clear(pair));
    testrun(0 == peer_read(&t.peer, 0));

    /* The peer is not locked out by any of it: its handshake is done */

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&t.peer, 20));

    Keys keys = {0};
    testrun(peer_keys(&t.peer, &keys));
    testrun(pair->dtls.handshaked);
    testrun(pair_has_keys(pair, &keys));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == t.stream->state_protocol.dtls);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_garbage_after_handshake(void) {

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;
    Pair *pair = t.pair;

    testrun(register_pair(pair));
    select_pair(&t, pair);

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&t.peer, 20));
    peer_drain(&t.peer);

    Keys keys = {0};
    testrun(peer_keys(&t.peer, &keys));
    testrun(pair_has_keys(pair, &keys));
    testrun(stream_has_keys(stream, &keys));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);

    SSL *ssl = pair->dtls.ssl;

    /* Records which are not of the association are dropped (RFC 6347
     * 4.1.2.7): the association and the keys stay as they are. Anyone may
     * send datagrams with the address of the peer. */

    uint8_t first[] = {20, 21, 22, 23, 24, 25, 26, 63};
    size_t sizes[] = {1, 12, 13, 14, 60, 200, 1400};
    uint8_t fill[] = {0x00, 0xff, 0x01, 0xfe};

    for (size_t i = 0; i < sizeof(first); i++) {
        for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
            for (size_t f = 0; f < sizeof(fill); f++) {

                testrun(garbage_in(&t, &t.peer, first[i], sizes[k], fill[f]));

                if (ssl != pair->dtls.ssl)
                    testrun_log_failure("dropped by %i, %zu bytes of %02x",
                                        first[i], sizes[k], fill[f]);

                testrun(ssl == pair->dtls.ssl);
                testrun(pair->dtls.handshaked);
            }
        }
    }

    // a ClientHello of someone else, with the address of the peer
    Peer other = {0};
    testrun(peer_open(&other, &t));
    testrun(peer_dtls(&other, TEST_PROFILES, OV_TEST_CERT_ONE,
                      OV_TEST_CERT_ONE_KEY, false));
    other.hold = true;
    testrun(!peer_handshake(&other, 1));
    testrun(0 < other.sent);

    uint8_t hello[4096] = {0};
    memcpy(hello, other.last, other.last_size);
    testrun(io_external_ssl(t.proxy, hello, other.last_size, &t.peer.addr));
    peer_close(&other);

    testrun(ssl == pair->dtls.ssl);
    testrun(pair->dtls.handshaked);
    testrun(pair_has_keys(pair, &keys));
    testrun(stream_has_keys(stream, &keys));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);

    // the media still runs
    testrun(media_roundtrip(&t, &t.peer, &keys));

    /* Application data of the peer is read, and nothing else */

    peer_drain(&t.peer);
    testrun(5 == SSL_write(t.peer.ssl, "hello", 5));
    testrun(ssl == pair->dtls.ssl);
    testrun(pair_has_keys(pair, &keys));
    testrun(0 == BIO_ctrl_pending(pair->dtls.read));

    /* The peer closes the association: the keys of the pair are dropped */

    SSL_shutdown(t.peer.ssl);
    testrun(pair_is_clear(pair));

    // a new handshake of the peer, with new keys for the stream
    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&t.peer, 20));
    peer_drain(&t.peer);

    Keys renewed = {0};
    testrun(peer_keys(&t.peer, &renewed));
    testrun(0 != memcmp(keys.client_key, renewed.client_key, keys.key_len));
    testrun(pair_has_keys(pair, &renewed));
    testrun(stream_has_keys(stream, &renewed));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
    testrun(media_roundtrip(&t, &t.peer, &renewed));

    /* Records which look like ones of the association, but are of someone
     * else: it does not end, however many are sent */

    ssl = pair->dtls.ssl;

    for (size_t i = 0; i < 3 * 400; i++) {

        // ChangeCipherSpec, handshake and data of the epoch of the keys
        static const uint8_t types[] = {20, 22, 23};
        static const uint8_t lengths[] = {1, 76, 200};

        uint8_t record[13 + 200] = {types[i % 3], 0xfe, 0xfd, 0, 1};
        record[9] = (uint8_t)(i >> 8);
        record[10] = (uint8_t)i;
        record[12] = lengths[i % 3];

        testrun(io_external_ssl(t.proxy, record, 13 + lengths[i % 3],
                                &t.peer.addr));
        testrun(ssl == pair->dtls.ssl);
    }

    testrun(pair_has_keys(pair, &renewed));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
    testrun(media_roundtrip(&t, &t.peer, &renewed));

    /* Data nobody reads is not collected without limit: the association is
     * dropped with more than 64k pending */

    uint8_t junk[1000] = {0};
    memset(junk, 0xff, sizeof(junk));
    junk[0] = 23;

    testrun(NULL != pair->dtls.ssl);
    for (int i = 0; i < 70; i++)
        testrun(sizeof(junk) ==
                (size_t)BIO_write(pair->dtls.read, junk, sizeof(junk)));

    testrun(65536 < BIO_ctrl_pending(pair->dtls.read));
    testrun(garbage_in(&t, &t.peer, 23, 100, 0xff));
    testrun(pair_is_clear(pair));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Keys of a pair, as exported by a handshake */
static void fake_keys(Pair *pair, const char *profile, uint32_t key_len,
                      uint32_t salt_len, ov_ice_proxy_generic_dtls_type type,
                      uint8_t seed) {

    pair->srtp.profile = ov_data_pointer_free(pair->srtp.profile);
    pair->srtp.profile = profile ? strdup(profile) : NULL;
    pair->srtp.ready = true;
    pair->srtp.key_len = key_len;
    pair->srtp.salt_len = salt_len;
    pair->dtls.type = type;

    for (size_t i = 0; i < OV_ICE_PROXY_SRTP_KEY_MAX; i++) {
        pair->srtp.server.key[i] = (uint8_t)(seed + i);
        pair->srtp.client.key[i] = (uint8_t)(seed + 0x40 + i);
    }

    for (size_t i = 0; i < OV_ICE_PROXY_SRTP_SALT_MAX; i++) {
        pair->srtp.server.salt[i] = (uint8_t)(seed + 0x80 + i);
        pair->srtp.client.salt[i] = (uint8_t)(seed + 0xc0 + i);
    }
}

/*----------------------------------------------------------------------------*/

static void reset_states(Stream *stream) {

    stream->state = OV_ICE_PROXY_GENERIC_RUNNING;
    stream->state_protocol.dtls = OV_ICE_PROXY_GENERIC_INIT;
    stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_INIT;
    stream->session->state = OV_ICE_PROXY_GENERIC_RUNNING;
}

/*----------------------------------------------------------------------------*/

int test_stream_callback_selected_ready(void) {

    Setup t = {0};
    testrun(setup(&t));

    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;

    testrun(!stream_callback_selected_ready(NULL));

    /* Without a pair selected, or without its keys, SRTP of the stream
     * fails */

    testrun(!stream_callback_selected_ready(stream));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == session->state);

    reset_states(stream);
    stream->selected = pair;

    testrun(!stream_callback_selected_ready(stream));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state);

    // key and salt do not fit the key of the policy
    reset_states(stream);
    fake_keys(pair, "SRTP_AES128_CM_SHA1_80", 40, 14,
              OV_ICE_PROXY_GENERIC_DTLS_PASSIVE, 1);
    testrun(!stream_callback_selected_ready(stream));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.srtp);
    testrun(stream_has_no_keys(stream));

    // a profile without policy
    reset_states(stream);
    fake_keys(pair, "SRTP_NULL_SHA1_80", 16, 14,
              OV_ICE_PROXY_GENERIC_DTLS_PASSIVE, 1);
    testrun(!stream_callback_selected_ready(stream));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.srtp);
    testrun(stream_has_no_keys(stream));

    // no role of DTLS
    reset_states(stream);
    fake_keys(pair, "SRTP_AES128_CM_SHA1_80", 16, 14, 0, 1);
    testrun(!stream_callback_selected_ready(stream));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.srtp);
    testrun(stream_has_no_keys(stream));

    // no SRTP session
    reset_states(stream);
    fake_keys(pair, "SRTP_AES128_CM_SHA1_80", 16, 14,
              OV_ICE_PROXY_GENERIC_DTLS_PASSIVE, 1);

    srtp_t in = session->srtp.in;
    session->srtp.in = NULL;
    testrun(!stream_callback_selected_ready(stream));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.srtp);
    session->srtp.in = in;

    srtp_t out = session->srtp.out;
    session->srtp.out = NULL;
    testrun(!stream_callback_selected_ready(stream));
    session->srtp.out = out;
    testrun(stream_has_no_keys(stream));

    /* The passive side: the stream receives with the key of the client,
     * and sends with the key of the server. Key and salt are joined. */

    struct {

        const char *profile;
        uint32_t key_len;
        uint32_t salt_len;

    } profiles[] = {{"SRTP_AEAD_AES_256_GCM", 32, 12},
                    {"SRTP_AEAD_AES_128_GCM", 16, 12},
                    {"SRTP_AES128_CM_SHA1_80", 16, 14}};

    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {

        uint32_t k = profiles[i].key_len;
        uint32_t s = profiles[i].salt_len;

        /* Keys again and again: the SRTP streams of the session are
         * replaced, e.g. for a new DTLS association */

        for (uint8_t seed = 1; seed < 4; seed++) {

            reset_states(stream);
            stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
            stream->state_protocol.dtls = OV_ICE_PROXY_GENERIC_COMPLETED;

            // of the round before
            if ((0 != i) || (1 != seed))
                stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_COMPLETED;

            fake_keys(pair, profiles[i].profile, k, s,
                      OV_ICE_PROXY_GENERIC_DTLS_PASSIVE, seed);

            testrun(stream_callback_selected_ready(stream));

            testrun(OV_ICE_PROXY_GENERIC_COMPLETED ==
                    stream->state_protocol.srtp);
            testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
            testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);

            testrun(0 == memcmp(stream->local.key, pair->srtp.client.key, k));
            testrun(0 ==
                    memcmp(stream->local.key + k, pair->srtp.client.salt, s));
            testrun(0 == memcmp(stream->remote.key, pair->srtp.server.key, k));
            testrun(0 ==
                    memcmp(stream->remote.key + k, pair->srtp.server.salt, s));

            // nothing of the buffers of the pair behind key and salt
            testrun(is_zero(stream->local.key + k + s,
                            OV_ICE_PROXY_SRTP_KEY_MAX - k - s));
            testrun(is_zero(stream->remote.key + k + s,
                            OV_ICE_PROXY_SRTP_KEY_MAX - k - s));

            testrun(ssrc_specific == stream->local.policy.ssrc.type);
            testrun(TEST_SSRC == stream->local.policy.ssrc.value);
            testrun(ssrc_specific == stream->remote.policy.ssrc.type);
            testrun(stream->local.ssrc == stream->remote.policy.ssrc.value);

            // the keys work, in the directions of the passive side
            Keys keys = {.profile = profiles[i].profile,
                         .key_len = k,
                         .salt_len = s};
            memcpy(keys.client_key, pair->srtp.client.key, k);
            memcpy(keys.server_key, pair->srtp.server.key, k);
            memcpy(keys.client_salt, pair->srtp.client.salt, s);
            memcpy(keys.server_salt, pair->srtp.server.salt, s);

            testrun(media_roundtrip(&t, &t.peer, &keys));
        }
    }

    /* The active side: the other way around */

    reset_states(stream);
    stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_COMPLETED;
    fake_keys(pair, "SRTP_AEAD_AES_256_GCM", 32, 12,
              OV_ICE_PROXY_GENERIC_DTLS_ACTIVE, 9);

    testrun(stream_callback_selected_ready(stream));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);

    testrun(0 == memcmp(stream->local.key, pair->srtp.server.key, 32));
    testrun(0 == memcmp(stream->local.key + 32, pair->srtp.server.salt, 12));
    testrun(0 == memcmp(stream->remote.key, pair->srtp.client.key, 32));
    testrun(0 == memcmp(stream->remote.key + 32, pair->srtp.client.salt, 12));

    /* Keys which fail are not left in use: SRTP of the stream fails */

    fake_keys(pair, "SRTP_NULL_SHA1_80", 16, 14,
              OV_ICE_PROXY_GENERIC_DTLS_PASSIVE, 1);
    testrun(!stream_callback_selected_ready(stream));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state);

    uint8_t packet[112] = {0x80, 100};
    testrun(-1 == ov_ice_proxy_generic_stream_send(t.generic, t.id, 0, packet,
                                                   sizeof(packet)));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stream_complete_dtls(void) {

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;
    Pair *pair = t.pair;

    Pair *other = pair_create(stream);
    testrun(other);
    other->remote.socket = (ov_socket_data){.host = "127.0.0.1", .port = 1};

    testrun(!stream_complete_dtls(NULL, pair));
    testrun(!stream_complete_dtls(stream, NULL));
    testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.dtls);

    /* No pair selected yet: DTLS is done, SRTP waits for STUN */

    testrun(stream_complete_dtls(stream, pair));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state);
    testrun(stream_has_no_keys(stream));

    /* The pair selected: the keys of the pair are used */

    reset_states(stream);
    select_pair(&t, pair);
    fake_keys(pair, "SRTP_AES128_CM_SHA1_80", 16, 14,
              OV_ICE_PROXY_GENERIC_DTLS_PASSIVE, 1);

    testrun(stream_complete_dtls(stream, pair));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
    testrun(0 == memcmp(stream->local.key, pair->srtp.client.key, 16));
    testrun(0 == memcmp(stream->remote.key, pair->srtp.server.key, 16));

    /* Another pair than the one selected, which has keys in use: a new
     * association of the peer (the caller verified its certificate), its
     * keys replace the ones in use */

    fake_keys(other, "SRTP_AES128_CM_SHA1_80", 16, 14,
              OV_ICE_PROXY_GENERIC_DTLS_PASSIVE, 7);

    uint8_t seven[16] = {0};
    memcpy(seven, other->srtp.client.key, 16);
    testrun(0 != memcmp(stream->local.key, seven, 16));

    testrun(stream_complete_dtls(stream, other));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == t.session->state);
    testrun(pair == stream->selected);
    testrun(pair->srtp.ready);
    testrun(pair_is_clear(other));
    testrun(0 == memcmp(pair->srtp.client.key, seven, 16));
    testrun(0 == memcmp(stream->local.key, seven, 16));

    /* Another pair than the one selected, which has no keys: the keys move
     * to the pair selected (all pairs share the DTLS association of the
     * peer) */

    reset_states(stream);
    srtp_unset_data(pair);
    fake_keys(other, "SRTP_AES128_CM_SHA1_80", 16, 14,
              OV_ICE_PROXY_GENERIC_DTLS_PASSIVE, 9);
    memcpy(seven, other->srtp.client.key, 16);

    testrun(stream_complete_dtls(stream, other));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
    testrun(pair == stream->selected);
    testrun(pair->srtp.ready);
    testrun(pair_is_clear(other));
    testrun(0 == memcmp(pair->srtp.client.key, seven, 16));
    testrun(0 == memcmp(stream->local.key, seven, 16));

    /* The pair selected, without keys */

    reset_states(stream);
    srtp_unset_data(pair);

    testrun(stream_complete_dtls(stream, pair));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == stream->state);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static unsigned int fast_dtls_timer_cb(SSL *ssl, unsigned int timer_us) {
    UNUSED(ssl);
    UNUSED(timer_us);
    return 1;
}

/*----------------------------------------------------------------------------*/

int test_dtls_retransmit_timeout_exhaustion(void) {

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;
    Pair *pair = t.pair;

    /* NULL pair returns false */
    testrun(!dtls_retransmit_timer(OV_TIMER_INVALID, NULL));

    /* Pair without SSL is a harmless no-op */
    testrun(dtls_retransmit_timer(OV_TIMER_INVALID, pair));
    testrun(NULL == pair->dtls.ssl);

    /* Drive DTLS past cookie verification so the server creates an SSL object
     * and arms the DTLS retransmit timer, then stall the peer. */
    testrun(register_pair(pair));
    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    t.peer.hold = false;
    testrun(!peer_handshake(&t.peer, 2));
    testrun(NULL != pair->dtls.ssl);
    testrun(!pair->dtls.handshaked);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);

    /* Shorten OpenSSL's DTLS retransmit timer to 1 us and advance the timer
     * callback until OpenSSL exhausts its retransmit limit and returns < 0. */
    DTLS_set_timer_cb(pair->dtls.ssl, fast_dtls_timer_cb);

    /* Wait past the initial timer (typically 1s) once so the first
     * DTLSv1_handle_timeout fires and re-arms with our 1 us callback. */
    struct timeval tv = {0};
    if (1 == DTLSv1_get_timeout(pair->dtls.ssl, &tv)) {
        uint64_t wait_us =
            (uint64_t)tv.tv_sec * 1000000ULL + (uint64_t)tv.tv_usec + 5000ULL;
        if (wait_us > 1500000ULL)
            wait_us = 1500000ULL;
        usleep((useconds_t)wait_us);
    }

    bool failed = false;
    for (int i = 0; i < 64; i++) {
        testrun(dtls_retransmit_timer(pair->dtls.timer, pair));
        if (NULL == pair->dtls.ssl) {
            failed = true;
            break;
        }
        usleep(200);
    }
    testrun(failed);
    testrun(OV_TIMER_INVALID == pair->dtls.timer);
    testrun(pair_is_clear(pair));

    // the handshake given up is not the failure of the stream
    testrun(OV_ICE_PROXY_GENERIC_FAILED != stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_FAILED != stream->state);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == t.session->state);

    /* A NULL-pair call to dtls_timer_update is also a safe no-op */
    dtls_timer_update(NULL);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      DTLS of a pair moved to another pair, deadline of the handshake,
 *      timer of the flights, errors of the handshake
 *
 *      ------------------------------------------------------------------------
 */

/* The peer goes on from the address of another socket: socket and address
 * of both are exchanged */
static void peer_move(Peer *peer, Peer *other) {

    int socket = peer->socket;
    peer->socket = other->socket;
    other->socket = socket;

    ov_socket_data addr = peer->addr;
    peer->addr = other->addr;
    other->addr = addr;
}

/*----------------------------------------------------------------------------*/

int test_pair_adopt_dtls(void) {

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;
    Pair *pair = t.pair;

    Peer other = {0};
    testrun(peer_open(&other, &t));

    Pair *pair2 = add_pair(&t, &other);
    testrun(pair2);
    testrun(register_pair(pair));
    testrun(register_pair(pair2));

    testrun(!pair_adopt_dtls(NULL, pair));
    testrun(!pair_adopt_dtls(pair2, NULL));

    // a pair without DTLS and without keys has nothing to adopt
    testrun(!pair_adopt_dtls(pair2, pair));
    testrun(pair_is_clear(pair2));

    /* Keys only, e.g. of a handshake done */

    fake_keys(pair, "SRTP_AES128_CM_SHA1_80", 16, 14,
              OV_ICE_PROXY_GENERIC_DTLS_PASSIVE, 3);

    // not of itself
    testrun(!pair_adopt_dtls(pair, pair));
    testrun(pair->srtp.ready);
    testrun(NULL != pair->srtp.profile);

    // not of, and not for, the pair of another stream
    Stream foreign = {0};
    Pair alien = {0};
    alien.stream = &foreign;
    alien.dtls.timer = OV_TIMER_INVALID;

    testrun(!pair_adopt_dtls(&alien, pair));
    testrun(pair->srtp.ready);
    testrun(!alien.srtp.ready);
    testrun(NULL == alien.srtp.profile);

    alien.srtp.ready = true;
    testrun(!pair_adopt_dtls(pair2, &alien));
    testrun(alien.srtp.ready);
    testrun(pair_is_clear(pair2));

    Pair before = *pair;
    char *profile = pair->srtp.profile;

    testrun(pair_adopt_dtls(pair2, pair));

    testrun(pair2->srtp.ready);
    testrun(profile == pair2->srtp.profile);
    testrun(16 == pair2->srtp.key_len);
    testrun(14 == pair2->srtp.salt_len);
    testrun(OV_ICE_PROXY_GENERIC_DTLS_PASSIVE == pair2->dtls.type);
    testrun(0 == memcmp(&pair2->srtp.server, &before.srtp.server,
                        sizeof(before.srtp.server)));
    testrun(0 == memcmp(&pair2->srtp.client, &before.srtp.client,
                        sizeof(before.srtp.client)));
    testrun(NULL == pair2->dtls.ssl);
    testrun(NULL == pair2->dtls.write);
    testrun(OV_TIMER_INVALID == pair2->dtls.timer);

    // nothing is left with the pair the keys came from
    testrun(pair_is_clear(pair));

    // the keys adopted are the keys of the stream, once the pair is selected
    select_pair(&t, pair2);
    stream->state_protocol.dtls = OV_ICE_PROXY_GENERIC_COMPLETED;
    testrun(stream_callback_selected_ready(stream));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
    testrun(0 == memcmp(stream->local.key, before.srtp.client.key, 16));
    testrun(0 == memcmp(stream->remote.key, before.srtp.server.key, 16));

    // whatever the adopting pair had before is dropped
    fake_keys(pair, "SRTP_AEAD_AES_256_GCM", 32, 12,
              OV_ICE_PROXY_GENERIC_DTLS_ACTIVE, 9);

    testrun(pair_adopt_dtls(pair, pair2));
    testrun(profile == pair->srtp.profile);
    testrun(0 == strcmp("SRTP_AES128_CM_SHA1_80", pair->srtp.profile));
    testrun(16 == pair->srtp.key_len);
    testrun(14 == pair->srtp.salt_len);
    testrun(OV_ICE_PROXY_GENERIC_DTLS_PASSIVE == pair->dtls.type);
    testrun(0 == memcmp(&pair->srtp.server, &before.srtp.server,
                        sizeof(before.srtp.server)));
    testrun(pair_is_clear(pair2));

    peer_close(&other);
    setup_clear(&t);

    /* A handshake in progress: it goes on with the adopting pair */

    testrun(setup(&t));

    stream = t.stream;
    pair = t.pair;

    testrun(peer_open(&other, &t));
    pair2 = add_pair(&t, &other);
    testrun(pair2);
    testrun(register_pair(pair));
    testrun(register_pair(pair2));

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));
    testrun(!peer_handshake(&t.peer, 2));

    SSL *ssl = pair->dtls.ssl;
    BIO *write = pair->dtls.write;
    BIO *read = pair->dtls.read;
    testrun(NULL != ssl);
    testrun(NULL != write);
    testrun(!pair->dtls.handshaked);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);
    testrun(pair == BIO_get_data(write));

    testrun(pair_adopt_dtls(pair2, pair));

    testrun(ssl == pair2->dtls.ssl);
    testrun(write == pair2->dtls.write);
    testrun(read == pair2->dtls.read);
    testrun(OV_ICE_PROXY_GENERIC_DTLS_PASSIVE == pair2->dtls.type);
    testrun(!pair2->dtls.handshaked);
    testrun(!pair2->srtp.ready);

    // the SSL writes to the address of the adopting pair
    testrun(pair2 == BIO_get_data(write));

    // lost flights are sent again for the adopting pair
    testrun(OV_TIMER_INVALID != pair2->dtls.timer);
    testrun(pair_is_clear(pair));
    testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.dtls);

    // the timer of the pair before is gone: nothing is called for it
    t.loop->run(t.loop, 2000);
    testrun(pair_is_clear(pair));
    testrun(ssl == pair2->dtls.ssl);

    // the peer goes on with the address of the adopting pair
    peer_move(&t.peer, &other);
    select_pair(&t, pair2);
    testrun(peer_handshake(&t.peer, 20));

    testrun(ssl == pair2->dtls.ssl);
    testrun(pair2->dtls.handshaked);
    testrun(OV_TIMER_INVALID == pair2->dtls.timer);
    testrun(pair_is_clear(pair));

    Keys keys = {0};
    testrun(peer_keys(&t.peer, &keys));
    testrun(pair_has_keys(pair2, &keys));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
    testrun(stream_has_keys(stream, &keys));
    testrun(media_roundtrip(&t, &t.peer, &keys));

    peer_close(&other);
    setup_clear(&t);

    /* A handshake done: association and keys are the ones of the adopting
     * pair, no timer is set */

    testrun(setup(&t));

    stream = t.stream;
    pair = t.pair;

    testrun(peer_open(&other, &t));
    pair2 = add_pair(&t, &other);
    testrun(pair2);
    testrun(register_pair(pair));
    testrun(register_pair(pair2));

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&t.peer, 20));
    peer_drain(&t.peer);

    testrun(peer_keys(&t.peer, &keys));
    testrun(pair->dtls.handshaked);
    testrun(pair_has_keys(pair, &keys));
    testrun(stream_has_no_keys(stream));

    ssl = pair->dtls.ssl;
    write = pair->dtls.write;

    testrun(pair_adopt_dtls(pair2, pair));

    testrun(ssl == pair2->dtls.ssl);
    testrun(pair2 == BIO_get_data(write));
    testrun(pair2->dtls.handshaked);
    testrun(OV_TIMER_INVALID == pair2->dtls.timer);
    testrun(pair_has_keys(pair2, &keys));
    testrun(pair_is_clear(pair));

    // the media runs with the keys adopted, to the address of the pair
    peer_move(&t.peer, &other);
    select_pair(&t, pair2);
    testrun(stream_callback_selected_ready(stream));
    testrun(stream_has_keys(stream, &keys));
    testrun(media_roundtrip(&t, &t.peer, &keys));

    // the association adopted is the one of the peer: its close is read
    SSL_shutdown(t.peer.ssl);
    testrun(pair_is_clear(pair2));

    peer_close(&other);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The check of the pair is answered by the peer: with the pair nominated
 * it is the one STUN selects. DTLS which arrives meanwhile is for the
 * client of the peer. */
static bool nominate(Setup *t, Pair *pair, Peer *peer) {

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t request[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t response[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t request_size = 0;

    peer_read(peer, 0);

    pair->nominated = true;
    if (!send_stun_binding_request(t->proxy, pair))
        return false;

    struct pollfd pfd = {.fd = peer->socket, .events = POLLIN};

    while ((0 == request_size) && (1 == poll(&pfd, 1, WAIT_SOME))) {

        ssize_t n = recv(peer->socket, in, sizeof(in), 0);
        if (n <= 0)
            break;

        if (in[0] < 4) {
            memcpy(request, in, (size_t)n);
            request_size = (size_t)n;
        } else if (peer->read && (in[0] >= 20) && (in[0] <= 63)) {
            BIO_write(peer->read, in, (int)n);
        }
    }

    if (0 == request_size)
        return false;

    size_t size = ov_stun_ice_encode_success_response(
        response, sizeof(response), request, request_size, &peer->addr.sa,
        t->stream->remote.pass);

    if (0 == size)
        return false;

    if (!io_external_stun(t->proxy, response, size, &peer->addr))
        return false;

    return (pair == t->stream->selected) &&
           (OV_ICE_PROXY_GENERIC_COMPLETED == t->stream->state_protocol.stun);
}

/*----------------------------------------------------------------------------*/

/* Starts the handshake of the client of a peer, up to an association of its
 * pair which is not done */
static bool handshake_started(Peer *peer, Pair *pair) {

    for (int i = 0; (i < 4) && !pair->dtls.ssl; i++)
        if (peer_handshake(peer, 1))
            return false;

    return (NULL != pair->dtls.ssl) && !pair->dtls.handshaked &&
           !pair->srtp.ready;
}

/*----------------------------------------------------------------------------*/

int test_nomination_ignores_foreign_handshake(void) {

    /* Somebody got a pair of its own address (e.g. with a captured Binding
     * request sent again from there) and started a DTLS handshake it does
     * not complete. The pair of the peer is nominated before the peer sent
     * its ClientHello: the handshake of the stranger stays where it is. It
     * was moved to the pair selected, the ClientHello of the peer was
     * given to it, and the handshake of the peer was never done. */

    for (int dtls12 = 0; dtls12 < 2; dtls12++) {

        Setup t = {0};
        testrun(setup(&t));

        Session *session = t.session;
        Stream *stream = t.stream;
        Pair *pair = t.pair;
        testrun(register_pair(pair));

        Peer stranger = {0};
        testrun(peer_open(&stranger, &t));

        Pair *foreign = add_pair(&t, &stranger);
        testrun(foreign);
        testrun(register_pair(foreign));

        testrun(peer_dtls(&stranger, TEST_PROFILES, OV_TEST_CERT_ONE,
                          OV_TEST_CERT_ONE_KEY, 1 == dtls12));
        testrun(handshake_started(&stranger, foreign));

        SSL *ssl = foreign->dtls.ssl;

        testrun(nominate(&t, pair, &t.peer));

        testrun(pair == stream->selected);
        testrun(NULL == pair->dtls.ssl);
        testrun(pair_is_clear(pair));
        testrun(ssl == foreign->dtls.ssl);
        testrun(foreign == BIO_get_data(foreign->dtls.write));
        testrun(OV_TIMER_INVALID != foreign->dtls.timer);
        testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.dtls);

        /* The handshake of the peer is one of its own, at the pair
         * selected */

        testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, 1 == dtls12));
        testrun(peer_handshake(&t.peer, 20));
        peer_drain(&t.peer);

        Keys keys = {0};
        testrun(peer_keys(&t.peer, &keys));
        testrun(pair->dtls.handshaked);
        testrun(pair->dtls.ssl != ssl);
        testrun(pair_has_keys(pair, &keys));
        testrun(stream_has_keys(stream, &keys));

        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);
        testrun(media_roundtrip(&t, &t.peer, &keys));

        // nothing of the stranger was touched, nothing of it is in use
        testrun(ssl == foreign->dtls.ssl);
        testrun(!foreign->srtp.ready);

        /* What the stranger sends on is for its own association only: the
         * keys of the stream stay the ones of the peer */

        peer_handshake(&stranger, 20);
        peer_drain(&stranger);
        testrun(pair_is_clear(foreign));
        testrun(pair_has_keys(pair, &keys));
        testrun(stream_has_keys(stream, &keys));
        testrun(media_roundtrip(&t, &t.peer, &keys));

        peer_close(&stranger);
        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_nomination_while_handshake_runs(void) {

    /* The peer starts its handshake over one pair, another pair is
     * nominated while the handshake runs. The handshake is done where it
     * was started, association and keys move to the pair selected then:
     * whether the peer goes on from the address it started at (moved 0),
     * or from the address of the pair selected (moved 1). */

    for (int run = 0; run < 4; run++) {

        bool dtls12 = (0 != (run & 1));
        bool moved = (0 != (run & 2));

        Setup t = {0};
        testrun(setup(&t));

        Session *session = t.session;
        Stream *stream = t.stream;
        Pair *pair = t.pair;

        Peer other = {0};
        testrun(peer_open(&other, &t));

        Pair *pair2 = add_pair(&t, &other);
        testrun(pair2);
        testrun(register_pair(pair));
        testrun(register_pair(pair2));

        testrun(peer_dtls(&other, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, dtls12));
        testrun(handshake_started(&other, pair2));

        SSL *ssl = pair2->dtls.ssl;

        testrun(nominate(&t, pair, &t.peer));

        // not done yet: it stays with the pair it was started at
        testrun(pair == stream->selected);
        testrun(NULL == pair->dtls.ssl);
        testrun(ssl == pair2->dtls.ssl);
        testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.dtls);

        if (moved) {

            /* The client sends from the address of the pair selected, and
             * reads what arrives at either address */

            peer_move(&other, &t.peer);
            t.peer.read = other.read;

            for (int i = 0; i < 20; i++) {

                ERR_clear_error();
                if (1 == SSL_do_handshake(other.ssl))
                    break;

                peer_read(&t.peer, 1);
                peer_read(&other, 0);
            }

            ERR_clear_error();
            peer_read(&t.peer, 0);
            t.peer.read = NULL;
            peer_move(&other, &t.peer);

            testrun(1 == SSL_is_init_finished(other.ssl));

        } else {

            testrun(peer_handshake(&other, 20));
        }

        peer_drain(&other);

        Keys keys = {0};
        testrun(peer_keys(&other, &keys));

        testrun(pair == stream->selected);
        testrun(pair->dtls.handshaked);
        testrun(pair == BIO_get_data(pair->dtls.write));
        testrun(pair_has_keys(pair, &keys));
        testrun(pair_is_clear(pair2));
        testrun(stream_has_keys(stream, &keys));

        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);

        // media over the path STUN selected
        testrun(media_roundtrip(&t, &t.peer, &keys));

        peer_close(&other);
        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* true if the association of the pair is one of the client random given */
static bool pair_has_random(const Pair *pair, const uint8_t *random) {

    uint8_t own[OV_DTLS_CLIENT_RANDOM_SIZE] = {0};

    return pair->dtls.ssl &&
           (sizeof(own) ==
            SSL_get_client_random(pair->dtls.ssl, own, sizeof(own))) &&
           (0 == memcmp(own, random, sizeof(own)));
}

/*----------------------------------------------------------------------------*/

int test_nomination_ignores_diverting_handshake(void) {

    /* Somebody who reads along has a pair of its own address (a captured
     * Binding request sent again from there) and a cookie for that address
     * (a cookie is of the address only). It reads the random of the first
     * ClientHello of the peer and sends a ClientHello of that random with
     * its own cookie: its pair holds an association of the random of the
     * peer, which is not done. The ClientHello of the peer which returns
     * the cookie of the pair selected was taken for one of that handshake,
     * given to the association of the stranger, and never answered. */

    Setup t = {0};
    testrun(setup(&t));

    ov_ice_proxy *proxy = t.proxy;
    Session *session = t.session;
    Stream *stream = t.stream;
    Pair *pair = t.pair;
    testrun(register_pair(pair));

    Peer stranger = {0};
    testrun(peer_open(&stranger, &t));

    Pair *foreign = add_pair(&t, &stranger);
    testrun(foreign);
    testrun(register_pair(foreign));

    testrun(nominate(&t, pair, &t.peer));
    testrun(pair == stream->selected);

    /* The peer: ClientHello without cookie, answered with the
     * HelloVerifyRequest */

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));
    testrun(!peer_handshake(&t.peer, 1));
    testrun(1 == t.peer.sent);
    testrun(3 == t.peer.head[13]);
    testrun(pair_is_clear(pair));

    uint8_t first[4096] = {0};
    size_t first_size = t.peer.last_size;
    memcpy(first, t.peer.last, first_size);

    const uint8_t *r = ov_dtls_client_hello_random(first, first_size);
    testrun(r);

    uint8_t random[OV_DTLS_CLIENT_RANDOM_SIZE] = {0};
    memcpy(random, r, sizeof(random));

    /* The stranger: gets a cookie for its address with a handshake of its
     * own, and returns it with the random of the peer */

    testrun(peer_dtls(&stranger, TEST_PROFILES, OV_TEST_CERT_ONE,
                      OV_TEST_CERT_ONE_KEY, true));
    testrun(!peer_handshake(&stranger, 1));
    testrun(3 == stranger.head[13]);
    testrun(pair_is_clear(foreign));

    stranger.hold = true;
    ERR_clear_error();
    testrun(1 != SSL_do_handshake(stranger.ssl));
    ERR_clear_error();
    stranger.hold = false;
    testrun(2 == stranger.sent);

    uint8_t forged[4096] = {0};
    size_t forged_size = stranger.last_size;
    memcpy(forged, stranger.last, forged_size);
    testrun(NULL != ov_dtls_client_hello_random(forged, forged_size));
    memcpy(forged + 27, random, sizeof(random));

    testrun(io_external_ssl(proxy, forged, forged_size, &stranger.addr));

    // the association of the stranger has the random of the peer
    testrun(NULL != foreign->dtls.ssl);
    testrun(!foreign->srtp.ready);
    testrun(pair_has_random(foreign, random));
    testrun(pair_is_clear(pair));

    SSL *ssl = foreign->dtls.ssl;

    /* The ClientHello without cookie again (the HelloVerifyRequest was
     * lost): answered as the first one, nothing is kept */

    peer_read(&t.peer, 0);
    int received = t.peer.received;

    BIO *read = t.peer.read;
    t.peer.read = NULL;

    uint8_t buffer[4096] = {0};
    memcpy(buffer, first, first_size);
    testrun(io_external_ssl(proxy, buffer, first_size, &t.peer.addr));
    testrun(1 == peer_read(&t.peer, 1));
    testrun(received + 1 == t.peer.received);
    testrun(22 == t.peer.head[0]);
    testrun(3 == t.peer.head[13]);
    testrun(pair_is_clear(pair));
    testrun(ssl == foreign->dtls.ssl);

    t.peer.read = read;

    /* The ClientHello of the peer with the cookie of the pair selected
     * starts the handshake of that pair, which is done */

    testrun(peer_handshake(&t.peer, 20));
    peer_drain(&t.peer);

    Keys keys = {0};
    testrun(peer_keys(&t.peer, &keys));
    testrun(pair->dtls.handshaked);
    testrun(pair->dtls.ssl != ssl);
    testrun(pair_has_random(pair, random));
    testrun(pair_has_keys(pair, &keys));
    testrun(stream_has_keys(stream, &keys));

    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);
    testrun(media_roundtrip(&t, &t.peer, &keys));

    // nothing of the stranger was touched, nothing of it is in use
    testrun(ssl == foreign->dtls.ssl);
    testrun(!foreign->srtp.ready);

    peer_close(&stranger);
    setup_clear(&t);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_nomination_straddling_handshake(void) {

    /* DTLS 1.2: the peer got its HelloVerifyRequest at one pair (the cookie
     * is of that address), the pair of another one of its addresses is
     * nominated then, and the peer returns the cookie from there. A second
     * HelloVerifyRequest is ignored by the client: the cookie of the other
     * address of the peer is taken at the pair selected, the handshake is
     * the one of that pair. With a stranger whose unfinished handshake has
     * the random of the peer (test_nomination_ignores_diverting_handshake)
     * the ClientHello was given to the stranger, and the peer was never
     * answered: a ClientHello with a cookie is of a handshake of another
     * pair only if the cookie is one of the address of that pair. The
     * check of the first address succeeded. Run 2: the first address is
     * the one of a pair made for a Binding request whose check was never
     * answered (anybody who sent a captured request again): its cookie is
     * not taken at the pair selected. Run 3: the first address is the one
     * of a signaled candidate whose check did not succeed (anybody who has
     * that address, e.g. a private one of the peer in the LAN of a
     * stranger, who returned the cookie from the address of the pair
     * selected, spoofed): its cookie is not taken either. */

    for (int run = 0; run < 4; run++) {

        bool with_stranger = (1 == run);

        Setup t = {0};
        testrun(setup(&t));

        ov_ice_proxy *proxy = t.proxy;
        Session *session = t.session;
        Stream *stream = t.stream;
        Pair *pair = t.pair;
        testrun(register_pair(pair));

        Peer other = {0};
        testrun(peer_open(&other, &t));
        Pair *first = add_pair(&t, &other);
        testrun(first);
        testrun(register_pair(first));
        first->success_count = 1;

        Peer stranger = {0};
        testrun(peer_open(&stranger, &t));
        Pair *foreign = add_pair(&t, &stranger);
        testrun(foreign);
        testrun(register_pair(foreign));

        // the first ClientHello of the peer, from its first address
        testrun(peer_dtls(&other, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, true));
        testrun(!peer_handshake(&other, 1));
        testrun(1 == other.sent);
        testrun(3 == other.head[13]);
        testrun(pair_is_clear(first));

        const uint8_t *r = ov_dtls_client_hello_random(other.last,
                                                       other.last_size);
        testrun(r);
        uint8_t random[OV_DTLS_CLIENT_RANDOM_SIZE] = {0};
        memcpy(random, r, sizeof(random));

        testrun(nominate(&t, pair, &t.peer));
        testrun(pair == stream->selected);

        SSL *ssl = NULL;

        if (with_stranger) {

            testrun(peer_dtls(&stranger, TEST_PROFILES, OV_TEST_CERT_ONE,
                              OV_TEST_CERT_ONE_KEY, true));
            testrun(!peer_handshake(&stranger, 1));
            testrun(3 == stranger.head[13]);

            stranger.hold = true;
            ERR_clear_error();
            testrun(1 != SSL_do_handshake(stranger.ssl));
            ERR_clear_error();
            stranger.hold = false;

            uint8_t forged[4096] = {0};
            size_t forged_size = stranger.last_size;
            memcpy(forged, stranger.last, forged_size);
            testrun(NULL != ov_dtls_client_hello_random(forged, forged_size));
            memcpy(forged + 27, random, sizeof(random));

            testrun(io_external_ssl(proxy, forged, forged_size,
                                    &stranger.addr));
            testrun(pair_has_random(foreign, random));
            testrun(!foreign->srtp.ready);
            ssl = foreign->dtls.ssl;
        }

        /* The peer goes on from the address of the pair selected, with the
         * cookie of its first address */

        if (run >= 2) {

            if (2 == run)
                first->local.type = OV_ICE_PEER_REFLEXIVE;

            first->success_count = 0;

            peer_move(&other, &t.peer);
            testrun(!peer_handshake(&other, 4));
            peer_move(&other, &t.peer);

            testrun(pair_is_clear(pair));
            testrun(pair_is_clear(first));

            peer_close(&stranger);
            peer_close(&other);
            setup_clear(&t);
            continue;
        }

        peer_move(&other, &t.peer);
        testrun(peer_handshake(&other, 20));
        peer_drain(&other);
        peer_move(&other, &t.peer);

        Keys keys = {0};
        testrun(peer_keys(&other, &keys));
        testrun(pair->dtls.handshaked);
        testrun(pair->dtls.ssl != ssl);
        testrun(pair_has_random(pair, random));
        testrun(pair_has_keys(pair, &keys));
        testrun(stream_has_keys(stream, &keys));
        testrun(pair_is_clear(first));

        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.srtp);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == session->state);
        testrun(media_roundtrip(&t, &t.peer, &keys));

        // nothing of the stranger was touched, nothing of it is in use
        testrun(ssl == foreign->dtls.ssl);
        testrun(!foreign->srtp.ready);

        peer_close(&stranger);
        peer_close(&other);
        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_nomination_ignores_diverting_handshake_dtls13(void) {

#ifdef DTLS1_3_VERSION

    Setup t = {0};
    ov_ice_proxy *proxy = NULL;
    Stream *stream = NULL;
    Pair *pair = NULL;
    Pair *foreign = NULL;
    Peer stranger = {0};
    uint8_t first[4096] = {0};
    size_t first_size = 0;
    const uint8_t *r = NULL;
    uint8_t random[OV_DTLS_CLIENT_RANDOM_SIZE] = {0};
    uint8_t buffer[4096] = {0};
    SSL *ssl = NULL;
    Keys keys = {0};

    /* DTLS 1.3: the first ClientHello of the peer starts the association
     * of the pair selected. The same ClientHello sent again by the stranger
     * starts one of the same random at its pair: the peer goes on with the
     * one of its own pair. */

    testrun(setup(&t));

    proxy = t.proxy;
    stream = t.stream;
    pair = t.pair;
    testrun(register_pair(pair));

    testrun(peer_open(&stranger, &t));
    foreign = add_pair(&t, &stranger);
    testrun(foreign);
    testrun(register_pair(foreign));

    testrun(nominate(&t, pair, &t.peer));

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    DTLS_set_link_mtu(t.peer.ssl, 4000);
    testrun(!peer_handshake(&t.peer, 1));
    testrun(1 == t.peer.sent);
    testrun(NULL != pair->dtls.ssl);

    first_size = t.peer.last_size;
    memcpy(first, t.peer.last, first_size);
    r = ov_dtls_client_hello_random(first, first_size);
    testrun(r);
    memcpy(random, r, sizeof(random));

    memcpy(buffer, first, first_size);
    testrun(io_external_ssl(proxy, buffer, first_size, &stranger.addr));
    testrun(pair_has_random(foreign, random));
    testrun(pair_has_random(pair, random));

    ssl = foreign->dtls.ssl;

    testrun(peer_handshake(&t.peer, 20));
    peer_drain(&t.peer);

    testrun(peer_keys(&t.peer, &keys));
    testrun(pair->dtls.handshaked);
    testrun(pair_has_keys(pair, &keys));
    testrun(stream_has_keys(stream, &keys));
    testrun(0 == strcmp("DTLSv1.3", SSL_get_version(pair->dtls.ssl)));
    testrun(ssl == foreign->dtls.ssl);
    testrun(!foreign->srtp.ready);

    peer_close(&stranger);
    setup_clear(&t);

    /* The other order: the copy of the stranger is there before
     * the first ClientHello of the peer. That one was taken for the
     * handshake of the stranger, the peer was never answered. */

    testrun(setup(&t));

    proxy = t.proxy;
    stream = t.stream;
    pair = t.pair;
    testrun(register_pair(pair));

    testrun(peer_open(&stranger, &t));
    foreign = add_pair(&t, &stranger);
    testrun(foreign);
    testrun(register_pair(foreign));

    testrun(nominate(&t, pair, &t.peer));

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    DTLS_set_link_mtu(t.peer.ssl, 4000);

    t.peer.hold = true;
    ERR_clear_error();
    testrun(1 != SSL_do_handshake(t.peer.ssl));
    ERR_clear_error();
    t.peer.hold = false;
    testrun(1 == t.peer.sent);

    first_size = t.peer.last_size;
    memcpy(first, t.peer.last, first_size);
    r = ov_dtls_client_hello_random(first, first_size);
    testrun(r);
    memcpy(random, r, sizeof(random));

    memcpy(buffer, first, first_size);
    testrun(io_external_ssl(proxy, buffer, first_size, &stranger.addr));
    testrun(pair_has_random(foreign, random));
    testrun(pair_is_clear(pair));

    ssl = foreign->dtls.ssl;

    memcpy(buffer, first, first_size);
    testrun(io_external_ssl(proxy, buffer, first_size, &t.peer.addr));
    testrun(pair_has_random(pair, random));

    testrun(peer_handshake(&t.peer, 20));
    peer_drain(&t.peer);

    testrun(peer_keys(&t.peer, &keys));
    testrun(pair->dtls.handshaked);
    testrun(pair_has_keys(pair, &keys));
    testrun(stream_has_keys(stream, &keys));
    testrun(media_roundtrip(&t, &t.peer, &keys));
    testrun(ssl == foreign->dtls.ssl);
    testrun(!foreign->srtp.ready);

    peer_close(&stranger);
    setup_clear(&t);

#endif

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_handshake_deadline_dtls12(void) {

    /* A handshake of DTLS 1.2 is started with the ClientHello which
     * returns the cookie: whoever sends it and nothing else is given 15
     * seconds as well, the association of its pair is dropped then. It
     * had no deadline, and was kept as long as OpenSSL sent its flight
     * again. */

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;
    Pair *pair = t.pair;
    testrun(register_pair(pair));

    uint64_t before = ov_time_get_current_time_usecs();

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));
    testrun(handshake_started(&t.peer, pair));

    uint64_t after = ov_time_get_current_time_usecs();

    testrun(before + 15000000ULL <= pair->dtls.handshake_deadline_usec);
    testrun(after + 15000000ULL >= pair->dtls.handshake_deadline_usec);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);

    // before the deadline: kept
    SSL *ssl = pair->dtls.ssl;
    uint64_t deadline = pair->dtls.handshake_deadline_usec;
    uint32_t timer = pair->dtls.timer;

    testrun(ov_event_loop_timer_unset(t.loop, timer, NULL));
    testrun(dtls_retransmit_timer(timer, pair));
    testrun(ssl == pair->dtls.ssl);
    testrun(deadline == pair->dtls.handshake_deadline_usec);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);

    // one microsecond before, and at the deadline
    Pair *other = pair_create(stream);
    testrun(other);

    pair->dtls.handshake_deadline_usec =
        ov_time_get_current_time_usecs() + 60000000ULL;
    timer = pair->dtls.timer;
    testrun(ov_event_loop_timer_unset(t.loop, timer, NULL));
    testrun(dtls_retransmit_timer(timer, pair));
    testrun(ssl == pair->dtls.ssl);

    pair->dtls.handshake_deadline_usec = ov_time_get_current_time_usecs();
    timer = pair->dtls.timer;
    testrun(ov_event_loop_timer_unset(t.loop, timer, NULL));
    testrun(dtls_retransmit_timer(timer, pair));

    // the association of this pair only, the stream did not fail
    testrun(pair_is_clear(pair));
    testrun(0 == pair->dtls.handshake_deadline_usec);
    testrun(OV_TIMER_INVALID == pair->dtls.timer);
    testrun(pair_is_clear(other));
    testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state);

    // the peer is not locked out, and a handshake done has no deadline
    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));
    testrun(peer_handshake(&t.peer, 20));
    testrun(pair->dtls.handshaked);
    testrun(pair->srtp.ready);
    testrun(OV_TIMER_INVALID == pair->dtls.timer);

    ssl = pair->dtls.ssl;
    pair->dtls.handshake_deadline_usec = 1;
    testrun(dtls_retransmit_timer(0, pair));
    testrun(ssl == pair->dtls.ssl);
    testrun(pair->srtp.ready);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Starts a handshake of the peer which is not done, with a deadline.
 *
 * With DTLS 1.3 (OpenSSL 4) the first ClientHello starts it without a cookie
 * exchange. An OpenSSL without DTLS 1.3 (3.x, e.g. Debian 13) answers the
 * first ClientHello with a HelloVerifyRequest and keeps no association: the
 * handshake is started by the second ClientHello then. The proxy sets the
 * deadline in either case. */
static bool handshake_with_deadline(Setup *t, Pair *pair) {

    if (!peer_dtls(&t->peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                   false))
        return false;

#ifdef DTLS1_3_VERSION

    if (peer_handshake(&t->peer, 1))
        return false;

#else

    if (peer_handshake(&t->peer, 2))
        return false;

#endif

    return (NULL != pair->dtls.ssl) && !pair->dtls.handshaked &&
           (0 != pair->dtls.handshake_deadline_usec);
}

/*----------------------------------------------------------------------------*/

int test_handshake_deadline(void) {

    /* A handshake which is started is given 15 seconds, the association is
     * dropped then */

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;
    Pair *pair = t.pair;
    testrun(register_pair(pair));

    testrun(0 == pair->dtls.handshake_deadline_usec);

    uint64_t before = ov_time_get_current_time_usecs();
    testrun(handshake_with_deadline(&t, pair));
    uint64_t after = ov_time_get_current_time_usecs();

    testrun(NULL != pair->dtls.ssl);
    testrun(!pair->dtls.handshaked);
    testrun(before + 15000000ULL <= pair->dtls.handshake_deadline_usec);
    testrun(after + 15000000ULL >= pair->dtls.handshake_deadline_usec);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);

    /* The timer before the deadline: the association is kept, the timer is
     * set again */

    SSL *ssl = pair->dtls.ssl;
    uint64_t deadline = pair->dtls.handshake_deadline_usec;
    uint32_t timer = pair->dtls.timer;

    testrun(ov_event_loop_timer_unset(t.loop, timer, NULL));
    testrun(dtls_retransmit_timer(timer, pair));
    testrun(ssl == pair->dtls.ssl);
    testrun(deadline == pair->dtls.handshake_deadline_usec);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);

    /* The timer after the deadline: the association is dropped. The stream
     * did not fail, the peer may start again */

    pair->dtls.handshake_deadline_usec = ov_time_get_current_time_usecs();
    timer = pair->dtls.timer;
    testrun(ov_event_loop_timer_unset(t.loop, timer, NULL));
    testrun(dtls_retransmit_timer(timer, pair));

    testrun(pair_is_clear(pair));
    testrun(0 == pair->dtls.handshake_deadline_usec);
    testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_RUNNING == stream->state);

    /* The deadline is kept by the timer of the event loop: with a deadline
     * reached ... */

    testrun(handshake_with_deadline(&t, pair));
    testrun(NULL != pair->dtls.ssl);
    testrun(0 != pair->dtls.handshake_deadline_usec);

    pair->dtls.handshake_deadline_usec = 1;
    dtls_timer_update(pair);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);

    for (int i = 0; (i < 100) && pair->dtls.ssl; i++)
        t.loop->run(t.loop, 2000);

    testrun(pair_is_clear(pair));
    testrun(OV_ICE_PROXY_GENERIC_INIT == stream->state_protocol.dtls);

    /* ... and with one which is reached before the flight of OpenSSL is
     * sent again (1 second) */

    testrun(handshake_with_deadline(&t, pair));
    testrun(NULL != pair->dtls.ssl);

    pair->dtls.handshake_deadline_usec =
        ov_time_get_current_time_usecs() + 3000;
    dtls_timer_update(pair);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);
    testrun(NULL != pair->dtls.ssl);

    for (int i = 0; (i < 100) && pair->dtls.ssl; i++)
        t.loop->run(t.loop, 2000);

    testrun(pair_is_clear(pair));

    /* The peer is not locked out: a handshake within the deadline is done,
     * the timer is not set any more */

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&t.peer, 20));
    testrun(pair->dtls.handshaked);
    testrun(pair->srtp.ready);
    testrun(OV_TIMER_INVALID == pair->dtls.timer);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);

    // a deadline left over does not drop a handshake done
    ssl = pair->dtls.ssl;
    pair->dtls.handshake_deadline_usec = 1;
    testrun(dtls_retransmit_timer(0, pair));
    testrun(ssl == pair->dtls.ssl);
    testrun(pair->srtp.ready);

    dtls_timer_update(pair);
    testrun(OV_TIMER_INVALID == pair->dtls.timer);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A check of the peer (a Binding request) from the address: true if it
 * was taken */
static bool binding_request_in(Setup *t, const ov_socket_data *from,
                               const char *tid) {

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t len = ov_stun_ice_encode_binding_request(
        buf, sizeof(buf), (const uint8_t *)tid, TEST_UFRAG, t->stream->uuid,
        t->stream->local.pass, 0x6e0001ff, false, 1, false);

    return (len > 20) && io_external_stun(t->proxy, buf, len, from);
}

/*----------------------------------------------------------------------------*/

int test_blind_hellos_dtls13(void) {

    /* A captured Binding request, sent again from as many (spoofed)
     * addresses as a stream has pairs, and a DTLS 1.3 ClientHello without
     * cookie from each of them: each started an association (answered with
     * a HelloRetryRequest nobody reads), which kept its pair from being
     * dropped for its deadline - and was started again without limit. The
     * stream took no pair any more: the new address of the peer got none.
     * An association keeps its pair only once our cookie was returned to it
     * (the address received). The handshake of the peer which runs at a
     * pair whose check was not answered so far is still kept. (DTLS 1.2
     * starts no association without cookie.) */

#ifdef DTLS1_3_VERSION

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;
    char tid[13] = {0};

    /* The peer, at a pair made for its check, not answered so far: its
     * handshake runs, our cookie was returned */

    Peer peer = {0};
    testrun(peer_open(&peer, &t));

    stream->prflx.since -= 1000000ULL;
    testrun(binding_request_in(&t, &peer.addr, "request-peer"));
    peer_read(&peer, 1);

    Pair *own = get_pair_by_remote(stream, &peer.addr);
    testrun(own);
    testrun(OV_ICE_PEER_REFLEXIVE == own->local.type);
    testrun(0 == own->success_count);

    testrun(peer_dtls(&peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));

    for (int i = 0; (i < 4) && !(own->dtls.ssl &&
                                 ov_dtls_cookie_is_returned(own->dtls.ssl));
         i++)
        testrun(!peer_handshake(&peer, 1));

    testrun(own->dtls.ssl);
    testrun(ov_dtls_cookie_is_returned(own->dtls.ssl));
    testrun(!own->dtls.handshaked);
    SSL *ssl = own->dtls.ssl;

    /* The flood: a pair for each address, an association of each (as if
     * the requests came over some seconds, see
     * OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND) */

    Peer blind = {0};
    testrun(peer_open(&blind, &t));

    for (uint16_t i = 0; i < OV_ICE_PROXY_PAIRS_MAX; i++) {

        // (ports nobody listens at)
        ov_socket_data bogus = {.host = "127.0.0.1", .port = 101 + i};
        testrun(ov_socket_fill_sockaddr_storage(&bogus.sa, AF_INET, bogus.host,
                                                bogus.port));

        stream->prflx.since -= 1000000ULL;
        snprintf(tid, sizeof(tid), "request-%04u", (unsigned)i);
        testrun(binding_request_in(&t, &bogus, tid));

        Pair *pair = get_pair_by_remote(stream, &bogus);
        testrun(pair);

        blind.addr = bogus;
        testrun(peer_dtls(&blind, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, false));
        testrun(!peer_handshake(&blind, 1));

        // an association without cookie returned
        testrun(pair->dtls.ssl);
        testrun(!ov_dtls_cookie_is_returned(pair->dtls.ssl));
    }

    testrun(OV_ICE_PROXY_PAIRS_MAX == ov_node_count(stream->pairs));

    // the handshake of the peer is still there
    testrun(own == get_pair_by_remote(stream, &peer.addr));
    testrun(ssl == own->dtls.ssl);

    /* The peer from a new address: it gets a pair */

    Peer moved = {0};
    testrun(peer_open(&moved, &t));

    stream->prflx.since -= 1000000ULL;
    testrun(binding_request_in(&t, &moved.addr, "request-new1"));
    testrun(get_pair_by_remote(stream, &moved.addr));
    testrun(ssl == own->dtls.ssl);

    // and the peer completes its handshake where it started it
    testrun(peer_handshake(&peer, 20));
    testrun(own->dtls.handshaked);
    testrun(own->srtp.ready);

    /* A ClientHello with the address of the peer, before the one of the peer:
     * it does not keep the peer out */

    blind.addr = moved.addr;
    testrun(peer_dtls(&blind, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(!peer_handshake(&blind, 1));

    Pair *pair = get_pair_by_remote(stream, &moved.addr);
    testrun(pair);
    testrun(pair->dtls.ssl);
    peer_read(&moved, 1);

    testrun(peer_dtls(&moved, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&moved, 20));
    testrun(pair->dtls.handshaked);

    peer_close(&moved);
    peer_close(&blind);
    peer_close(&peer);
    setup_clear(&t);
#endif
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cookie_flood(void) {

    /* A captured Binding request, sent again from many ports of a host of
     * whoever sent it: it receives there, gets our cookie at each address
     * and returns it. Each association with the cookie returned kept its
     * pair (no check of it answered) for its deadline: 8 pairs a second
     * with 15 seconds each kept all pairs of the stream, and the new
     * address of the peer got none. Pairs protected by a returned cookie
     * only are bounded per host (and per stream): the oldest ones keep
     * it, the handshake of the peer under way among them. (DTLS 1.2: on
     * DTLS 1.3 a cookie is returned the same way, after a
     * HelloRetryRequest.) */

    Setup t = {0};
    testrun(setup(&t));

    Stream *stream = t.stream;
    char tid[13] = {0};

    /* The peer, at a pair made for its check, not answered so far: its
     * handshake runs, our cookie was returned */

    Peer peer = {0};
    testrun(peer_open(&peer, &t));

    stream->prflx.since -= 1000000ULL;
    testrun(binding_request_in(&t, &peer.addr, "request-peer"));
    peer_read(&peer, 1);

    Pair *own = get_pair_by_remote(stream, &peer.addr);
    testrun(own);
    testrun(OV_ICE_PEER_REFLEXIVE == own->local.type);
    testrun(0 == own->success_count);

    testrun(peer_dtls(&peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));

    for (int i = 0; (i < 4) && !(own->dtls.ssl &&
                                 ov_dtls_cookie_is_returned(own->dtls.ssl));
         i++)
        testrun(!peer_handshake(&peer, 1));

    testrun(own->dtls.ssl);
    testrun(ov_dtls_cookie_is_returned(own->dtls.ssl));
    testrun(!own->dtls.handshaked);
    SSL *ssl = own->dtls.ssl;

    /* The flood: a socket of its own for each address, each one returns
     * the cookie it got (as if the requests came over some seconds, see
     * OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND) */

    Peer evil[OV_ICE_PROXY_PAIRS_MAX] = {0};
    size_t returned = 0;

    for (size_t i = 0; i < OV_ICE_PROXY_PAIRS_MAX; i++) {

        testrun(peer_open(&evil[i], &t));

        stream->prflx.since -= 1000000ULL;
        snprintf(tid, sizeof(tid), "request-%04u", (unsigned)i);
        testrun(binding_request_in(&t, &evil[i].addr, tid));
        peer_read(&evil[i], 1);

        Pair *pair = get_pair_by_remote(stream, &evil[i].addr);
        if (!pair)
            continue;

        testrun(peer_dtls(&evil[i], TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, true));

        for (int k = 0; (k < 4) && !(pair->dtls.ssl && ov_dtls_cookie_is_returned(
                                                           pair->dtls.ssl));
             k++)
            peer_handshake(&evil[i], 1);

        if (pair->dtls.ssl && ov_dtls_cookie_is_returned(pair->dtls.ssl))
            returned++;
    }

    // whoever received at its addresses returned the cookies
    testrun(returned > 4);

    // the handshake of the peer is still there
    testrun(own == get_pair_by_remote(stream, &peer.addr));
    testrun(ssl == own->dtls.ssl);

    /* The peer from a new address: it gets a pair */

    Peer moved = {0};
    testrun(peer_open(&moved, &t));

    stream->prflx.since -= 1000000ULL;
    testrun(binding_request_in(&t, &moved.addr, "request-new1"));
    testrun(get_pair_by_remote(stream, &moved.addr));
    testrun(ssl == own->dtls.ssl);

    // and the peer completes its handshake where it started it
    testrun(peer_handshake(&peer, 20));
    testrun(own->dtls.handshaked);
    testrun(own->srtp.ready);

    for (size_t i = 0; i < OV_ICE_PROXY_PAIRS_MAX; i++)
        peer_close(&evil[i]);

    peer_close(&moved);
    peer_close(&peer);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_dtls_timer_of_incomplete_pair(void) {

    /* The timer of the flights of a pair which is not (or no longer) part of
     * a stream of a session of a proxy with a loop */

    Setup t = {0};
    testrun(setup(&t));

    static ov_ice_proxy proxy = {0};
    static ov_event_loop loop = {0};
    Session session = {0};
    Stream stream = {0};
    Pair lone = {0};

    memset(&proxy, 0, sizeof(proxy));
    memset(&loop, 0, sizeof(loop));

    struct {
        Stream *stream;
        Session *session;
        ov_ice_proxy *proxy;
        ov_event_loop *loop;
    } chain[] = {{NULL, NULL, NULL, NULL},
                 {&stream, NULL, NULL, NULL},
                 {&stream, &session, NULL, NULL},
                 {&stream, &session, &proxy, NULL},
                 {&stream, &session, &proxy, &loop}};

    lone.dtls.ssl = SSL_new(t.proxy->dtls.ctx);
    testrun(lone.dtls.ssl);
    lone.dtls.timer = OV_TIMER_INVALID;

    // no flight sent, no deadline: nothing to wait for
    lone.stream = t.stream;
    dtls_timer_update(&lone);
    testrun(OV_TIMER_INVALID == lone.dtls.timer);

    for (size_t i = 0; i < sizeof(chain) / sizeof(chain[0]); i++) {

        lone.stream = chain[i].stream;
        stream.session = chain[i].session;
        session.proxy = chain[i].proxy;
        proxy.public.config.loop = chain[i].loop;

        // an id of a timer is forgotten, there is no loop to unset it
        lone.dtls.timer = 77;
        dtls_timer_cancel(&lone);
        testrun(OV_TIMER_INVALID == lone.dtls.timer);

        /* a deadline to wait for, but no loop to set a timer: without the
         * timer there is no deadline, the association is dropped (it was
         * kept) */
        lone.dtls.timer = 77;
        lone.dtls.handshake_deadline_usec = 1;
        dtls_timer_update(&lone);
        testrun(OV_TIMER_INVALID == lone.dtls.timer);
        testrun(NULL == lone.dtls.ssl);
        testrun(0 == lone.dtls.handshake_deadline_usec);

        lone.dtls.ssl = SSL_new(t.proxy->dtls.ctx);
        testrun(lone.dtls.ssl);
    }

    /* With the loop of a proxy the deadline is waited for */

    lone.stream = t.stream;
    lone.dtls.handshake_deadline_usec =
        ov_time_get_current_time_usecs() + 10000000ULL;
    dtls_timer_update(&lone);
    testrun(OV_TIMER_INVALID != lone.dtls.timer);

    // not for a handshake done, with its keys
    lone.dtls.handshaked = true;
    lone.srtp.ready = true;
    dtls_timer_update(&lone);
    testrun(OV_TIMER_INVALID == lone.dtls.timer);

    testrun(dtls_retransmit_timer(0, &lone));
    testrun(NULL != lone.dtls.ssl);
    testrun(OV_TIMER_INVALID == lone.dtls.timer);

    lone.dtls.handshaked = false;
    lone.srtp.ready = false;
    dtls_timer_update(&lone);
    testrun(OV_TIMER_INVALID != lone.dtls.timer);

    // dropped with its timer: the loop does not call for the pair any more
    dtls_drop(&lone);
    testrun(pair_is_clear(&lone));
    testrun(0 == lone.dtls.handshake_deadline_usec);
    t.loop->run(t.loop, 2000);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The ClientHello of a new handshake of the peer, in one datagram, which is
 * not handed to the proxy */
static size_t peer_hello(Peer *peer, bool dtls12, uint8_t *out, size_t size) {

    if (!peer_dtls(peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                   dtls12))
        return 0;

    DTLS_set_link_mtu(peer->ssl, 4000);

    peer->hold = true;
    ERR_clear_error();
    SSL_do_handshake(peer->ssl);
    ERR_clear_error();
    peer->hold = false;

    if ((1 != peer->sent) || (peer->last_size > size))
        return 0;

    memcpy(out, peer->last, peer->last_size);
    return peer->last_size;
}

/*----------------------------------------------------------------------------*/

int test_dtls_handshake_passive_errors(void) {

    Setup t = {0};
    testrun(setup(&t));

    ov_ice_proxy *proxy = t.proxy;
    Stream *stream = t.stream;
    Pair *pair = t.pair;
    testrun(register_pair(pair));

    uint8_t hello[4096] = {0};
    uint8_t buffer[4096] = {0};

    size_t size = peer_hello(&t.peer, true, hello, sizeof(hello));
    testrun(size > 60);
    testrun(!ov_dtls_client_hello_offers_dtls13(hello, size));

    memcpy(buffer, hello, size);
    testrun(!dtls_handshake_passive(NULL, pair, buffer, size));
    testrun(!dtls_handshake_passive(proxy, NULL, buffer, size));
    testrun(!dtls_handshake_passive(proxy, pair, NULL, size));
    testrun(!dtls_handshake_passive(proxy, pair, buffer, 0));
    testrun(pair_is_clear(pair));
    testrun(0 == peer_read(&t.peer, 0));

    /* SRTP profiles the SSL does not accept: no association, no answer */

    char profile[OV_ICE_SRTP_PROFILE_MAX] = {0};
    snprintf(profile, sizeof(profile), "%s",
             proxy->public.config.config.dtls.srtp.profile);
    strcpy(proxy->public.config.config.dtls.srtp.profile, "SRTP_UNKNOWN");

    memcpy(buffer, hello, size);
    testrun(!dtls_handshake_passive(proxy, pair, buffer, size));
    testrun(pair_is_clear(pair));
    testrun(0 == peer_read(&t.peer, 0));

    strcpy(proxy->public.config.config.dtls.srtp.profile, profile);

    /* The HelloVerifyRequest cannot be sent: nothing is kept for the peer,
     * a ClientHello sent again is answered */

    int socket = proxy->socket;
    proxy->socket = -1;

    memcpy(buffer, hello, size);
    errno = 0;
    testrun(!dtls_handshake_passive(proxy, pair, buffer, size));
    testrun(pair_is_clear(pair));

    proxy->socket = socket;
    testrun(0 == peer_read(&t.peer, 0));

    memcpy(buffer, hello, size);
    testrun(dtls_handshake_passive(proxy, pair, buffer, size));
    testrun(pair_is_clear(pair));
    testrun(1 == peer_read(&t.peer, 1));
    testrun(22 == t.peer.head[0]);
    testrun(3 == t.peer.head[13]);

    /* The cookie of the peer is accepted, but the first flight cannot be
     * sent: the association is dropped. The ClientHello sent again starts
     * the handshake, which is done. */

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));
    testrun(!peer_handshake(&t.peer, 1));
    testrun(3 == t.peer.head[13]);

    t.peer.hold = true;
    ERR_clear_error();
    testrun(1 != SSL_do_handshake(t.peer.ssl));
    ERR_clear_error();
    t.peer.hold = false;
    testrun(2 == t.peer.sent);

    size_t cookie_size = t.peer.last_size;
    uint8_t cookie_hello[4096] = {0};
    memcpy(cookie_hello, t.peer.last, cookie_size);

    proxy->socket = -1;
    memcpy(buffer, cookie_hello, cookie_size);
    errno = 0;
    testrun(!dtls_handshake_passive(proxy, pair, buffer, cookie_size));
    testrun(pair_is_clear(pair));
    proxy->socket = socket;

    memcpy(buffer, cookie_hello, cookie_size);
    testrun(io_external_ssl(proxy, buffer, cookie_size, &t.peer.addr));
    testrun(NULL != pair->dtls.ssl);
    testrun(!pair->dtls.handshaked);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);

    testrun(peer_handshake(&t.peer, 20));
    testrun(pair->dtls.handshaked);
    testrun(pair->srtp.ready);
    testrun(0 == strcmp("DTLSv1.2", SSL_get_version(pair->dtls.ssl)));

    dtls_drop(pair);
    testrun(pair_is_clear(pair));
    peer_read(&t.peer, 0);

#ifdef DTLS1_3_VERSION

    /* (An OpenSSL without DTLS 1.3, e.g. 3.x of Debian 13, has no handshake
     * which is started without the cookie exchange: nothing to check) */

    /* A ClientHello of DTLS 1.3 in one datagram starts the handshake at
     * once, with a deadline */

    size = peer_hello(&t.peer, false, hello, sizeof(hello));
    testrun(size > 60);
    testrun(ov_dtls_client_hello_offers_dtls13(hello, size));

    memcpy(buffer, hello, size);
    testrun(dtls_handshake_passive(proxy, pair, buffer, size));
    testrun(NULL != pair->dtls.ssl);
    testrun(!pair->dtls.handshaked);
    testrun(0 != pair->dtls.handshake_deadline_usec);
    testrun(OV_TIMER_INVALID != pair->dtls.timer);
    testrun(0 < peer_read(&t.peer, 1));

    dtls_drop(pair);
    testrun(pair_is_clear(pair));
    peer_read(&t.peer, 0);

    // the answer cannot be sent: nothing is kept
    proxy->socket = -1;
    memcpy(buffer, hello, size);
    errno = 0;
    testrun(!dtls_handshake_passive(proxy, pair, buffer, size));
    testrun(pair_is_clear(pair));
    testrun(0 == pair->dtls.handshake_deadline_usec);
    proxy->socket = socket;

    /* One of DTLS 1.3 which offers no cipher of the proxy: the handshake
     * fails, nothing is kept */

    size_t o = 13 + 12 + 34;
    o += 1 + hello[o];
    o += 1 + hello[o];
    size_t ciphers = ((size_t)hello[o] << 8) | hello[o + 1];
    o += 2;
    testrun(ciphers >= 2);
    testrun(o + ciphers < size);

    for (size_t i = 0; i + 1 < ciphers; i += 2) {
        hello[o + i] = 0x13;
        hello[o + i + 1] = 0x05;
    }

    testrun(ov_dtls_client_hello_offers_dtls13(hello, size));

    memcpy(buffer, hello, size);
    testrun(!dtls_handshake_passive(proxy, pair, buffer, size));
    testrun(pair_is_clear(pair));
    testrun(0 == pair->dtls.handshake_deadline_usec);

    // not an error of the socket, and not of the stream
    memcpy(buffer, hello, size);
    testrun(io_external_ssl(proxy, buffer, size, &t.peer.addr));
    testrun(pair_is_clear(pair));
    testrun(OV_ICE_PROXY_GENERIC_FAILED != stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_FAILED != stream->state);
    peer_read(&t.peer, 0);

#endif /* DTLS1_3_VERSION */

    /* The peer is not locked out by any of it */

    testrun(OV_ICE_PROXY_GENERIC_FAILED != stream->state_protocol.dtls);
    testrun(OV_ICE_PROXY_GENERIC_FAILED != stream->state);

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&t.peer, 20));
    testrun(pair->dtls.handshaked);
    testrun(pair->srtp.ready);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_handshake_refused_by_peer(void) {

    /* The peer ends the handshake with a fatal alert (it does not accept
     * the certificate of the proxy): the association is dropped, the peer
     * may start again */

    for (int dtls12 = 0; dtls12 < 2; dtls12++) {

        Setup t = {0};
        testrun(setup(&t));

        Stream *stream = t.stream;
        Pair *pair = t.pair;
        testrun(register_pair(pair));

        testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, 1 == dtls12));
        SSL_set_verify(t.peer.ssl, SSL_VERIFY_PEER, NULL);

        testrun(!peer_handshake(&t.peer, 20));
        ERR_clear_error();

        // the handshake was started
        testrun(1 < t.peer.sent);
        testrun(0 < t.peer.received);

        testrun(pair_is_clear(pair));
        testrun(!pair->srtp.ready);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED != stream->state_protocol.dtls);
        testrun(stream_has_no_keys(stream));

        peer_read(&t.peer, 0);

        testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, 1 == dtls12));
        testrun(peer_handshake(&t.peer, 20));
        testrun(pair->dtls.handshaked);
        testrun(pair->srtp.ready);
        testrun(OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.dtls);

        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_dtls_io_invalid(void) {

    Setup t = {0};
    testrun(setup(&t));

    Pair *pair = t.pair;
    uint8_t buffer[100] = {22};

    testrun(!dtls_io(NULL, buffer, sizeof(buffer)));
    testrun(!dtls_io(pair, NULL, sizeof(buffer)));
    testrun(!dtls_io(pair, buffer, 0));

    // without association
    testrun(!dtls_io(pair, buffer, sizeof(buffer)));
    testrun(pair_is_clear(pair));

    Pair lone = {0};
    lone.stream = t.stream;
    lone.dtls.timer = OV_TIMER_INVALID;
    lone.dtls.ssl = SSL_new(t.proxy->dtls.ctx);
    testrun(lone.dtls.ssl);

    // more than an int holds
    testrun(!dtls_io(&lone, buffer, (size_t)INT_MAX + 1));

    // without the BIO the datagrams are written to
    testrun(!dtls_io(&lone, buffer, sizeof(buffer)));

    BIO *read = BIO_new(BIO_s_mem());
    BIO *write = BIO_new(BIO_s_mem());
    testrun(read && write);
    BIO_set_mem_eof_return(read, -1);
    SSL_set_bio(lone.dtls.ssl, read, write);
    lone.dtls.read = read;

    /* A handshake of the active side is not done by the proxy: the datagram
     * is taken, the handshake does not go on */

    lone.dtls.type = OV_ICE_PROXY_GENERIC_DTLS_ACTIVE;
    testrun(!dtls_io(&lone, buffer, sizeof(buffer)));
    testrun(NULL != lone.dtls.ssl);
    testrun(!lone.dtls.handshaked);
    testrun(sizeof(buffer) == BIO_ctrl_pending(read));
    testrun(0 == BIO_ctrl_pending(write));
    testrun(!lone.srtp.ready);

    /* No keys without association, or without certificate of the peer */

    testrun(!certificate_matches(NULL, NULL));
    testrun(!certificate_matches(t.stream, NULL));
    testrun(!peer_certificate_matches(NULL));
    testrun(!peer_certificate_matches(pair));
    testrun(!peer_certificate_matches(&lone));

    uint32_t key_len = 0;
    uint32_t salt_len = 0;
    uint8_t key[OV_ICE_PROXY_SRTP_KEY_MAX] = {0};
    uint8_t salt[OV_ICE_PROXY_SRTP_SALT_MAX] = {0};
    testrun(NULL ==
            dtls_get_srtp_keys(NULL, &key_len, &salt_len, key, salt, key, salt));
    testrun(!get_profile(NULL));
    testrun(!get_profile(pair));
    testrun(!get_profile(&lone));
    testrun(!lone.srtp.ready);

    dtls_drop(&lone);
    testrun(pair_is_clear(&lone));

    /* Certificates, and the cookies of TLS 1.3 */

    testrun(!load_certificates(NULL, &t.proxy->public.config, "DTLS"));
    testrun(!load_certificates(t.proxy->dtls.ctx, NULL, "DTLS"));
    testrun(!load_certificates(t.proxy->dtls.ctx, &t.proxy->public.config,
                               NULL));
    testrun(load_certificates(t.proxy->dtls.ctx, &t.proxy->public.config,
                              "DTLS"));

    unsigned char cookie[DTLS1_COOKIE_LENGTH + 1] = {0};
    testrun(0 == ice_proxy_stateless_cookie_generate(NULL, cookie, NULL));
    testrun(0 == ice_proxy_stateless_cookie_verify(NULL, cookie,
                                                   DTLS1_COOKIE_LENGTH + 1));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint32_t no_timer(ov_event_loop *self, uint64_t relative_usec,
                         void *data,
                         bool (*callback)(uint32_t id, void *data)) {

    UNUSED(self);
    UNUSED(relative_usec);
    UNUSED(data);
    UNUSED(callback);
    return OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

int test_dtls_without_timer(void) {

    /* The loop has no timer left */

    Setup t = {0};
    testrun(setup(&t));

    ov_ice_proxy *proxy = t.proxy;
    Pair *pair = t.pair;
    testrun(register_pair(pair));

    uint32_t (*set)(ov_event_loop *, uint64_t, void *,
                    bool (*)(uint32_t, void *)) = t.loop->timer.set;

    /* The keys of the cookies are renewed, but not again: reported */

    testrun(ov_event_loop_timer_unset(t.loop, proxy->timer.dtls_key_renew,
                                      NULL));

    t.loop->timer.set = no_timer;
    testrun(!renew_dtls_keys(0, proxy));
    testrun(OV_TIMER_INVALID == proxy->timer.dtls_key_renew);

    // DTLS is not configured without the renewal of the keys
    testrun(!configure_dtls(proxy));
    testrun(OV_TIMER_INVALID == proxy->timer.dtls_key_renew);

    /* A handshake is started without timer for its flights and its
     * deadline: it was kept for as long as the session, it is dropped at
     * once */

    for (int dtls12 = 0; dtls12 < 2; dtls12++) {

        testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, 1 == dtls12));

        // DTLS 1.2: the second ClientHello, with the cookie, starts it
        for (int i = 0; i < 2; i++)
            testrun(!peer_handshake(&t.peer, 1));

        testrun(NULL == pair->dtls.ssl);
        testrun(0 == pair->dtls.handshake_deadline_usec);
        testrun(OV_TIMER_INVALID == pair->dtls.timer);
        peer_drain(&t.peer);
    }

    t.loop->timer.set = set;

    // with a timer, a new handshake is done

    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      false));
    testrun(peer_handshake(&t.peer, 20));
    testrun(pair->dtls.handshaked);
    testrun(pair->srtp.ready);

    testrun(configure_dtls(proxy));
    testrun(OV_TIMER_INVALID != proxy->timer.dtls_key_renew);

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static bool transaction_is_known(Setup *t, const char *id) {

    char key[25] = {0};

    for (size_t i = 0; i < 12; i++)
        snprintf(key + 2 * i, 3, "%02x", (uint8_t)id[i]);

    return NULL != ov_dict_get(t->proxy->transactions, key);
}

/*----------------------------------------------------------------------------*/

/* The answer of setup, with another SSRC, or without one (NULL) */
static bool answer_with(Setup *t, const uint32_t *ssrc) {

    char sdp[2048] = {0};
    char line[64] = {0};

    if (ssrc)
        snprintf(line, sizeof(line), "a=ssrc:%u cname:x\r\n", *ssrc);

    snprintf(sdp, sizeof(sdp),
             "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
             "a=ice-options:trickle\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\nc=IN IP4 127.0.0.1\r\n"
             "a=ice-ufrag:" TEST_UFRAG "\r\na=ice-pwd:" TEST_PASS "\r\n"
             "a=setup:active\r\na=fingerprint:%s\r\n"
             "%s",
             fingerprint_of_test_cert(), line);

    ov_sdp_session *answer = ov_sdp_parse(sdp, strlen(sdp));
    if (!answer)
        return false;

    bool result =
        ov_ice_proxy_generic_update_session(t->generic, t->id, answer);

    ov_sdp_session_free(answer);
    return result;
}

/*----------------------------------------------------------------------------*/

static bool answer_again(Setup *t, uint32_t ssrc) {
    return answer_with(t, &ssrc);
}

/*----------------------------------------------------------------------------*/

static int media_count = 0;

static void cb_media(void *userdata, const char *uuid, int stream,
                     uint8_t *buffer, size_t size) {

    UNUSED(userdata);
    UNUSED(uuid);
    UNUSED(stream);
    UNUSED(buffer);
    UNUSED(size);
    media_count++;
}

/*----------------------------------------------------------------------------*/

/* A Binding request of the peer, from whatever address */
static bool request_from(Setup *t, const ov_socket_data *from,
                         bool controlling, bool use_candidate) {

    static uint32_t count = 0;

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    char tid[13] = {0};
    snprintf(tid, sizeof(tid), "req-%08u", count++);

    size_t len = ov_stun_ice_encode_binding_request(
        buf, sizeof(buf), (const uint8_t *)tid, TEST_UFRAG, t->stream->uuid,
        t->stream->local.pass, 0x6e0001ff, controlling,
        controlling ? UINT64_MAX : 1, use_candidate);

    return (len > 20) && io_external_stun(t->proxy, buf, len, from);
}

/*----------------------------------------------------------------------------*/

/* The peer answers all checks which arrived at its socket */
static int answer_checks(Setup *t, Peer *peer) {

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};
    int count = 0;

    struct pollfd pfd = {.fd = peer->socket, .events = POLLIN};

    while (1 == poll(&pfd, 1, 2)) {

        ssize_t n = recv(peer->socket, in, sizeof(in), 0);
        if (n <= 0)
            break;

        // Binding requests only
        if ((0 != in[0]) || (1 != in[1]))
            continue;

        count++;

        size_t len = ov_stun_ice_encode_success_response(
            out, sizeof(out), in, (size_t)n, &peer->addr.sa, TEST_PASS);

        io_external_stun(t->proxy, out, len, &peer->addr);
    }

    return count;
}

/*----------------------------------------------------------------------------*/

/* A session completed with the peer of the candidate */
static bool setup_completed(Setup *t, bool controlling) {

    if (!setup(t))
        return false;

    t->proxy->public.config.callbacks.stream.io = cb_media;

    if (!register_pair(t->pair) ||
        !peer_dtls(&t->peer, "SRTP_AES128_CM_SHA1_80", OV_TEST_CERT,
                   OV_TEST_CERT_KEY, false) ||
        !peer_handshake(&t->peer, 20))
        return false;

    peer_drain(&t->peer);

    const uint64_t start = ov_time_get_current_time_usecs();

    while ((OV_ICE_PROXY_GENERIC_COMPLETED != t->session->state) &&
           (ov_time_get_current_time_usecs() - start < WAIT_MAX_USECS)) {

        request_from(t, &t->peer.addr, !controlling, !controlling);
        t->loop->run(t->loop, 20000);
        answer_checks(t, &t->peer);
    }

    return (OV_ICE_PROXY_GENERIC_COMPLETED == t->session->state) &&
           (controlling == t->session->controlling) &&
           (t->pair == t->stream->selected);
}

/*----------------------------------------------------------------------------*/

/* The peer sends requests from its address for some time. Who does not
 * answer (NULL) is dead. Ends with the pair of `until` selected. */
static bool run_follow(Setup *t, const ov_socket_data *from, Peer *answers,
                       Peer *more, bool controlling, uint64_t usecs) {

    uint64_t start = ov_time_get_current_time_usecs();

    while (ov_time_get_current_time_usecs() - start < usecs) {

        request_from(t, from, !controlling, !controlling);
        t->loop->run(t->loop, 50000);

        if (answers)
            answer_checks(t, answers);

        if (more)
            answer_checks(t, more);

        if (t->stream->selected == get_pair_by_remote(t->stream, from))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* The SRTP of the peer: one context for as long as the peer lives */
typedef struct {

    // of their own: libsrtp has one key for "any SSRC" per session
    srtp_t receive;
    srtp_t send;
    uint8_t in[OV_ICE_PROXY_SRTP_KEY_MAX];
    uint8_t out[OV_ICE_PROXY_SRTP_KEY_MAX];
    uint32_t ssrc;

} PeerSrtp;

/*----------------------------------------------------------------------------*/

static bool peer_srtp_open(PeerSrtp *self, Peer *peer, uint32_t ssrc) {

    Keys keys = {0};
    srtp_policy_t in = {0};
    srtp_policy_t out = {0};

    memset(self, 0, sizeof(PeerSrtp));
    self->ssrc = ssrc;

    if (!peer_keys(peer, &keys) ||
        !ov_ice_srtp_policy_from_profile(keys.profile, &in.rtp, &in.rtcp) ||
        !ov_ice_srtp_policy_from_profile(keys.profile, &out.rtp, &out.rtcp))
        return false;

    memcpy(self->in, keys.server_key, keys.key_len);
    memcpy(self->in + keys.key_len, keys.server_salt, keys.salt_len);
    memcpy(self->out, keys.client_key, keys.key_len);
    memcpy(self->out + keys.key_len, keys.client_salt, keys.salt_len);

    in.ssrc.type = ssrc_any_inbound;
    in.key = self->in;
    out.ssrc.type = ssrc_any_outbound;
    out.key = self->out;

    return (srtp_err_status_ok == srtp_create(&self->receive, &in)) &&
           (srtp_err_status_ok == srtp_create(&self->send, &out));
}

/*----------------------------------------------------------------------------*/

static void peer_srtp_close(PeerSrtp *self) {

    srtp_dealloc(self->receive);
    srtp_dealloc(self->send);
}

/*----------------------------------------------------------------------------*/

/* One packet in each direction, both accepted */
static bool media_both_ways(Setup *t, Peer *peer, PeerSrtp *srtp,
                            uint16_t seq) {

    uint8_t packet[OV_UDP_PAYLOAD_OCTETS] = {0x80, 100, (uint8_t)(seq >> 8),
                                             (uint8_t)seq};
    uint32_t ssrc = htonl(srtp->ssrc);
    memcpy(packet + 8, &ssrc, 4);

    int len = 112;
    int before = media_count;

    if (srtp_err_status_ok != srtp_protect(srtp->send, packet, &len))
        return false;

    sendto(peer->socket, packet, (size_t)len, 0,
           (struct sockaddr *)&t->proxy->local.sa, sizeof(struct sockaddr_in));

    const uint64_t start = ov_time_get_current_time_usecs();

    while ((before == media_count) &&
           (ov_time_get_current_time_usecs() - start < WAIT_MAX_USECS))
        t->loop->run(t->loop, 2000);

    if (before + 1 != media_count)
        return false;

    uint8_t rtp[112] = {0x80, 100, (uint8_t)(seq >> 8), (uint8_t)seq};

    if (0 >= ov_ice_proxy_generic_stream_send(t->generic, t->id, 0, rtp,
                                              sizeof(rtp)))
        return false;

    struct pollfd pfd = {.fd = peer->socket, .events = POLLIN};

    while (1 == poll(&pfd, 1, WAIT_SOME)) {

        uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
        ssize_t n = recv(peer->socket, in, sizeof(in), 0);

        if ((n <= 0) || (0x80 != in[0]))
            continue;

        int l = (int)n;
        return srtp_err_status_ok == srtp_unprotect(srtp->receive, in, &l);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Media beyond a wrap of the sequence number */
static bool media_wrap(Setup *t, Peer *peer, PeerSrtp *srtp) {

    for (uint32_t seq = 20000; seq <= 65536 + 10; seq += 5000) {
        if (!media_both_ways(t, peer, srtp, (uint16_t)seq))
            return false;
    }

    return media_both_ways(t, peer, srtp, 10000);
}

/*----------------------------------------------------------------------------*/

/* The peer moves to another address while media runs: the stream follows,
 * whichever side is controlling, and the keys stay with their rollover
 * counter: media is understood in both directions. */
static int check_peer_moves(bool controlling) {

    Setup t = {0};
    PeerSrtp srtp = {0};
    testrun(setup_completed(&t, controlling));
    testrun(peer_srtp_open(&srtp, &t.peer, TEST_SSRC));
    testrun(media_wrap(&t, &t.peer, &srtp));

    Peer moved = {0};
    testrun(peer_open(&moved, &t));

    testrun(run_follow(&t, &moved.addr, &moved, NULL, controlling,
                       WAIT_MAX_USECS));
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == t.session->state);
    testrun(!t.pair->nominated);

    peer_drain(&moved);
    testrun(media_both_ways(&t, &moved, &srtp, 10001));

    // and back
    peer_drain(&t.peer);
    testrun(run_follow(&t, &t.peer.addr, &t.peer, NULL, controlling,
                       WAIT_MAX_USECS));
    peer_drain(&t.peer);
    testrun(media_both_ways(&t, &t.peer, &srtp, 10002));

    peer_srtp_close(&srtp);
    peer_close(&moved);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_peer_moves_controlling(void) { return check_peer_moves(true); }

/*----------------------------------------------------------------------------*/

int test_peer_moves_controlled(void) { return check_peer_moves(false); }

/*----------------------------------------------------------------------------*/

int test_peer_does_not_move(void) {

    Setup t = {0};
    testrun(setup_completed(&t, true));

    /* The peer is silent for about 12 seconds, more if the process is held up:
     * its consent, lost after 30, is not what is tested */
    t.proxy->consent.timeout_usecs = 10 * WAIT_MAX_USECS;

    Peer other = {0};
    testrun(peer_open(&other, &t));

    /* The pair selected answers: requests from another address do not move
     * the media, even if that address answers as well */

    testrun(!run_follow(&t, &other.addr, &t.peer, &other, true, 4000000));
    testrun(t.pair == t.stream->selected);

    for (Pair *pair = t.stream->pairs; pair; pair = ov_node_next(pair))
        testrun((pair == t.pair) || !pair->nominated);

    /* Nobody answers (a captured request, sent again after the peer is
     * gone): nothing is selected, and the checks end */

    testrun(!run_follow(&t, &other.addr, NULL, NULL, true, 1000000));
    testrun(t.pair == t.stream->selected);

    // (each tick sets the timer of the next one: their number is bounded)
    const uint64_t start = ov_time_get_current_time_usecs();

    while ((OV_TIMER_INVALID != t.stream->follow.timer) &&
           (ov_time_get_current_time_usecs() - start < WAIT_MAX_USECS)) {

        t.loop->run(t.loop, 10 * 1000);
        testrun(OV_ICE_PROXY_FOLLOW_MAX_TICKS + 1 >= t.stream->follow.tick);
    }

    testrun(OV_TIMER_INVALID == t.stream->follow.timer);
    peer_drain(&other);
    t.loop->run(t.loop, 1000 * 1000);
    testrun(OV_TIMER_INVALID == t.stream->follow.timer);
    testrun(0 == answer_checks(&t, &other));
    testrun(t.pair == t.stream->selected);
    testrun(OV_ICE_PROXY_GENERIC_COMPLETED == t.session->state);

    /* The controlled side does not select the pair of an address which does
     * not answer now, only because it once did (a captured request with
     * USE-CANDIDATE) */

    peer_close(&other);
    setup_clear(&t);

    testrun(setup_completed(&t, false));
    testrun(peer_open(&other, &t));
    testrun(run_follow(&t, &other.addr, &other, NULL, false,
                       WAIT_MAX_USECS));
    Pair *now = t.stream->selected;
    testrun(now != t.pair);
    testrun(OV_ICE_PAIR_SUCCESS == t.pair->state);
    testrun(!run_follow(&t, &t.peer.addr, NULL, NULL, false, 1000000));
    testrun(now == t.stream->selected);

    peer_close(&other);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* More addresses of the peer than there are pairs, each was answered */
int test_peer_moves_often(void) {

    Setup t = {0};
    testrun(setup_completed(&t, false));

    Peer last = {0};

    for (int i = 0; i < OV_ICE_PROXY_PAIRS_MAX + 4; i++) {

        Peer next = {0};
        testrun(peer_open(&next, &t));

        // (the pairs made per second are bounded)
        t.stream->prflx.since = 0;

        testrun(run_follow(&t, &next.addr, &next, NULL, false,
                       WAIT_MAX_USECS));
        testrun(ov_node_count(t.stream->pairs) <= OV_ICE_PROXY_PAIRS_MAX);

        if (0 != i)
            peer_close(&last);
        last = next;
    }

    peer_close(&last);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_transactions_bounded(void) {

    Setup t = {0};
    testrun(setup(&t));

    /* the peer nominates with each request within Ta: one immediate
     * check of the pair, the others are left to the trigger queue */
    for (int i = 0; i < 100; i++) {

        // (however long the requests take)
        if (0 != t.pair->progress.last)
            t.pair->progress.last = ov_time_get_current_time_usecs();

        testrun(request_from(&t, &t.peer.addr, true, true));
    }

    testrun(OV_ICE_PROXY_PAIR_TRANSACTIONS_MAX >
            ov_dict_count(t.proxy->transactions));
    testrun(3 > ov_dict_count(t.proxy->transactions));

    // the peer asks for a check with each request, Ta apart, answers none
    for (int i = 0; i < 1000; i++) {
        t.pair->progress.last = 0;
        testrun(request_from(&t, &t.peer.addr, true, true));
    }

    testrun(OV_ICE_PROXY_PAIR_TRANSACTIONS_MAX ==
            ov_dict_count(t.proxy->transactions));

    size_t count = 0;
    for (Transaction *x = t.pair->transactions; x; x = x->pair_next)
        count++;
    testrun(OV_ICE_PROXY_PAIR_TRANSACTIONS_MAX == count);

    // the last one is there
    testrun(t.pair->transactions);
    testrun(transaction_is_known(&t, t.pair->transaction_id));

    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_update_remote_ssrc(void) {

    Setup t = {0};
    PeerSrtp srtp = {0};

    stream_update_remote_ssrc(NULL);

    testrun(setup_completed(&t, true));
    testrun(peer_srtp_open(&srtp, &t.peer, TEST_SSRC));
    testrun(media_wrap(&t, &t.peer, &srtp));

    /* The answer is repeated: nothing changes */

    testrun(answer_again(&t, TEST_SSRC));
    testrun(media_both_ways(&t, &t.peer, &srtp, 10001));

    /* With another SSRC the peer is heard with that one, what is sent to it
     * goes on */

    testrun(answer_again(&t, TEST_SSRC + 1));
    testrun(TEST_SSRC + 1 == t.stream->remote.ssrc);
    srtp.ssrc = TEST_SSRC + 1;
    testrun(media_both_ways(&t, &t.peer, &srtp, 10002));

    /* Without keys for it nothing of the peer is heard any more: failed */

    testrun(OV_ICE_PROXY_GENERIC_FAILED != t.session->state);
    t.stream->local.policy.rtp.cipher_type = 4711;
    testrun(answer_again(&t, TEST_SSRC + 2));
    testrun(OV_ICE_PROXY_GENERIC_FAILED == t.stream->state);
    testrun(OV_ICE_PROXY_GENERIC_FAILED == t.session->state);

    peer_srtp_close(&srtp);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Media of the peer is not heard */
static bool media_not_heard(Setup *t, Peer *peer, PeerSrtp *srtp,
                            uint16_t seq) {

    uint8_t packet[OV_UDP_PAYLOAD_OCTETS] = {0x80, 100, (uint8_t)(seq >> 8),
                                             (uint8_t)seq};
    uint32_t ssrc = htonl(srtp->ssrc);
    memcpy(packet + 8, &ssrc, 4);

    int len = 112;
    int before = media_count;

    if (srtp_err_status_ok != srtp_protect(srtp->send, packet, &len))
        return false;

    sendto(peer->socket, packet, (size_t)len, 0,
           (struct sockaddr *)&t->proxy->local.sa, sizeof(struct sockaddr_in));

    for (int i = 0; i < 20; i++)
        t->loop->run(t->loop, 2000);

    return before == media_count;
}

/*----------------------------------------------------------------------------*/

int test_ssrc_learned(void) {

    Setup t = {0};
    PeerSrtp srtp = {0};

    /* An answer without SSRC (e.g. recvonly of a browser without
     * microphone) completes */

    setup_without_ssrc = true;
    bool completed = setup_completed(&t, true);
    setup_without_ssrc = false;
    testrun(completed);
    testrun(!t.stream->remote.ssrc_known);
    testrun(!t.stream->remote.ssrc_is_seen);

    /* Not authenticated with the keys of the stream: not taken */

    Keys keys = {0};
    testrun(peer_keys(&t.peer, &keys));
    PeerSrtp wrong = {0};
    testrun(peer_srtp_open(&wrong, &t.peer, 4711));
    memset(wrong.out, 0x55, sizeof(wrong.out));
    srtp_dealloc(wrong.send);
    srtp_policy_t out = {0};
    testrun(ov_ice_srtp_policy_from_profile(keys.profile, &out.rtp, &out.rtcp));
    out.ssrc.type = ssrc_any_outbound;
    out.key = wrong.out;
    testrun(srtp_err_status_ok == srtp_create(&wrong.send, &out));
    testrun(media_not_heard(&t, &t.peer, &wrong, 1));
    testrun(!t.stream->remote.ssrc_is_seen);
    peer_srtp_close(&wrong);

    /* The first SSRC authenticated is the one of the stream */

    testrun(peer_srtp_open(&srtp, &t.peer, 4711));
    testrun(media_both_ways(&t, &t.peer, &srtp, 100));
    testrun(t.stream->remote.ssrc_is_seen);
    testrun(4711 == t.stream->remote.ssrc_seen);
    testrun(media_wrap(&t, &t.peer, &srtp));

    // another one is not
    PeerSrtp other = {0};
    testrun(peer_srtp_open(&other, &t.peer, 4712));
    testrun(media_not_heard(&t, &t.peer, &other, 200));
    peer_srtp_close(&other);

    // an answer without SSRC again keeps the one seen
    testrun(answer_with(&t, NULL));
    testrun(4711 == t.stream->remote.ssrc_seen);
    testrun(media_both_ways(&t, &t.peer, &srtp, 10003));

    /* Announced, the SSRC is the one of the answer, 0 too */

    testrun(answer_again(&t, 0));
    testrun(t.stream->remote.ssrc_known);
    testrun(!t.stream->remote.ssrc_is_seen);
    testrun(media_not_heard(&t, &t.peer, &srtp, 10004));
    srtp.ssrc = 0;
    testrun(media_both_ways(&t, &t.peer, &srtp, 10005));

    /* Without SSRC once more, it is learned anew */

    testrun(answer_with(&t, NULL));
    testrun(!t.stream->remote.ssrc_known);
    testrun(!t.stream->remote.ssrc_is_seen);
    srtp.ssrc = 4713;
    testrun(media_both_ways(&t, &t.peer, &srtp, 10006));
    testrun(4713 == t.stream->remote.ssrc_seen);

    peer_srtp_close(&srtp);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Sends packets which look like SRTP of the peer, each with an SSRC of its
 * own, without keys of the stream (a spoofed address) */
static void send_garbage(Setup *t, Peer *peer, uint32_t first, size_t count) {

    for (size_t i = 0; i < count; i++) {

        uint8_t packet[112] = {0x80, 100, (uint8_t)(i >> 8), (uint8_t)i};
        uint32_t ssrc = htonl(first + (uint32_t)i);
        memcpy(packet + 8, &ssrc, 4);
        memset(packet + 12, 0x55 + (int)i, sizeof(packet) - 12);

        sendto(peer->socket, packet, sizeof(packet), 0,
               (struct sockaddr *)&t->proxy->local.sa,
               sizeof(struct sockaddr_in));
    }
}

/*----------------------------------------------------------------------------*/

int test_ssrc_probe_flood(void) {

    Setup t = {0};
    PeerSrtp srtp = {0};
    uint32_t roc = 0;

    setup_without_ssrc = true;
    bool completed = setup_completed(&t, true);
    setup_without_ssrc = false;
    testrun(completed);
    testrun(!t.stream->remote.ssrc_known);
    testrun(!t.stream->remote.ssrc_is_seen);
    testrun(!t.stream->remote.ssrc_probe);

    /* A flood of SSRCs without the keys of the stream: none is taken, and
     * libsrtp gets no stream for any of them */

    int before = media_count;
    send_garbage(&t, &t.peer, 5000, 64);
    for (int i = 0; i < 50; i++)
        t.loop->run(t.loop, 2000);

    testrun(before == media_count);
    testrun(!t.stream->remote.ssrc_is_seen);
    testrun(t.stream->remote.ssrc_probe);
    testrun(srtp_err_status_ok !=
            srtp_get_stream_roc(t.session->srtp.in, 5000, &roc));
    testrun(srtp_err_status_ok !=
            srtp_get_stream_roc(t.session->srtp.in, 5063, &roc));
    testrun(srtp_err_status_ok !=
            srtp_get_stream_roc(t.stream->remote.ssrc_probe, 5000, &roc));

    /* The first packet of the peer right after more of it is taken */

    send_garbage(&t, &t.peer, 6000, 64);
    testrun(peer_srtp_open(&srtp, &t.peer, 4711));
    testrun(media_both_ways(&t, &t.peer, &srtp, 100));
    testrun(t.stream->remote.ssrc_is_seen);
    testrun(4711 == t.stream->remote.ssrc_seen);
    testrun(!t.stream->remote.ssrc_probe);
    testrun(srtp_err_status_ok ==
            srtp_get_stream_roc(t.session->srtp.in, 4711, &roc));
    testrun(media_both_ways(&t, &t.peer, &srtp, 101));

    peer_srtp_close(&srtp);
    setup_clear(&t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#ifdef DTLS1_3_VERSION

/* A fresh DTLS 1.3 peer, its first flight, @returns whether the peer got as
 * far as to return our cookie (rounds of flights) */
static bool dtls13_attempt(Setup *t, Pair *pair, int rounds) {

    if (!peer_dtls(&t->peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                   false))
        return false;

    for (int i = 0; i < rounds; i++) {
        peer_handshake(&t->peer, 1);
        if (pair->dtls.ssl && ov_dtls_cookie_is_returned(pair->dtls.ssl))
            return true;
    }

    // (not drained: SSL_read of the peer answered the HelloRetryRequest)
    return false;
}

#endif /* DTLS1_3_VERSION */

int test_dtls13_passive_attempt_limit(void) {

#ifdef DTLS1_3_VERSION
    Setup t = {0};
    testrun(setup_config(&t, NULL, NULL));

    Pair *pair = t.pair;
    testrun(register_pair(pair));
    select_pair(&t, pair);

    /* ClientHellos which only claim the address of the peer (spoofed: the
     * HelloRetryRequest with our cookie goes to the peer, which does not
     * answer it) are not counted: they kept the peer out for the window */
    for (uint32_t i = 0; i < 3 * OV_ICE_PROXY_DTLS_PASSIVE_ATTEMPTS_MAX; i++) {
        testrun(!dtls13_attempt(&t, pair, 1));
        testrun(pair->dtls.ssl);
        testrun(0 == pair->dtls.passive_attempts);
        dtls_drop(pair);
    }

    // handshakes whose peer returned the cookie are, once each
    for (uint32_t i = 0; i < OV_ICE_PROXY_DTLS_PASSIVE_ATTEMPTS_MAX; i++) {
        testrun(dtls13_attempt(&t, pair, 4));
        testrun(i + 1 == pair->dtls.passive_attempts);
        // broken off: the peer goes on no more
        dtls_drop(pair);
    }

    /* Next passive DTLS 1.3 attempt on the same pair must be refused */
    testrun(!dtls13_attempt(&t, pair, 1));
    testrun(NULL == pair->dtls.ssl);
    testrun(OV_ICE_PROXY_DTLS_PASSIVE_ATTEMPTS_MAX ==
            pair->dtls.passive_attempts);

    /* Not for good: once the window is over, it is tried again */
    pair->dtls.passive_window -= OV_ICE_PROXY_DTLS_PASSIVE_WINDOW_USEC;
    testrun(dtls13_attempt(&t, pair, 4));
    testrun(pair->dtls.ssl);
    testrun(1 == pair->dtls.passive_attempts);

    setup_clear(&t);
#endif
    return testrun_log_success();
}

int test_dtls_fragmented_client_hello(void) {

    /* A ClientHello which does not fit into one datagram (a post quantum key
     * share, a long list of ALPN, a small MTU): each fragment is a record of
     * its own, the cookie is asked for and returned nevertheless. */

    static const int mtus[] = {1200, 700, 256};

    for (int i = 0; i < 6; i++) {

        Setup t = {0};
        testrun(setup(&t));
        testrun(register_pair(t.pair));

        testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT,
                          OV_TEST_CERT_KEY, 0 != i / 3));
        testrun(0 != DTLS_set_link_mtu(t.peer.ssl, mtus[i % 3]));

        // 6 names of 99 octets
        uint8_t alpn[600] = {0};

        for (int k = 0; k < 6; k++) {
            alpn[k * 100] = 99;
            memset(alpn + k * 100 + 1, 'a' + k, 99);
        }

        testrun(0 == SSL_set_alpn_protos(t.peer.ssl, alpn, sizeof(alpn)));

        testrun(peer_handshake(&t.peer, 20));
        testrun(t.pair->dtls.ssl);

        setup_clear(&t);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_dtls_error_queue(void) {

    /* The error queue is the one of the thread: what the handshake of one
     * peer left in it was taken for an error of the next connection. */

    Setup t = {0};
    testrun(setup(&t));
    testrun(register_pair(t.pair));

    // a ClientHello without cookie: DTLSv1_listen returns 0
    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));

    t.peer.hold = true;
    testrun(0 >= SSL_do_handshake(t.peer.ssl));
    t.peer.hold = false;
    ERR_clear_error();

    uint8_t hello[4096] = {0};
    const size_t size = t.peer.last_size;
    testrun((size > 0) && (size < sizeof(hello)));

    memcpy(hello, t.peer.last, size);
    io_external_ssl(t.proxy, hello, size, &t.peer.addr);
    testrun(0 == ERR_peek_error());

    // broken in each way: whatever it is refused for, nothing is left
    for (size_t i = 13; i < size; i++) {

        memcpy(hello, t.peer.last, size);
        hello[i] ^= 0xFF;
        io_external_ssl(t.proxy, hello, size, &t.peer.addr);
        testrun(0 == ERR_peek_error());
    }

    // something left by someone else does not break the handshake
    testrun(peer_dtls(&t.peer, TEST_PROFILES, OV_TEST_CERT, OV_TEST_CERT_KEY,
                      true));
    testrun(peer_handshake(&t.peer, 20));

    setup_clear(&t);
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

    testrun_test(test_srtp_profiles_supported);
    testrun_test(test_create_fingerprint_cert);
    testrun_test(test_dtls_filter);
    testrun_test(test_srtp_unset_data);
    testrun_test(test_configure_dtls);
    testrun_test(test_io_external_ssl_ignored);
    testrun_test(test_cookie_exchange);
    testrun_test(test_cookie_keys_renewed);
    testrun_test(test_handshake);
    testrun_test(test_handshake_of_selected_pair);
    testrun_test(test_handshake_profiles);
    testrun_test(test_fingerprint);
    testrun_test(test_fingerprint_dtls12);
    testrun_test(test_peer_without_certificate);
    testrun_test(test_foreign_certificate_of_another_pair);
    testrun_test(test_foreign_certificate_before_completion);
    testrun_test(test_dtls_restart_of_another_pair);
    testrun_test(test_dtls_of_another_pair);
    testrun_test(test_garbage_before_handshake);
    testrun_test(test_garbage_after_handshake);
    testrun_test(test_stream_callback_selected_ready);
    testrun_test(test_stream_complete_dtls);
    testrun_test(test_dtls_retransmit_timeout_exhaustion);
    testrun_test(test_pair_adopt_dtls);
    testrun_test(test_nomination_ignores_foreign_handshake);
    testrun_test(test_nomination_while_handshake_runs);
    testrun_test(test_nomination_ignores_diverting_handshake);
    testrun_test(test_nomination_straddling_handshake);
    testrun_test(test_nomination_ignores_diverting_handshake_dtls13);
    testrun_test(test_handshake_deadline_dtls12);
    testrun_test(test_handshake_deadline);
    testrun_test(test_blind_hellos_dtls13);
    testrun_test(test_cookie_flood);
    testrun_test(test_dtls_timer_of_incomplete_pair);
    testrun_test(test_dtls_handshake_passive_errors);
    testrun_test(test_handshake_refused_by_peer);
    testrun_test(test_dtls_io_invalid);
    testrun_test(test_dtls_without_timer);
    testrun_test(test_peer_moves_controlling);
    testrun_test(test_peer_moves_controlled);
    testrun_test(test_peer_does_not_move);
    testrun_test(test_peer_moves_often);
    testrun_test(test_transactions_bounded);
    testrun_test(test_update_remote_ssrc);
    testrun_test(test_ssrc_learned);
    testrun_test(test_ssrc_probe_flood);
    testrun_test(test_dtls13_passive_attempt_limit);
    testrun_test(test_dtls_fragmented_client_hello);
    testrun_test(test_dtls_error_queue);

    if (peer_bio) {
        BIO_meth_free(peer_bio);
        peer_bio = NULL;
    }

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
