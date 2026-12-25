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
        @file           ov_interconnect_session_internal.h
        @author         Töpfer, Markus

        @date           2026-01-15

        Private internal declarations shared across the ov_interconnect_session
        modules (ov_interconnect_session_core.c, ov_interconnect_session_srtp.c,
        ov_interconnect_session_dtls.c). Not installed publicly.

        ------------------------------------------------------------------------
*/
#ifndef ov_interconnect_session_internal_h
#define ov_interconnect_session_internal_h

#include "../include/ov_interconnect_session.h"
#include "ov_interconnect_dtls_filter.h"

#include <limits.h>
#include <netinet/in.h>
#include <strings.h>
#include <sys/socket.h>

#include <openssl/conf.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <srtp2/srtp.h>

#include <ov_base/ov_convert.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_id.h>
#include <ov_rtp/ov_rtp_frame.h>
#include <ov_net/ov_socket.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>

#include <ov_ice/ov_stun_binding.h>
#include <ov_ice/ov_stun_frame.h>
#include <ov_encryption/ov_pqc.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

/* Time between two keepalives, if nothing else is configured. Each side
 * counts the answers to its own requests only: a remote with some other
 * interval (300 seconds in former versions) answers them as well. */
#define KEEPALIVE_DEFAULT_USEC (30ULL * 1000 * 1000)

/* Keepalives without response until the session is reset, at the next one:
 * with the default a dead path is found within 150 seconds. */
#define KEEPALIVE_OPEN_NORMAL 4

/* ... of a probe, see KEEPALIVE_PROBE_USEC. The larger one of both. */
#define KEEPALIVE_OPEN_MAX 5

/* Attributes of a keepalive which is verified, more are none of ours */
#define KEEPALIVE_ATTRIBUTES_MAX 16

/* Keepalives of a probe (ov_interconnect_session_i_probe) are this far
 * apart (at most the keepalive interval): a dead session is reset after
 * KEEPALIVE_OPEN_MAX of them, which span 4 intervals (10 seconds) - a peer
 * which answers late or loses some seconds of datagrams keeps its session.
 * A test may define it. */
#ifndef KEEPALIVE_PROBE_USEC
#define KEEPALIVE_PROBE_USEC 2500000
#endif

/* After an answered probe the session is not probed again for this long:
 * any registered peer can claim the address of the session, each claim
 * made the remote of the session send an answer. */
#define KEEPALIVE_PROBE_HOLDOFF_USEC (30ULL * 1000 * 1000)

/* A refused claim of the media address of a session is logged once, then
 * at most once per interval with the number of claims without message. */
#define CLAIM_LOG_INTERVAL_USEC (10ULL * 1000 * 1000)

/* A failed handshake of the active side is started again after this number
 * of handshake intervals (config.reconnect_interval_usecs). */
#define HANDSHAKE_RETRY_INTERVALS 50

/* Records read of one datagram, a datagram MAY contain several. */
#define DTLS_RECORDS_PER_DATAGRAM_MAX 16

/* Size of the DTLS records sent. Without the filter BIO does not know any
 * MTU and openssl falls back to its minimum of 256 bytes, which are 6 and
 * more datagrams for a flight with a certificate. 1200 bytes fit into the
 * minimum MTU of IPv6. */
#define DTLS_MTU 1200

#define RTP_HEADER_MIN 12

/* Rollover counters ahead of the own one a frame which fails the SRTP check
 * is checked with (@see srtp_lost_rollover): some hours without any frame
 * received at 50 frames per second. */
#define SRTP_ROLLOVER_AHEAD_MAX 64

/* One frame is checked per interval at most: anybody is able to send frames
 * which fail. */
#define SRTP_ROLLOVER_CHECK_USEC (100ULL * 1000)

/*----------------------------------------------------------------------------*/

/* What a session uses of its base and of the loops of the base. A table,
 * so the tests run sessions without an ov_interconnect, which opens the
 * sockets of all of its interfaces and starts mixer processes. */
typedef struct ov_interconnect_session_base_ops {

    int (*media_socket)(const ov_interconnect *base);
    bool (*is_encrypted)(const ov_interconnect *base);

    const ov_interconnect_loop *(*get_loop)(const ov_interconnect *base,
                                            const char *name);

    /* The loop as it is used by the session: the SSRC of its frames within
     * the multicast group and the mixer it is sent the frames of
     * (@see ov_interconnect_i_loop_get_lane) */
    ov_interconnect_loop *(*get_lane)(ov_interconnect *base,
                                      const ov_interconnect_session *session,
                                      const char *name, bool create);

    void (*release_lanes)(ov_interconnect *base,
                          const ov_interconnect_session *session);

    bool (*srtp_ready)(ov_interconnect *base, ov_interconnect_session *session);

    bool (*reset_session)(ov_interconnect *base, const char *id, int socket);

    uint32_t (*loop_ssrc)(const ov_interconnect_loop *loop);
    const char *(*loop_name)(const ov_interconnect_loop *loop);
    bool (*loop_has_mixer)(const ov_interconnect_loop *loop);
    bool (*loop_assign_mixer)(ov_interconnect_loop *loop);

    bool (*loop_send)(ov_interconnect_loop *loop, const uint8_t *buffer,
                      size_t size);

} ov_interconnect_session_base_ops;

extern ov_interconnect_session_base_ops ov_interconnect_session_i_base;

/*----------------------------------------------------------------------------*/

struct ov_interconnect_session {

    ov_interconnect_session_config config;

    struct {
        char host[OV_HOST_NAME_MAX];
        uint16_t port;
        struct sockaddr_storage sa;
        socklen_t len;
        bool valid;
    } media_dest;

    ov_id id;

    bool loops_added;

    ov_dict *ssrcs; // remote ssrc -> name of the loop
    ov_dict *loops; // name of the loop -> remote ssrc

    /* Remote SSRCs replaced since the SRTP keys were set: a new stream of
     * one would accept its frames recorded before (new replay window). */
    ov_dict *retired; // remote ssrc -> (void *)1

    struct ov_interconnect_association {

        ov_dtls_type type;
        ov_dtls *dtls;

        // true once the handshake is done AND the peer is verified
        bool handshaked;

        /* True while a passive DTLS 1.3 handshake is awaiting its first
         * peer response after HelloRetryRequest (not yet return-routed). */
        bool passive_dtls13_unverified;

        /* Complete handshake messages of the peer the passive side
         * accepted. The second one answers the HelloRetryRequest: its
         * cookie was sent to the address of the peer. */
        size_t passive_messages;

        /* The handshake is given up by then, 0 if there is none */
        uint64_t deadline_usec;

        SSL *ssl;
        SSL_CTX *ctx; // context of the active side

        // owned by ssl
        BIO *read;
        BIO *write;

    } dtls;

    /* The association in use while the peer does another handshake, as it was
     * started again: its keys are valid until the new one is verified
     * (RFC 6347 4.2.8). No SSL: there is none. */
    struct ov_interconnect_association former;

    struct {

        char fingerprint[OV_DTLS_FINGERPRINT_MAX];

    } remote;

    struct {

        bool ready;
        char *profile;

        uint32_t key_len;
        uint32_t salt_len;

        struct {

            uint8_t key[OV_DTLS_KEY_MAX];
            uint8_t salt[OV_DTLS_SALT_MAX];

        } server;

        struct {

            uint8_t key[OV_DTLS_KEY_MAX];
            uint8_t salt[OV_DTLS_SALT_MAX];

        } client;

        // streams received, i.e. of the SSRCs of the remote
        struct {

            srtp_t session;
            srtp_policy_t policy;
            uint8_t key[OV_DTLS_KEY_MAX];

        } in;

        // streams sent, i.e. of the SSRCs of the local loops
        struct {

            srtp_t session;
            srtp_policy_t policy;
            uint8_t key[OV_DTLS_KEY_MAX];

        } out;

        // when a frame was checked by srtp_lost_rollover, 0 if none was
        uint64_t rollover_check_usec;

    } srtp;

    struct {

        uint32_t handshake;
        uint32_t keepalive;

    } timer;

    struct {

        uint64_t open;

        /* The transaction ids of the last KEEPALIVE_OPEN_MAX requests
         * (tx_ids of them, the next one at tx_next): an answer to any of
         * them counts. With the last one only, a peer whose answers take
         * longer than the interval of the requests never matched. */
        uint8_t transaction_id[KEEPALIVE_OPEN_MAX][12];
        size_t tx_ids;
        size_t tx_next;

        /* Keepalives every KEEPALIVE_PROBE_USEC until one is answered */
        bool probing;
        /* When the last probe was answered, 0 if none was */
        uint64_t probe_answered_usec;

    } keepalive;

    /* The messages of refused claims of the media address
     * (ov_interconnect_session_i_claim_log_due) */
    struct {

        uint64_t last_usec;
        uint64_t suppressed;
        bool logged;

    } claims;

    /* The messages of new handshakes while an association is in use: anybody
     * who sends with the address of the peer starts one with each datagram */
    uint64_t handshake_logged_usec;
};

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_interconnect_session_core.c                  */
/*----------------------------------------------------------------------------*/

void ov_interconnect_session_i_srtp_reset(ov_interconnect_session *self);
void ov_interconnect_session_i_dtls_reset(ov_interconnect_session *self);

/* Starts the DTLS handshake of the active side if it failed, and there was no
 * timer to start it again */
void ov_interconnect_session_i_handshake_check(ov_interconnect_session *self);

/* The former association is replaced by the one of dtls */
void ov_interconnect_session_i_dtls_drop_former(ov_interconnect_session *self);

/* A handshake failed: back to the former association, or reset without one */
void ov_interconnect_session_i_dtls_abandon(ov_interconnect_session *self);

/* True once the handshake with the media address is done and the peer is
 * verified: the media address is in use by this session. */
bool ov_interconnect_session_i_handshaked(const ov_interconnect_session *self);

/* Some other peer claims the media address of the session: a keepalive is
 * sent now, and the next ones every KEEPALIVE_PROBE_USEC until one is
 * answered. A session whose peer is gone (its connection dropped without a
 * close) is reset within seconds instead of KEEPALIVE_OPEN_MAX keepalive
 * intervals (about 150 s by default) - and the address is free again.
 * Nothing changes for a session which is probed already, or whose last
 * probe was answered less than KEEPALIVE_PROBE_HOLDOFF_USEC ago. */
bool ov_interconnect_session_i_probe(ov_interconnect_session *self);

/* true: log the refused claim of the media address of the session made at
 * now_usec, *suppressed is the number of claims refused without message
 * since the last one. */
bool ov_interconnect_session_i_claim_log_due(ov_interconnect_session *self,
                                             uint64_t now_usec,
                                             uint64_t *suppressed);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_interconnect_session_srtp.c                  */
/*----------------------------------------------------------------------------*/

int ov_interconnect_session_i_verify_peer(int preverify_ok,
                                          X509_STORE_CTX *ctx);
bool ov_interconnect_session_i_check_peer(ov_interconnect_session *self);
bool ov_interconnect_session_i_srtp_has_stream(srtp_t srtp_session,
                                               uint32_t ssrc);
bool ov_interconnect_session_i_srtp_add_loop_streams(
    ov_interconnect_session *self, const char *name, uint32_t remote_ssrc);
bool ov_interconnect_session_i_prepare_streams(
    ov_interconnect_session *session);
const char *ov_interconnect_session_i_get_srtp_keys(
    ov_interconnect_session *self, uint32_t *key_len, uint32_t *salt_len,
    uint8_t *server_key, uint8_t *server_salt, uint8_t *client_key,
    uint8_t *client_salt);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_interconnect_session_internal_h */
