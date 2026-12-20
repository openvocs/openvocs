/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           fuzz_media.c

        What anybody sends to the media socket of an interconnect: STUN, DTLS,
        (S)RTP and anything else, to the IO function of the socket
        (ov_interconnect_i_io_external_media).

        Input:

            [mode] ([flags] [length, 2 octets] [datagram]) ...

        up to FUZZ_DATAGRAMS datagrams, see README.md for mode and flags.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include "../../../src/lib/ov_interconnect/src/ov_interconnect_internal.h"
#include "../../../src/lib/ov_interconnect/src/ov_interconnect_session_internal.h"

#include <ov_encryption/ov_sdes_srtp.h>
#include <ov_ice/ov_stun_message_integrity.h>

#include <poll.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_DATAGRAMS 16

/* mode */
#define MODE_KEEPALIVE_KEY 0x01 // the session has a key for its keepalives
#define MODE_FINGERPRINT 0x02   // ... the fingerprint of its remote
#define MODE_HANDSHAKED 0x04    // ... SRTP keys, as after a DTLS handshake
#define MODE_KEEPALIVE_SENT 0x08 // ... sent a keepalive which is not answered
#define MODE_NO_SESSION 0x10    // there is no session at all

/* flags of a datagram */
#define FLAG_COMPLETE 0x01 // completed like the remote of the session does it
#define FLAG_TRANSACTION 0x02 // STUN: transaction id of the keepalive sent
#define FLAG_OTHER_SOCKET 0x04 // not sent from the media address of the session
#define FLAG_WRONG_KEY 0x08 // (with FLAG_COMPLETE) MESSAGE-INTEGRITY of another key

#define FUZZ_SOCKET 77
#define FUZZ_SSRC 0x01020304
#define FUZZ_LOOP "fuzz"

#define FUZZ_CERT OPENVOCS_ROOT "/resources/certificate/openvocs.test.crt"
#define FUZZ_KEY OPENVOCS_ROOT "/resources/certificate/openvocs.test.key"

static ov_interconnect *g_ic = NULL;
static ov_event_loop *g_loop = NULL;

static int g_remote = -1; // the media address of the session
static int g_other = -1;  // somebody else
static ov_socket_data g_remote_address = {0};

/*----------------------------------------------------------------------------*/

static void *fuzz_peer_free(void *data) {
    free(data);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static int udp_socket(ov_socket_data *local) {

    ov_socket_configuration config = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});

    int fd = ov_socket_create(config, false, NULL);
    FUZZ_CHECK(-1 != fd);
    FUZZ_CHECK(ov_socket_ensure_nonblocking(fd));

    if (local)
        FUZZ_CHECK(ov_socket_get_data(fd, local, NULL));

    return fd;
}

/*----------------------------------------------------------------------------*/

static void init_fixture(void) {

    if (g_ic)
        return;

    g_loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 64});
    FUZZ_CHECK(NULL != g_loop);

    g_ic = calloc(1, sizeof(ov_interconnect));
    FUZZ_CHECK(NULL != g_ic);

    g_ic->magic_byte = OV_INTERCONNECT_MAGIC_BYTES;
    g_ic->config.loop = g_loop;
    g_ic->config.socket.client = false;
    g_ic->config.encryption = true;
    snprintf(g_ic->config.name, sizeof(g_ic->config.name), "fuzz_ic");

    g_ic->socket.signaling = -1;
    g_ic->socket.mixer = -1;
    g_ic->socket.cc = -1;
    g_ic->respawn.timer = OV_TIMER_INVALID;

    ov_dict_config scfg = ov_dict_intptr_key_config(64);
    scfg.value.data_function.free = ov_interconnect_session_free;
    g_ic->session.by_signaling = ov_dict_create(scfg);
    g_ic->session.by_media_remote =
        ov_dict_create(ov_dict_string_key_config(64));

    ov_dict_config lcfg = ov_dict_string_key_config(64);
    lcfg.value.data_function.free = ov_interconnect_loop_free;
    g_ic->loops = ov_dict_create(lcfg);

    ov_dict_config pcfg = ov_dict_intptr_key_config(64);
    pcfg.value.data_function.free = fuzz_peer_free;
    g_ic->peers = ov_dict_create(pcfg);

    g_ic->registered = ov_dict_create(ov_dict_intptr_key_config(64));
    g_ic->throttle = ov_auth_throttle_create(ov_auth_throttle_config_default());
    g_ic->mixers = ov_mixer_registry_create((ov_mixer_registry_config){0});

    ov_dtls_config dtls = {.loop = g_loop};
    snprintf(dtls.cert, sizeof(dtls.cert), "%s", FUZZ_CERT);
    snprintf(dtls.key, sizeof(dtls.key), "%s", FUZZ_KEY);
    snprintf(dtls.ca.file, sizeof(dtls.ca.file), "%s", FUZZ_CERT);
    snprintf(dtls.srtp.profile, sizeof(dtls.srtp.profile), "%s",
             OV_DTLS_SRTP_PROFILES);

    g_ic->dtls = ov_dtls_create(dtls);
    FUZZ_CHECK(NULL != g_ic->dtls);

    FUZZ_CHECK(ov_interconnect_dtls_filter_init());
    FUZZ_CHECK(ov_sdes_srtp_init());

    ov_socket_data media = {0};
    g_ic->socket.media = udp_socket(&media);
    snprintf(g_ic->config.socket.media.host,
             sizeof(g_ic->config.socket.media.host), "%s", media.host);
    g_ic->config.socket.media.port = media.port;
    g_ic->config.socket.media.type = UDP;

    g_remote = udp_socket(&g_remote_address);
    g_other = udp_socket(NULL);
}

/*----------------------------------------------------------------------------*/

/* What the instance sent is of no interest, but fills the sockets */
static void drain(int fd) {

    uint8_t buffer[2048];

    while (0 < recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT)) {
    }
}

/*----------------------------------------------------------------------------*/

/* The session is given SRTP keys and the stream of FUZZ_SSRC, as a handshake
 * does it. remote is a SRTP session which protects as the remote does. */
static void fake_handshake(ov_interconnect_session *session, srtp_t *remote) {

    session->dtls.type = OV_DTLS_PASSIVE;
    session->srtp.profile = ov_string_dup("SRTP_AES128_CM_SHA1_80");
    session->srtp.key_len = 16;
    session->srtp.salt_len = 14;

    memset(session->srtp.server.key, 0x11, sizeof(session->srtp.server.key));
    memset(session->srtp.server.salt, 0x22, sizeof(session->srtp.server.salt));
    memset(session->srtp.client.key, 0x33, sizeof(session->srtp.client.key));
    memset(session->srtp.client.salt, 0x44, sizeof(session->srtp.client.salt));

    FUZZ_CHECK(srtp_err_status_ok ==
               srtp_create(&session->srtp.in.session, NULL));
    FUZZ_CHECK(srtp_err_status_ok ==
               srtp_create(&session->srtp.out.session, NULL));
    FUZZ_CHECK(ov_interconnect_session_i_prepare_streams(session));

    /* The loop is no loop of the instance (which would open its multicast
     * sockets), so the stream received is added here */
    session->srtp.in.policy.ssrc.type = ssrc_specific;
    session->srtp.in.policy.ssrc.value = FUZZ_SSRC;
    session->srtp.in.policy.key = session->srtp.in.key;
    session->srtp.in.policy.next = NULL;

    FUZZ_CHECK(srtp_err_status_ok ==
               srtp_add_stream(session->srtp.in.session,
                               &session->srtp.in.policy));

    FUZZ_CHECK(srtp_err_status_ok == srtp_create(remote, NULL));
    FUZZ_CHECK(srtp_err_status_ok ==
               srtp_add_stream(*remote, &session->srtp.in.policy));

    session->srtp.ready = true;
    session->dtls.handshaked = true;
}

/*----------------------------------------------------------------------------*/

static bool is_stun(const uint8_t *buffer, size_t size) {

    return (size >= 20) && (buffer[0] <= 3) && (0 == size % 4);
}

/*----------------------------------------------------------------------------*/

/* The datagram as the remote of the session sends it: STUN with the
 * MESSAGE-INTEGRITY of the key of the session, RTP protected with its SRTP
 * keys. Returns the size of the datagram afterwards. */
static size_t complete(ov_interconnect_session *session, srtp_t remote,
                       uint8_t flags, uint8_t *buffer, size_t size,
                       size_t capacity) {

    if (is_stun(buffer, size) && (size + 24 <= capacity) &&
        (0 != session->config.keepalive.length)) {

        uint8_t key[OV_INTERCONNECT_KEEPALIVE_KEY_SIZE] = {0};
        memcpy(key, session->config.keepalive.key, sizeof(key));

        if (flags & FLAG_WRONG_KEY)
            key[0] ^= 0x01;

        uint8_t *next = NULL;

        if (ov_stun_add_message_integrity(buffer, capacity, buffer + size,
                                          &next, key, sizeof(key)))
            size = (size_t)(next - buffer);

        return size;
    }

    if (remote && (size >= RTP_HEADER_MIN) && (2 == (buffer[0] >> 6)) &&
        (size + SRTP_MAX_TRAILER_LEN <= capacity)) {

        // the stream of the remote, no CSRCs and no extension to parse
        const uint32_t ssrc = htonl(FUZZ_SSRC);
        memcpy(buffer + 8, &ssrc, sizeof(ssrc));
        buffer[0] = 0x80;

        int length = (int)size;

        if (srtp_err_status_ok == srtp_protect(remote, buffer, &length))
            size = (size_t)length;
    }

    return size;
}

/*----------------------------------------------------------------------------*/

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();
    init_fixture();

    if ((size < 1) || (size > 8192))
        return 0;

    const uint8_t mode = data[0];
    size_t pos = 1;

    ov_interconnect_session *session = NULL;
    srtp_t remote = NULL;

    if (0 == (mode & MODE_NO_SESSION)) {

        ov_interconnect_session_config config = {
            .base = g_ic,
            .loop = g_loop,
            .dtls = g_ic->dtls,
            .signaling = FUZZ_SOCKET,
            .keepalive_trigger_usec = 3600 * 1000 * 1000ull,
        };

        config.remote.media = g_remote_address;

        if (mode & MODE_KEEPALIVE_KEY) {
            memset(config.keepalive.key, 0x5a, sizeof(config.keepalive.key));
            config.keepalive.length = sizeof(config.keepalive.key);
        }

        session = ov_interconnect_i_session_create(g_ic, config, FUZZ_SOCKET);
        FUZZ_CHECK(NULL != session);

        FUZZ_CHECK(ov_interconnect_session_add(session, FUZZ_LOOP, FUZZ_SSRC));

        if (mode & MODE_FINGERPRINT)
            FUZZ_CHECK(ov_interconnect_session_set_remote_fingerprint(
                session, ov_dtls_get_fingerprint(g_ic->dtls)));

        if (mode & MODE_HANDSHAKED)
            fake_handshake(session, &remote);

        if (mode & MODE_KEEPALIVE_SENT)
            FUZZ_CHECK(ov_interconnect_session_i_probe(session));
    }

    for (size_t i = 0; (i < FUZZ_DATAGRAMS) && (pos + 3 <= size); i++) {

        uint8_t buffer[OV_UDP_PAYLOAD_OCTETS + SRTP_MAX_TRAILER_LEN] = {0};

        const uint8_t flags = data[pos];
        size_t length = ((size_t)data[pos + 1] << 8) | data[pos + 2];
        pos += 3;

        if (length > size - pos)
            length = size - pos;

        if ((0 == length) || (length > OV_UDP_PAYLOAD_OCTETS))
            break;

        memcpy(buffer, data + pos, length);
        pos += length;

        // the session may be gone with a datagram before
        session =
            ov_interconnect_i_get_session_by_signaling_socket(g_ic, FUZZ_SOCKET);

        if (!session && remote) {
            srtp_dealloc(remote);
            remote = NULL;
        }

        if (session && (flags & FLAG_TRANSACTION) && is_stun(buffer, length) &&
            (0 < session->keepalive.tx_ids))
            memcpy(buffer + 8, session->keepalive.transaction_id[0], 12);

        const bool signed_by_remote =
            session && (flags & FLAG_COMPLETE) && !(flags & FLAG_WRONG_KEY);

        if (session && (flags & FLAG_COMPLETE))
            length = complete(session, remote, flags, buffer, length,
                              sizeof(buffer));

        const uint64_t open = session ? session->keepalive.open : 0;
        const bool keyed = session && (0 != session->config.keepalive.length);
        const bool stun = (buffer[0] <= 3);

        struct sockaddr_storage media = {0};
        FUZZ_CHECK(ov_socket_fill_sockaddr_storage(
            &media, AF_INET, g_ic->config.socket.media.host,
            g_ic->config.socket.media.port));

        const int from = (flags & FLAG_OTHER_SOCKET) ? g_other : g_remote;

        if ((ssize_t)length != sendto(from, buffer, length, 0,
                                      (struct sockaddr *)&media,
                                      sizeof(struct sockaddr_in)))
            break;

        struct pollfd fd = {.fd = g_ic->socket.media, .events = POLLIN};

        if (1 != poll(&fd, 1, 1000))
            break;

        ov_interconnect_i_io_external_media(g_ic->socket.media, OV_EVENT_IO_IN,
                                            g_ic);

        /* The keepalives of a session with a key are answered by its
         * remote only: whatever is not signed with the key, or does not
         * come from the media address, leaves them open. */

        ov_interconnect_session *left =
            ov_interconnect_i_get_session_by_signaling_socket(g_ic, FUZZ_SOCKET);

        if (left && (left == session) && stun &&
            ((keyed && !signed_by_remote) || (flags & FLAG_OTHER_SOCKET)))
            FUZZ_CHECK(open == left->keepalive.open);

        drain(g_remote);
        drain(g_other);
    }

    if (remote)
        srtp_dealloc(remote);

    /* Whatever state the datagrams left: the session is dropped, with its
     * timers, DTLS and SRTP */
    ov_interconnect_i_cb_signaling_close(g_ic, FUZZ_SOCKET);

    FUZZ_CHECK(0 == ov_dict_count(g_ic->session.by_signaling));
    FUZZ_CHECK(0 == ov_dict_count(g_ic->session.by_media_remote));

    // a datagram which is left is the first one of the next input
    uint8_t rest[2048];
    while (0 < recv(g_ic->socket.media, rest, sizeof(rest), MSG_DONTWAIT)) {
    }

    drain(g_remote);
    drain(g_other);

    return 0;
}
