/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)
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
#ifndef ov_ice_internal_h
#define ov_ice_internal_h

#include "../include/ov_ice.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>

#include <openssl/conf.h>
#include <openssl/err.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>

#include <ov_base/ov_convert.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_encryption/ov_dtls.h>
#include <ov_encryption/ov_hash.h>
#include <ov_encryption/ov_pqc.h>
#include <ov_net/ov_socket_async.h>

#include "../include/ov_stun_frame.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

struct Transaction;

#define OV_ICE_STUN_UNAUTH_SOURCE_SLOTS 256

struct ov_ice {

    uint16_t magic_bytes;

    ov_ice_config config;

    bool autodiscovery;

    struct {

        uint32_t min;
        uint32_t max;
        uint32_t next; // where the search for a free port starts

    } ports;

    struct {

        bool stun;
        bool ice;
        bool dtls;

    } debug;

    struct {

        uint32_t dtls_key_renew;
        uint32_t transactions;

        /* since when one of them, or one of a session, could not be set (0:
         * they are), see ov_ice_i_timer_lost */
        uint64_t lost_usec;
        bool sessions_lost;

    } timer;

    /* > 0 while a callback of the user or the IO of a socket is processed:
     * a session MUST NOT be freed below its users */
    size_t callbacks_running;

    // a user of the DTLS filter (ov_ice_dtls_filter_init succeeded)
    bool dtls_filter;

    struct {

        ov_ice_dtls_cookie_store *cookies;
        SSL_CTX *ctx;
        SSL_CTX *client_ctx;
        char fingerprint[OV_ICE_DTLS_FINGERPRINT_MAX];
        uint64_t expiry_logged_usec; // ov_dtls_ctx_log_expiry_daily

    } dtls;

    ov_ice_server *server;

    /* Consent freshness of the selected pairs (RFC 7675 5.1), see
     * ov_ice_i_consent. Set by ov_ice_create, tests shorten them. */
    struct {

        uint64_t interval_min_usecs;
        uint64_t interval_max_usecs;
        uint64_t timeout_usecs;

    } consent;

    ov_dict *interfaces;
    /* id -> transaction, and the same transactions in order of creation */
    ov_dict *transactions;
    struct Transaction *transaction_list;
    struct Transaction *transaction_last;
    /* userdata -> its transactions (struct TransactionUser) */
    ov_dict *transaction_users;

    ov_dict *sessions;

    /* Global token bucket bounding unauthenticated UDP STUN responses across
     * all base sockets of this ov_ice instance (anti-reflection). */
    struct {
        uint64_t last_refill_usec;
        uint32_t tokens;
    } stun_unauth;

    /* ... and of each source address (slots of a secret hash, as of
     * ov_ice_proxy): one source cannot take all of the global bucket */
    struct {
        uint64_t seed;
        struct {
            uint64_t last_refill_usec;
            uint32_t tokens;
        } slot[OV_ICE_STUN_UNAUTH_SOURCE_SLOTS];
    } stun_unauth_source;

    ov_socket_async *resolver;
};

/* A consent check of a selected pair every 4 to 6 seconds, consent is lost
 * without answer for 30 seconds (RFC 7675 5.1) */
#define OV_ICE_CONSENT_INTERVAL_MIN_USECS 4000000
#define OV_ICE_CONSENT_INTERVAL_MAX_USECS 6000000
#define OV_ICE_CONSENT_TIMEOUT_USECS 30000000

/* The times of the consent checks of self */
bool ov_ice_i_consent(const ov_ice *self, uint64_t *interval_min_usecs,
                      uint64_t *interval_max_usecs, uint64_t *timeout_usecs);

/* The role the Binding request of a transaction was sent with: a 487 is
 * answered with the opposite of this role (RFC 8445 7.2.5.1), not with the
 * opposite of the role the session has by now. */
bool ov_ice_transaction_set_controlling(ov_ice *self,
                                        const uint8_t *transaction_id,
                                        bool controlling);

/* 1 controlling, 0 controlled, -1 for a transaction not known */
int ov_ice_transaction_controlling(ov_ice *self, const uint8_t *transaction_id);

/* A timer of a session (or of a pair of it) could not be set: it was lost for
 * good. It is tried again with the next checks, and each second, see
 * ov_ice_session_i_timers_ensure. */
void ov_ice_i_timer_lost(ov_ice *self);

/* The configuration of the instance without a copy (ov_ice_get_config copies
 * some 17 KB), a zero one for NULL. Valid as long as the instance. */
const ov_ice_config *ov_ice_config_of(const ov_ice *self);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_internal_h */
