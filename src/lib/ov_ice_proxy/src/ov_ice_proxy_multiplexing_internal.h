/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)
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
*/
#ifndef ov_ice_proxy_multiplexing_internal_h
#define ov_ice_proxy_multiplexing_internal_h

#include "../include/ov_ice_proxy_multiplexing.h"

/* Slots of the per source limit of unauthenticated STUN responses */
#define OV_ICE_PROXY_STUN_UNAUTH_SOURCE_SLOTS 256

#include <inttypes.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <pthread.h>
#include <sys/socket.h>

#include <ov_base/ov_utils.h>

#include <openssl/conf.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>

#include <ov_base/ov_buffer.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_convert.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_id.h>
#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_node.h>
#include <ov_base/ov_random.h>
#include <ov_net/ov_socket.h>
#include <ov_base/ov_string.h>

#include <ov_ice/ov_stun_attributes_rfc5245.h> // RFC ICE
#include <ov_ice/ov_stun_attributes_rfc5389.h> // RFC STUN
#include <ov_ice/ov_stun_attributes_rfc8489.h>
#include <ov_ice/ov_stun_attributes_rfc8656.h>
#include <ov_ice/ov_stun_binding.h>
#include <ov_ice/ov_stun_frame.h>
#include <ov_ice/ov_stun_ice_auth.h>

#include <ov_ice/ov_ice_candidate.h>
#include <ov_ice/ov_ice_stream.h>
#include <ov_ice/ov_ice_string.h>

#include <ov_encryption/ov_hash.h>
#include <ov_encryption/ov_pqc.h>

#include <srtp2/srtp.h>

#define OV_ICE_UFRAG_MAX 256 // RFC 5245 SDP length
#define OV_ICE_PASS_MAX 256  // RFC 5245 SDP length

#define OV_ICE_UFRAG_MIN 4 // RFC 5245 SDP length
#define OV_ICE_PASS_MIN 22 // RFC 5245 SDP length

// Default DTLS keys and key length
#define OV_ICE_DTLS_FINGERPRINT_MAX 3 * OV_SHA512_SIZE + 10 // SPname/0 HEX

#define OV_ICE_SRTP_PROFILE_MAX 1024

#define OV_ICE_SRTP_KEY_MAX 48  // min 32 key + 14 salt
#define OV_ICE_SRTP_SALT_MAX 14 // 112 bit salt

#define OV_ICE_SSL_BUFFER_SIZE 16000 // max SSL buffer size

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

#define OV_ICE_PROXY_MAGIC_BYTES 0x1cef

/*----------------------------------------------------------------------------*/

#define OV_ICE_PROXY_DTLS_KEYS_QUANTITY_DEFAULT 10
#define OV_ICE_PROXY_DTLS_KEYS_LENGTH_DEFAULT 20
#define OV_ICE_PROXY_DTLS_KEYS_LIFETIME_DEFAULT 300000000
#define OV_ICE_PROXY_DTLS_RECONNECT_DEFAULT 50000 // 50ms
#define OV_ICE_PROXY_DTLS_CONNECTION_MAGIC_BYTE 0x12FA

#define OV_ICE_PROXY_TRANSACTIONS_LIFETIME_DEFAULT 300000000
#define OV_ICE_PROXY_CONNECTIVITY_PACE_USECS 50000
#define OV_ICE_PROXY_SESSION_TIMEOUT_USECS 60000000

#define OV_ICE_PROXY_SSL_ERROR_STRING_BUFFER_SIZE 200

#define IMPL_STUN_ATTR_FRAMES 50

/* Candidate pairs of one stream, candidates beyond are ignored */
#define OV_ICE_PROXY_PAIRS_MAX 32

/* A pair in progress is checked again after this time without answer
 * (RFC 8489 6.2.1 RTO), and fails after OV_ICE_PROXY_PAIR_TIMEOUT_USECS */
#define OV_ICE_PROXY_PAIR_RETRANSMIT_USECS 500000
#define OV_ICE_PROXY_PAIR_TIMEOUT_USECS 10000000

/* A pair we nominated which does not answer for this time is not nominated any
 * more: another one is, if there is one */
#define OV_ICE_PROXY_NOMINATION_TIMEOUT_USECS 3000000

/* Pairs made for Binding requests (peer reflexive) per stream and second:
 * as many for addresses of hosts the peer was seen at, as for all others */
#define OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND 8

/* Checks of one pair waiting for their answer. With one more the oldest is
 * dropped: the peer is able to trigger checks, not to pile them up. At the
 * pace of the checks these are some seconds of round trip time. */
#define OV_ICE_PROXY_PAIR_TRANSACTIONS_MAX 100

/* A timer which could not be set is not tried again with each check */
#define OV_ICE_PROXY_TIMER_RETRY_USECS (100 * 1000)

/* A completed stream follows the peer to another address, see
 * stream_follow_peer (ov_ice_proxy_mux_stun.c). Times are in ticks. */
#define OV_ICE_PROXY_FOLLOW_TICK_USECS 250000
/* without answer of the pair selected for this long, the stream moves */
#define OV_ICE_PROXY_FOLLOW_DEAD_TICKS 8
/* without any pair selected by then, it is given up until the next request */
#define OV_ICE_PROXY_FOLLOW_MAX_TICKS 40
/* time between two attempts, if this side is the controlling one */
#define OV_ICE_PROXY_FOLLOW_HOLD_TICKS 8
/* pairs checked per tick, besides the one selected */
#define OV_ICE_PROXY_FOLLOW_PAIRS 4

/* A DTLS handshake which is not done within this time is dropped, with the
 * association of its pair only */
#define OV_ICE_PROXY_DTLS_HANDSHAKE_USECS 15000000ULL

/* Maximum passive DTLS 1.3 handshakes started at one pair (bounds stateful
 * PQC handshakes that bypass DTLSv1_listen cookie exchange). */
#define OV_ICE_PROXY_DTLS_PASSIVE_ATTEMPTS_MAX 5
/* Time in which at most OV_ICE_PROXY_DTLS_PASSIVE_ATTEMPTS_MAX are made */
#define OV_ICE_PROXY_DTLS_PASSIVE_WINDOW_USEC 30000000

/* A consent check of the selected pair every 4 to 6 seconds, consent is lost
 * without answer for 30 seconds (RFC 7675 5.1), see stream_consent_start */
#define OV_ICE_PROXY_CONSENT_INTERVAL_MIN_USECS 4000000
#define OV_ICE_PROXY_CONSENT_INTERVAL_MAX_USECS 6000000
#define OV_ICE_PROXY_CONSENT_TIMEOUT_USECS 30000000

/* The attribute of the SDP, RFC 8840 */
#define OV_ICE_PROXY_SDP_END_OF_CANDIDATES "end-of-candidates"

/*----------------------------------------------------------------------------*/

typedef struct ov_ice_proxy {

    ov_ice_proxy_generic public;

    ov_socket_data local;
    ov_ice_candidate candidate;

    int socket;

    struct {

        ov_ice_proxy_generic_dtls_cookie_store *cookies;
        SSL_CTX *ctx;
        char fingerprint[ov_ice_proxy_generic_dtls_FINGERPRINT_MAX];
        uint64_t expiry_logged_usec; // ov_dtls_ctx_log_expiry_daily

    } dtls;

    struct {

        uint32_t dtls_key_renew;
        uint32_t transactions_invalidate;

        /* since when transactions_invalidate could not be set (0: it is) */
        uint64_t transactions_lost_usec;

        /* since when a timer of some session (consent checks, report of its
         * state) could not be set, see sessions_timers_retry */
        uint64_t sessions_lost_usec;

    } timer;

    ov_dict *sessions;
    ov_dict *streams;
    ov_dict *remote;
    ov_dict *transactions;

    // a user of dtls_filter_methods
    bool dtls_filter;

    /* Times of the consent checks, the defaults OV_ICE_PROXY_CONSENT_*
     * (tests shorten them) */
    struct {

        uint64_t interval_min_usecs;
        uint64_t interval_max_usecs;
        uint64_t timeout_usecs;

    } consent;

    /* Token bucket bounding unauthenticated UDP STUN responses (anti-reflection) */
    struct {
        uint64_t last_refill_usec;
        uint32_t tokens;
    } stun_unauth;

    /* The same for each source address, in slots by a hash with a secret
     * seed: one sender does not use up the bucket of all */
    struct {

        uint64_t seed; // 0: not set yet

        struct {
            uint64_t last_refill_usec;
            uint32_t tokens;
        } slot[OV_ICE_PROXY_STUN_UNAUTH_SOURCE_SLOTS];

    } stun_unauth_source;

} ov_ice_proxy;

/*----------------------------------------------------------------------------*/

typedef struct Pair Pair;
typedef struct Stream Stream;
typedef struct Session Session;
typedef struct Transaction Transaction;

/*----------------------------------------------------------------------------*/

struct Pair {

    ov_node node;
    Stream *stream;

    ov_ice_pair_state state;
    char transaction_id[13];

    bool nominated;
    uint64_t priority;

    struct {

        ov_ice_proxy_generic_dtls_type type;
        bool handshaked;

        SSL *ssl;
        SSL_CTX *ctx;

        BIO *read;
        BIO *write;

        uint32_t timer;
        uint64_t handshake_deadline_usec;

        // done, the answer is not there yet: the deadline is the one of that
        bool waits_for_answer;

        /* An association of this pair, not done, had our cookie returned
         * while no check of the pair was answered: such an association
         * protects the pair once (pair_may_make_room), whoever started
         * it again kept the pair for good. Not reset by dtls_drop. */
        bool cookie_protection_spent;

        /* Passive DTLS 1.3 handshakes at this pair whose peer returned our
         * cookie, since passive_window. Not reset by dtls_drop. */
        uint32_t passive_attempts;
        uint64_t passive_window;

        /* The association is a passive DTLS 1.3 one, not counted in
         * passive_attempts so far: it is once the cookie is returned */
        bool passive_uncounted;

    } dtls;

    struct {

        bool ready;
        char *profile;

        uint32_t key_len;
        uint32_t salt_len;

        struct {

            uint8_t key[OV_ICE_PROXY_SRTP_KEY_MAX];
            uint8_t salt[OV_ICE_PROXY_SRTP_SALT_MAX];

        } server;

        struct {

            uint8_t key[OV_ICE_PROXY_SRTP_KEY_MAX];
            uint8_t salt[OV_ICE_PROXY_SRTP_SALT_MAX];

        } client;

    } srtp;

    struct {

        ov_ice_candidate_type type;
        uint64_t priority;

    } local;

    struct {

        uint64_t priority;
        ov_socket_data socket;

        struct sockaddr_storage cached_dest;
        socklen_t cached_dest_len;
        char cached_host[OV_HOST_NAME_MAX];
        uint16_t cached_port;
        int cached_socket;
        bool cached_valid;

    } remote;

    uint64_t success_count;

    struct {

        uint64_t started; // first check without answer, 0 if none
        uint64_t last;    // last check sent

    } progress;

    /* Intrusive doubly-linked list of active STUN transactions for O(1) drop */
    Transaction *transactions;

    /* of the current attempt to follow the peer, see stream_follow_peer */
    struct {

        uint32_t asked;  // tick of the last request of the peer, 0 if none
        uint32_t checks; // checks sent
        uint32_t last;   // tick of the last one
        bool answered;

        // order of the nominations of the peer (controlled)
        uint64_t nomination;

    } follow;

    // time of pair_create, see pair_is_unanswered
    uint64_t created;

    /* last answer of the peer to a check of the pair, or the time it was
     * selected (RFC 7675), see stream_consent_start */
    uint64_t consent_last;
};

/*----------------------------------------------------------------------------*/

struct Stream {

    ov_node node;

    ov_id uuid;
    int index;

    Session *session;

    uint16_t format;

    ov_ice_proxy_generic_state state;

    struct {

        ov_ice_proxy_generic_state stun;
        ov_ice_proxy_generic_state dtls;
        ov_ice_proxy_generic_state srtp;

    } state_protocol;

    struct {

        uint32_t ssrc;
        char pass[OV_ICE_PASS_MAX];

        srtp_policy_t policy;
        uint8_t key[OV_ICE_PROXY_SRTP_KEY_MAX];

    } local;

    struct {

        /* The SSRC the peer announced (a=ssrc), 0 is one too. Without one
         * the first SSRC authenticated with the keys of the stream is
         * taken (ssrc_seen). Packets are probed for it with ssrc_probe
         * (ov_ice_srtp_probe): keys of local.policy for any SSRC, made
         * once, NULL if not in use. */
        uint32_t ssrc;
        bool ssrc_known;
        uint32_t ssrc_seen;
        bool ssrc_is_seen;
        srtp_t ssrc_probe;
        bool gathered;

        char user[OV_ICE_UFRAG_MAX];
        char pass[OV_ICE_PASS_MAX];

        char fingerprint[OV_ICE_DTLS_FINGERPRINT_MAX];

        srtp_policy_t policy;
        uint8_t key[OV_ICE_PROXY_SRTP_KEY_MAX];

    } remote;

    struct {

        uint32_t nominate;

    } timer;

    // of the next consent check of the pair selected
    struct {

        uint32_t timer;

    } consent;

    /* see stream_follow_peer */
    struct {

        uint32_t timer;
        uint32_t tick;
        bool hold; // the timer ends the time between two attempts
        uint64_t nominations;

    } follow;

    /* pairs made for Binding requests within the current second, see
     * stream_add_peer_reflexive_pair */
    struct {

        uint64_t since;
        uint32_t count; // of hosts the peer was not seen at
        uint32_t known; // of hosts the peer was seen at

    } prflx;

    ov_list *valid;
    ov_list *trigger;

    Pair *pairs;
    Pair *selected;

    // sequence and timestamp of the SRTP sent, see ov_ice_rtp_sender
    ov_ice_rtp_sender rtp_out;
};

/*----------------------------------------------------------------------------*/

struct Session {

    ov_id uuid;

    ov_ice_proxy_generic_state state;

    // the last state reported with the callback session.state
    ov_ice_proxy_generic_state reported;

    /* The creation of the session failed, its id was never returned:
     * the drop of a session nobody knows is not reported */
    bool unreturned;

    ov_ice_proxy *proxy;

    bool controlling;

    uint64_t tiebreaker;

    struct {

        srtp_t in;
        srtp_t out;

    } srtp;

    struct {

        uint32_t session_timeout;
        uint32_t connectivity;
        uint32_t report;

    } timer;

    Stream *streams;
};

/*----------------------------------------------------------------------------*/

struct Transaction {

    uint64_t created;
    Pair *pair;
    char key[25];

    /* The role the binding request of the transaction was sent with, see
     * the 487 response in io_stun_error */
    bool controlling;

    Transaction *pair_prev;
    Transaction *pair_next;
};


#define OV_ICE_MUX_INTERNAL __attribute__((visibility("hidden")))

/* Core session/stream/pair lifecycle (ov_ice_proxy_multiplexing.c) */
OV_ICE_MUX_INTERNAL ov_ice_proxy *as_ice_proxy(const void *data);
OV_ICE_MUX_INTERNAL bool register_pair(Pair *pair);
/* register_pair for a pair whose check was answered at its address: takes
 * the address over from a stream which registered it on requests only */
OV_ICE_MUX_INTERNAL bool register_pair_answered(Pair *pair);
OV_ICE_MUX_INTERNAL void *pair_free(void *self);
OV_ICE_MUX_INTERNAL Pair *pair_create(Stream *stream);
OV_ICE_MUX_INTERNAL ssize_t pair_send(Pair *pair, const uint8_t *buffer,
                                      size_t size);
OV_ICE_MUX_INTERNAL bool pair_calculate_local_priority(Pair *pair);
OV_ICE_MUX_INTERNAL bool pair_calculate_priority(Pair *pair);
OV_ICE_MUX_INTERNAL Pair *get_pair_by_remote(Stream *stream,
                                             const ov_socket_data *remote);
OV_ICE_MUX_INTERNAL Pair *get_pair_by_candidate(Stream *stream,
                                                const ov_ice_candidate *c);
OV_ICE_MUX_INTERNAL bool session_report_state(uint32_t timer, void *data);
OV_ICE_MUX_INTERNAL void session_state_change(Session *session);
OV_ICE_MUX_INTERNAL void stream_state_change(Stream *stream);
OV_ICE_MUX_INTERNAL Stream *stream_create(Session *session, int i);
OV_ICE_MUX_INTERNAL Stream *get_stream_by_remote(ov_ice_proxy *self,
                                                 const ov_socket_data *remote);
OV_ICE_MUX_INTERNAL Stream *get_stream_by_ufrag(ov_ice_proxy *self,
                                                const char *ufrag,
                                                size_t length);
OV_ICE_MUX_INTERNAL Pair *stream_add_peer_reflexive_pair(
    Stream *stream, const ov_socket_data *remote, uint64_t priority);
OV_ICE_MUX_INTERNAL bool stream_order(Stream *stream);
OV_ICE_MUX_INTERNAL bool stream_prune(Stream *stream);
OV_ICE_MUX_INTERNAL Session *session_create(ov_ice_proxy *self);
OV_ICE_MUX_INTERNAL bool session_change_role(Session *self,
                                             uint64_t remote_tiebreaker);
/** true if the SSRC is in use within the session: the one a stream sends
 *  with, or the one of the peer of a stream other than `except` (announced,
 *  or seen). The SRTP session of the peers is shared by the streams, and
 *  libsrtp keeps one set of keys for an SSRC. */
OV_ICE_MUX_INTERNAL bool session_ssrc_in_use(const Session *session,
                                             const Stream *except,
                                             uint32_t ssrc);

/* STUN / connectivity checks / nomination (ov_ice_proxy_mux_stun.c) */
OV_ICE_MUX_INTERNAL void *transaction_free(void *self);
OV_ICE_MUX_INTERNAL bool transactions_drop_pair(ov_ice_proxy *self, Pair *pair);
OV_ICE_MUX_INTERNAL bool invalidate_transactions(uint32_t timer, void *self);
/* Sets the timer of invalidate_transactions, if it is not set. If that fails it
 * is tried again with one of the next checks. */
OV_ICE_MUX_INTERNAL bool transactions_timer_set(ov_ice_proxy *self);
/* A timer of a session could not be set: it is tried again with whatever
 * happens at the proxy, see sessions_timers_retry */
OV_ICE_MUX_INTERNAL void session_timer_lost(Session *session);
OV_ICE_MUX_INTERNAL void sessions_timers_retry(ov_ice_proxy *self);
OV_ICE_MUX_INTERNAL bool send_stun_binding_request(ov_ice_proxy *self,
                                                   Pair *pair);
OV_ICE_MUX_INTERNAL bool stream_update_stun(Stream *stream);
OV_ICE_MUX_INTERNAL bool session_unfreeze(Session *session);
OV_ICE_MUX_INTERNAL bool session_checklists_run(Session *session);
OV_ICE_MUX_INTERNAL bool session_update_stun(Session *session);
/** Consent checks of the pair selected (RFC 7675), once STUN selected one.
 *  Without answer for the timeout the STUN of the stream failed. */
OV_ICE_MUX_INTERNAL bool stream_consent_start(Stream *stream);
OV_ICE_MUX_INTERNAL bool io_external_stun(ov_ice_proxy *self, uint8_t *buffer,
                                          size_t size,
                                          const ov_socket_data *remote);

/* DTLS / SRTP / X.509 fingerprints (ov_ice_proxy_mux_dtls.c) */
OV_ICE_MUX_INTERNAL bool srtp_profiles_supported(const char *profiles);
OV_ICE_MUX_INTERNAL bool stream_callback_selected_ready(Stream *stream);
/** Give the SRTP keys of the peer to the SSRC announced last (a repeated
 *  answer may change it while media runs). */
OV_ICE_MUX_INTERNAL void stream_update_remote_ssrc(Stream *stream);

OV_ICE_MUX_INTERNAL void consent_intervals_from_keepalive(ov_ice_proxy *self,
                                                          uint64_t keepalive);
OV_ICE_MUX_INTERNAL bool stream_complete_dtls(Stream *stream, Pair *pair);
OV_ICE_MUX_INTERNAL bool pair_adopt_dtls(Pair *pair, Pair *from);
OV_ICE_MUX_INTERNAL bool create_fingerprint_cert(const char *path,
                                                 ov_hash_function hash,
                                                 char *out);
OV_ICE_MUX_INTERNAL bool srtp_unset_data(Pair *pair);
OV_ICE_MUX_INTERNAL void dtls_drop(Pair *pair);
OV_ICE_MUX_INTERNAL bool get_profile(Pair *pair);
/* The fingerprint of the answer is there: handshakes done before are checked
 * by the event loop */
OV_ICE_MUX_INTERNAL void dtls_answer_known(Stream *stream);
OV_ICE_MUX_INTERNAL bool dtls_filter_init(void);
OV_ICE_MUX_INTERNAL void dtls_filter_deinit(void);
OV_ICE_MUX_INTERNAL bool io_external_ssl(ov_ice_proxy *self, uint8_t *buffer,
                                         size_t size,
                                         const ov_socket_data *remote);
OV_ICE_MUX_INTERNAL bool configure_dtls(ov_ice_proxy *self);

/* SDP / candidate / trickle API (ov_ice_proxy_mux_sdp.c) */
OV_ICE_MUX_INTERNAL const char *ov_ice_proxy_create_session(
    ov_ice_proxy_generic *generic, ov_sdp_session *sdp);
OV_ICE_MUX_INTERNAL bool ov_ice_proxy_session_drop(
    ov_ice_proxy_generic *generic, const char *session_id);
OV_ICE_MUX_INTERNAL bool ov_ice_proxy_session_update(
    ov_ice_proxy_generic *generic, const char *session_id,
    const ov_sdp_session *sdp);
OV_ICE_MUX_INTERNAL bool ov_ice_proxy_stream_candidate_in(
    ov_ice_proxy_generic *generic, const char *session_id, uint32_t stream_id,
    const ov_ice_candidate *candidate);
OV_ICE_MUX_INTERNAL bool ov_ice_proxy_stream_end_of_candidates_in(
    ov_ice_proxy_generic *generic, const char *session_id, uint32_t stream_id);

#endif /* ov_ice_proxy_multiplexing_internal_h */
