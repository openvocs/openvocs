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
        @file           ov_ice_test.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "ov_ice.c"
#include <ov_test/testrun.h>

#include "../include/ov_stun_attributes_rfc5245.h"
#include "../include/ov_stun_attributes_rfc5389.h"
#include "../include/ov_stun_binding.h"
#include "../include/ov_stun_frame.h"
#include "../include/ov_stun_ice_auth.h"
#include "../include/ov_stun_nonce.h"
#include "../include/ov_stun_realm.h"
#include "../include/ov_turn_allocate.h"
#include "../include/ov_turn_attr_data.h"
#include "../include/ov_turn_attr_lifetime.h"
#include "../include/ov_turn_attr_xor_peer_address.h"
#include "../include/ov_turn_attr_xor_relayed_address.h"
#include "../include/ov_turn_create_permission.h"
#include "../include/ov_turn_data.h"
#include "../include/ov_turn_refresh.h"
#include "../include/ov_turn_send.h"
#include <ov_sdp/ov_sdp.h>

#include <openssl/evp.h>

#include <fcntl.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

static const char *OFFER = "v=0\r\n"
                           "o=- 1 1 IN IP4 0.0.0.0\r\n"
                           "s=-\r\n"
                           "t=0 0\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n";

static const char *REMOTE = "v=0\r\n"
                            "o=- 1 1 IN IP4 0.0.0.0\r\n"
                            "s=-\r\n"
                            "t=0 0\r\n"
                            "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                            "a=rtpmap:100 opus/48000/2\r\n"
                            "a=ice-ufrag:abcd\r\n"
                            "a=ice-pwd:0123456789012345678901\r\n"
                            "a=ice-options:trickle\r\n"
                            "a=fingerprint:sha-256 AA:BB\r\n"
                            "a=setup:active\r\n"
                            "a=rtcp-mux\r\n"
                            "a=ssrc:1234 cname:x\r\n";

/*----------------------------------------------------------------------------*/

struct peer {

    ov_ice *ice;
    char session[40];

    struct peer *other;

    bool drop_in_callback;

    // port of a STUN server to gather a reflexive candidate at
    uint16_t stun_port;

    // port of a TURN server to gather a relayed candidate at
    uint16_t turn_port;

    // tell the other one the relayed candidates only
    bool relay_only;

    // tell the other one this port instead of the one of the candidates
    uint16_t fake_port;

    int completed;
    int failed;
    int dropped;

    size_t io_count;
    size_t io_size;
    uint8_t io[200];
};

/*----------------------------------------------------------------------------*/

/* A machine with too much to do lets the process stand still for seconds. What
 * is to happen is waited for (WAIT_FOR), with a deadline nothing but a defect
 * reaches. How fast it happened, and that nothing had to be sent again, can be
 * told only if the process was not held up: see stalled(). */

#define WAIT_MAX_USECS (60ULL * 1000 * 1000)

// a slice of the loop is 20 ms at most, whatever it does takes less than this
#define STALL_USECS (150 * 1000)

static uint64_t slice_last = 0;
static uint64_t slice_longest = 0;

/*----------------------------------------------------------------------------*/

static void stall_reset(void) {

    slice_last = ov_time_get_current_time_usecs();
    slice_longest = 0;
}

/*----------------------------------------------------------------------------*/

/* The process stood still since stall_reset, within the loop or outside */
static bool stalled(void) {

    uint64_t now = ov_time_get_current_time_usecs();

    if (now - slice_last > slice_longest)
        slice_longest = now - slice_last;

    slice_last = now;
    return slice_longest > STALL_USECS;
}

/*----------------------------------------------------------------------------*/

/* The loop for this time, in slices */
static void run_for(ov_event_loop *loop, uint64_t usecs) {

    const uint64_t start = ov_time_get_current_time_usecs();
    uint64_t gone = 0;

    do {
        uint64_t slice = usecs - gone;
        loop->run(loop, (slice > 10 * 1000) ? 10 * 1000 : slice);
        stalled();
        gone = ov_time_get_current_time_usecs() - start;

    } while (gone < usecs);
}

/*----------------------------------------------------------------------------*/

/* Runs the loop until the condition is true, which is tested then */
#define WAIT_FOR(loop, condition)                                              \
    do {                                                                       \
        const uint64_t wait_start = ov_time_get_current_time_usecs();          \
        while (!(condition) &&                                                 \
               (ov_time_get_current_time_usecs() - wait_start <                \
                WAIT_MAX_USECS))                                               \
            run_for(loop, 5 * 1000);                                           \
        testrun(condition);                                                    \
    } while (0)

/*----------------------------------------------------------------------------*/

/* Something is there to be read */
static bool readable(int fd) {

    uint8_t in[1] = {0};
    return 0 < recv(fd, in, sizeof(in), MSG_PEEK | MSG_DONTWAIT);
}

/*----------------------------------------------------------------------------*/

static void cb_drop(void *userdata, const char *uuid) {

    struct peer *peer = userdata;
    UNUSED(uuid);
    if (peer)
        peer->dropped++;
}

/*----------------------------------------------------------------------------*/

static void cb_state(void *userdata, const char *uuid, ov_ice_state state) {

    struct peer *peer = userdata;
    if (!peer)
        return;

    if (OV_ICE_COMPLETED == state)
        peer->completed++;

    if (OV_ICE_FAILED == state)
        peer->failed++;

    // what a user of the library does once a session is of no use
    if (peer->drop_in_callback)
        ov_ice_drop_session(peer->ice, uuid);
}

/*----------------------------------------------------------------------------*/

static void cb_io(void *userdata, const char *uuid, int stream_id,
                  uint8_t *buffer, size_t size) {

    struct peer *peer = userdata;
    UNUSED(uuid);
    UNUSED(stream_id);

    if (!peer)
        return;

    peer->io_count++;
    peer->io_size = size;

    if (size <= sizeof(peer->io))
        memcpy(peer->io, buffer, size);
}

/*----------------------------------------------------------------------------*/

static bool cb_candidate(void *userdata, const char *uuid, const char *ufrag,
                         int stream_id, ov_ice_candidate candidate) {

    struct peer *peer = userdata;
    UNUSED(uuid);
    UNUSED(ufrag);

    if (!peer || !peer->other || (0 == peer->other->session[0]))
        return true;

    if (peer->relay_only && (OV_ICE_RELAYED != candidate.type))
        return true;

    if (peer->fake_port)
        candidate.port = peer->fake_port;

    /* What is signalled is the candidate, as with the string of the SDP:
     * not the server it was gathered at */

    candidate.server = (ov_ice_server){0};

    ov_ice_add_candidate(peer->other->ice, peer->other->session, stream_id,
                         &candidate);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool cb_end_of_candidates(void *userdata, const char *uuid,
                                 int stream_id) {

    struct peer *peer = userdata;
    UNUSED(uuid);

    if (!peer || !peer->other || (0 == peer->other->session[0]))
        return true;

    ov_ice_add_end_of_candidates(peer->other->ice, peer->other->session,
                                 stream_id);
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_ice *make_ice(ov_event_loop *loop, struct peer *peer) {

    ov_ice_config config = {.loop = loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    if (peer) {

        config.callbacks.userdata = peer;
        config.callbacks.session.drop = cb_drop;
        config.callbacks.session.state = cb_state;
        config.callbacks.stream.io = cb_io;
        config.callbacks.candidates.new = cb_candidate;
        config.callbacks.candidates.end_of_candidates = cb_end_of_candidates;
    }

    ov_ice *ice = ov_ice_create(&config);
    if (!ice)
        return NULL;

    if (peer)
        peer->ice = ice;

    if (getenv("OV_ICE_TEST_DEBUG")) {
        ov_ice_set_debug_stun(ice, true);
        ov_ice_set_debug_ice(ice, true);
        ov_ice_set_debug_dtls(ice, true);
    }

    ov_ice_add_interface(ice, "127.0.0.1");

    if (peer && peer->stun_port) {

        ov_ice_server server = {
            .type = OV_ICE_STUN_SERVER,
            .socket = {.type = UDP, .port = peer->stun_port}};

        strcpy(server.socket.host, "127.0.0.1");

        ov_ice_add_server(ice, server);
    }

    if (peer && peer->turn_port) {

        ov_ice_server server = {
            .type = OV_ICE_TURN_SERVER,
            .socket = {.type = UDP, .port = peer->turn_port}};

        strcpy(server.socket.host, "127.0.0.1");
        strcpy(server.auth.user, "user");
        strcpy(server.auth.pass, "secret");

        ov_ice_add_server(ice, server);
    }

    return ice;
}

/*----------------------------------------------------------------------------*/

static int udp_socket(uint16_t *port) {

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

static void send_to(int fd, uint16_t port, const uint8_t *buf, size_t len) {

    struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons(port)};
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(fd, buf, len, 0, (struct sockaddr *)&sa, sizeof(sa));
}

/*----------------------------------------------------------------------------*/

static bool offer(ov_ice *ice, char *id) {

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    const char *uuid = ov_ice_create_session_offer(ice, sdp);

    if (uuid)
        strcpy(id, uuid);

    ov_sdp_session_free(sdp);
    return (NULL != uuid);
}

/*----------------------------------------------------------------------------*/

static size_t binding_request(uint8_t *buf, size_t size,
                              const ov_ice_stream *stream, const char *pass,
                              bool controlling, uint64_t tiebreaker,
                              bool use_candidate) {

    /* A connectivity check as a peer sends it to `stream` */

    uint8_t *ptr = buf + 20;
    uint8_t tid[13] = "abcdefghijkl";
    char username[600] = {0};
    snprintf(username, sizeof(username), "%s:abcd", stream->uuid);

    memset(buf, 0, size);

    ov_stun_frame_set_request(buf, size);
    ov_stun_frame_set_method(buf, size, STUN_BINDING);
    ov_stun_frame_set_magic_cookie(buf, size);
    ov_stun_frame_set_transaction_id(buf, size, tid);

    if (controlling) {
        ov_stun_ice_controlling_encode(ptr, size - (ptr - buf), &ptr,
                                       tiebreaker);
    } else {
        ov_stun_ice_controlled_encode(ptr, size - (ptr - buf), &ptr,
                                      tiebreaker);
    }

    if (use_candidate)
        ov_stun_ice_use_candidate_encode(ptr, size - (ptr - buf), &ptr);

    ov_stun_ice_priority_encode(ptr, size - (ptr - buf), &ptr, 1234);
    ov_stun_username_encode(ptr, size - (ptr - buf), &ptr, (uint8_t *)username,
                            strlen(username));

    ov_stun_frame_set_length(buf, size,
                             (ptr - buf) - 20 +
                                 ov_stun_message_integrity_encoding_length() +
                                 ov_stun_fingerprint_encoding_length());

    if (!ov_stun_add_message_integrity(buf, (ptr - buf) + 24 + 8, ptr, &ptr,
                                       (uint8_t *)pass, strlen(pass)))
        return 0;

    if (!ov_stun_add_fingerprint(buf, (ptr - buf) + 8, ptr, &ptr))
        return 0;

    return ptr - buf;
}

/*----------------------------------------------------------------------------*/

static size_t count_fds(void) {

    size_t count = 0;

    for (int fd = 0; fd < 1024; fd++)
        if (-1 != fcntl(fd, F_GETFD))
            count++;

    return count;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      A TURN server, as much of it as the client needs (RFC 5766)
 *
 *      ------------------------------------------------------------------------
 */

struct turn_mock {

    ov_event_loop *loop;

    int server;
    int relay;
    uint16_t server_port;
    uint16_t relay_port;

    struct sockaddr_in client;
    bool allocated;

    // permissions are for addresses, not for ports
    bool permission;

    uint8_t key[16];
    char nonce[32];

    // answer the next Refresh with 438 and a new nonce
    bool stale_once;

    // sign with something else than the key of the credential
    bool bad_integrity;

    // never accept the credential
    bool reject;

    // Allocate requests which are lost: without and with credential
    size_t lose_plain;
    size_t lose_auth;

    uint32_t lifetime;

    size_t allocate_plain;
    size_t allocate_auth;
    size_t refreshes;
    size_t deallocations;
    size_t refresh_with_transport;
    size_t permissions;
    size_t sends;
    size_t datas;
    size_t rejected;
};

/*----------------------------------------------------------------------------*/

static void mock_send(struct turn_mock *m, uint8_t *out, uint8_t *ptr,
                      bool integrity, const struct sockaddr_in *to) {

    size_t size = OV_UDP_PAYLOAD_OCTETS;
    size_t len = ptr - out;
    uint8_t *next = NULL;

    ov_stun_frame_set_length(out, size, len - 20);

    if (integrity) {

        uint8_t key[16] = {0};
        memcpy(key, m->key, 16);

        if (m->bad_integrity)
            key[0] ^= 0xff;

        ov_stun_add_message_integrity(out, size, out + len, &next, key, 16);
        len = next - out;
        ov_stun_attribute_set_length(out, size, len - 20);
    }

    ov_stun_add_fingerprint(out, size, out + len, NULL);
    len += ov_stun_fingerprint_encoding_length();

    sendto(m->server, out, len, 0, (const struct sockaddr *)to, sizeof(*to));
}

/*----------------------------------------------------------------------------*/

static uint8_t *mock_start(uint8_t *out, const uint8_t *request, size_t length,
                           bool success) {

    size_t size = OV_UDP_PAYLOAD_OCTETS;
    memset(out, 0, size);

    if (success) {
        ov_stun_frame_set_success_response(out, size);
    } else {
        ov_stun_frame_set_error_response(out, size);
    }

    ov_stun_frame_set_method(out, size,
                             ov_stun_frame_get_method(request, length));
    ov_stun_frame_set_magic_cookie(out, size);
    ov_stun_frame_set_transaction_id(
        out, size, ov_stun_frame_get_transaction_id(request, length));

    return out + 20;
}

/*----------------------------------------------------------------------------*/

static void mock_challenge(struct turn_mock *m, const uint8_t *request,
                           size_t length, uint16_t code,
                           const struct sockaddr_in *to) {

    uint8_t out[OV_UDP_PAYLOAD_OCTETS];
    uint8_t *ptr = mock_start(out, request, length, false);
    size_t size = sizeof(out);

    ov_stun_error_code_encode(ptr, size - (ptr - out), &ptr, code,
                              (uint8_t *)"challenge", 9);
    ov_stun_realm_encode(ptr, size - (ptr - out), &ptr, (uint8_t *)"realm", 5);
    ov_stun_nonce_encode(ptr, size - (ptr - out), &ptr, (uint8_t *)m->nonce,
                         strlen(m->nonce));

    mock_send(m, out, ptr, false, to);
}

/*----------------------------------------------------------------------------*/

static bool mock_server_io(int socket, uint8_t events, void *userdata) {

    struct turn_mock *m = userdata;
    UNUSED(events);

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};
    size_t size = sizeof(out);

    uint8_t *attr[50] = {0};

    struct sockaddr_in from = {0};
    socklen_t flen = sizeof(from);

    ssize_t n =
        recvfrom(socket, in, sizeof(in), 0, (struct sockaddr *)&from, &flen);

    if (n < 20)
        return true;

    if (!ov_stun_frame_is_valid(in, n) || !ov_stun_frame_slice(in, n, attr, 50))
        return true;

    uint16_t method = ov_stun_frame_get_method(in, n);

    struct sockaddr_storage relay = {0};
    ov_socket_fill_sockaddr_storage(&relay, AF_INET, "127.0.0.1",
                                    m->relay_port);

    if (TURN_SEND == method) {

        /* Send indication: the data for the peer */

        uint8_t *attr_peer =
            ov_stun_attributes_get_type(attr, 50, TURN_XOR_PEER_ADDRESS);
        uint8_t *attr_data =
            ov_stun_attributes_get_type(attr, 50, TURN_ATTR_DATA);

        struct sockaddr_storage peer = {0};
        struct sockaddr_storage *ptr = &peer;
        const uint8_t *data = NULL;
        size_t len = 0;

        if (!attr_peer || !attr_data || !m->allocated || !m->permission ||
            !ov_turn_attr_xor_peer_address_decode(
                attr_peer, n - (attr_peer - in), in, &ptr) ||
            !ov_turn_attr_data_decode(attr_data, n - (attr_data - in), &data,
                                      &len)) {
            m->rejected++;
            return true;
        }

        m->sends++;
        sendto(m->relay, data, len, 0, (struct sockaddr *)&peer,
               sizeof(struct sockaddr_in));
        return true;
    }

    if (!ov_stun_frame_class_is_request(in, n))
        return true;

    /* Requests need the long term credential */

    uint8_t *attr_integrity =
        ov_stun_attributes_get_type(attr, 50, STUN_MESSAGE_INTEGRITY);

    if (TURN_ALLOCATE == method) {

        size_t *lose = attr_integrity ? &m->lose_auth : &m->lose_plain;

        if (0 < *lose) {
            (*lose)--;
            return true;
        }
    }

    if (!attr_integrity) {

        if (TURN_ALLOCATE == method)
            m->allocate_plain++;

        mock_challenge(m, in, n, 401, &from);
        return true;
    }

    uint8_t *attr_nonce = ov_stun_attributes_get_type(attr, 50, STUN_NONCE);
    uint8_t *nonce = NULL;
    size_t nonce_len = 0;

    if (m->reject || !attr_nonce ||
        !ov_stun_nonce_decode(attr_nonce, n - (attr_nonce - in), &nonce,
                              &nonce_len) ||
        !ov_stun_check_message_integrity(in, n, attr, 50, m->key, 16, true)) {

        if (TURN_ALLOCATE == method)
            m->allocate_auth++;

        mock_challenge(m, in, n, 401, &from);
        return true;
    }

    if ((nonce_len != strlen(m->nonce)) ||
        (0 != memcmp(nonce, m->nonce, nonce_len))) {

        mock_challenge(m, in, n, 438, &from);
        return true;
    }

    uint8_t *ptr = NULL;

    switch (method) {

    case TURN_ALLOCATE: {

        m->allocate_auth++;
        m->allocated = true;
        m->client = from;

        struct sockaddr_storage mapped = {0};
        memcpy(&mapped, &from, sizeof(from));

        ptr = mock_start(out, in, n, true);
        ov_turn_attr_xor_relayed_address_encode(ptr, size - (ptr - out), out,
                                                &ptr, &relay);
        ov_stun_xor_mapped_address_encode(ptr, size - (ptr - out), out, &ptr,
                                          &mapped);
        ov_turn_attr_lifetime_encode(ptr, size - (ptr - out), &ptr,
                                     m->lifetime);
        mock_send(m, out, ptr, true, &from);
        break;
    }

    case TURN_REFRESH:

        if (m->stale_once) {

            m->stale_once = false;
            strcpy(m->nonce, "nonce2");
            mock_challenge(m, in, n, 438, &from);
            break;
        }

        // REQUESTED-TRANSPORT is of the Allocate
        if (ov_stun_attributes_get_type(attr, 50, 0x0019))
            m->refresh_with_transport++;

        uint32_t asked = m->lifetime;
        uint8_t *attr_lifetime =
            ov_stun_attributes_get_type(attr, 50, TURN_LIFETIME);

        if (attr_lifetime &&
            ov_turn_attr_lifetime_decode(attr_lifetime,
                                         n - (attr_lifetime - in), &asked) &&
            (0 == asked)) {

            // the client is done with its allocation
            m->deallocations++;

        } else {

            asked = m->lifetime;
            m->refreshes++;
        }

        ptr = mock_start(out, in, n, true);
        ov_turn_attr_lifetime_encode(ptr, size - (ptr - out), &ptr, asked);
        mock_send(m, out, ptr, true, &from);
        break;

    case TURN_CREATE_PERMISSION:

        if (!ov_stun_attributes_get_type(attr, 50, TURN_XOR_PEER_ADDRESS))
            break;

        m->permissions++;
        m->permission = true;

        ptr = mock_start(out, in, n, true);
        mock_send(m, out, ptr, true, &from);
        break;

    default:
        break;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool mock_relay_io(int socket, uint8_t events, void *userdata) {

    /* What a peer sends to the relayed address: to the client, within a
     * Data indication */

    struct turn_mock *m = userdata;
    UNUSED(events);

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t tid[13] = {0};
    uint8_t *next = NULL;

    struct sockaddr_storage from = {0};
    socklen_t flen = sizeof(from);

    ssize_t n =
        recvfrom(socket, in, sizeof(in), 0, (struct sockaddr *)&from, &flen);

    if (n < 1)
        return true;

    if (!m->allocated || !m->permission) {
        m->rejected++;
        return true;
    }

    ov_stun_frame_generate_transaction_id(tid);

    if (!ov_turn_create_data(out, sizeof(out), &next, tid, &from, in, n, false))
        return true;

    m->datas++;

    sendto(m->server, out, next - out, 0, (struct sockaddr *)&m->client,
           sizeof(m->client));

    return true;
}

/*----------------------------------------------------------------------------*/

static bool mock_start_server(struct turn_mock *m, ov_event_loop *loop) {

    unsigned int len = 0;
    unsigned char md[EVP_MAX_MD_SIZE] = {0};

    m->loop = loop;
    m->server = udp_socket(&m->server_port);
    m->relay = udp_socket(&m->relay_port);
    m->lifetime = 600;
    strcpy(m->nonce, "nonce1");

    // the long term credential of "user" with "secret"
    const char *input = "user:realm:secret";

    if (1 != EVP_Digest(input, strlen(input), md, &len, EVP_md5(), NULL))
        return false;

    memcpy(m->key, md, 16);

    return loop->callback.set(loop, m->server, OV_EVENT_IO_IN, m,
                              mock_server_io) &&
           loop->callback.set(loop, m->relay, OV_EVENT_IO_IN, m, mock_relay_io);
}

/*----------------------------------------------------------------------------*/

static void mock_stop_server(struct turn_mock *m) {

    m->loop->callback.unset(m->loop, m->server, NULL);
    m->loop->callback.unset(m->loop, m->relay, NULL);
    close(m->server);
    close(m->relay);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ice_create(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    testrun(!ov_ice_create(NULL));

    ov_ice_config config = {0};
    testrun(!ov_ice_create(&config));

    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);
    testrun(ov_ice_cast(ice));

    // the configuration without a copy, a zero one without instance
    testrun(&ice->config == ov_ice_config_of(ice));
    testrun(ov_ice_config_of(NULL));
    testrun(NULL == ov_ice_config_of(NULL)->loop);
    testrun(0 == ov_ice_config_of(NULL)->limits.stun.keepalive_usecs);

    testrun(ice->dtls.ctx);
    testrun(ice->dtls.client_ctx);
    testrun(ice->dtls.cookies);
    testrun(0 != ice->dtls.fingerprint[0]);

    // 15 seconds, it was 150
    testrun(15 * 1000 * 1000 == ice->config.limits.stun.keepalive_usecs);
    testrun(30 * 1000 * 1000 == ice->config.limits.transaction_lifetime_usecs);

    /* Two instances, and one of them freed: the other one still works (the
     * BIO method and the cookies had been of the process) */

    ov_ice *second = make_ice(loop, NULL);
    testrun(second);
    testrun(second->dtls_filter);

    // out of a callback it is refused, nothing is freed
    ov_ice_callback_enter(second);
    testrun(second == ov_ice_free(second));
    testrun(ov_ice_cast(second));
    testrun(second->dtls_filter);
    ov_ice_callback_leave(second);

    testrun(NULL == ov_ice_free(second));

    char id[40] = {0};
    testrun(offer(ice, id));

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_config_from_value(void) {

    ov_ice_config config = ov_ice_config_from_value(NULL);
    testrun(NULL == config.loop);
    testrun(0 == config.limits.transaction_lifetime_usecs);
    testrun(0 == config.dtls.cert[0]);

    /* { "limits" : { "transaction_usecs" : .., "stun" : { .. } } } */

    ov_value *stun = ov_value_object();
    testrun(ov_value_object_set(stun, OV_ICE_KEY_SESSION_TIMEOUT_USECS,
                                ov_value_number(2000)));
    testrun(ov_value_object_set(stun, OV_ICE_KEY_STUN_PACE_USECS,
                                ov_value_number(3000)));
    testrun(ov_value_object_set(stun, OV_ICE_KEY_KEEPALIVE_USECS,
                                ov_value_number(4000)));

    ov_value *limits = ov_value_object();
    testrun(ov_value_object_set(limits, OV_ICE_KEY_TRANSACTION_LIFETIME_USECS,
                                ov_value_number(1000)));
    testrun(ov_value_object_set(limits, OV_KEY_STUN, stun));

    ov_value *conf = ov_value_object();
    testrun(ov_value_object_set(conf, OV_KEY_LIMITS, limits));

    config = ov_ice_config_from_value(conf);
    testrun(1000 == config.limits.transaction_lifetime_usecs);
    testrun(2000 == config.limits.stun.session_timeout_usecs);
    testrun(3000 == config.limits.stun.connectivity_pace_usecs);
    testrun(4000 == config.limits.stun.keepalive_usecs);

    /* What is no time is not set: negative, not a number, more than fits */

    testrun(ov_value_object_set(limits, OV_ICE_KEY_TRANSACTION_LIFETIME_USECS,
                                ov_value_number(-1)));
    testrun(ov_value_object_set(stun, OV_ICE_KEY_SESSION_TIMEOUT_USECS,
                                ov_value_string("2000")));
    testrun(ov_value_object_set(stun, OV_ICE_KEY_STUN_PACE_USECS,
                                ov_value_number(1e300)));
    testrun(ov_value_object_set(stun, OV_ICE_KEY_KEEPALIVE_USECS,
                                ov_value_number(18446744073709551616.0)));

    config = ov_ice_config_from_value(conf);
    testrun(0 == config.limits.transaction_lifetime_usecs);
    testrun(0 == config.limits.stun.session_timeout_usecs);
    testrun(0 == config.limits.stun.connectivity_pace_usecs);
    testrun(0 == config.limits.stun.keepalive_usecs);

    // a fraction is cut, 0 is 0
    testrun(ov_value_object_set(limits, OV_ICE_KEY_TRANSACTION_LIFETIME_USECS,
                                ov_value_number(1500.9)));
    testrun(ov_value_object_set(stun, OV_ICE_KEY_KEEPALIVE_USECS,
                                ov_value_number(0)));
    config = ov_ice_config_from_value(conf);
    testrun(1500 == config.limits.transaction_lifetime_usecs);
    testrun(0 == config.limits.stun.keepalive_usecs);

    testrun(ov_value_object_set(limits, OV_ICE_KEY_TRANSACTION_LIFETIME_USECS,
                                ov_value_number(1000)));
    testrun(ov_value_object_set(stun, OV_ICE_KEY_KEEPALIVE_USECS,
                                ov_value_number(4000)));

    /* The same below the key "ice" */

    ov_value *root = ov_value_object();
    testrun(ov_value_object_set(root, OV_KEY_ICE, conf));

    config = ov_ice_config_from_value(root);
    testrun(1000 == config.limits.transaction_lifetime_usecs);
    testrun(4000 == config.limits.stun.keepalive_usecs);

    root = ov_value_free(root);

    /* No limits: none are set */

    root = ov_value_object();
    config = ov_ice_config_from_value(root);
    testrun(0 == config.limits.transaction_lifetime_usecs);
    testrun(0 == config.limits.stun.session_timeout_usecs);
    testrun(0 == config.limits.stun.connectivity_pace_usecs);
    testrun(0 == config.limits.stun.keepalive_usecs);
    root = ov_value_free(root);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_config_limits(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    /* Limits which are set are used, the others are the defaults */

    ov_ice_config config = {.loop = loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    config.limits.transaction_lifetime_usecs = 1111;
    config.limits.stun.connectivity_pace_usecs = 5555;

    ov_ice *ice = ov_ice_create(&config);
    testrun(ice);

    ov_ice_config used = ov_ice_get_config(ice);
    testrun(loop == used.loop);
    testrun(1111 == used.limits.transaction_lifetime_usecs);
    testrun(5555 == used.limits.stun.connectivity_pace_usecs);
    testrun(OV_ICE_DEFAULT_SESSION_TIMEOUT_USECS ==
            used.limits.stun.session_timeout_usecs);
    testrun(OV_ICE_DEFAULT_KEEPALIVE_USECS == used.limits.stun.keepalive_usecs);
    testrun(loop == ov_ice_get_event_loop(ice));

    testrun(NULL == ov_ice_free(ice));

    // checks nearly without a pause
    config.limits.stun.connectivity_pace_usecs = 1;
    ice = ov_ice_create(&config);
    testrun(ice);
    used = ov_ice_get_config(ice);
    testrun(OV_ICE_CONNECTIVITY_PACE_MIN_USECS ==
            used.limits.stun.connectivity_pace_usecs);
    testrun(NULL == ov_ice_free(ice));

    config.limits.transaction_lifetime_usecs = 0;
    config.limits.stun.connectivity_pace_usecs = 0;
    config.limits.stun.session_timeout_usecs = 3333;
    config.limits.stun.keepalive_usecs = 4444;

    ice = ov_ice_create(&config);
    testrun(ice);

    used = ov_ice_get_config(ice);
    testrun(OV_ICE_DEFAULT_TRANSACTION_LIFETIME_USECS ==
            used.limits.transaction_lifetime_usecs);
    testrun(OV_ICE_DEFAULT_CONNECTIVITY_PACE_USECS ==
            used.limits.stun.connectivity_pace_usecs);
    testrun(3333 == used.limits.stun.session_timeout_usecs);
    testrun(4444 == used.limits.stun.keepalive_usecs);

    testrun(NULL == ov_ice_free(ice));

    /* No ICE without certificate: nothing to identify us with */

    strcpy(config.dtls.cert, "/no/such/certificate");
    testrun(NULL == ov_ice_create(&config));

    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, "/no/such/key");
    testrun(NULL == ov_ice_create(&config));

    // something else is not freed
    testrun((ov_ice *)loop == ov_ice_free((ov_ice *)loop));
    testrun(NULL == ov_ice_cast(loop));
    testrun(NULL == ov_ice_cast(NULL));

    /* Nothing of an ICE which is none */

    testrun(NULL == ov_ice_get_event_loop(NULL));
    testrun(NULL == ov_ice_get_dtls_ctx(NULL));
    testrun(NULL == ov_ice_get_dtls_client_ctx(NULL));
    testrun(NULL == ov_ice_get_dtls_cookies(NULL));
    testrun(!ov_ice_set_debug_stun(NULL, true));
    testrun(!ov_ice_set_debug_ice(NULL, true));
    testrun(!ov_ice_set_debug_dtls(NULL, true));
    testrun(!ov_ice_debug_stun(NULL));
    testrun(!ov_ice_debug_ice(NULL));
    testrun(!ov_ice_debug_dtls(NULL));

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_add_server(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    ov_ice_server stun = {.type = OV_ICE_STUN_SERVER,
                          .socket = {.type = UDP, .port = 3478}};
    strcpy(stun.socket.host, "127.0.0.1");

    testrun(!ov_ice_add_server(NULL, stun));

    /* A server has an address */

    ov_ice_server bad = stun;
    bad.socket.host[0] = 0;
    testrun(!ov_ice_add_server(ice, bad));

    bad = stun;
    bad.socket.port = 0;
    testrun(!ov_ice_add_server(ice, bad));

    bad = stun;
    bad.type = (ov_ice_server_type)7;
    testrun(!ov_ice_add_server(ice, bad));

    /* A TURN server has credentials */

    ov_ice_server turn = stun;
    turn.type = OV_ICE_TURN_SERVER;
    turn.socket.port = 3479;
    testrun(!ov_ice_add_server(ice, turn));

    strcpy(turn.auth.user, "user");
    testrun(!ov_ice_add_server(ice, turn));

    turn.auth.user[0] = 0;
    strcpy(turn.auth.pass, "pass");
    testrun(!ov_ice_add_server(ice, turn));

    testrun(NULL == ice->server);

    /* Servers in the order they were added, each one a copy with the
     * loop of the core */

    strcpy(turn.auth.user, "user");

    testrun(ov_ice_add_server(ice, stun));
    testrun(ov_ice_add_server(ice, turn));
    testrun(2 == ov_node_count(ice->server));

    ov_ice_server *first = ice->server;
    ov_ice_server *second = ov_node_next(first);

    testrun(OV_ICE_STUN_SERVER == first->type);
    testrun(3478 == first->socket.port);
    testrun(0 == strcmp("127.0.0.1", first->socket.host));
    testrun(loop == first->loop);

    testrun(OV_ICE_TURN_SERVER == second->type);
    testrun(3479 == second->socket.port);
    testrun(0 == strcmp("user", second->auth.user));
    testrun(0 == strcmp("pass", second->auth.pass));
    testrun(loop == second->loop);
    testrun(NULL == ov_node_next(second));

    /* New credentials of a TURN server, e.g. a renewed TURN REST one */

    ov_ice_server renewed = turn;
    strcpy(renewed.auth.user, "user2");
    strcpy(renewed.auth.pass, "pass2");

    testrun(!ov_ice_update_server_auth(NULL, renewed));

    // only a TURN server, with credentials, of the same host, port, type
    bad = renewed;
    bad.type = OV_ICE_STUN_SERVER;
    bad.socket.port = 3478;
    testrun(!ov_ice_update_server_auth(ice, bad));

    bad = renewed;
    bad.auth.user[0] = 0;
    testrun(!ov_ice_update_server_auth(ice, bad));

    bad = renewed;
    bad.auth.pass[0] = 0;
    testrun(!ov_ice_update_server_auth(ice, bad));

    bad = renewed;
    bad.socket.port = 3480;
    testrun(!ov_ice_update_server_auth(ice, bad));

    bad = renewed;
    strcpy(bad.socket.host, "127.0.0.2");
    testrun(!ov_ice_update_server_auth(ice, bad));

    bad = renewed;
    bad.socket.type = TCP;
    testrun(!ov_ice_update_server_auth(ice, bad));

    testrun(0 == strcmp("user", second->auth.user));
    testrun(0 == strcmp("pass", second->auth.pass));

    testrun(ov_ice_update_server_auth(ice, renewed));
    testrun(2 == ov_node_count(ice->server));
    testrun(second == ov_node_next(first));
    testrun(0 == strcmp("user2", second->auth.user));
    testrun(0 == strcmp("pass2", second->auth.pass));
    testrun(3479 == second->socket.port);
    testrun(loop == second->loop);
    testrun(0 == first->auth.user[0]);

    /* Interfaces */

    testrun(!ov_ice_add_interface(NULL, "127.0.0.1"));
    testrun(!ov_ice_add_interface(ice, NULL));
    testrun(ov_ice_add_interface(ice, "127.0.0.1"));
    testrun(1 == ov_ice_get_interfaces(ice));
    // the same once more is the same
    testrun(ov_ice_add_interface(ice, "127.0.0.1"));
    testrun(1 == ov_ice_get_interfaces(ice));

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_transactions(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    uint8_t id[13] = {0};
    uint8_t other[13] = {0};
    int a = 1;
    int b = 2;

    testrun(!ov_ice_transaction_create(NULL, id, 13, &a));
    testrun(!ov_ice_transaction_create(ice, NULL, 13, &a));
    // no room for an id
    testrun(!ov_ice_transaction_create(ice, id, 11, &a));
    testrun(0 == id[0]);
    testrun(0 == ov_dict_count(ice->transactions));

    testrun(NULL == ov_ice_transaction_peek(NULL, id));
    testrun(NULL == ov_ice_transaction_peek(ice, NULL));
    testrun(NULL == ov_ice_transaction_get(NULL, id));
    testrun(NULL == ov_ice_transaction_get(ice, NULL));
    testrun(!ov_ice_transaction_unset(NULL, id));
    testrun(!ov_ice_transaction_unset(ice, NULL));
    testrun(!ov_ice_transaction_drop(NULL, &a));
    testrun(!ov_ice_transaction_drop(ice, NULL));

    /* An id of 12 bytes, none of them 0, each one another */

    testrun(ov_ice_transaction_create(ice, id, 12, &a));
    testrun(12 == strlen((char *)id));
    testrun(ov_ice_transaction_create(ice, other, 13, &b));
    testrun(0 != memcmp(id, other, 12));
    testrun(2 == ov_dict_count(ice->transactions));

    // looked at: still there
    testrun(&a == ov_ice_transaction_peek(ice, id));
    testrun(&a == ov_ice_transaction_peek(ice, id));
    testrun(&b == ov_ice_transaction_peek(ice, other));

    // taken: gone
    testrun(&a == ov_ice_transaction_get(ice, id));
    testrun(NULL == ov_ice_transaction_get(ice, id));
    testrun(NULL == ov_ice_transaction_peek(ice, id));
    testrun(!ov_ice_transaction_unset(ice, id));
    testrun(1 == ov_dict_count(ice->transactions));

    testrun(ov_ice_transaction_unset(ice, other));
    testrun(NULL == ov_ice_transaction_peek(ice, other));
    testrun(0 == ov_dict_count(ice->transactions));
    testrun(NULL == ice->transaction_list);

    /* All of the transactions of something are dropped with it, the
     * others stay */

    uint8_t ids[5][13] = {0};

    for (size_t i = 0; i < 5; i++)
        testrun(ov_ice_transaction_create(ice, ids[i], 13,
                                          (i % 2) ? (void *)&a : (void *)&b));

    testrun(5 == ov_dict_count(ice->transactions));
    testrun(ov_ice_transaction_drop(ice, &b));
    testrun(2 == ov_dict_count(ice->transactions));
    testrun(2 == ov_node_count(ice->transaction_list));

    for (size_t i = 0; i < 5; i++) {

        if (i % 2) {
            testrun(&a == ov_ice_transaction_peek(ice, ids[i]));
        } else {
            testrun(NULL == ov_ice_transaction_peek(ice, ids[i]));
        }
    }

    // nothing of it: nothing is dropped
    testrun(ov_ice_transaction_drop(ice, &b));
    testrun(2 == ov_dict_count(ice->transactions));

    /* Sessions which are unknown */

    testrun(!ov_ice_drop_session(NULL, "unknown"));
    testrun(!ov_ice_drop_session(ice, NULL));
    testrun(NULL == ov_ice_create_session_offer(NULL, NULL));
    testrun(NULL == ov_ice_create_session_offer(ice, NULL));
    testrun(NULL == ov_ice_create_session_answer(NULL, NULL));
    testrun(NULL == ov_ice_create_session_answer(ice, NULL));

    // freed with the transactions which are left
    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct api_record {

    int candidates;
    int end_of_candidates;
    int states;
    int io;
    int drops;

    bool result;

    char uuid[64];
    char ufrag[64];
    int stream_id;
    ov_ice_candidate candidate;
    ov_ice_state state;
    size_t size;
    uint8_t first;

    // callbacks of the ICE running while the callback is called
    uint32_t running;
    ov_ice *ice;
};

static bool api_candidate(void *userdata, const char *uuid, const char *ufrag,
                          int stream_id, ov_ice_candidate candidate) {

    struct api_record *r = userdata;
    r->candidates++;
    strncpy(r->uuid, uuid, sizeof(r->uuid) - 1);
    strncpy(r->ufrag, ufrag ? ufrag : "", sizeof(r->ufrag) - 1);
    r->stream_id = stream_id;
    r->candidate = candidate;
    r->running = r->ice->callbacks_running;
    return r->result;
}

static bool api_end_of_candidates(void *userdata, const char *uuid,
                                  int stream_id) {

    struct api_record *r = userdata;
    r->end_of_candidates++;
    strncpy(r->uuid, uuid, sizeof(r->uuid) - 1);
    r->stream_id = stream_id;
    r->running = r->ice->callbacks_running;
    return r->result;
}

static void api_state(void *userdata, const char *uuid, ov_ice_state state) {

    struct api_record *r = userdata;
    r->states++;
    strncpy(r->uuid, uuid, sizeof(r->uuid) - 1);
    r->state = state;
    r->running = r->ice->callbacks_running;
}

static void api_io(void *userdata, const char *uuid, int stream_id,
                   uint8_t *buffer, size_t size) {

    struct api_record *r = userdata;
    r->io++;
    strncpy(r->uuid, uuid, sizeof(r->uuid) - 1);
    r->stream_id = stream_id;
    r->size = size;
    r->first = buffer[0];
    r->running = r->ice->callbacks_running;
}

static void api_drop(void *userdata, const char *uuid) {

    struct api_record *r = userdata;
    r->drops++;
    strncpy(r->uuid, uuid, sizeof(r->uuid) - 1);
    r->running = r->ice->callbacks_running;
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_callbacks(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    struct api_record record = {.result = true};

    ov_ice_config config = {.loop = loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);
    config.callbacks.userdata = &record;
    config.callbacks.session.drop = api_drop;
    config.callbacks.session.state = api_state;
    config.callbacks.stream.io = api_io;
    config.callbacks.candidates.new = api_candidate;
    config.callbacks.candidates.end_of_candidates = api_end_of_candidates;

    ov_ice *ice = ov_ice_create(&config);
    testrun(ice);
    record.ice = ice;

    ov_ice_candidate candidate = {.type = OV_ICE_HOST,
                                  .transport = UDP,
                                  .component_id = 1,
                                  .priority = 77,
                                  .port = 4711};
    strcpy(candidate.addr, "192.0.2.1");

    uint8_t buffer[10] = {0x80, 1, 2, 3};

    /* The count of the running callbacks */

    testrun(0 == ice->callbacks_running);
    ov_ice_callback_leave(ice);
    testrun(0 == ice->callbacks_running);
    ov_ice_callback_enter(ice);
    ov_ice_callback_enter(ice);
    testrun(2 == ice->callbacks_running);
    ov_ice_callback_leave(ice);
    ov_ice_callback_leave(ice);
    ov_ice_callback_leave(ice);
    testrun(0 == ice->callbacks_running);
    ov_ice_callback_enter(NULL);
    ov_ice_callback_leave(NULL);

    /* A new candidate: the callback is called with it, its result is
     * the result */

    testrun(!ov_ice_trickle_candidate(NULL, "id", "ufrag", 1, &candidate));
    testrun(!ov_ice_trickle_candidate(ice, NULL, "ufrag", 1, &candidate));
    testrun(!ov_ice_trickle_candidate(ice, "id", "ufrag", 1, NULL));
    testrun(0 == record.candidates);

    testrun(ov_ice_trickle_candidate(ice, "id", "ufrag", 3, &candidate));
    testrun(1 == record.candidates);
    testrun(0 == strcmp("id", record.uuid));
    testrun(0 == strcmp("ufrag", record.ufrag));
    testrun(3 == record.stream_id);
    testrun(4711 == record.candidate.port);
    testrun(77 == record.candidate.priority);
    testrun(0 == strcmp("192.0.2.1", record.candidate.addr));
    testrun(1 == record.running);
    testrun(0 == ice->callbacks_running);

    record.result = false;
    testrun(!ov_ice_trickle_candidate(ice, "id2", "ufrag", 3, &candidate));
    testrun(2 == record.candidates);
    testrun(0 == strcmp("id2", record.uuid));
    testrun(0 == ice->callbacks_running);

    /* End of candidates */

    testrun(!ov_ice_trickle_end_of_candidates(NULL, "id", 1));
    testrun(!ov_ice_trickle_end_of_candidates(ice, NULL, 1));
    testrun(0 == record.end_of_candidates);

    testrun(!ov_ice_trickle_end_of_candidates(ice, "id3", 5));
    testrun(1 == record.end_of_candidates);
    testrun(0 == strcmp("id3", record.uuid));
    testrun(5 == record.stream_id);
    testrun(1 == record.running);
    testrun(0 == ice->callbacks_running);

    record.result = true;
    testrun(ov_ice_trickle_end_of_candidates(ice, "id3", 5));
    testrun(2 == record.end_of_candidates);

    /* State */

    ov_ice_session_state_callback(NULL, "id", OV_ICE_COMPLETED);
    ov_ice_session_state_callback(ice, NULL, OV_ICE_COMPLETED);
    testrun(0 == record.states);

    ov_ice_session_state_callback(ice, "id4", OV_ICE_COMPLETED);
    testrun(1 == record.states);
    testrun(OV_ICE_COMPLETED == record.state);
    testrun(0 == strcmp("id4", record.uuid));
    testrun(1 == record.running);
    testrun(0 == ice->callbacks_running);

    ov_ice_session_state_callback(ice, "id4", OV_ICE_FAILED);
    testrun(2 == record.states);
    testrun(OV_ICE_FAILED == record.state);

    /* IO */

    ov_ice_stream_io_callback(NULL, "id", 1, buffer, 4);
    ov_ice_stream_io_callback(ice, NULL, 1, buffer, 4);
    ov_ice_stream_io_callback(ice, "id", 1, NULL, 4);
    testrun(0 == record.io);

    ov_ice_stream_io_callback(ice, "id5", 2, buffer, 4);
    testrun(1 == record.io);
    testrun(0 == strcmp("id5", record.uuid));
    testrun(2 == record.stream_id);
    testrun(4 == record.size);
    testrun(0x80 == record.first);
    testrun(1 == record.running);
    testrun(0 == ice->callbacks_running);

    /* Drop */

    testrun(!ov_ice_session_drop_callback(NULL, "id"));
    testrun(!ov_ice_session_drop_callback(ice, NULL));
    testrun(0 == record.drops);

    testrun(ov_ice_session_drop_callback(ice, "id6"));
    testrun(1 == record.drops);
    testrun(0 == strcmp("id6", record.uuid));
    testrun(1 == record.running);
    testrun(0 == ice->callbacks_running);

    testrun(NULL == ov_ice_free(ice));

    /* Without callbacks: nothing to call is no error */

    ice = make_ice(loop, NULL);
    testrun(ice);

    memset(&record, 0, sizeof(record));

    testrun(ov_ice_trickle_candidate(ice, "id", "ufrag", 3, &candidate));
    testrun(ov_ice_trickle_end_of_candidates(ice, "id", 3));
    ov_ice_session_state_callback(ice, "id", OV_ICE_COMPLETED);
    ov_ice_stream_io_callback(ice, "id", 2, buffer, 4);
    testrun(ov_ice_session_drop_callback(ice, "id"));
    testrun(0 == ice->callbacks_running);
    testrun(0 == record.candidates + record.end_of_candidates + record.states +
                     record.io + record.drops);

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_session_api(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    /* Debug switches */

    testrun(!ov_ice_debug_stun(ice));
    testrun(!ov_ice_debug_ice(ice));
    testrun(!ov_ice_debug_dtls(ice));
    testrun(ov_ice_set_debug_stun(ice, true));
    testrun(ov_ice_debug_stun(ice));
    testrun(!ov_ice_debug_ice(ice));
    testrun(ov_ice_set_debug_ice(ice, true));
    testrun(ov_ice_debug_ice(ice));
    testrun(!ov_ice_debug_dtls(ice));
    testrun(ov_ice_set_debug_dtls(ice, true));
    testrun(ov_ice_debug_dtls(ice));
    testrun(ov_ice_set_debug_stun(ice, false));
    testrun(ov_ice_set_debug_ice(ice, false));
    testrun(ov_ice_set_debug_dtls(ice, false));
    testrun(!ov_ice_debug_stun(ice));
    testrun(!ov_ice_debug_ice(ice));
    testrun(!ov_ice_debug_dtls(ice));

    /* What is of the core */

    testrun(NULL == ov_ice_get_fingerprint(NULL));
    testrun(ice->dtls.fingerprint == ov_ice_get_fingerprint(ice));
    testrun(ice->dtls.ctx == ov_ice_get_dtls_ctx(ice));
    testrun(ice->dtls.client_ctx == ov_ice_get_dtls_client_ctx(ice));
    testrun(ice->dtls.cookies == ov_ice_get_dtls_cookies(ice));
    testrun(NULL == ov_ice_get_config(NULL).loop);

    /* Port range: 0 is any port, otherwise min .. max within 16 bit */

    testrun(!ov_ice_set_port_range(NULL, 1000, 2000));
    testrun(ov_ice_set_port_range(ice, 1000, 2000));
    testrun(1000 == ice->ports.min);
    testrun(2000 == ice->ports.max);
    testrun(!ov_ice_set_port_range(ice, 2000, 1999));
    testrun(!ov_ice_set_port_range(ice, 2000, 65536));
    testrun(1000 == ice->ports.min);
    testrun(2000 == ice->ports.max);
    testrun(ov_ice_set_port_range(ice, 2000, 2000));
    testrun(2000 == ice->ports.min);
    testrun(ov_ice_set_port_range(ice, 1, 65535));
    testrun(65535 == ice->ports.max);
    testrun(ov_ice_set_port_range(ice, 0, 0));
    testrun(0 == ice->ports.min);
    testrun(0 == ice->ports.max);

    /* Sessions which are unknown */

    ov_ice_candidate candidate = {.type = OV_ICE_HOST,
                                  .transport = UDP,
                                  .component_id = 1,
                                  .priority = 77,
                                  .port = 4711};
    strcpy(candidate.addr, "127.0.0.1");
    strcpy((char *)candidate.foundation, "1");

    uint8_t buffer[20] = {0x80};

    ov_sdp_session *sdp = ov_sdp_parse(REMOTE, strlen(REMOTE));
    testrun(sdp);

    testrun(!ov_ice_session_process_answer(NULL, "unknown", sdp));
    testrun(!ov_ice_session_process_answer(ice, NULL, sdp));
    testrun(!ov_ice_session_process_answer(ice, "unknown", NULL));
    testrun(!ov_ice_session_process_answer(ice, "unknown", sdp));

    testrun(!ov_ice_add_candidate(NULL, "unknown", 0, &candidate));
    testrun(!ov_ice_add_candidate(ice, NULL, 0, &candidate));
    testrun(!ov_ice_add_candidate(ice, "unknown", 0, NULL));
    testrun(!ov_ice_add_candidate(ice, "unknown", 0, &candidate));

    testrun(!ov_ice_add_end_of_candidates(NULL, "unknown", 0));
    testrun(!ov_ice_add_end_of_candidates(ice, NULL, 0));
    testrun(!ov_ice_add_end_of_candidates(ice, "unknown", 0));

    testrun(0 == ov_ice_get_stream_ssrc(NULL, "unknown", 0));
    testrun(0 == ov_ice_get_stream_ssrc(ice, NULL, 0));
    testrun(0 == ov_ice_get_stream_ssrc(ice, "unknown", 0));

    testrun(-1 == ov_ice_stream_send(NULL, "unknown", 0, buffer, 20));
    testrun(-1 == ov_ice_stream_send(ice, NULL, 0, buffer, 20));
    testrun(-1 == ov_ice_stream_send(ice, "unknown", 0, buffer, 20));

    /* A session, and the streams of it by their number */

    char id[40] = {0};
    testrun(offer(ice, id));
    testrun(1 == ov_dict_count(ice->sessions));

    ov_ice_session *session = ov_dict_get(ice->sessions, id);
    testrun(session);
    ov_ice_stream *stream = session->streams;
    testrun(stream);

    testrun(0 != stream->local.ssrc);
    testrun(stream->local.ssrc == ov_ice_get_stream_ssrc(ice, id, 0));
    testrun(0 == ov_ice_get_stream_ssrc(ice, id, 1));

    // no stream 1, no pair selected at stream 0
    testrun(-1 == ov_ice_stream_send(ice, id, 1, buffer, 20));
    testrun(-1 == ov_ice_stream_send(ice, id, 0, buffer, 20));

    testrun(!ov_ice_add_candidate(ice, id, 1, &candidate));
    testrun(NULL == stream->candidates.remote);
    testrun(!ov_ice_add_end_of_candidates(ice, id, 1));
    testrun(!stream->remote.gathered);

    testrun(ov_ice_session_process_answer(ice, id, sdp));
    testrun(0 == strcmp("abcd", stream->remote.user));

    testrun(ov_ice_add_candidate(ice, id, 0, &candidate));
    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(4711 == stream->candidates.remote->port);

    testrun(ov_ice_add_end_of_candidates(ice, id, 0));
    testrun(stream->remote.gathered);

    /* Dropped while a callback of the core is running: the session is
     * still there until that one is done */

    ov_ice_callback_enter(ice);
    testrun(!ov_ice_drop_session(ice, "unknown"));
    testrun(ov_ice_drop_session(ice, id));
    testrun(session == ov_dict_get(ice->sessions, id));
    ov_ice_callback_leave(ice);

    loop->run(loop, 20 * 1000);
    testrun(NULL == ov_dict_get(ice->sessions, id));
    testrun(0 == ov_dict_count(ice->sessions));

    // dropped right away without
    testrun(offer(ice, id));
    testrun(1 == ov_dict_count(ice->sessions));
    testrun(ov_ice_drop_session(ice, id));
    testrun(0 == ov_dict_count(ice->sessions));

    sdp = ov_sdp_session_free(sdp);

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_dtls_internals(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    /* Renewal of the cookie keys: new keys, and the timer for the next
     * renewal */

    testrun(!renew_dtls_keys(0, NULL));
    testrun(!renew_dtls_keys(0, loop));

    uint32_t timer = ice->timer.dtls_key_renew;
    testrun(OV_TIMER_INVALID != timer);

    testrun(renew_dtls_keys(timer, ice));
    testrun(OV_TIMER_INVALID != ice->timer.dtls_key_renew);
    testrun(timer != ice->timer.dtls_key_renew);

    // keys which cannot be created: the old ones stay, and the timer is set
    size_t quantity = ice->config.dtls.dtls.keys.quantity;
    ice->config.dtls.dtls.keys.quantity = 0;
    timer = ice->timer.dtls_key_renew;
    testrun(renew_dtls_keys(timer, ice));
    testrun(OV_TIMER_INVALID != ice->timer.dtls_key_renew);
    testrun(timer != ice->timer.dtls_key_renew);
    ice->config.dtls.dtls.keys.quantity = quantity;
    testrun(renew_dtls_keys(0, ice));
    testrun(OV_TIMER_INVALID != ice->timer.dtls_key_renew);

    /* Expiry of transactions which are older than their lifetime */

    testrun(!expire_transactions(0, NULL));
    testrun(!expire_transactions(0, loop));

    uint8_t first[13] = {0};
    uint8_t second[13] = {0};
    int a = 0;

    testrun(ov_ice_transaction_create(ice, first, 13, &a));
    testrun(ov_ice_transaction_create(ice, second, 13, &a));

    testrun(expire_transactions(0, ice));
    testrun(2 == ov_dict_count(ice->transactions));

    // the first one is older than the lifetime
    Transaction *t = ice->transaction_list;
    testrun(t);
    t->created -= ice->config.limits.transaction_lifetime_usecs + 1;

    testrun(expire_transactions(0, ice));
    testrun(1 == ov_dict_count(ice->transactions));
    testrun(NULL == ov_ice_transaction_peek(ice, first));
    testrun(&a == ov_ice_transaction_peek(ice, second));
    testrun(OV_TIMER_INVALID != ice->timer.transactions);

    transaction_drop(NULL, ice->transaction_list);
    transaction_drop(ice, NULL);
    testrun(1 == ov_dict_count(ice->transactions));

    /* Cookie callbacks of the stateless handshake */

    unsigned char cookie[DTLS1_COOKIE_LENGTH + 10] = {0};
    testrun(0 == ice_dtls_stateless_cookie_generate(NULL, cookie, NULL));
    testrun(0 == ice_dtls_stateless_cookie_verify(NULL, cookie,
                                                  DTLS1_COOKIE_LENGTH + 1));

    /* The certificate of a peer */

    testrun(0 == verify_peer_certificate(1, NULL));

    X509_STORE_CTX *ctx = X509_STORE_CTX_new();
    testrun(ctx);

    // no SSL the certificate is of
    testrun(0 == verify_peer_certificate(1, ctx));

    // some certificate of a chain, which is not looked at
    X509_STORE_CTX_set_error_depth(ctx, 1);
    testrun(1 == verify_peer_certificate(0, ctx));
    X509_STORE_CTX_set_error_depth(ctx, 0);

    // an SSL which is of no pair
    SSL *ssl = SSL_new(ice->dtls.ctx);
    testrun(ssl);
    testrun(1 == X509_STORE_CTX_set_ex_data(
                     ctx, SSL_get_ex_data_X509_STORE_CTX_idx(), ssl));
    testrun(0 == verify_peer_certificate(1, ctx));

    SSL_free(ssl);
    X509_STORE_CTX_free(ctx);

    testrun(!load_certificates(NULL, &ice->config, "DTLS"));
    testrun(!load_certificates(ice->dtls.ctx, NULL, "DTLS"));
    testrun(!load_certificates(ice->dtls.ctx, &ice->config, NULL));
    testrun(!init_dtls_ctx(NULL, ice->dtls.ctx, "DTLS"));
    testrun(!init_dtls_ctx(ice, NULL, "DTLS"));
    testrun(!init_dtls(NULL));
    testrun(!init_config(NULL));

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_local_credentials(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    char id[40] = {0};
    char id2[40] = {0};
    testrun(offer(ice, id));
    testrun(offer(ice, id2));

    ov_ice_session *session = ov_dict_get(ice->sessions, id);
    ov_ice_session *session2 = ov_dict_get(ice->sessions, id2);
    testrun(session && session2);

    // at least 128 bit (RFC 8445 5.3), it had been 4 characters
    testrun(24 == strlen(session->streams->local.pass));
    testrun(24 == strlen(session2->streams->local.pass));
    testrun(0 != strcmp(session->streams->local.pass,
                        session2->streams->local.pass));

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_drop_session_closes_sockets(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    char id[40] = {0};
    testrun(offer(ice, id));

    ov_ice_session *session = ov_dict_get(ice->sessions, id);
    testrun(session && session->streams && session->streams->bases);

    int fd = session->streams->bases->socket;
    uint16_t port = session->streams->bases->local.data.port;

    testrun(-1 != fcntl(fd, F_GETFD));
    testrun(ov_ice_drop_session(ice, id));
    testrun(-1 == fcntl(fd, F_GETFD));

    /* Something for the port of the session which is gone: whoever gets
     * the port next, the loop has no callback with the base left */

    uint16_t my = 0;
    int s = udp_socket(&my);
    send_to(s, port, (uint8_t *)"\x80hello", 6);
    loop->run(loop, 100 * 1000);

    /* Sessions do not leave sockets behind */

    size_t before = count_fds();

    for (int i = 0; i < 50; i++) {
        testrun(offer(ice, id));
        testrun(ov_ice_drop_session(ice, id));
    }

    testrun(before == count_fds());

    close(s);

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_stun_server_answer_after_gathering(void) {

    /* The STUN server answers after the candidate which waited for it was
     * dropped: the transaction MUST NOT lead to the candidate */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    ice->config.limits.transaction_lifetime_usecs = 300 * 1000;

    uint16_t my = 0;
    int s = udp_socket(&my);

    ov_ice_server server = {.type = OV_ICE_STUN_SERVER,
                            .socket = {.type = UDP, .port = my}};
    strcpy(server.socket.host, "127.0.0.1");
    testrun(ov_ice_add_server(ice, server));

    char id[40] = {0};
    testrun(offer(ice, id));

    uint8_t buf[1500] = {0};
    struct sockaddr_in from = {0};
    socklen_t flen = sizeof(from);

    ssize_t n =
        recvfrom(s, buf, sizeof(buf), 0, (struct sockaddr *)&from, &flen);
    testrun(n >= 20);

    testrun(1 == ov_dict_count(ice->transactions));

    // gone with the candidate
    WAIT_FOR(loop, 0 == ov_dict_count(ice->transactions));
    testrun(NULL == ice->transaction_list);

    testrun(ov_stun_frame_set_success_response(buf, n));
    sendto(s, buf, n, 0, (struct sockaddr *)&from, flen);
    loop->run(loop, 100 * 1000);

    close(s);

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_transactions(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    uint8_t id1[13] = {0};
    uint8_t id2[13] = {0};
    uint8_t id3[13] = {0};

    int a = 1;
    int b = 2;

    testrun(!ov_ice_transaction_create(NULL, id1, 13, &a));
    testrun(!ov_ice_transaction_create(ice, NULL, 13, &a));
    testrun(!ov_ice_transaction_create(ice, id1, 11, &a));

    testrun(ov_ice_transaction_create(ice, id1, 13, &a));
    testrun(ov_ice_transaction_create(ice, id2, 13, &b));
    testrun(ov_ice_transaction_create(ice, id3, 13, &a));
    testrun(3 == ov_dict_count(ice->transactions));

    // once
    testrun(&b == ov_ice_transaction_get(ice, id2));
    testrun(NULL == ov_ice_transaction_get(ice, id2));
    testrun(2 == ov_dict_count(ice->transactions));

    // all of some userdata
    testrun(ov_ice_transaction_create(ice, id2, 13, &b));
    testrun(ov_ice_transaction_drop(ice, &a));
    testrun(1 == ov_dict_count(ice->transactions));
    testrun(NULL == ov_ice_transaction_get(ice, id1));
    testrun(NULL == ov_ice_transaction_get(ice, id3));

    testrun(ov_ice_transaction_unset(ice, id2));
    testrun(!ov_ice_transaction_unset(ice, id2));
    testrun(0 == ov_dict_count(ice->transactions));

    /* Transactions nobody answers do not stay: they had been kept as
     * long as the process lived */

    ice->config.limits.transaction_lifetime_usecs = 200 * 1000;

    // the timer which runs was set with the lifetime of before
    loop->timer.unset(loop, ice->timer.transactions, NULL);
    testrun(expire_transactions(0, ice));

    uint64_t created = ov_time_get_current_time_usecs();
    testrun(ov_ice_transaction_create(ice, id1, 13, &a));
    testrun(ov_ice_transaction_create(ice, id2, 13, &b));
    testrun(2 == ov_dict_count(ice->transactions));

    /* The timer runs once in a lifetime: a transaction is dropped
     * between one and two lifetimes after it was created, i.e. at the
     * second run of the timer at the latest */

    stall_reset();
    size_t runs = 0;
    uint32_t timer = ice->timer.transactions;
    bool third = false;
    uint64_t created_third = 0;
    uint64_t start = ov_time_get_current_time_usecs();

    while ((!third || (0 < ov_dict_count(ice->transactions))) &&
           (ov_time_get_current_time_usecs() - start < WAIT_MAX_USECS)) {

        run_for(loop, 5 * 1000);
        uint64_t now = ov_time_get_current_time_usecs();

        // (peek: they stay)
        if (!ov_ice_transaction_peek(ice, id1) ||
            !ov_ice_transaction_peek(ice, id2))
            testrun(now - created >= 200 * 1000);

        if (third && !ov_ice_transaction_peek(ice, id3))
            testrun(now - created_third >= 200 * 1000);

        if (timer != ice->timer.transactions) {
            timer = ice->timer.transactions;
            runs++;
        }

        if (2 <= runs) {
            testrun(!ov_ice_transaction_peek(ice, id1));
            testrun(!ov_ice_transaction_peek(ice, id2));
        }

        // one which is younger than the others
        if (!third && (now - created >= 100 * 1000)) {
            created_third = ov_time_get_current_time_usecs();
            testrun(ov_ice_transaction_create(ice, id3, 13, &a));
            third = true;
        }
    }

    testrun(0 == ov_dict_count(ice->transactions));
    testrun(4 > runs);
    testrun(stalled() ||
            (ov_time_get_current_time_usecs() - created < 950 * 1000));
    testrun(NULL == ice->transaction_list);

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_remote_candidates(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    char id[40] = {0};
    testrun(offer(ice, id));

    ov_ice_session *session = ov_dict_get(ice->sessions, id);
    ov_ice_stream *stream = session->streams;

    /* A candidate with extensions, as each browser sends. The stream keeps
     * a copy of its own: the extensions had been the ones of the caller,
     * which frees them. */

    const char *c = "1 1 UDP 2122260223 127.0.0.1 5000 typ host "
                    "generation 0 ufrag abcd";

    ov_ice_candidate *cand = ov_ice_candidate_from_string(c, strlen(c));
    testrun(cand);
    testrun(ov_ice_add_candidate(ice, id, 0, cand));
    cand = ov_ice_candidate_free(cand);

    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(stream->candidates.remote->stream == stream);
    testrun(2 == ov_node_count(stream->candidates.remote->ext));
    testrun(0 == memcmp("generation",
                        stream->candidates.remote->ext->key->start, 10));
    testrun(1 == ov_node_count(stream->pairs));

    /* The same again: once */

    cand = ov_ice_candidate_from_string(c, strlen(c));
    testrun(ov_ice_add_candidate(ice, id, 0, cand));
    cand = ov_ice_candidate_free(cand);
    testrun(1 == ov_node_count(stream->candidates.remote));

    /* A name instead of an address (mDNS candidates of browsers): ignored,
     * and nothing is resolved. To resolve it blocked the loop for seconds
     * with each pair. */

    c = "2 1 UDP 2122260223 b124cc0e-8a1c-4a0a-9d2f-5a0b0a7d3c11.local 5000 "
        "typ host";

    cand = ov_ice_candidate_from_string(c, strlen(c));
    testrun(cand);

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(ov_ice_add_candidate(ice, id, 0, cand));
    testrun(ov_time_get_current_time_usecs() - start < 500 * 1000);
    cand = ov_ice_candidate_free(cand);

    testrun(1 == ov_node_count(stream->candidates.remote));
    testrun(1 == ov_node_count(stream->pairs));

    /* IPv6 candidate for an IPv4 base: a candidate, but no pair */

    c = "3 1 UDP 2122260223 ::1 5000 typ host";
    cand = ov_ice_candidate_from_string(c, strlen(c));
    testrun(ov_ice_add_candidate(ice, id, 0, cand));
    cand = ov_ice_candidate_free(cand);

    testrun(2 == ov_node_count(stream->candidates.remote));
    testrun(1 == ov_node_count(stream->pairs));

    /* A peer may not add candidates without end */

    for (int i = 0; i < 100; i++) {

        char buf[200] = {0};
        snprintf(buf, sizeof(buf), "%i 1 UDP 2122260223 127.0.0.1 %i typ host",
                 i + 10, 6000 + i);

        cand = ov_ice_candidate_from_string(buf, strlen(buf));
        testrun(cand);
        ov_ice_add_candidate(ice, id, 0, cand);
        cand = ov_ice_candidate_free(cand);
    }

    testrun(OV_ICE_REMOTE_CANDIDATES_MAX ==
            ov_node_count(stream->candidates.remote));
    testrun(ov_node_count(stream->pairs) <= OV_ICE_PAIRS_MAX);

    testrun(ov_ice_drop_session(ice, id));

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_stun_request(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    char id[40] = {0};
    testrun(offer(ice, id));

    ov_ice_session *session = ov_dict_get(ice->sessions, id);
    ov_ice_stream *stream = session->streams;
    uint16_t port = stream->bases->local.data.port;

    uint16_t my = 0;
    int s = udp_socket(&my);

    ov_sdp_session *sdp = ov_sdp_parse(REMOTE, strlen(REMOTE));
    testrun(sdp);
    testrun(ov_ice_session_process_answer(ice, id, sdp));
    sdp = ov_sdp_session_free(sdp);

    testrun(0 == strcmp("abcd", stream->remote.user));
    testrun(0 == strcmp("0123456789012345678901", stream->remote.pass));
    testrun(1234 == stream->remote.ssrc);

    uint8_t buf[1500] = {0};
    uint8_t in[1500] = {0};

    /* Not the password of the stream: 401, and no candidate for the
     * sender */

    size_t len =
        binding_request(buf, sizeof(buf), stream, "wrong", false, 1, false);
    testrun(len > 0);

    send_to(s, port, buf, len);
    WAIT_FOR(loop, readable(s));

    ssize_t n = recv(s, in, sizeof(in), 0);
    testrun(n >= 20);
    testrun(ov_stun_frame_class_is_error_response(in, n));
    testrun(NULL == stream->candidates.remote);
    testrun(NULL == stream->pairs);

    /* A role conflict the session loses: it becomes the controlled one and
     * creates its pairs anew. The pairs of the request had been collected
     * before, and used afterwards. */

    char c[200] = {0};
    snprintf(c, sizeof(c), "1 1 UDP 2122260223 127.0.0.1 %i typ host", my);
    ov_ice_candidate *cand = ov_ice_candidate_from_string(c, strlen(c));
    testrun(ov_ice_add_candidate(ice, id, 0, cand));
    cand = ov_ice_candidate_free(cand);

    testrun(1 == ov_node_count(stream->pairs));
    testrun(session->controlling);

    len = binding_request(buf, sizeof(buf), stream, stream->local.pass, true,
                          UINT64_MAX, false);
    testrun(len > 0);

    send_to(s, port, buf, len);
    WAIT_FOR(loop, !session->controlling);
    run_for(loop, 50 * 1000);

    testrun(1 == ov_node_count(stream->pairs));

    /* One request, one response - whatever else arrives are the checks of
     * the session itself */

    size_t responses = 0;

    while (0 < (n = recv(s, in, sizeof(in), MSG_DONTWAIT))) {

        if (ov_stun_frame_class_is_success_response(in, n))
            responses++;
    }

    testrun(1 == responses);

    /* USE-CANDIDATE of the controlling peer for a pair without a check
     * which succeeded: nominated, selected once the check succeeds */

    len = binding_request(buf, sizeof(buf), stream, stream->local.pass, true,
                          UINT64_MAX, true);
    testrun(len > 0);

    send_to(s, port, buf, len);
    WAIT_FOR(loop, stream->pairs->nominated);
    testrun(NULL == stream->selected);
    testrun(OV_ICE_COMPLETED != session->state);

    /* A response to the check of the session which is not signed with the
     * password of the peer does not make the pair valid */

    while (0 < (n = recv(s, in, sizeof(in), MSG_DONTWAIT))) {
    };

    WAIT_FOR(loop, readable(s));
    n = recv(s, in, sizeof(in), MSG_DONTWAIT);

    testrun(n >= 20);
    testrun(ov_stun_frame_class_is_request(in, n));

    uint8_t *next = NULL;
    struct sockaddr_storage sa = {0};
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "127.0.0.1", port));

    testrun(ov_stun_frame_set_success_response(in, sizeof(in)));
    testrun(ov_stun_xor_mapped_address_encode(in + 20, sizeof(in) - 20, in,
                                              &next, &sa));
    testrun(ov_stun_frame_set_length(in, sizeof(in), (next - in) - 20));

    send_to(s, port, in, next - in);
    loop->run(loop, 50 * 1000);

    testrun(ov_list_is_empty(stream->valid));
    testrun(NULL == stream->selected);

    close(s);

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_answer(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    ov_sdp_session *sdp = ov_sdp_parse(REMOTE, strlen(REMOTE));
    testrun(sdp);

    const char *id = ov_ice_create_session_answer(ice, sdp);
    testrun(id);

    // one session for one offer, there had been two
    testrun(1 == ov_dict_count(ice->sessions));

    ov_ice_session *session = ov_dict_get(ice->sessions, id);
    testrun(session);

    // the offerer is the controlling one
    testrun(!session->controlling);

    ov_ice_stream *stream = session->streams;
    testrun(stream);
    testrun(0 == strcmp("abcd", stream->remote.user));
    testrun(0 == strcmp("0123456789012345678901", stream->remote.pass));
    testrun(0 == strcmp("sha-256 AA:BB", stream->remote.fingerprint));
    testrun(1234 == stream->remote.ssrc);
    testrun(OV_ICE_DTLS_PASSIVE == stream->type);

    /* a=setup:passive for a=setup:active, and nothing else: it had been
     * "a=passive" and "a=setup:actpass" */

    ov_sdp_description *desc = sdp->description;
    testrun(desc);

    const char *setup = ov_sdp_attribute_get(desc->attributes, OV_KEY_SETUP);
    testrun(setup);
    testrun(0 == strcmp(setup, "passive"));
    testrun(!ov_sdp_attribute_is_set(desc->attributes, "passive"));
    testrun(!ov_sdp_attribute_is_set(desc->attributes, "active"));

    size_t setups = 0;
    size_t mux = 0;

    for (ov_sdp_list *attr = desc->attributes; attr;
         attr = ov_node_next(attr)) {

        if (0 == strcmp(attr->key, OV_KEY_SETUP))
            setups++;

        if (0 == strcmp(attr->key, OV_KEY_RTCP_MUX))
            mux++;
    }

    testrun(1 == setups);
    testrun(1 == mux);

    testrun(0 ==
            strcmp(stream->local.pass,
                   ov_sdp_attribute_get(desc->attributes, OV_ICE_STRING_PASS)));

    sdp = ov_sdp_session_free(sdp);

    /* Credentials which do not fit are no credentials (they had been
     * copied with the size of the buffer, whatever their length) */

    char *big = calloc(1, 4000);
    testrun(big);

    char pwd[1000] = {0};
    memset(pwd, 'a', 600);

    snprintf(big, 4000,
             "v=0\r\n"
             "o=- 1 1 IN IP4 0.0.0.0\r\n"
             "s=-\r\n"
             "t=0 0\r\n"
             "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
             "a=ice-ufrag:abcd\r\n"
             "a=ice-pwd:%s\r\n"
             "a=fingerprint:sha-256 AA:BB\r\n"
             "a=setup:active\r\n"
             "a=rtcp-mux\r\n",
             pwd);

    sdp = ov_sdp_parse(big, strlen(big));

    if (sdp) {
        testrun(NULL == ov_ice_create_session_answer(ice, sdp));
        sdp = ov_sdp_session_free(sdp);
    }

    free(big);

    testrun(1 == ov_dict_count(ice->sessions));

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool run_until_completed(ov_event_loop *loop, struct peer *a,
                                struct peer *b, uint64_t max_usecs) {

    uint64_t start = ov_time_get_current_time_usecs();

    while (ov_time_get_current_time_usecs() - start < max_usecs) {

        run_for(loop, 20 * 1000);

        if (a->completed && b->completed)
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool connect_peers(ov_event_loop *loop, struct peer *a, struct peer *b,
                          const char *fingerprint_for_a) {

    /* a sends the offer, b the answer */

    if (!make_ice(loop, a) || !make_ice(loop, b))
        return false;

    a->other = b;
    b->other = a;

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    if (!sdp)
        return false;

    const char *id = ov_ice_create_session_offer(a->ice, sdp);
    if (!id)
        return false;

    strcpy(a->session, id);

    id = ov_ice_create_session_answer(b->ice, sdp);
    if (!id)
        return false;

    strcpy(b->session, id);

    if (fingerprint_for_a) {

        /* What a sees as certificate of b is not what b has */

        ov_sdp_attribute_del(&sdp->description->attributes, OV_KEY_FINGERPRINT);

        if (!ov_sdp_attribute_add(&sdp->description->attributes,
                                  OV_KEY_FINGERPRINT, fingerprint_for_a))
            return false;
    }

    if (!ov_ice_session_process_answer(a->ice, a->session, sdp))
        return false;

    ov_sdp_session_free(sdp);
    return true;
}

/*----------------------------------------------------------------------------*/

int check_offer_answer(void) {

    /* Two instances, all the way: candidates, checks, nomination, DTLS
     * with a as server and b as client, keys, media in both directions.
     *
     * Of this the role of the DTLS client and the controlled role never
     * completed, and the completion did not wait for DTLS. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    struct peer a = {0};
    struct peer b = {0};

    testrun(connect_peers(loop, &a, &b, NULL));

    ov_ice_session *sa = ov_dict_get(a.ice->sessions, a.session);
    ov_ice_session *sb = ov_dict_get(b.ice->sessions, b.session);
    testrun(sa && sb);

    testrun(sa->controlling);
    testrun(!sb->controlling);
    testrun(OV_ICE_DTLS_PASSIVE == sa->streams->type);
    testrun(OV_ICE_DTLS_ACTIVE == sb->streams->type);

    /* No media without keys */

    uint8_t early[100] = {0x80, 100};
    loop->run(loop, 100 * 1000);
    testrun(-1 == ov_ice_stream_send(a.ice, a.session, 0, early, 100));
    testrun(-1 == ov_ice_stream_send(b.ice, b.session, 0, early, 100));

    testrun(run_until_completed(loop, &a, &b, WAIT_MAX_USECS));

    testrun(1 == a.completed);
    testrun(1 == b.completed);
    testrun(0 == a.failed);
    testrun(0 == b.failed);

    testrun(OV_ICE_COMPLETED == sa->state);
    testrun(OV_ICE_COMPLETED == sb->state);

    ov_ice_stream *stream_a = sa->streams;
    ov_ice_stream *stream_b = sb->streams;

    testrun(stream_a->selected);
    testrun(stream_b->selected);
    testrun(OV_ICE_COMPLETED == stream_a->stun);
    testrun(OV_ICE_COMPLETED == stream_a->dtls);
    testrun(OV_ICE_COMPLETED == stream_a->srtp);
    testrun(OV_ICE_COMPLETED == stream_b->stun);
    testrun(OV_ICE_COMPLETED == stream_b->dtls);
    testrun(OV_ICE_COMPLETED == stream_b->srtp);

    testrun(stream_a->selected->dtls.verified);
    testrun(stream_b->selected->dtls.verified);
    testrun(OV_ICE_DTLS_PASSIVE == stream_a->selected->dtls.type);
    testrun(OV_ICE_DTLS_ACTIVE == stream_b->selected->dtls.type);

    // same keys at both ends
    // the first profile both offer: SRTP_AEAD_AES_256_GCM, 256 bit keys
    testrun(0 == strcmp("SRTP_AEAD_AES_256_GCM",
                        stream_a->selected->srtp.profile));
    testrun(32 == stream_a->selected->srtp.key_len);
    testrun(32 == stream_b->selected->srtp.key_len);
    testrun(0 == memcmp(stream_a->selected->srtp.client.key,
                        stream_b->selected->srtp.client.key, 32));
    testrun(0 == memcmp(stream_a->selected->srtp.server.key,
                        stream_b->selected->srtp.server.key, 32));

    /* The pairs which are not selected are freed out of the loop */

    WAIT_FOR(loop, (1 == ov_node_count(stream_a->pairs)) &&
                       (1 == ov_node_count(stream_b->pairs)));
    testrun(1 == ov_node_count(stream_a->pairs));
    testrun(1 == ov_node_count(stream_b->pairs));
    testrun(stream_a->pairs == stream_a->selected);

    /* Media: SRTP of a arrives as RTP at b, with the SSRC of the stream
     * of b - and the other way round */

    struct peer *from[] = {&a, &b};
    struct peer *to[] = {&b, &a};
    ov_ice_session *session_to[] = {sb, sa};

    for (size_t i = 0; i < 2; i++) {

        uint8_t rtp[200] = {0};
        rtp[0] = 0x80;
        rtp[1] = 100;
        rtp[3] = 1 + i;

        // whatever SSRC the user has, the one of the stream is sent
        uint32_t ssrc = htonl(7);
        memcpy(rtp + 8, &ssrc, 4);
        memcpy(rtp + 12, "payload of the test", 19);

        /* Sent as SRTP: the keys are used by the library, what the user
         * hands over is RTP. (It was sent as it came, in clear - the peer
         * here would not have accepted it.) */

        ssize_t sent =
            ov_ice_stream_send(from[i]->ice, from[i]->session, 0, rtp, 12 + 19);

        testrun(sent > 12 + 19);

        WAIT_FOR(loop, 0 < to[i]->io_count);
        testrun(1 == to[i]->io_count);

        // without the authentication tag: the size had been the one of SRTP
        testrun(12 + 19 == to[i]->io_size);
        testrun(0 == memcmp(to[i]->io + 12, "payload of the test", 19));

        ssrc = htonl(session_to[i]->streams->local.ssrc);
        testrun(0 == memcmp(to[i]->io + 8, &ssrc, 4));
    }

    /* A peer which did not announce its SSRC: the first one authenticated
     * is the one of the stream, packets with another one are dropped
     * before the SRTP context (which kept a state for each one) */

    uint32_t announced = stream_a->remote.ssrc;
    stream_a->remote.ssrc = 0;
    stream_a->remote.ssrc_is_seen = false;

    for (uint8_t n = 0; n < 3; n++) {

        uint8_t rtp[200] = {0x80, 100, 0, 10 + n};
        memcpy(rtp + 12, "payload of the test", 19);
        testrun(12 + 19 <
                ov_ice_stream_send(b.ice, b.session, 0, rtp, 12 + 19));

        // (the one of case 1 is dropped)
        if (1 == n)
            loop->run(loop, 50 * 1000);
        else
            WAIT_FOR(loop, ((0 == n) ? 1 : 2) < a.io_count);

        switch (n) {

        case 0:
            testrun(2 == a.io_count);
            testrun(stream_a->remote.ssrc_is_seen);
            testrun(sb->streams->local.ssrc == stream_a->remote.ssrc_seen);
            // as if the one seen first had been another one
            stream_a->remote.ssrc_seen++;
            break;

        case 1:
            testrun(2 == a.io_count);
            stream_a->remote.ssrc = announced;
            break;

        default:
            testrun(3 == a.io_count);
        }
    }

    /* RTCP of the peer shares the port (a=rtcp-mux): it is no media */

    uint8_t rtcp[100] = {0x80, 200, 0, 6};
    uint32_t sender = htonl(sb->streams->local.ssrc);
    memcpy(rtcp + 4, &sender, 4);

    int rtcp_len = 28;
    testrun(srtp_err_status_ok ==
            srtp_protect_rtcp(sb->srtp.session, rtcp, &rtcp_len));
    testrun(rtcp_len > 28);
    testrun(rtcp_len ==
            ov_ice_pair_send(stream_b->selected, rtcp, (size_t)rtcp_len));

    loop->run(loop, 50 * 1000);
    testrun(3 == a.io_count);

    /* Something which is no SRTP of the peer, and less than a header */

    uint8_t junk[100] = {0x80, 100, 0, 9};
    uint16_t port = stream_a->selected->local->port;
    uint16_t my = 0;
    int s = udp_socket(&my);

    send_to(s, port, junk, sizeof(junk));
    send_to(s, port, junk, 4);
    loop->run(loop, 50 * 1000);

    testrun(3 == a.io_count);
    close(s);

    testrun(ov_ice_drop_session(a.ice, a.session));
    testrun(1 == a.dropped);

    testrun(NULL == ov_ice_free(a.ice));
    testrun(NULL == ov_ice_free(b.ice));
    testrun(1 == b.dropped);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_fingerprint_mismatch(void) {

    /* b has the key of its certificate, but the certificate is not the
     * one of the SDP a got: whoever completed the handshake is not the
     * peer of the signalling. The DTLS server did not look at the
     * certificate of its peer at all. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    struct peer a = {0};
    struct peer b = {0};

    testrun(connect_peers(
        loop, &a, &b,
        "sha-256 00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:"
        "44:55:66:77:88:99:AA:BB:CC:DD:EE:FF"));

    ov_ice_session *sa = ov_dict_get(a.ice->sessions, a.session);
    testrun(sa);

    testrun(!run_until_completed(loop, &a, &b, 3 * 1000 * 1000));

    testrun(0 == a.completed);

    /* b is told with an alert: its handshake does not complete either */

    ov_ice_session *sb = NULL;

    // (its second handshake: see below)
    WAIT_FOR(loop, (NULL != (sb = ov_dict_get(b.ice->sessions, b.session))) &&
                       sb->streams->selected &&
                       (2 <= sb->streams->selected->handshake_attempts));
    testrun(0 == a.completed);
    testrun(sa == ov_dict_get(a.ice->sessions, a.session));
    testrun(0 == b.completed);
    testrun(OV_ICE_COMPLETED != sb->streams->dtls);
    testrun(OV_ICE_COMPLETED != sb->streams->srtp);

    /* b, the DTLS client, started its handshake again after the alert:
     * nobody else does. Not forever. */
    testrun(sb->streams->selected);
    testrun(2 <= sb->streams->selected->handshake_attempts);
    testrun(OV_ICE_PAIR_HANDSHAKE_ACTIVE_MAX >=
            sb->streams->selected->handshake_attempts);

    testrun(OV_ICE_COMPLETED != sa->state);
    testrun(OV_ICE_COMPLETED != sa->streams->dtls);
    testrun(OV_ICE_COMPLETED != sa->streams->srtp);

    for (ov_ice_pair *pair = sa->streams->pairs; pair;
         pair = ov_node_next(pair)) {

        testrun(!pair->dtls.verified);
        testrun(!pair->srtp.ready);
    }

    testrun(NULL == ov_ice_free(a.ice));
    testrun(NULL == ov_ice_free(b.ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_keepalive(void) {

    /* The selected pair is kept alive with STUN Binding Indications when
     * nothing else is sent (RFC 8445 11) */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    ice->config.limits.stun.keepalive_usecs = 100 * 1000;

    char id[40] = {0};
    testrun(offer(ice, id));

    ov_ice_session *session = ov_dict_get(ice->sessions, id);
    ov_ice_stream *stream = session->streams;

    uint16_t my = 0;
    int s = udp_socket(&my);

    ov_sdp_session *sdp = ov_sdp_parse(REMOTE, strlen(REMOTE));
    testrun(ov_ice_session_process_answer(ice, id, sdp));
    sdp = ov_sdp_session_free(sdp);

    char c[200] = {0};
    snprintf(c, sizeof(c), "1 1 UDP 2122260223 127.0.0.1 %i typ host", my);
    ov_ice_candidate *cand = ov_ice_candidate_from_string(c, strlen(c));
    testrun(ov_ice_add_candidate(ice, id, 0, cand));
    cand = ov_ice_candidate_free(cand);

    testrun(stream->pairs);
    testrun(OV_TIMER_INVALID == stream->pairs->timer.keepalive);

    testrun(ov_ice_stream_select_pair(stream, stream->pairs));
    testrun(OV_TIMER_INVALID != stream->pairs->timer.keepalive);

    stall_reset();
    uint64_t start = ov_time_get_current_time_usecs();
    uint64_t gone = 0;

    uint8_t in[1500] = {0};
    size_t indications = 0;
    ssize_t n = 0;

    while (((gone < 350 * 1000) || (indications < 2)) &&
           (gone < WAIT_MAX_USECS)) {

        run_for(loop, 10 * 1000);
        gone = ov_time_get_current_time_usecs() - start;

        while (0 < (n = recv(s, in, sizeof(in), MSG_DONTWAIT))) {

            if (ov_stun_frame_is_valid(in, n) &&
                ov_stun_frame_class_is_indication(in, n) &&
                (STUN_BINDING == ov_stun_frame_get_method(in, n)))
                indications++;
        }
    }

    // each 100 ms, not more often
    testrun(indications >= 2);
    testrun(indications <= 1 + gone / (100 * 1000));
    testrun(stalled() || (gone < 500 * 1000));

    /* Not over a pair which is not the selected one any longer */

    stream->selected = NULL;
    loop->run(loop, 150 * 1000);

    while (0 < (n = recv(s, in, sizeof(in), MSG_DONTWAIT))) {
    };

    loop->run(loop, 300 * 1000);

    indications = 0;

    while (0 < (n = recv(s, in, sizeof(in), MSG_DONTWAIT))) {

        if (ov_stun_frame_is_valid(in, n) &&
            ov_stun_frame_class_is_indication(in, n))
            indications++;
    }

    testrun(0 == indications);

    close(s);

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void consent_short(ov_ice *ice) {

    ice->consent.interval_min_usecs = 50 * 1000;
    ice->consent.interval_max_usecs = 100 * 1000;
    ice->consent.timeout_usecs = 400 * 1000;
}

/*----------------------------------------------------------------------------*/

int check_consent(void) {

    /* The selected pair is used as long as the peer answers our checks
     * (RFC 7675). A peer which was gone kept the session completed
     * forever: the keepalive gets no answer, and nothing else was sent. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    struct peer a = {0};
    struct peer b = {0};

    testrun(connect_peers(loop, &a, &b, NULL));

    /* (the timeout is short once the peer is gone: a process which stands
     * still for longer loses the consent, as it has to) */
    consent_short(a.ice);
    consent_short(b.ice);
    a.ice->consent.timeout_usecs = WAIT_MAX_USECS;
    b.ice->consent.timeout_usecs = WAIT_MAX_USECS;

    testrun(run_until_completed(loop, &a, &b, WAIT_MAX_USECS));

    ov_ice_session *sa = ov_dict_get(a.ice->sessions, a.session);
    testrun(sa);
    testrun(OV_TIMER_INVALID != sa->streams->selected->consent.timer);

    /* A peer which answers keeps its consent: it is renewed with each
     * answer, i.e. for longer than any timeout */

    ov_ice_session *sb = ov_dict_get(b.ice->sessions, b.session);
    testrun(sb);

    for (int i = 0; i < 6; i++) {

        uint64_t of_a = sa->streams->selected->consent.last_usec;
        uint64_t of_b = sb->streams->selected->consent.last_usec;

        WAIT_FOR(loop, (0 < a.failed) || (0 < b.failed) ||
                           ((of_a < sa->streams->selected->consent.last_usec) &&
                            (of_b < sb->streams->selected->consent.last_usec)));
        testrun(0 == a.failed);
        testrun(0 == b.failed);
    }

    testrun(0 == a.failed);
    testrun(0 == b.failed);
    testrun(OV_ICE_COMPLETED == sa->state);

    /* The peer is gone: no answer any more */

    testrun(NULL == ov_ice_free(b.ice));
    b.ice = NULL;
    a.other = NULL;

    consent_short(a.ice);
    stall_reset();

    const uint64_t start = ov_time_get_current_time_usecs();
    uint64_t last = 0;

    while ((0 == a.failed) &&
           (ov_time_get_current_time_usecs() - start < WAIT_MAX_USECS)) {

        // (the session is there as long as it did not fail)
        last = sa->streams->selected->consent.last_usec;
        run_for(loop, 5 * 1000);
    }

    testrun(1 == a.failed);

    // not before the timeout, and soon after it
    testrun(ov_time_get_current_time_usecs() - last >= 400 * 1000);
    testrun(stalled() ||
            (ov_time_get_current_time_usecs() - start < 3 * 1000 * 1000));

    // and dropped, as a session which failed is
    WAIT_FOR(loop, 0 < a.dropped);
    testrun(1 == a.dropped);
    testrun(0 == ov_dict_count(a.ice->sessions));
    testrun(1 == a.failed);

    testrun(NULL == ov_ice_free(a.ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_answer_starts_checks(void) {

    /* The offer has the credentials and a candidate of the peer: the
     * answerer checks at once. It waited for a check of the peer. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    uint16_t my = 0;
    int s = udp_socket(&my);

    char text[2000] = {0};
    snprintf(text, sizeof(text),
             "%sa=candidate:1 1 UDP 2122260223 127.0.0.1 %i typ host\r\n",
             REMOTE, my);

    ov_sdp_session *sdp = ov_sdp_parse(text, strlen(text));
    testrun(sdp);

    const char *id = ov_ice_create_session_answer(ice, sdp);
    testrun(id);
    sdp = ov_sdp_session_free(sdp);

    ov_ice_session *session = ov_dict_get(ice->sessions, id);
    testrun(session);
    testrun(session->streams->pairs);

    // (nothing else is sent to the socket)
    WAIT_FOR(loop, readable(s));

    uint8_t in[1500] = {0};
    size_t requests = 0;
    ssize_t n = 0;

    while (0 < (n = recv(s, in, sizeof(in), MSG_DONTWAIT))) {

        if (ov_stun_frame_is_valid(in, (size_t)n) &&
            ov_stun_frame_class_is_request(in, (size_t)n) &&
            (STUN_BINDING == ov_stun_frame_get_method(in, (size_t)n)))
            requests++;
    }

    testrun(0 < requests);

    close(s);

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_ice_candidate *local_relay(ov_ice_stream *stream) {

    for (ov_ice_candidate *c = stream->candidates.local; c;
         c = ov_node_next(c)) {

        if (OV_ICE_RELAYED == c->type)
            return c;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

int check_turn(void) {

    /* a reaches b over a TURN server only: b is told the relayed candidate
     * of a and nothing else, a is told a port of b where nobody listens.
     *
     * Allocation with the long term credential, permission, checks, DTLS
     * and media within Send and Data indications, Refresh. Of this the
     * client sent the first request, and nothing else. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    struct turn_mock m = {0};
    testrun(mock_start_server(&m, loop));
    m.lifetime = 2;

    uint16_t nowhere = 0;
    int hole = udp_socket(&nowhere);

    struct peer a = {.turn_port = m.server_port, .relay_only = true};
    struct peer b = {.fake_port = nowhere};

    stall_reset();
    testrun(connect_peers(loop, &a, &b, NULL));

    ov_ice_session *sa = ov_dict_get(a.ice->sessions, a.session);
    ov_ice_session *sb = ov_dict_get(b.ice->sessions, b.session);
    testrun(sa && sb);

    testrun(run_until_completed(loop, &a, &b, WAIT_MAX_USECS));

    /* One request without credential, one with it. (Sent again only if the
     * answer was not read in time) */

    testrun(1 <= m.allocate_plain);
    testrun(1 <= m.allocate_auth);
    testrun(stalled() || (1 == m.allocate_plain));
    testrun(stalled() || (1 == m.allocate_auth));
    testrun(m.permissions >= 1);
    testrun(m.sends > 0);
    testrun(m.datas > 0);

    // (what arrives before a has its permission is dropped by the server)

    ov_ice_candidate *relay = local_relay(sa->streams);
    testrun(relay);
    testrun(OV_ICE_GATHERING_SUCCESS == relay->gathering);
    testrun(m.relay_port == relay->port);
    testrun(0 == strcmp("127.0.0.1", relay->addr));
    testrun(relay->base->local.data.port == relay->rport);
    testrun(0 == strcmp("realm", relay->turn.realm));
    testrun(0 == strcmp("nonce1", relay->turn.nonce));
    testrun(0 == memcmp(m.key, relay->turn.key, 16));

    /* The selected pairs are the ones over the relay */

    testrun(sa->streams->selected);
    testrun(sa->streams->selected->local == relay);
    testrun(sb->streams->selected);
    testrun(OV_ICE_RELAYED == sb->streams->selected->remote->type);
    testrun(m.relay_port == sb->streams->selected->remote->port);

    testrun(OV_ICE_COMPLETED == sa->streams->dtls);
    testrun(OV_ICE_COMPLETED == sb->streams->dtls);
    testrun(OV_ICE_COMPLETED == sa->streams->srtp);
    testrun(OV_ICE_COMPLETED == sb->streams->srtp);

    /* Media, both ways */

    struct peer *from[] = {&a, &b};
    struct peer *to[] = {&b, &a};

    for (size_t i = 0; i < 2; i++) {

        uint8_t rtp[200] = {0x80, 100, 0, 1 + i};
        memcpy(rtp + 12, "payload of the test", 19);

        size_t sends = m.sends;
        size_t datas = m.datas;

        testrun(0 < ov_ice_stream_send(from[i]->ice, from[i]->session, 0, rtp,
                                       12 + 19));

        WAIT_FOR(loop, 0 < to[i]->io_count);
        testrun(1 == to[i]->io_count);
        testrun(12 + 19 == to[i]->io_size);
        testrun(0 == memcmp(to[i]->io + 12, "payload of the test", 19));

        // a sends within Send, b arrives within Data
        testrun((0 == i) ? (m.sends > sends) : (m.datas > datas));
    }

    /* The allocation is kept: a Refresh well before it expires, also when
     * the server wants a new nonce in between */

    stall_reset();
    uint64_t start = ov_time_get_current_time_usecs();
    WAIT_FOR(loop, m.refreshes >= 1);
    testrun(stalled() ||
            (ov_time_get_current_time_usecs() - start < 1500 * 1000));

    size_t refreshes = m.refreshes;
    m.stale_once = true;

    stall_reset();
    start = ov_time_get_current_time_usecs();
    WAIT_FOR(loop, !m.stale_once && (m.refreshes > refreshes));
    testrun(stalled() ||
            (ov_time_get_current_time_usecs() - start < 1500 * 1000));
    testrun(0 == strcmp("nonce2", relay->turn.nonce));
    testrun(OV_ICE_GATHERING_SUCCESS == relay->gathering);

    /* A permission the server answers with 438 (Stale Nonce) is created
     * again with the new nonce */

    size_t permissions = m.permissions;
    strcpy(m.nonce, "nonce3");

    testrun(ov_ice_pair_create_turn_permission(sa->streams->selected));

    WAIT_FOR(loop, m.permissions > permissions);
    testrun(0 == strcmp("nonce3", relay->turn.nonce));
    testrun(OV_ICE_PAIR_FAILED != sa->streams->selected->state);
    testrun(!ov_ice_pair_create_turn_permission(NULL));

    /* A permission does not cancel the check of the pair waiting for its
     * answer: a transaction of its own */
    {
        ov_ice_pair *sel = sa->streams->selected;
        testrun(ov_ice_transaction_create(a.ice, sel->transaction_id, 13,
                                          sel));
        testrun(ov_ice_pair_create_turn_permission(sel));
        testrun(0 != memcmp(sel->transaction_id,
                            sel->permission_transaction_id, 12));
        testrun(sel == ov_ice_transaction_get(a.ice, sel->transaction_id));

        // (the answer to the permission)
        permissions = m.permissions;
        WAIT_FOR(loop, m.permissions > permissions);
        run_for(loop, 200 * 1000);
    }

    // confirmed: renewed later, not resent
    testrun(OV_TIMER_INVALID != sa->streams->selected->timer.permission_renew);
    testrun(!ov_ice_pair_turn_permission_confirmed(NULL));
    testrun(ov_ice_pair_turn_permission_confirmed(sa->streams->selected));
    testrun(OV_TIMER_INVALID != sa->streams->selected->timer.permission_renew);

    permissions = m.permissions;
    loop->run(loop, 200 * 1000);
    testrun(m.permissions == permissions);

    testrun(OV_ICE_COMPLETED == sa->state);
    testrun(OV_ICE_COMPLETED == sb->state);

    // a Refresh is no Allocate
    testrun(0 == m.refresh_with_transport);

    close(hole);

    /* Who is done with a relay tells the server: the allocation had been
     * left to expire, open for the peers with a permission. */

    testrun(0 == m.deallocations);
    testrun(NULL == ov_ice_free(a.ice));

    WAIT_FOR(loop, 0 < m.deallocations);
    testrun(1 == m.deallocations);
    testrun(0 == m.refresh_with_transport);

    testrun(NULL == ov_ice_free(b.ice));

    mock_stop_server(&m);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_ice *api_ice(ov_event_loop *loop, struct api_record *record,
                       ov_ice_server server) {

    ov_ice_config config = {.loop = loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);
    config.callbacks.userdata = record;
    config.callbacks.session.drop = api_drop;
    config.callbacks.session.state = api_state;
    config.callbacks.candidates.new = api_candidate;
    config.callbacks.candidates.end_of_candidates = api_end_of_candidates;

    ov_ice *ice = ov_ice_create(&config);
    if (!ice)
        return NULL;

    record->ice = ice;
    record->result = true;

    if (!ov_ice_add_interface(ice, "127.0.0.1") ||
        !ov_ice_add_server(ice, server))
        return ov_ice_free(ice);

    return ice;
}

/*----------------------------------------------------------------------------*/

int check_gathering_stun_lost(void) {

    /* The first two requests to the STUN server are lost: they are sent
     * again with the same transaction, after 500 ms and another 1000 ms.
     * The candidate is trickled once it is known, the end of the candidates
     * is told afterwards, and once. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    uint16_t port = 0;
    int s = udp_socket(&port);

    // resolved by name: gathering is not over before either
    ov_ice_server server = {.type = OV_ICE_STUN_SERVER,
                            .socket = {.type = UDP, .port = port}};
    strcpy(server.socket.host, "localhost");

    struct api_record record = {0};
    ov_ice *ice = api_ice(loop, &record, server);
    testrun(ice);

    char id[40] = {0};
    uint64_t start = ov_time_get_current_time_usecs();
    testrun(offer(ice, id));

    ov_ice_session *session = ov_dict_get(ice->sessions, id);
    testrun(session);

    ov_ice_candidate *reflexive = NULL;
    for (ov_ice_candidate *c = session->streams->candidates.local; c;
         c = ov_node_next(c))
        if (OV_ICE_SERVER_REFLEXIVE == c->type)
            reflexive = c;
    testrun(reflexive);

    uint8_t first[1500] = {0};
    uint8_t in[1500] = {0};
    ssize_t first_len = 0;
    uint64_t at[3] = {0};
    size_t requests = 0;

    struct sockaddr_storage from = {0};
    socklen_t flen = sizeof(from);

    stall_reset();

    while ((requests < 3) &&
           (ov_time_get_current_time_usecs() - start < WAIT_MAX_USECS)) {

        // (a slice sends one of them at most)
        run_for(loop, 5 * 1000);

        flen = sizeof(from);
        ssize_t n = recvfrom(s, in, sizeof(in), MSG_DONTWAIT,
                             (struct sockaddr *)&from, &flen);

        if (n < 1)
            continue;

        at[requests] = ov_time_get_current_time_usecs();

        // the time to the next one, which is doubled with each
        testrun(0 < reflexive->gather.requests);
        testrun(reflexive->gather.rto_usecs ==
                (500ULL * 1000) << (reflexive->gather.requests - 1));

        if (0 == requests) {
            memcpy(first, in, n);
            first_len = n;
        }

        testrun(n == first_len);
        testrun(0 == memcmp(first, in, n));

        requests++;
    }

    testrun(3 == requests);

    // and is kept: when they arrived tells it only without a stall
    if (!stalled()) {
        testrun(at[1] - at[0] > 400 * 1000);
        testrun(at[1] - at[0] < 900 * 1000);
        testrun(at[2] - at[1] > 900 * 1000);
        testrun(at[2] - at[1] < 1600 * 1000);
    }

    // the host candidate was told, the end was not
    WAIT_FOR(loop, session->nominate_started && (1 <= record.candidates));
    testrun(1 == record.candidates);
    testrun(0 == record.end_of_candidates);

    uint8_t out[1500] = {0};
    uint8_t *next = NULL;
    memcpy(out, first, 20);
    testrun(ov_stun_frame_set_success_response(out, sizeof(out)));
    testrun(ov_stun_xor_mapped_address_encode(out + 20, sizeof(out) - 20, out,
                                              &next, &from));
    testrun(ov_stun_frame_set_length(out, sizeof(out), next - out - 20));
    testrun(0 < sendto(s, out, next - out, 0, (struct sockaddr *)&from, flen));

    WAIT_FOR(loop, 1 <= record.end_of_candidates);
    testrun(2 == record.candidates);
    testrun(OV_ICE_SERVER_REFLEXIVE == record.candidate.type);
    testrun(1 == record.end_of_candidates);

    // nothing is sent again once it is answered (but before it was read)
    while (0 < recv(s, in, sizeof(in), MSG_DONTWAIT)) {
        testrun(stalled());
    }
    loop->run(loop, 2500 * 1000);
    testrun(1 > recv(s, in, sizeof(in), MSG_DONTWAIT));
    testrun(1 == record.end_of_candidates);
    testrun(OV_TIMER_INVALID == session->timer.nominate_timeout);

    close(s);

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_gathering_turn_lost(void) {

    /* The first Allocate is lost, and so is the first one with the
     * credential: each transaction is repeated on its own */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    struct turn_mock m = {0};
    testrun(mock_start_server(&m, loop));
    m.lose_plain = 1;
    m.lose_auth = 1;

    ov_ice_server server = {.type = OV_ICE_TURN_SERVER,
                            .socket = {.type = UDP, .port = m.server_port}};
    strcpy(server.socket.host, "127.0.0.1");
    strcpy(server.auth.user, "user");
    strcpy(server.auth.pass, "secret");

    struct api_record record = {0};
    ov_ice *ice = api_ice(loop, &record, server);
    testrun(ice);

    char id[40] = {0};
    stall_reset();
    testrun(offer(ice, id));

    WAIT_FOR(loop, (2 <= record.candidates) && (1 <= record.end_of_candidates));

    testrun(1 <= m.allocate_plain);
    testrun(1 <= m.allocate_auth);
    testrun(0 == m.lose_plain);
    testrun(0 == m.lose_auth);
    testrun(stalled() || (1 == m.allocate_plain));
    testrun(stalled() || (1 == m.allocate_auth));
    testrun(2 == record.candidates);
    testrun(OV_ICE_RELAYED == record.candidate.type);
    testrun(m.relay_port == record.candidate.port);
    testrun(1 == record.end_of_candidates);

    testrun(NULL == ov_ice_free(ice));
    mock_stop_server(&m);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_gathering_no_answer(void) {

    /* A server which never answers: gathering ends with the lifetime of a
     * transaction, and the end of the candidates is told */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    uint16_t port = 0;
    int s = udp_socket(&port);

    ov_ice_server server = {.type = OV_ICE_STUN_SERVER,
                            .socket = {.type = UDP, .port = port}};
    strcpy(server.socket.host, "127.0.0.1");

    struct api_record record = {0};
    ov_ice *ice = api_ice(loop, &record, server);
    testrun(ice);
    ice->config.limits.transaction_lifetime_usecs = 1200 * 1000;

    char id[40] = {0};
    stall_reset();
    uint64_t start = ov_time_get_current_time_usecs();
    testrun(offer(ice, id));

    ov_ice_session *session = ov_dict_get(ice->sessions, id);
    testrun(session);

    testrun(2 == ov_node_count(session->streams->candidates.local));

    // (with the timer of the session after that)
    WAIT_FOR(loop, 1 <= record.end_of_candidates);

    uint64_t gone = ov_time_get_current_time_usecs() - start;
    testrun(gone >= 1200 * 1000);
    testrun(stalled() || (gone < 1900 * 1000));

    testrun(1 == ov_node_count(session->streams->candidates.local));
    testrun(1 == record.candidates);
    testrun(1 == record.end_of_candidates);
    testrun(NULL == ice->transaction_list);

    // at 0 ms and 500 ms, the one at 1500 ms is too late
    uint8_t in[1500] = {0};
    testrun(0 < recv(s, in, sizeof(in), MSG_DONTWAIT));
    testrun((0 < recv(s, in, sizeof(in), MSG_DONTWAIT)) || stalled());
    testrun(1 > recv(s, in, sizeof(in), MSG_DONTWAIT));

    close(s);

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_gathering_does_not_delay(void) {

    /* The server of the controlling side does not answer: the session
     * completes meanwhile, and the server is not asked again then */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    uint16_t port = 0;
    int s = udp_socket(&port);

    struct peer a = {.stun_port = port};
    struct peer b = {0};

    stall_reset();
    uint64_t start = ov_time_get_current_time_usecs();
    testrun(connect_peers(loop, &a, &b, NULL));

    ov_ice_session *sa = ov_dict_get(a.ice->sessions, a.session);
    testrun(sa);
    testrun(2 == ov_node_count(sa->streams->candidates.local));

    // (the server is given up after 30 seconds)
    testrun(run_until_completed(loop, &a, &b, WAIT_MAX_USECS));
    testrun(stalled() ||
            (ov_time_get_current_time_usecs() - start < 3 * 1000 * 1000));

    WAIT_FOR(loop, 1 == ov_node_count(sa->streams->candidates.local));
    testrun(sa->streams->selected);

    uint8_t in[1500] = {0};
    while (0 < recv(s, in, sizeof(in), MSG_DONTWAIT)) {
    };

    loop->run(loop, 1600 * 1000);
    testrun(1 > recv(s, in, sizeof(in), MSG_DONTWAIT));
    testrun(0 == a.failed);
    testrun(0 == b.failed);

    close(s);

    testrun(NULL == ov_ice_free(a.ice));
    testrun(NULL == ov_ice_free(b.ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_turn_rejected(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    /* A server which does not accept the credential is asked a few times,
     * not for ever */

    struct turn_mock m = {0};
    testrun(mock_start_server(&m, loop));
    m.reject = true;

    struct peer a = {.turn_port = m.server_port};
    testrun(make_ice(loop, &a));
    stall_reset();
    testrun(offer(a.ice, a.session));

    ov_ice_session *session = ov_dict_get(a.ice->sessions, a.session);
    testrun(session);
    testrun(local_relay(session->streams));

    WAIT_FOR(loop, !local_relay(session->streams) ||
                       (OV_ICE_GATHERING_FAILED ==
                        local_relay(session->streams)->gathering));

    // (more only if one was sent again, as its answer was not read in time)
    testrun(1 <= m.allocate_plain);
    testrun(3 <= m.allocate_auth);
    testrun(stalled() || (1 == m.allocate_plain));
    testrun(stalled() || (3 == m.allocate_auth));
    testrun(stalled() || local_relay(session->streams));

    // dropped when gathering ends
    WAIT_FOR(loop, NULL == local_relay(session->streams));
    testrun(0 == ov_dict_count(a.ice->transactions));

    testrun(NULL == ov_ice_free(a.ice));
    mock_stop_server(&m);

    /* A success which is not signed with the key of the credential is not
     * the answer of the server */

    struct turn_mock n = {0};
    testrun(mock_start_server(&n, loop));
    n.bad_integrity = true;

    struct peer b = {.turn_port = n.server_port};
    testrun(make_ice(loop, &b));
    testrun(offer(b.ice, b.session));

    session = ov_dict_get(b.ice->sessions, b.session);
    testrun(session);

    stall_reset();
    WAIT_FOR(loop, 1 <= n.allocate_auth);
    run_for(loop, 300 * 1000);

    testrun(stalled() || (1 == n.allocate_auth));
    testrun(local_relay(session->streams));
    testrun(OV_ICE_GATHERING_SUCCESS !=
            local_relay(session->streams)->gathering);
    testrun(0 == local_relay(session->streams)->addr[0]);

    /* Data of someone who is no server of an allocation is not unpacked */

    uint16_t my = 0;
    int s = udp_socket(&my);

    uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t tid[13] = "abcdefghijkl";
    uint8_t *next = NULL;
    uint8_t rtp[40] = {0x80, 100};

    struct sockaddr_storage peer = {0};
    testrun(ov_socket_fill_sockaddr_storage(&peer, AF_INET, "127.0.0.1", 9));
    testrun(ov_turn_create_data(out, sizeof(out), &next, tid, &peer, rtp,
                                sizeof(rtp), false));

    send_to(s, session->streams->bases->local.data.port, out, next - out);
    loop->run(loop, 50 * 1000);

    testrun(0 == b.io_count);
    testrun(NULL == session->streams->bases->relay);

    close(s);

    testrun(NULL == ov_ice_free(b.ice));
    mock_stop_server(&n);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_drop_in_callback(void) {

    /* The session is dropped by the callback which tells that it is
     * completed, which is called while a packet of the session is
     * processed: dropped it is, but not below whatever uses it. */

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    struct peer a = {.drop_in_callback = true};
    struct peer b = {.drop_in_callback = true};

    testrun(connect_peers(loop, &a, &b, NULL));

    testrun(run_until_completed(loop, &a, &b, WAIT_MAX_USECS));

    WAIT_FOR(loop, (0 < a.dropped) && (0 < b.dropped));
    run_for(loop, 50 * 1000);

    testrun(1 == a.dropped);
    testrun(1 == b.dropped);
    testrun(0 == ov_dict_count(a.ice->sessions));
    testrun(0 == ov_dict_count(b.ice->sessions));
    testrun(0 == a.ice->callbacks_running);
    testrun(0 == b.ice->callbacks_running);

    testrun(NULL == ov_ice_free(a.ice));
    testrun(NULL == ov_ice_free(b.ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

/* One end of a pair of peers whose address changes: the sockets of it are no
 * longer reached, a new one answers for it. */
struct moved {

    struct peer *peer;     // the one which is to follow
    ov_ice_stream *stream; // its stream

    char pass[OV_ICE_STUN_PASS_MAX]; // of the one which moves
    uint16_t to;                     // port of the one which is to follow

    int fd;
    uint16_t port;

    int checks;
};

/*----------------------------------------------------------------------------*/

static bool moved_open(struct moved *self, struct peer *peer,
                       struct peer *other) {

    memset(self, 0, sizeof(struct moved));

    ov_ice_session *session = ov_dict_get(peer->ice->sessions, peer->session);
    ov_ice_session *far = ov_dict_get(other->ice->sessions, other->session);
    if (!session || !far)
        return false;

    self->peer = peer;
    self->stream = session->streams;
    self->to = session->streams->selected->local->port;
    memcpy(self->pass, far->streams->local.pass, sizeof(self->pass));

    self->fd = udp_socket(&self->port);
    return -1 != fcntl(self->fd, F_SETFL, O_NONBLOCK);
}

/*----------------------------------------------------------------------------*/

/* The new address sends requests, and answers the ones it gets. Returns true
 * once it is the one selected, false if it is not within usecs (and was
 * checked). */
static bool moved_run(struct moved *self, ov_event_loop *loop, bool answers,
                      uint64_t usecs) {

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};

    bool controlling = !self->stream->session->controlling;
    uint64_t start = ov_time_get_current_time_usecs();
    uint64_t gone = 0;
    self->checks = 0;

    while ((gone < usecs) || ((0 == self->checks) && (gone < WAIT_MAX_USECS))) {

        size_t len = binding_request(out, 1000, self->stream,
                                     self->stream->local.pass, controlling, 1,
                                     controlling);
        send_to(self->fd, self->to, out, len);
        loop->run(loop, 50 * 1000);

        ssize_t n = 0;
        while (0 < (n = recv(self->fd, in, sizeof(in), 0))) {

            if ((0 != in[0]) || (1 != in[1]))
                continue;

            self->checks++;

            if (!answers)
                continue;

            struct sockaddr_storage sa = {0};
            ov_socket_fill_sockaddr_storage(&sa, AF_INET, "127.0.0.1",
                                            self->to);

            len = ov_stun_ice_encode_success_response(
                out, sizeof(out), in, (size_t)n, &sa, self->pass);
            send_to(self->fd, self->to, out, len);
        }

        if (self->stream->selected &&
            (self->port == self->stream->selected->remote->port))
            return true;

        gone = ov_time_get_current_time_usecs() - start;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool send_seq(ov_event_loop *loop, struct peer *from, struct peer *to,
                     uint16_t seq) {

    uint8_t rtp[112] = {0x80, 100, (uint8_t)(seq >> 8), (uint8_t)seq};
    size_t before = to->io_count;

    if (0 >= ov_ice_stream_send(from->ice, from->session, 0, rtp, sizeof(rtp)))
        return false;

    uint64_t start = ov_time_get_current_time_usecs();

    while ((before == to->io_count) &&
           (ov_time_get_current_time_usecs() - start < WAIT_MAX_USECS))
        loop->run(loop, 2000);

    return before + 1 == to->io_count;
}

/*----------------------------------------------------------------------------*/

/* The SRTP of the peer which moved goes on: rollover counter 1 */
static bool moved_media(struct moved *self, ov_event_loop *loop,
                        uint32_t remote_ssrc, uint16_t seq) {

    ov_ice_stream *stream = self->stream;
    srtp_policy_t in = stream->remote.policy;
    srtp_policy_t out = stream->local.policy;
    out.ssrc.type = ssrc_specific;
    out.ssrc.value = remote_ssrc;
    in.next = NULL;
    out.next = NULL;

    srtp_t srtp = NULL;
    if ((srtp_err_status_ok != srtp_create(&srtp, NULL)) ||
        (srtp_err_status_ok != srtp_add_stream(srtp, &in)) ||
        (srtp_err_status_ok != srtp_add_stream(srtp, &out)) ||
        (srtp_err_status_ok != srtp_set_stream_roc(srtp, in.ssrc.value, 1)))
        return false;

    uint32_t ssrc = htonl(remote_ssrc);

    /* The rollover counter of what is sent: by sequence numbers which run over.
     * srtp_set_stream_roc is ignored by srtp_protect of libsrtp 2.2 */
    for (uint32_t i = 20000; i <= 60000; i += 20000) {

        uint8_t old[OV_UDP_PAYLOAD_OCTETS] = {0x80, 100, (uint8_t)(i >> 8),
                                              (uint8_t)i};
        memcpy(old + 8, &ssrc, 4);
        int n = 112;
        if (srtp_err_status_ok != srtp_protect(srtp, old, &n))
            return false;
    }

    uint8_t rtp[OV_UDP_PAYLOAD_OCTETS] = {0x80, 100, (uint8_t)(seq >> 8),
                                          (uint8_t)seq};

    while (0 < recv(self->fd, rtp + 12, 1000, 0)) {
    }

    memset(rtp + 12, 0, sizeof(rtp) - 12);

    bool sent = 0 < ov_ice_stream_send(self->peer->ice, self->peer->session, 0,
                                       rtp, 112);
    usleep(20 * 1000);

    uint8_t buf[OV_UDP_PAYLOAD_OCTETS] = {0};
    int len = (int)recv(self->fd, buf, sizeof(buf), 0);

    bool received = (len > 12) && (0x80 == buf[0]) &&
                    (srtp_err_status_ok == srtp_unprotect(srtp, buf, &len));

    memcpy(rtp + 8, &ssrc, 4);
    len = 112;

    size_t before = self->peer->io_count;

    bool accepted = srtp_err_status_ok == srtp_protect(srtp, rtp, &len);
    send_to(self->fd, self->to, rtp, (size_t)len);

    uint64_t start = ov_time_get_current_time_usecs();

    while (accepted && (before == self->peer->io_count) &&
           (ov_time_get_current_time_usecs() - start < WAIT_MAX_USECS))
        loop->run(loop, 2000);

    accepted = accepted && (before + 1 == self->peer->io_count);

    srtp_dealloc(srtp);
    return sent && received && accepted;
}

/*----------------------------------------------------------------------------*/

/* The address of the peer changes after the session is completed: the stream
 * follows in both roles, with the keys and their rollover counter. The peer
 * announced its SSRC, or did not. */
static int check_moves(bool controlling, bool announced) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    struct peer a = {0};
    struct peer b = {0};
    testrun(connect_peers(loop, &a, &b, NULL));

    // a sent the offer: it is the controlling one
    struct peer *stays = controlling ? &a : &b;
    struct peer *moves = controlling ? &b : &a;

    ov_ice_session *session = ov_dict_get(stays->ice->sessions, stays->session);
    ov_ice_session *far = ov_dict_get(moves->ice->sessions, moves->session);
    ov_ice_stream *stream = session->streams;

    uint32_t remote_ssrc = far->streams->local.ssrc;

    if (!announced)
        stream->remote.ssrc = 0;

    testrun(run_until_completed(loop, &a, &b, WAIT_MAX_USECS));
    loop->run(loop, 100 * 1000);
    testrun(controlling == session->controlling);

    /* The sequence runs over (rollover counter 1). Steps of
     * OV_ICE_RTP_SENDER_MAX_FORWARD at most: a larger jump is rebased by
     * the sender (ov_ice_rtp_sender), which keeps the sequence continuous. */
    for (uint32_t seq = 20000; seq <= 80000;
         seq += OV_ICE_RTP_SENDER_MAX_FORWARD) {
        testrun(send_seq(loop, &a, &b, (uint16_t)seq));
        testrun(send_seq(loop, &b, &a, (uint16_t)seq));
    }

    struct moved moved = {0};
    testrun(moved_open(&moved, stays, moves));

    ov_ice_pair *old = stream->selected;

    /* The controlling side does not move as long as the pair selected is
     * alive */

    if (controlling) {

        testrun(!moved_run(&moved, loop, true, 3000 * 1000));
        testrun(0 < moved.checks);
        testrun(old == stream->selected);
        testrun(send_seq(loop, &a, &b, 14465));
    }

    // what the peer answers at its old address is no valid answer from here
    far->streams->local.pass[0] ^= 1;

    /* Nor does it check from there any more: the consent check of the
     * controlling one nominates the old pair again. And the consent of the
     * one which stays is not what is tested: without an answer it is lost
     * after 30 seconds */
    ov_ice_pair *gone = far->streams->selected;
    testrun(gone);

    if (OV_TIMER_INVALID != gone->consent.timer)
        testrun(loop->timer.unset(loop, gone->consent.timer, NULL));

    gone->consent.timer = OV_TIMER_INVALID;
    stays->ice->consent.timeout_usecs = 10 * WAIT_MAX_USECS;

    // an address which does not answer is not selected
    testrun(!moved_run(&moved, loop, false, 2500 * 1000));
    testrun(old == stream->selected);

    testrun(moved_run(&moved, loop, true, WAIT_MAX_USECS));
    testrun(!old->nominated);
    testrun(OV_ICE_COMPLETED == stream->state);
    testrun(OV_ICE_COMPLETED == session->state);
    testrun(0 == stays->failed);

    testrun(moved_media(&moved, loop, remote_ssrc, 14470));

    close(moved.fd);
    testrun(NULL == ov_ice_free(a.ice));
    testrun(NULL == ov_ice_free(b.ice));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_moves_controlling(void) { return check_moves(true, true); }

/*----------------------------------------------------------------------------*/

int check_moves_controlled(void) { return check_moves(false, true); }

/*----------------------------------------------------------------------------*/

int check_moves_unannounced(void) { return check_moves(false, false); }

/*----------------------------------------------------------------------------*/

/* More addresses than there are remote candidates, each was answered */
int check_moves_often(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    struct peer a = {0};
    struct peer b = {0};
    testrun(connect_peers(loop, &a, &b, NULL));
    testrun(run_until_completed(loop, &a, &b, WAIT_MAX_USECS));
    loop->run(loop, 100 * 1000);

    for (int i = 0; i < OV_ICE_REMOTE_CANDIDATES_MAX + 4; i++) {

        struct moved moved = {0};
        testrun(moved_open(&moved, &b, &a));
        testrun(moved_run(&moved, loop, true, WAIT_MAX_USECS));
        testrun(ov_node_count(moved.stream->candidates.remote) <=
                OV_ICE_REMOTE_CANDIDATES_MAX);
        close(moved.fd);
    }

    ov_ice_free(a.ice);
    ov_ice_free(b.ice);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The peer sees our socket with another address (1:1 NAT): one candidate for
 * that address, and its pair is the one nominated */
int check_mapped_address(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    struct peer a = {0};
    testrun(make_ice(loop, &a));

    char id[40] = {0};
    testrun(offer(a.ice, id));

    ov_sdp_session *sdp = ov_sdp_parse(REMOTE, strlen(REMOTE));
    testrun(ov_ice_session_process_answer(a.ice, id, sdp));
    ov_sdp_session_free(sdp);

    ov_ice_session *session = ov_dict_get(a.ice->sessions, id);
    ov_ice_stream *stream = session->streams;

    uint16_t port = 0;
    int fd = udp_socket(&port);
    testrun(-1 != fcntl(fd, F_SETFL, O_NONBLOCK));

    uint16_t to = stream->bases->local.data.port;
    uint64_t before = ov_node_count(stream->candidates.local);

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t out[OV_UDP_PAYLOAD_OCTETS] = {0};

    size_t len = binding_request(out, 1000, stream, stream->local.pass, false,
                                 1, false);
    send_to(fd, to, out, len);

    struct sockaddr_storage sa = {0};
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "203.0.113.1", to));

    /* The answers take 200 ms: several checks are sent before the first one
     * is answered */

    struct {
        uint8_t buf[300];
        size_t len;
        uint64_t due;
    } answers[200] = {0};

    size_t head = 0;
    size_t tail = 0;

    const uint64_t start = ov_time_get_current_time_usecs();
    uint64_t now = start;

    while ((OV_ICE_COMPLETED != stream->stun) &&
           (now - start < WAIT_MAX_USECS)) {

        loop->run(loop, 5000);

        now = ov_time_get_current_time_usecs();

        for (; (head < tail) && (answers[head].due <= now); head++)
            send_to(fd, to, answers[head].buf, answers[head].len);

        ssize_t n = 0;
        while (0 < (n = recv(fd, in, sizeof(in), 0))) {

            if ((0 != in[0]) || (1 != in[1]))
                continue;

            if (tail == sizeof(answers) / sizeof(answers[0]))
                continue;

            answers[tail].len = ov_stun_ice_encode_success_response(
                answers[tail].buf, sizeof(answers[tail].buf), in, (size_t)n,
                &sa, "0123456789012345678901");
            answers[tail].due = now + 200 * 1000;
            tail++;
        }
    }

    testrun(OV_ICE_COMPLETED == stream->stun);
    testrun(before + 1 == ov_node_count(stream->candidates.local));
    testrun(0 == strcmp("203.0.113.1", stream->selected->local->addr));

    close(fd);
    ov_ice_free(a.ice);
    ov_event_loop_free(loop);
    return testrun_log_success();
}

static size_t transactions_of(ov_ice *ice, const void *userdata) {

    size_t count = 0;
    for (Transaction *t = ice->transaction_list; t; t = ov_node_next(t))
        count += (t->data == userdata);
    return count;
}

/* A full table: the oldest transaction goes, a new one failed and with it its
 * pair */
int test_ov_ice_transactions_limits(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);

    // none expires while the table is filled, however long that takes
    ice->config.limits.transaction_lifetime_usecs = 10 * WAIT_MAX_USECS;

    int a = 0;
    int b = 0;
    uint8_t first[13] = {0};
    uint8_t second[13] = {0};
    uint8_t id[13] = {0};

    /* The limit of one user: its own oldest one, not the one of others */

    testrun(ov_ice_transaction_create(ice, first, 13, &b));
    testrun(ov_ice_transaction_create(ice, second, 13, &a));

    for (size_t i = 1; i < OV_ICE_TRANSACTIONS_OF_USER_MAX; i++)
        testrun(ov_ice_transaction_create(ice, id, 13, &a));

    testrun(&a == ov_ice_transaction_peek(ice, second));
    testrun(ov_ice_transaction_create(ice, id, 13, &a));
    testrun(NULL == ov_ice_transaction_peek(ice, second));
    testrun(&b == ov_ice_transaction_peek(ice, first));
    testrun(&a == ov_ice_transaction_peek(ice, id));
    testrun(OV_ICE_TRANSACTIONS_OF_USER_MAX == transactions_of(ice, &a));

    // drop takes all of the user, and nothing else
    testrun(ov_ice_transaction_drop(ice, &a));
    testrun(1 == ov_dict_count(ice->transactions));
    testrun(1 == ov_dict_count(ice->transaction_users));
    testrun(ice->transaction_list == ice->transaction_last);
    testrun(ov_ice_transaction_unset(ice, first));
    testrun(0 == ov_dict_count(ice->transaction_users));
    testrun(NULL == ice->transaction_list);
    testrun(NULL == ice->transaction_last);

    // without a user: none to be limited, or found
    testrun(ov_ice_transaction_create(ice, id, 13, NULL));
    testrun(1 == ov_dict_count(ice->transactions));
    testrun(0 == ov_dict_count(ice->transaction_users));
    testrun(ov_ice_transaction_unset(ice, id));

    /* The limit of all of them. (a create walked the list: this took
     * minutes) */

    static char users[OV_ICE_TRANSACTIONS_MAX /
                      OV_ICE_TRANSACTIONS_OF_USER_MAX + 1] = {0};

    testrun(ov_ice_transaction_create(ice, first, 13, &b));
    testrun(ov_ice_transaction_create(ice, second, 13, &b));

    for (size_t i = 2; i < OV_ICE_TRANSACTIONS_MAX; i++)
        testrun(ov_ice_transaction_create(
            ice, id, 13, users + i / OV_ICE_TRANSACTIONS_OF_USER_MAX));

    testrun(OV_ICE_TRANSACTIONS_MAX == ov_dict_count(ice->transactions));
    testrun(&b == ov_ice_transaction_peek(ice, first));

    testrun(ov_ice_transaction_create(ice, id, 13, &a));
    testrun(OV_ICE_TRANSACTIONS_MAX == ov_dict_count(ice->transactions));
    testrun(&a == ov_ice_transaction_peek(ice, id));
    testrun(NULL == ov_ice_transaction_peek(ice, first));
    testrun(&b == ov_ice_transaction_peek(ice, second));

    /* The one dropped is the last one of the user which gets the new one */

    testrun(ov_ice_transaction_create(ice, id, 13, &b));
    testrun(NULL == ov_ice_transaction_peek(ice, second));
    testrun(&b == ov_ice_transaction_peek(ice, id));
    testrun(1 == transactions_of(ice, &b));

    /* Expired: as soon as another one is created, all of them */

    // (the clock starts with the host: that may be up for less than the lifetime)
    ice->config.limits.transaction_lifetime_usecs = 1;
    for (Transaction *t = ice->transaction_list; t; t = ov_node_next(t))
        t->created = 1;

    testrun(ov_ice_transaction_create(ice, id, 13, &a));
    testrun(1 == ov_dict_count(ice->transactions));
    testrun(1 == ov_dict_count(ice->transaction_users));

    // a lifetime without end is one (the sum wrapped)
    ice->config.limits.transaction_lifetime_usecs = UINT64_MAX;
    transactions_expire(ice);
    testrun(&a == ov_ice_transaction_peek(ice, id));

    testrun(NULL == ov_ice_free(ice));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint32_t (*g_timer_set)(ov_event_loop *, uint64_t, void *,
                               bool (*)(uint32_t, void *)) = NULL;
static bool g_timer_fails = false;

static uint32_t timer_set_failing(ov_event_loop *loop, uint64_t usec,
                                  void *data,
                                  bool (*callback)(uint32_t, void *)) {

    if (g_timer_fails)
        return OV_TIMER_INVALID;

    return g_timer_set(loop, usec, data, callback);
}

/* A timer which could not be set once was lost for good */
int test_ov_ice_timers_fail(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    g_timer_set = loop->timer.set;
    loop->timer.set = timer_set_failing;

    // none at all: no ICE
    ov_ice_config config = {.loop = loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    g_timer_fails = true;
    testrun(NULL == ov_ice_create(&config));
    g_timer_fails = false;

    ov_ice *ice = make_ice(loop, NULL);
    testrun(ice);
    testrun(0 == ice->timer.lost_usec);

    int a = 0;
    uint8_t id[13] = {0};

    uint32_t transactions = ice->timer.transactions;
    uint32_t keys = ice->timer.dtls_key_renew;
    testrun(loop->timer.unset(loop, transactions, NULL));
    testrun(loop->timer.unset(loop, keys, NULL));

    g_timer_fails = true;
    testrun(expire_transactions(transactions, ice));
    testrun(renew_dtls_keys(keys, ice));
    testrun(OV_TIMER_INVALID == ice->timer.transactions);
    testrun(OV_TIMER_INVALID == ice->timer.dtls_key_renew);
    testrun(0 != ice->timer.lost_usec);

    // set again with a transaction, though not with each one
    g_timer_fails = false;
    ice->timer.lost_usec = ov_time_get_current_time_usecs();
    testrun(ov_ice_transaction_create(ice, id, 13, &a));
    testrun(OV_TIMER_INVALID == ice->timer.transactions);

    ice->timer.lost_usec = 1;
    testrun(ov_ice_transaction_create(ice, id, 13, &a));
    testrun(OV_TIMER_INVALID != ice->timer.transactions);
    testrun(OV_TIMER_INVALID != ice->timer.dtls_key_renew);
    testrun(0 == ice->timer.lost_usec);

    // one of them sets the other one
    keys = ice->timer.dtls_key_renew;
    testrun(loop->timer.unset(loop, keys, NULL));
    ice->timer.dtls_key_renew = OV_TIMER_INVALID;
    transactions = ice->timer.transactions;
    testrun(loop->timer.unset(loop, transactions, NULL));
    testrun(expire_transactions(transactions, ice));
    testrun(OV_TIMER_INVALID != ice->timer.transactions);
    testrun(OV_TIMER_INVALID != ice->timer.dtls_key_renew);

    testrun(NULL == ov_ice_free(ice));
    loop->timer.set = g_timer_set;
    testrun(NULL == ov_event_loop_free(loop));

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
    testrun_test(test_ov_ice_create);
    testrun_test(test_ov_ice_config_from_value);
    testrun_test(test_ov_ice_config_limits);
    testrun_test(test_ov_ice_add_server);
    testrun_test(test_ov_ice_transactions);
    testrun_test(test_ov_ice_transactions_limits);
    testrun_test(test_ov_ice_timers_fail);
    testrun_test(test_ov_ice_callbacks);
    testrun_test(test_ov_ice_session_api);
    testrun_test(test_ov_ice_dtls_internals);
    testrun_test(check_local_credentials);
    testrun_test(check_drop_session_closes_sockets);
    testrun_test(check_stun_server_answer_after_gathering);
    testrun_test(check_transactions);
    testrun_test(check_remote_candidates);
    testrun_test(check_stun_request);
    testrun_test(check_answer);
    testrun_test(check_offer_answer);
    testrun_test(check_fingerprint_mismatch);
    testrun_test(check_keepalive);
    testrun_test(check_consent);
    testrun_test(check_answer_starts_checks);
    testrun_test(check_turn);
    testrun_test(check_gathering_stun_lost);
    testrun_test(check_gathering_turn_lost);
    testrun_test(check_gathering_no_answer);
    testrun_test(check_gathering_does_not_delay);
    testrun_test(check_turn_rejected);
    testrun_test(check_drop_in_callback);
    testrun_test(check_moves_controlling);
    testrun_test(check_moves_controlled);
    testrun_test(check_moves_unannounced);
    testrun_test(check_moves_often);
    testrun_test(check_mapped_address);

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
