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
        @file           ov_ice_stream.h
        @author         Markus Töpfer

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_stream_h
#define ov_ice_stream_h

/** Forward declaration of an ICE media stream. */
typedef struct ov_ice_stream ov_ice_stream;

#include "ov_ice_base.h"
#include "ov_ice_candidate.h"
#include "ov_ice_session.h"
#include "ov_ice_state.h"

#include <ov_base/ov_id.h>
#include <ov_base/ov_node.h>
#include <ov_sdp/ov_sdp.h>

#include <srtp2/srtp.h>

/** ICE media stream holding candidates, pairs, bases, and DTLS/SRTP state. */
struct ov_ice_stream {

    ov_node node; /**< Intrusive list node for linking streams in a session. */
    ov_id uuid;   /**< Unique stream identifier (used as local ICE ufrag). */

    ov_ice_dtls_type type; /**< DTLS handshake role (active or passive). */
    ov_ice_state state;    /**< Overall ICE stream state. */

    ov_ice_state stun; /**< STUN connectivity check state. */
    ov_ice_state dtls; /**< DTLS handshake state. */
    ov_ice_state srtp; /**< SRTP key/session readiness state. */

    int index; /**< Zero-based media description index in the SDP. */

    ov_ice_session *session; /**< Owning ICE session. */

    struct {

        uint32_t ssrc; /**< Local RTP SSRC for outgoing media. */
        bool gathered; /**< True once local candidate gathering has completed. */
        bool ended;    /**< True once the end of the candidates was told. */

        char pass[OV_ICE_STUN_PASS_MAX]; /**< Local ICE password (ice-pwd). */

        srtp_policy_t policy;             /**< Inbound libsrtp2 policy. */
        uint8_t key[OV_ICE_SRTP_KEY_MAX]; /**< Inbound SRTP master key and salt. */

    } local; /**< Local parameters, SRTP keys of what the peer sends. */

    struct {

        uint32_t ssrc; /**< Remote RTP SSRC announced in SDP (0 if unspecified). */
        bool gathered; /**< True once remote end-of-candidates was received. */

        /** ssrc 0 (not announced): the SSRC of the first SRTP packet which
         * was authenticated, others are dropped from then on */
        uint32_t ssrc_seen;
        /** ssrc_seen is set */
        bool ssrc_is_seen;
        /** keys of local.policy for any SSRC, to find ssrc_seen with
         * (ov_ice_srtp_probe), NULL if not in use */
        srtp_t ssrc_probe;

        char user[OV_ICE_STUN_USER_MAX]; /**< Remote ICE username fragment (ice-ufrag). */
        char pass[OV_ICE_STUN_PASS_MAX]; /**< Remote ICE password (ice-pwd). */

        char fingerprint[OV_ICE_DTLS_FINGERPRINT_MAX]; /**< Expected remote DTLS certificate fingerprint. */

        srtp_policy_t policy;             /**< Outbound libsrtp2 policy. */
        uint8_t key[OV_ICE_SRTP_KEY_MAX]; /**< Outbound SRTP master key and salt. */

    } remote; /**< Remote parameters, SRTP keys of what is sent to it. */

    struct {

        uint32_t nominate; /**< Timer ID for stream pair nomination. */

    } timer; /**< Event loop timer IDs owned by this stream. */

    struct {

        uint32_t timer; /**< Timer ID of the current attempt, or of the time until the next one. */
        uint32_t tick;  /**< Ticks of the current attempt. */
        bool hold;      /**< The timer ends the time between two attempts. */
        uint64_t nominations; /**< Counts the nominations of a controlling peer. */

    } follow; /**< Following the peer to another address, see ov_ice_stream_follow_peer. */

    ov_list *valid;   /**< Valid candidate pair list (RFC 8445). */
    ov_list *trigger; /**< Triggered check queue (RFC 8445). */

    ov_ice_pair *pairs;    /**< Linked list of all candidate pairs for this stream. */
    ov_ice_pair *selected; /**< Currently selected candidate pair for media transport. */

    struct {

        ov_ice_candidate *local;  /**< Linked list of gathered local candidates. */
        ov_ice_candidate *remote; /**< Linked list of received remote candidates. */

    } candidates; /**< Local and remote candidate lists. */

    ov_ice_base *bases; /**< Linked list of local base sockets for this stream. */

    /** Rate limit for peer-reflexive candidate creation per second. */
    struct {
        uint64_t second; /**< Timestamp (seconds) of the current PRFLX window. */
        uint32_t count;  /**< Number of PRFLX pairs created in this second. */
    } prflx;
};

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Allocate and initialize a new ov_ice_stream for session at SDP index. */
ov_ice_stream *ov_ice_stream_create(ov_ice_session *session, int index);
/** Cast a generic pointer to ov_ice_stream after verifying magic bytes. */
ov_ice_stream *ov_ice_stream_cast(const void *data);
/** Free an ov_ice_stream and all its bases, candidates, and pairs. */
void *ov_ice_stream_free(void *self);

/**
 *  The address of the peer may change while media runs (another network, a
 *  new port of its NAT). A completed stream runs no checks any more: it gets
 *  to know with an authenticated Binding request of the peer at another pair
 *  than the selected one. The pair is checked then, and
 *
 *  - controlled: selected once it answered, if the peer nominated it.
 *  - controlling: nominated and selected if it answers and the pair selected
 *    does not any more. With the pair selected still alive nothing changes:
 *    a Binding request is not protected against being sent again from
 *    another address, and a peer sends them from all of its addresses.
 *
 *  Does nothing for a stream which is not completed.
 *
 *  @param stream       completed stream
 *  @param pair         pair of the stream the request came in at
 *  @param nominated    the request had USE-CANDIDATE
 */
void ov_ice_stream_follow_peer(ov_ice_stream *stream, ov_ice_pair *pair,
                               bool nominated);
/** Note that the peer (controlling) nominated pair, a pair of stream. */
void ov_ice_stream_nominated_by_peer(ov_ice_stream *stream, ov_ice_pair *pair);

/** Extract or populate the SDP connection information for stream. */
ov_sdp_connection ov_ice_stream_get_connection(ov_ice_stream *stream,
                                               ov_sdp_description *desc);

/** Add a remote candidate to stream and form candidate pairs. With the
 *  maximum of remote candidates reached, ov_ice_stream_drop_unanswered_candidate
 *  makes room. */
bool ov_ice_stream_candidate(ov_ice_stream *stream, const ov_ice_candidate *c);

/**
 *  Drop the oldest peer reflexive remote candidate (made for a Binding
 *  request) none of whose pairs was answered, is selected, or has a DTLS
 *  association which shows the peer (active, done, or our cookie was
 *  returned to it) - with its pairs. Makes room in a stream which has its
 *  maximum of remote candidates or pairs: a captured Binding request, sent
 *  again from other addresses, filled it for good. A returned cookie alone
 *  protects the oldest 2 candidates of a host and 4 of the stream only:
 *  whoever receives at many ports of its host returns it at each. A completed
 *  stream without such a candidate drops one the peer left: not selected, no
 *  association, and without request for the longest time.
 *
 *  @returns true if a candidate was dropped
 */
bool ov_ice_stream_drop_unanswered_candidate(ov_ice_stream *stream);
/** Mark remote candidate gathering as finished for stream. */
bool ov_ice_stream_end_of_candidates(ov_ice_stream *stream);
/** Return the local RTP SSRC of stream. */
uint32_t ov_ice_stream_get_stream_ssrc(ov_ice_stream *stream);
/** Encrypt with SRTP and send an RTP/RTCP buffer over stream's selected pair. */
ssize_t ov_ice_stream_send_stream(ov_ice_stream *stream, const uint8_t *buffer,
                                  size_t size);

/** Configure stream for the active (DTLS client) role with expected remote fingerprint. */
bool ov_ice_stream_set_active(ov_ice_stream *stream, const char *fingerprint);
/** Configure stream for the passive (DTLS server) role. */
bool ov_ice_stream_set_passive(ov_ice_stream *stream);

/**
 *  Use `pair` for the media of the stream: the result of ICE. The DTLS
 *  association of the stream is moved to the pair, or started, if the stream
 *  is the DTLS client.
 */
bool ov_ice_stream_select_pair(ov_ice_stream *stream, ov_ice_pair *pair);

/** Order candidate pairs of stream by descending priority. */
bool ov_ice_stream_order(ov_ice_stream *stream);
/** Prune redundant candidate pairs in stream per RFC 8445. */
bool ov_ice_stream_prune(ov_ice_stream *stream);

/** Handle SRTP readiness on the selected candidate pair of stream. */
bool ov_ice_stream_cb_selected_srtp_ready(ov_ice_stream *stream);

/** Process a newly gathered remote candidate and update candidate pairs. */
bool ov_ice_stream_process_remote_gathered(ov_ice_stream *stream,
                                           ov_ice_candidate *candidate);

/** Trickle newly gathered local candidates of stream to the application callback. */
bool ov_ice_stream_trickle_candidates(ov_ice_stream *stream);

/** Re-evaluate stream ICE/DTLS/SRTP states and advance nomination if ready. */
bool ov_ice_stream_update(ov_ice_stream *stream);

/** Sort candidate pairs of stream by priority. */
bool ov_ice_stream_sort_priority(ov_ice_stream *stream);

/** Recalculate priorities of all candidate pairs in stream (e.g. after role change). */
bool ov_ice_stream_recalculate_priorities(ov_ice_stream *stream);

/** Stop candidate gathering and mark local gathering complete for stream. */
bool ov_ice_stream_gathering_stop(ov_ice_stream *stream);

/**
 * Populate libsrtp2 RTP and RTCP crypto policies for a DTLS-SRTP protection
 * profile name (RFC 5764 §4.1.2 / RFC 7714 §14.2).
 *
 * @param profile  Negotiated DTLS-SRTP profile string.
 * @param rtp      Output RTP crypto policy.
 * @param rtcp     Output RTCP crypto policy.
 * @returns true on a supported profile, false otherwise.
 */
bool ov_ice_srtp_policy_from_profile(const char *profile,
                                     srtp_crypto_policy_t *rtp,
                                     srtp_crypto_policy_t *rtcp);

/**
 * true if both policies are for the same SSRC, with the same crypto policies
 * and the same master key: a libsrtp stream of `a` is the one of `b`, with
 * its rollover counter and replay window. Both keys are to hold
 * rtp.cipher_key_len bytes (key and salt).
 */
bool ov_ice_srtp_policy_is_same(const srtp_policy_t *a, const srtp_policy_t *b);

/**
 * The SRTP policies of a DTLS association (RFC 5764 4.2): `in` for what the
 * peer sends, `out` for what is sent to the peer. Both get the crypto
 * policies of `profile` (see ov_ice_srtp_policy_from_profile), and their
 * master key followed by the master salt in `in_key` and `out_key`, which
 * they point to. `active`: we are the DTLS client, the peer sends with the
 * keys of the server. The SSRCs are left to the caller.
 *
 * @param profile     name of the SRTP profile negotiated
 * @param active      true if we are the DTLS client
 * @param key_len     length of client_key and server_key
 * @param salt_len    length of client_salt and server_salt
 * @param client_key  master key of the DTLS client
 * @param client_salt master salt of the DTLS client
 * @param server_key  master key of the DTLS server
 * @param server_salt master salt of the DTLS server
 * @param in          policy to set for what the peer sends
 * @param in_key      buffer for the key of in, to be kept as long as in
 * @param out         policy to set for what is sent to the peer
 * @param out_key     buffer for the key of out, to be kept as long as out
 * @param key_size    size of in_key and out_key, at least key_len + salt_len
 * @returns false for a profile not supported, or keys which do not fit;
 * nothing of the keys is left in in_key and out_key then.
 */
bool ov_ice_srtp_policies_from_dtls(
    const char *profile, bool active, uint32_t key_len, uint32_t salt_len,
    const uint8_t *client_key, const uint8_t *client_salt,
    const uint8_t *server_key, const uint8_t *server_salt, srtp_policy_t *in,
    uint8_t *in_key, srtp_policy_t *out, uint8_t *out_key, size_t key_size);

/**
 * true if an SRTP packet is authenticated with the keys of `policy`,
 * whatever its SSRC: for the first packet of a peer which did not announce
 * its SSRC. The packet is not changed.
 *
 * `*probe` is an SRTP session made with the keys at the first call (the
 * only key derivation), and used by the calls after it: a packet which
 * fails costs one check of its authentication tag, and nothing is added to
 * or removed from libsrtp for it. To be freed with ov_ice_srtp_probe_free
 * once the SSRC is known, when the keys change, and at the end.
 *
 * @param probe   SRTP session of the probe, *probe NULL at first
 * @param policy  inbound policy with the keys, its SSRC is not used
 * @param buffer  SRTP packet
 * @param size    size of the packet, at most OV_UDP_PAYLOAD_OCTETS
 * @returns false for a packet not authenticated, or without probe
 */
bool ov_ice_srtp_probe(srtp_t *probe, const srtp_policy_t *policy,
                       const uint8_t *buffer, size_t size);

/** Frees the SRTP session of ov_ice_srtp_probe, *probe is NULL after it. */
void ov_ice_srtp_probe_free(srtp_t *probe);

/**
 * Unprotects the first SRTP packet of a peer which did not announce its
 * SSRC, and gives the keys of `policy` to its SSRC within `session`: the
 * packet is probed (ov_ice_srtp_probe), the keys are added for its SSRC,
 * and it is unprotected in place. A packet which fails leaves nothing
 * within libsrtp. One which is unprotected leaves the keys for its SSRC,
 * and the probe is freed.
 *
 * The caller checks before that the SSRC is not in use within `session`
 * (libsrtp keeps one set of keys for an SSRC), and records the SSRC
 * learned after it: ov_ice in remote.ssrc_seen, ov_ice_proxy in
 * remote.ssrc_seen and local.policy (see their READMEs).
 *
 * @param session SRTP session the keys of the peer are added to
 * @param probe   SRTP session of the probe, see ov_ice_srtp_probe
 * @param policy  inbound policy with the keys, its SSRC is not used
 * @param buffer  SRTP packet, unprotected in place
 * @param size    size of the packet, the size of the RTP packet after it
 * @returns true if the packet is unprotected
 */
bool ov_ice_srtp_learn(srtp_t session, srtp_t *probe,
                       const srtp_policy_t *policy, uint8_t *buffer, int *size);

#endif /* ov_ice_stream_h */
