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
        @file           ov_ice_pair.h
        @author         Markus Töpfer

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_pair_h
#define ov_ice_pair_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Forward declaration of an ICE candidate pair. */
typedef struct ov_ice_pair ov_ice_pair;

#include "ov_ice_candidate.h"
#include "ov_ice_definitions.h"
#include "ov_ice_state.h"

#include <ov_base/ov_node.h>

/** Active DTLS handshakes started at one pair, see
 * ov_ice_pair_handshake_active */
#define OV_ICE_PAIR_HANDSHAKE_ACTIVE_MAX 5
/** Passive DTLS 1.3 handshakes started at one pair, see
 * ov_ice_pair_handshake_passive */
#define OV_ICE_PAIR_HANDSHAKE_PASSIVE_MAX 5
/** Time in which at most OV_ICE_PAIR_HANDSHAKE_PASSIVE_MAX passive
 * handshakes are started, see ov_ice_pair_handshake_passive */
#define OV_ICE_PAIR_HANDSHAKE_PASSIVE_WINDOW_USEC 30000000

/**
 * ICE candidate pair combining a local and remote candidate with DTLS/SRTP state.
 *
 * Allocated by the library only: members are appended in later versions,
 * sizeof is no contract. Internal fields reference distribution OpenSSL
 * handles; external modules MUST use the opaque ov_ice API rather than
 * accessing struct members directly.
 */
struct ov_ice_pair {

    ov_node node; /**< Intrusive list node for linking pairs in a stream. */

    ov_ice_pair_state state; /**< Current connectivity check state of the pair. */
    ov_ice_stream *stream;   /**< Owning ICE stream. */

    /** of the connectivity check (Binding) of the pair */
    uint8_t transaction_id[13];

    /** of the TURN CreatePermission of a relayed pair, of its own: one
     * request must not cancel the other one waiting for its answer */
    uint8_t permission_transaction_id[13];

    /** Consecutive 438 (stale nonce) retries for CreatePermission. Of the pair:
     * the requests of all pairs of a candidate get a 438 at once, and with a
     * common count the ones behind the second failed. */
    uint8_t permission_attempts;

    uint64_t priority; /**< Pair priority calculated per RFC 8445. */

    bool nominated; /**< Whether this pair has been nominated for media. */

    const ov_ice_candidate *local;  /**< Local candidate of this pair. */
    const ov_ice_candidate *remote; /**< Remote candidate of this pair. */

    uint16_t success_count;  /**< Number of successful connectivity checks. */
    uint16_t progress_count; /**< Number of checks sent since the last answer. */
    uint64_t last_check_usec; /**< Time the last check was sent. */

    struct {

        uint32_t asked;  /**< Tick of the last request of the peer, 0 if none. */
        uint32_t checks; /**< Checks sent. */
        uint32_t last;   /**< Tick of the last check. */
        bool answered;   /**< A check was answered. */
        uint64_t nomination; /**< Order of the nominations of a controlling peer. */

    } follow; /**< Current attempt to follow the peer, see ov_ice_stream_follow_peer. */

    struct {

        /** Passive: the handshake of the association started, it takes
         * what the address of the pair sends (it is not done, see
         * verified). DTLS 1.2: set with the ClientHello which returned our
         * cookie (DTLSv1_listen). DTLS 1.3: set with the first ClientHello
         * OpenSSL took, with or without cookie (a HelloRetryRequest is
         * answered by the same association). */
        bool handshaked;

        /** Handshake done, and the certificate of the peer has the
         * fingerprint of its SDP. */
        bool verified;

        ov_ice_dtls_type type; /**< DTLS role (active client or passive server). */

        SSL *ssl;     /**< OpenSSL DTLS connection handle. */
        SSL_CTX *ctx; /**< OpenSSL DTLS context used by ssl. */

        BIO *read;  /**< Memory BIO for incoming DTLS packets. */
        BIO *write; /**< Memory BIO for outgoing DTLS packets. */

        uint64_t handshake_deadline_usec; /**< Deadline after which an incomplete passive DTLS handshake resets. UINT64_MAX: the handshake is done, and waits for the SDP answer as long as the session does. */

    } dtls; /**< DTLS handshake and transport state for this pair. */

    struct {

        bool ready;                  /**< Whether SRTP keys have been derived and are ready. */
        bool selected_callback_done; /**< Whether the stream SRTP-ready callback has been invoked. */
        char *profile;               /**< Negotiated DTLS-SRTP protection profile name. */

        uint32_t key_len;  /**< Length of each SRTP master key in bytes. */
        uint32_t salt_len; /**< Length of each SRTP master salt in bytes. */

        struct {

            uint8_t key[OV_ICE_SRTP_KEY_MAX];   /**< Server write SRTP master key. */
            uint8_t salt[OV_ICE_SRTP_SALT_MAX]; /**< Server write SRTP master salt. */

        } server; /**< Server-side SRTP keying material. */

        struct {

            uint8_t key[OV_ICE_SRTP_KEY_MAX];   /**< Client write SRTP master key. */
            uint8_t salt[OV_ICE_SRTP_SALT_MAX]; /**< Client write SRTP master salt. */

        } client; /**< Client-side SRTP keying material. */

    } srtp; /**< Derived SRTP keying material and profile state. */

    struct {

        uint32_t permission_renew; /**< Timer ID for renewing TURN peer permissions. */
        uint32_t handshake;        /**< Timer ID for DTLS handshake retransmission. */
        uint32_t keepalive;        /**< Timer ID for STUN keepalive indications. */

    } timer; /**< Event loop timer IDs owned by this pair. */

    /* Last in the struct: whoever was built with the struct before still
     * finds the members above where they were. */
    struct {

        uint32_t timer;     /**< Timer ID of the next consent check. */
        uint64_t last_usec; /**< Last answer of the peer to a check of the pair,
                               or the start of the checks. */

    } consent; /**< Consent freshness of the selected pair (RFC 7675). */

    uint32_t handshake_attempts; /**< Active DTLS handshakes started at the
                                    pair, see ov_ice_pair_handshake_active. */
    uint32_t passive_handshake_attempts; /**< Passive DTLS 1.3 handshakes
                                            at the pair whose peer returned
                                            our cookie, since
                                            passive_handshake_window. */
    bool passive_handshake_uncounted; /**< The association of the pair is a
                                         passive DTLS 1.3 one not counted in
                                         passive_handshake_attempts so far:
                                         it is once the cookie is returned. */
    uint64_t passive_handshake_window; /**< Start of the window counted in
                                          passive_handshake_attempts. */

    struct {

        uint16_t errors; /**< Checks in a row which could not be sent. */
        uint64_t not_before_usec; /**< The next one, if it is not triggered. */

    } send; /**< Checks which cannot be sent, see ov_ice_pair_send_stun_binding_request. */
};

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new candidate pair from local and remote candidates for stream. */
ov_ice_pair *ov_ice_pair_create(ov_ice_stream *stream,
                                const ov_ice_candidate *local,
                                const ov_ice_candidate *remote);
/** Cast a generic pointer to ov_ice_pair after verifying magic bytes. */
ov_ice_pair *ov_ice_pair_cast(const void *data);
/** Free an ov_ice_pair and release its DTLS state and timers. */
void *ov_ice_pair_free(void *self);

/** Send a packet over the candidate pair (directly or via TURN Send indication). */
ssize_t ov_ice_pair_send(ov_ice_pair *self, const uint8_t *buffer, size_t size);

/** Convert an ov_ice_pair_state value to its string representation. */
const char *ov_ice_pair_state_to_string(ov_ice_pair_state state);

/** Process an incoming DTLS packet as a passive (server) handshake peer. */
bool ov_ice_pair_handshake_passive(ov_ice_pair *pair, const uint8_t *buffer,
                                   size_t size);

/**
 *  Initiate an active (client) DTLS handshake over the candidate pair.
 *
 *  A handshake which fails before the stream has one done (an alert, no
 *  answer, a certificate other than the one of the SDP) is started again
 *  after a second, as long as the pair is the selected one of its stream,
 *  up to OV_ICE_PAIR_HANDSHAKE_ACTIVE_MAX handshakes at the pair.
 */
bool ov_ice_pair_handshake_active(ov_ice_pair *pair);

/** The fingerprint of the peer is known from now on: a handshake the peer
 * completed before is verified, by the event loop. */
void ov_ice_pair_fingerprint_known(ov_ice_pair *pair);

/** Feed an incoming DTLS packet into the pair's active OpenSSL DTLS session. */
bool ov_ice_pair_dtls_io(ov_ice_pair *pair, const uint8_t *buffer, size_t size);

/**
 *  Move the DTLS association (and the SRTP keys) of `from` to `pair`:
 *  a stream uses the association of its selected pair. Whatever `pair` had
 *  is dropped. The caller decides whether the association is one to move
 *  (see ov_ice_stream_select_pair).
 */
bool ov_ice_pair_adopt_dtls(ov_ice_pair *pair, ov_ice_pair *from);

/**
 * true if the pair holds a DTLS association as server whose handshake is not
 * done (or done, but not verified with the fingerprint of the SDP).
 */
bool ov_ice_pair_dtls_is_unfinished(const ov_ice_pair *pair);

/**
 * true if the datagram starts with a ClientHello of the handshake the DTLS
 * association of the pair was started with: the first fragment of a
 * ClientHello with the client random of the association. A client keeps its
 * random for all ClientHellos of one handshake. A ClientHello which returns
 * a cookie (DTLS 1.2) is one of the association only if the cookie is one of
 * the address of the pair: the random is read by whoever reads along.
 */
bool ov_ice_pair_dtls_has_client_hello(const ov_ice_pair *pair,
                                       const uint8_t *buffer, size_t size);

/**
 * true if the datagram starts with a ClientHello which starts a handshake of
 * the address of the pair itself: the first ClientHello of a handshake
 * (message_seq 0), or one which returns a cookie the address of the pair was
 * sent (DTLS 1.2). Such a ClientHello is never one of the handshake of
 * another address, whatever its random is: the random of the peer is read by
 * whoever reads along, and sent in a ClientHello of its own.
 */
bool ov_ice_pair_dtls_hello_is_own(const ov_ice_pair *pair,
                                   const uint8_t *buffer, size_t size);

/**
 *  true if `cert` has the fingerprint the peer announced within its SDP
 *  for the stream of the pair.
 */
bool ov_ice_pair_certificate_matches(const ov_ice_pair *pair, X509 *cert);

/**
 *  Send STUN Binding Indications over the pair as long as it is the
 *  selected pair of its stream (RFC 8445 11).
 *
 *  Checks the consent of the peer as well (RFC 7675): a Binding request
 *  every 4 to 6 seconds. Without an answer to any check of the pair for 30
 *  seconds the session fails: its state callback is called with
 *  OV_ICE_FAILED, and it is dropped.
 */
bool ov_ice_pair_keepalive_start(ov_ice_pair *pair);

/** Send a TURN CreatePermission request for the remote candidate of pair. */
bool ov_ice_pair_create_turn_permission(ov_ice_pair *pair);

/**
 *  The TURN server confirmed the permission of a pair over a relayed
 *  candidate: it is renewed after 4 minutes. A permission request without
 *  this is sent again after 10 seconds.
 */
bool ov_ice_pair_turn_permission_confirmed(ov_ice_pair *pair);

/** Calculate and store the RFC 8445 pair priority based on session role. */
bool ov_ice_pair_calculate_priority(ov_ice_pair *pair, ov_ice_session *session);

/** Send a STUN Binding connectivity check request for pair. */
bool ov_ice_pair_send_stun_binding_request(ov_ice_pair *pair);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_pair_h */
