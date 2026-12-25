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
        @file           ov_ice.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "ov_ice_internal.h"
#include "ov_ice_session_internal.h"
#include <math.h>
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_utils.h>
#include <ov_encryption/ov_sdes_srtp.h>
#include <pthread.h>

SSL_CTX *ov_ice_get_dtls_ctx(const ov_ice *self) {

    if (!self)
        return NULL;
    return self->dtls.ctx;
}

/*----------------------------------------------------------------------------*/

SSL_CTX *ov_ice_get_dtls_client_ctx(const ov_ice *self) {

    if (!self)
        return NULL;
    return self->dtls.client_ctx;
}

/*----------------------------------------------------------------------------*/

ov_ice_dtls_cookie_store *ov_ice_get_dtls_cookies(const ov_ice *self) {

    if (!self)
        return NULL;
    return self->dtls.cookies;
}

/*----------------------------------------------------------------------------*/

void ov_ice_callback_enter(ov_ice *self) {

    if (self)
        self->callbacks_running++;
}

/*----------------------------------------------------------------------------*/

void ov_ice_callback_leave(ov_ice *self) {

    if (self && (0 < self->callbacks_running))
        self->callbacks_running--;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #interfaces
 *
 *      ------------------------------------------------------------------------
 */

static void *interface_free(void *self) {

    self = ov_data_pointer_free(self);
    return self;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #transactions
 *
 *      ------------------------------------------------------------------------
 */

/* One table for all sessions. If it is full the oldest one goes: a check whose
 * answer is not awaited any more, instead of the new one, which failed the
 * pair for good. */
#ifndef OV_ICE_TRANSACTIONS_MAX
#define OV_ICE_TRANSACTIONS_MAX 65536
#endif

/* Of one pair (or candidate): more than a pair without any answer is checked,
 * see ov_ice_pair_send_stun_binding_request. The oldest one goes. */
#define OV_ICE_TRANSACTIONS_OF_USER_MAX 128

/* The timers of the ICE which could not be set are not tried again more often */
#define OV_ICE_TIMERS_RETRY_USECS (100 * 1000)

typedef struct Transaction Transaction;

/* The transactions of one userdata, in order of creation */
typedef struct TransactionUser {

    void *data;
    size_t count;
    Transaction *first;
    Transaction *last;

} TransactionUser;

struct Transaction {

    ov_node node; // of all transactions, in order of creation

    char id[13];
    uint64_t created;
    void *data;

    TransactionUser *user;
    Transaction *user_next;
    Transaction *user_prev;

    // the role a Binding request was sent with, see ov_ice_internal.h
    bool controlling;
};

/*----------------------------------------------------------------------------*/

static void transaction_unlink_user(ov_ice *self, Transaction *t) {

    TransactionUser *user = t->user;
    if (!user)
        return;

    if (t->user_prev)
        t->user_prev->user_next = t->user_next;
    else
        user->first = t->user_next;

    if (t->user_next)
        t->user_next->user_prev = t->user_prev;
    else
        user->last = t->user_prev;

    t->user = NULL;
    user->count--;

    if (0 != user->count)
        return;

    ov_dict_remove(self->transaction_users, user->data);
    free(user);
}

/*----------------------------------------------------------------------------*/

/* @returns false if there is no memory */
static bool transaction_link_user(ov_ice *self, Transaction *t) {

    if (!t->data)
        return true;

    TransactionUser *user = ov_dict_get(self->transaction_users, t->data);

    if (!user) {

        user = calloc(1, sizeof(TransactionUser));
        if (!user)
            return false;

        user->data = t->data;

        if (!ov_dict_set(self->transaction_users, t->data, user, NULL)) {
            free(user);
            return false;
        }
    }

    t->user = user;
    t->user_prev = user->last;

    if (user->last)
        user->last->user_next = t;
    else
        user->first = t;

    user->last = t;
    user->count++;
    return true;
}

/*----------------------------------------------------------------------------*/

/* (without a walk of the list, as ov_node_push and ov_node_remove do: it may
 * have OV_ICE_TRANSACTIONS_MAX of them) */
static void transaction_drop(ov_ice *self, Transaction *t) {

    if (!self || !t)
        return;

    Transaction *next = ov_node_next(t);
    Transaction *prev = ov_node_prev(t);

    if (prev)
        prev->node.next = t->node.next;
    else
        self->transaction_list = next;

    if (next)
        next->node.prev = t->node.prev;
    else
        self->transaction_last = prev;

    transaction_unlink_user(self, t);

    // the dict holds the pointer only
    ov_dict_remove(self->transactions, t->id);

    t = ov_data_pointer_free(t);
}

/*----------------------------------------------------------------------------*/

/* The list is in order of creation */
static void transactions_expire(ov_ice *self) {

    const uint64_t now = ov_time_get_current_time_usecs();
    const uint64_t lifetime = self->config.limits.transaction_lifetime_usecs;

    while (self->transaction_list) {

        Transaction *t = self->transaction_list;

        // (no sum: a lifetime which is practically no limit wrapped)
        if ((now < t->created) || (now - t->created < lifetime))
            break;

        transaction_drop(self, t);
    }
}

/*----------------------------------------------------------------------------*/

static void timers_ensure(ov_ice *self);
static void timers_retry(ov_ice *self);

/*----------------------------------------------------------------------------*/

static bool transaction_id_to_key(const uint8_t *transaction_id,
                                  char key[13]) {

    if (!transaction_id || memchr(transaction_id, 0, 12))
        return false;

    memcpy(key, transaction_id, 12);
    key[12] = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_transaction_unset(ov_ice *self, const uint8_t *transaction_id) {

    char key[13] = {0};

    if (!self || !transaction_id_to_key(transaction_id, key))
        goto error;

    Transaction *t = ov_dict_get(self->transactions, key);
    if (!t)
        goto error;

    transaction_drop(self, t);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_transaction_create(ov_ice *self, uint8_t *buffer, size_t size,
                               void *userdata) {

    Transaction *transaction = NULL;
    char *key = NULL;

    if (!self || !buffer || size < 12)
        goto error;

    /* With each check, whatever became of the timers */
    timers_retry(self);
    transactions_expire(self);

    TransactionUser *user = ov_dict_get(self->transaction_users, userdata);

    if (user && (user->count >= OV_ICE_TRANSACTIONS_OF_USER_MAX))
        transaction_drop(self, user->first);

    if (ov_dict_count(self->transactions) >= OV_ICE_TRANSACTIONS_MAX)
        transaction_drop(self, self->transaction_list);

    transaction = calloc(1, sizeof(Transaction));
    if (!transaction)
        goto error;

    transaction->created = ov_time_get_current_time_usecs();
    transaction->data = userdata;

    // no byte of an id is 0: it is used as string
    if (!ov_stun_frame_generate_transaction_id((uint8_t *)transaction->id))
        goto error;

    if (ov_dict_get(self->transactions, transaction->id))
        goto error;

    key = ov_string_dup(transaction->id);
    if (!key)
        goto error;

    if (!ov_dict_set(self->transactions, key, transaction, NULL))
        goto error;

    key = NULL;

    if (!transaction_link_user(self, transaction)) {
        ov_dict_remove(self->transactions, transaction->id);
        goto error;
    }

    if (self->transaction_last) {
        self->transaction_last->node.next = &transaction->node;
        transaction->node.prev = &self->transaction_last->node;
    } else {
        self->transaction_list = transaction;
    }

    self->transaction_last = transaction;

    memcpy(buffer, transaction->id, 12);
    return true;
error:
    key = ov_data_pointer_free(key);
    transaction = ov_data_pointer_free(transaction);
    return false;
}

/*----------------------------------------------------------------------------*/

void *ov_ice_transaction_peek(ov_ice *self, const uint8_t *transaction_id) {

    char key[13] = {0};

    if (!self || !transaction_id_to_key(transaction_id, key))
        return NULL;

    Transaction *t = ov_dict_get(self->transactions, key);
    return t ? t->data : NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_transaction_set_controlling(ov_ice *self,
                                        const uint8_t *transaction_id,
                                        bool controlling) {

    char key[13] = {0};

    if (!self || !transaction_id_to_key(transaction_id, key))
        return false;

    Transaction *t = ov_dict_get(self->transactions, key);
    if (!t)
        return false;

    t->controlling = controlling;
    return true;
}

/*----------------------------------------------------------------------------*/

int ov_ice_transaction_controlling(ov_ice *self,
                                   const uint8_t *transaction_id) {

    char key[13] = {0};

    if (!self || !transaction_id_to_key(transaction_id, key))
        return -1;

    Transaction *t = ov_dict_get(self->transactions, key);
    if (!t)
        return -1;

    return t->controlling ? 1 : 0;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_i_consent(const ov_ice *self, uint64_t *interval_min_usecs,
                      uint64_t *interval_max_usecs, uint64_t *timeout_usecs) {

    if (!self || !interval_min_usecs || !interval_max_usecs || !timeout_usecs)
        return false;

    *interval_min_usecs = self->consent.interval_min_usecs;
    *interval_max_usecs = self->consent.interval_max_usecs;
    *timeout_usecs = self->consent.timeout_usecs;

    return true;
}

/*----------------------------------------------------------------------------*/

void *ov_ice_transaction_get(ov_ice *self, const uint8_t *transaction_id) {

    char key[13] = {0};

    if (!self || !transaction_id_to_key(transaction_id, key))
        goto error;

    Transaction *t = ov_dict_get(self->transactions, key);
    if (!t)
        goto error;

    void *p = t->data;
    transaction_drop(self, t);
    return p;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_transaction_drop(ov_ice *self, const void *userdata) {

    if (!self || !userdata)
        return false;

    // (freed with the last one of its transactions)
    TransactionUser *user = ov_dict_get(self->transaction_users, userdata);
    size_t count = user ? user->count : 0;

    while (0 < count--)
        transaction_drop(self, user->first);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool expire_transactions(uint32_t timer_id, void *data);

static bool transactions_timer_set(ov_ice *self) {

    uint64_t interval = self->config.limits.transaction_lifetime_usecs;
    if (interval > 1000 * 1000)
        interval = 1000 * 1000;

    self->timer.transactions = self->config.loop->timer.set(
        self->config.loop, interval, self, expire_transactions);

    return (OV_TIMER_INVALID != self->timer.transactions);
}

/*----------------------------------------------------------------------------*/

static bool expire_transactions(uint32_t timer_id, void *data) {

    UNUSED(timer_id);

    ov_ice *self = ov_ice_cast(data);
    if (!self)
        return false;

    self->timer.transactions = OV_TIMER_INVALID;

    transactions_expire(self);
    timers_ensure(self);
    return true;
}

/*----------------------------------------------------------------------------*/

static void transactions_clear(ov_ice *self) {

    while (self->transaction_list)
        transaction_drop(self, self->transaction_list);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #config
 *
 *      ------------------------------------------------------------------------
 */

static bool init_config(ov_ice_config *config) {

    if (!config)
        goto error;

    if (!config->loop) {

        ov_log_error("ICE core without loop unsupported.");
        goto error;
    }

    if (!ov_ice_dtls_config_init(&config->dtls)) {

        ov_log_error("ICE core DTLS config unsupported.");
        goto error;
    }

    if (0 == config->limits.transaction_lifetime_usecs)
        config->limits.transaction_lifetime_usecs =
            OV_ICE_DEFAULT_TRANSACTION_LIFETIME_USECS;

    if (0 == config->limits.stun.connectivity_pace_usecs)
        config->limits.stun.connectivity_pace_usecs =
            OV_ICE_DEFAULT_CONNECTIVITY_PACE_USECS;

    /* Checks without a pause were a busy loop, and a flood for the peer */
    if (OV_ICE_CONNECTIVITY_PACE_MIN_USECS >
        config->limits.stun.connectivity_pace_usecs) {

        ov_log_warning("ICE connectivity pace %" PRIu64
                       " usecs taken as %i usecs",
                       config->limits.stun.connectivity_pace_usecs,
                       OV_ICE_CONNECTIVITY_PACE_MIN_USECS);

        config->limits.stun.connectivity_pace_usecs =
            OV_ICE_CONNECTIVITY_PACE_MIN_USECS;
    }

    if (0 == config->limits.stun.session_timeout_usecs)
        config->limits.stun.session_timeout_usecs =
            OV_ICE_DEFAULT_SESSION_TIMEOUT_USECS;

    if (0 == config->limits.stun.keepalive_usecs)
        config->limits.stun.keepalive_usecs = OV_ICE_DEFAULT_KEEPALIVE_USECS;

    return true;

error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #dtls FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static bool load_certificates(SSL_CTX *ctx, const ov_ice_config *config,
                              const char *type) {

    if (!ctx || !config || !type)
        return false;

    return ov_dtls_ctx_load_certificates(ctx, config->dtls.cert,
                                         config->dtls.key, type);
}

/*----------------------------------------------------------------------------*/

static bool renew_dtls_keys(uint32_t timer_id, void *data);

static bool dtls_keys_timer_set(ov_ice *self) {

    self->timer.dtls_key_renew = self->config.loop->timer.set(
        self->config.loop, self->config.dtls.dtls.keys.lifetime_usec, self,
        renew_dtls_keys);

    return (OV_TIMER_INVALID != self->timer.dtls_key_renew);
}

/*----------------------------------------------------------------------------*/

static bool session_timers_ensure(const void *key, void *value, void *data) {

    UNUSED(key);

    if (value && !ov_ice_session_i_timers_ensure(value))
        *(bool *)data = false;

    return true;
}

/*----------------------------------------------------------------------------*/

/* Set the timers which are not set. One which could not be set (all of the
 * loop are taken) was lost for good: no transaction expired any more, or the
 * keys of the cookies were never rotated again. */
static void timers_ensure(ov_ice *self) {

    bool ok = true;

    if (self->timer.sessions_lost) {

        bool sessions_ok = true;
        ov_dict_for_each(self->sessions, &sessions_ok, session_timers_ensure);

        self->timer.sessions_lost = !sessions_ok;
        ok = sessions_ok;
    }

    if ((OV_TIMER_INVALID == self->timer.transactions) &&
        !transactions_timer_set(self))
        ok = false;

    if ((OV_TIMER_INVALID == self->timer.dtls_key_renew) &&
        !dtls_keys_timer_set(self))
        ok = false;

    if (ok) {
        self->timer.lost_usec = 0;
        return;
    }

    // told once, not with each try
    if (0 == self->timer.lost_usec)
        ov_log_error("ICE could not set the timer for transactions, DTLS "
                     "cookie keys or a session, tried again later");

    self->timer.lost_usec = ov_time_get_current_time_usecs();
}

/*----------------------------------------------------------------------------*/

void ov_ice_i_timer_lost(ov_ice *self) {

    if (!self)
        return;

    self->timer.sessions_lost = true;

    // (the time of the next try is not put off by one more)
    if (0 != self->timer.lost_usec)
        return;

    ov_log_error("ICE could not set a timer of a session, tried again later");
    self->timer.lost_usec = ov_time_get_current_time_usecs();
}

/*----------------------------------------------------------------------------*/

/* The next opportunity after timers_ensure failed: called with each
 * transaction and each new session */
static void timers_retry(ov_ice *self) {

    if (0 == self->timer.lost_usec)
        return;

    const uint64_t now = ov_time_get_current_time_usecs();

    if ((now >= self->timer.lost_usec) &&
        (now - self->timer.lost_usec < OV_ICE_TIMERS_RETRY_USECS))
        return;

    timers_ensure(self);
}

/*----------------------------------------------------------------------------*/

static bool renew_dtls_keys(uint32_t timer_id, void *data) {

    UNUSED(timer_id);

    ov_ice *self = ov_ice_cast(data);
    if (!self)
        goto error;

    self->timer.dtls_key_renew = OV_TIMER_INVALID;

    if (!ov_ice_dtls_cookie_store_initialize(
            self->dtls.cookies, self->config.dtls.dtls.keys.quantity,
            self->config.dtls.dtls.keys.length)) {

        /* The keys in use stay valid, the next rotation is tried after the
         * lifetime of a key */

        ov_log_error("Failed to rotate DTLS cookie keys - will retry");
    }

    ov_dtls_ctx_log_expiry_daily(self->dtls.ctx, self->config.dtls.cert,
                                 &self->dtls.expiry_logged_usec);

    timers_ensure(self);
    return true;
error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #FINGERPRINT
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/
/* RFC 8122 fingerprinting is consolidated in ov_encryption/ov_dtls.h         */
/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static int verify_peer_certificate(int preverify_ok, X509_STORE_CTX *ctx) {

    /* The certificates of the peers are self signed, as usual with WebRTC:
     * there is no chain to verify. What identifies the peer is the
     * fingerprint of its certificate within the SDP (RFC 8842, 5.1).
     *
     * If the fingerprint is known the certificate is compared right here,
     * which ends the handshake with an alert for the peer. It is compared
     * again once the handshake is done, which covers a fingerprint which
     * was not known here: nothing is used without. */

    UNUSED(preverify_ok);

    if (!ctx)
        return 0;

    // the certificate of the peer itself
    if (0 != X509_STORE_CTX_get_error_depth(ctx))
        return 1;

    SSL *ssl =
        X509_STORE_CTX_get_ex_data(ctx, SSL_get_ex_data_X509_STORE_CTX_idx());

    if (!ssl)
        return 0;

    BIO *bio = SSL_get_wbio(ssl);
    ov_ice_pair *pair = bio ? ov_ice_pair_cast(BIO_get_data(bio)) : NULL;

    if (!pair || !pair->stream)
        return 0;

    if (0 == pair->stream->remote.fingerprint[0])
        return 1;

    X509 *cert = X509_STORE_CTX_get_current_cert(ctx);

    if (!ov_ice_pair_certificate_matches(pair, cert)) {
        X509_STORE_CTX_set_error(ctx, X509_V_ERR_CERT_REJECTED);
        return 0;
    }

    return 1;
}

/*----------------------------------------------------------------------------*/

static int ice_dtls_stateless_cookie_generate(SSL *ssl, unsigned char *cookie,
                                              size_t *cookie_len) {

    if (!cookie_len)
        return 0;

    unsigned int len = 0;
    int r = ov_ice_dtls_cookie_generate(ssl, cookie, &len);
    if (1 == r)
        *cookie_len = len;
    return r;
}

/*----------------------------------------------------------------------------*/

static int ice_dtls_stateless_cookie_verify(SSL *ssl,
                                            const unsigned char *cookie,
                                            size_t cookie_len) {

    if (cookie_len > DTLS1_COOKIE_LENGTH)
        return 0;

    return ov_ice_dtls_cookie_verify(ssl, cookie, (unsigned int)cookie_len);
}

/*----------------------------------------------------------------------------*/

static bool init_dtls_ctx(ov_ice *self, SSL_CTX *ctx, const char *type) {

    if (!self || !ctx)
        goto error;

    if (!load_certificates(ctx, &self->config, type))
        goto error;

    if (!ov_pqc_configure_dtls_ctx(ctx))
        goto error;

    /* Both sides MUST present a certificate: without one there is no
     * fingerprint to compare */

    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
                       verify_peer_certificate);

    if (0 != SSL_CTX_set_tlsext_use_srtp(ctx, self->config.dtls.srtp.profile)) {

        ov_log_error("SSL failed to enabled SRTP profiles %s",
                     self->config.dtls.srtp.profile);
        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool init_dtls(ov_ice *self) {

    if (!self)
        goto error;

    if (!self->dtls.ctx) {
        self->dtls.ctx = SSL_CTX_new(DTLS_server_method());
    }

    if (!self->dtls.ctx)
        goto error;

    /* No sessions are resumed: each of them verifies the certificate of the
     * peer. (A client which tried to failed, as there is no session id
     * context.) */
    SSL_CTX_set_options(self->dtls.ctx, SSL_OP_NO_TICKET);
    SSL_CTX_set_session_cache_mode(self->dtls.ctx, SSL_SESS_CACHE_OFF);

    if (!self->dtls.client_ctx) {
        self->dtls.client_ctx = SSL_CTX_new(DTLS_client_method());
    }

    if (!self->dtls.client_ctx)
        goto error;

    if (!self->dtls.cookies) {
        self->dtls.cookies = ov_ice_dtls_cookie_store_create();
        if (!self->dtls.cookies)
            goto error;
    }

    if (OV_TIMER_INVALID != self->timer.dtls_key_renew) {

        self->config.loop->timer.unset(self->config.loop,
                                       self->timer.dtls_key_renew, NULL);
    }

    self->timer.dtls_key_renew = OV_TIMER_INVALID;

    if (!init_dtls_ctx(self, self->dtls.ctx, "DTLS"))
        goto error;

    self->dtls.expiry_logged_usec = 0;
    ov_dtls_ctx_log_expiry_daily(self->dtls.ctx, self->config.dtls.cert,
                                 &self->dtls.expiry_logged_usec);

    if (!init_dtls_ctx(self, self->dtls.client_ctx, "DTLS client"))
        goto error;

    if (!ov_ice_dtls_cookie_store_initialize(
            self->dtls.cookies, self->config.dtls.dtls.keys.quantity,
            self->config.dtls.dtls.keys.length))
        goto error;

    SSL_CTX_set_cookie_generate_cb(self->dtls.ctx, ov_ice_dtls_cookie_generate);
    SSL_CTX_set_cookie_verify_cb(self->dtls.ctx, ov_ice_dtls_cookie_verify);
    SSL_CTX_set_stateless_cookie_generate_cb(
        self->dtls.ctx, ice_dtls_stateless_cookie_generate);
    SSL_CTX_set_stateless_cookie_verify_cb(self->dtls.ctx,
                                           ice_dtls_stateless_cookie_verify);

    if (!dtls_keys_timer_set(self))
        goto error;

    if (!ov_dtls_cert_file_fingerprint(self->config.dtls.cert, OV_HASH_SHA256,
                                       self->dtls.fingerprint,
                                       OV_ICE_DTLS_FINGERPRINT_MAX)) {
        ov_log_error("SSL failed to create certificate fingerprint.");
        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_init_srtp(void) {

    return ov_sdes_srtp_init();
}

/*----------------------------------------------------------------------------*/

ov_ice *ov_ice_create(ov_ice_config *config) {

    ov_ice *self = NULL;

    if (!init_config(config)) {
        ov_log_error("Configuration error, cannot create ICE.");
        goto error;
    }

    // init openssl
    SSL_library_init();
    SSL_load_error_strings();

    if (!ov_ice_init_srtp()) {
        ov_log_error("Failed to init SRTP");
        goto error;
    }

    self = calloc(1, sizeof(ov_ice));
    if (!self)
        goto error;

    self->magic_bytes = OV_ICE_MAGIC_BYTES;
    self->config = *config;

    self->consent.interval_min_usecs = OV_ICE_CONSENT_INTERVAL_MIN_USECS;
    self->consent.interval_max_usecs = OV_ICE_CONSENT_INTERVAL_MAX_USECS;
    self->consent.timeout_usecs = OV_ICE_CONSENT_TIMEOUT_USECS;

    // counted: ov_ice_free gives it back, if it was taken
    if (!ov_ice_dtls_filter_init()) {
        ov_log_error("Failed to init the DTLS filter");
        goto error;
    }

    self->dtls_filter = true;

    if (!init_dtls(self)) {
        ov_log_error("Failed to init DTLS");
        goto error;
    }

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = interface_free;

    self->interfaces = ov_dict_create(d_config);
    if (!self->interfaces)
        goto error;

    // the transactions are owned by their list
    d_config.value.data_function.free = NULL;

    self->transactions = ov_dict_create(d_config);
    self->transaction_users = ov_dict_create(ov_dict_intptr_key_config(255));
    if (!self->transactions || !self->transaction_users)
        goto error;

    d_config.value.data_function.free = ov_ice_session_free;

    self->sessions = ov_dict_create(d_config);
    if (!self->sessions)
        goto error;

    if (!transactions_timer_set(self)) {
        ov_log_error("Failed to set the timer for ICE transactions");
        goto error;
    }

    return self;
error:
    ov_ice_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice *ov_ice_cast(const void *data) {

    if (!data)
        goto error;

    if (ov_magic_u16(data) == OV_ICE_MAGIC_BYTES)
        return (ov_ice *)data;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice *ov_ice_free(ov_ice *self) {

    if (!ov_ice_cast(self))
        goto error;

    if (0 < self->callbacks_running) {

        /* Out of a callback of this ICE (or the IO of one of its sockets):
         * whatever called uses it after the callback returned. */
        ov_log_error("ov_ice_free called from within a callback of the ICE - "
                     "refused, free it after the callback returned");
        goto error;
    }

    if (self->resolver)
        self->resolver = ov_socket_async_free(self->resolver);

    self->sessions = ov_dict_free(self->sessions);
    self->interfaces = ov_dict_free(self->interfaces);

    transactions_clear(self);
    self->transactions = ov_dict_free(self->transactions);
    self->transaction_users = ov_dict_free(self->transaction_users);

    if (OV_TIMER_INVALID != self->timer.transactions)
        ov_event_loop_timer_unset(self->config.loop, self->timer.transactions,
                                  NULL);

    if (OV_TIMER_INVALID != self->timer.dtls_key_renew)
        ov_event_loop_timer_unset(self->config.loop, self->timer.dtls_key_renew,
                                  NULL);

    self->dtls.cookies = ov_ice_dtls_cookie_store_free(self->dtls.cookies);

    if (self->dtls.ctx) {
        SSL_CTX_free(self->dtls.ctx);
    }

    if (self->dtls.client_ctx) {
        SSL_CTX_free(self->dtls.client_ctx);
    }

    if (self->dtls_filter)
        ov_ice_dtls_filter_deinit();

    self->dtls_filter = false;

    ov_ice_server *server = NULL;

    while (self->server) {

        server = ov_node_pop((void **)&self->server);
        server = ov_ice_server_free(server);
    }

    self->magic_bytes = 0;
    self = ov_data_pointer_free(self);
error:
    return self;
}

/*----------------------------------------------------------------------------*/

static uint64_t ice_value_to_u64(const ov_value *val) {
    if (!val || ov_value_is_null(val))
        return 0;
    double d = ov_value_is_number(val) ? ov_value_get_number(val) : -1.0;
    if (!isfinite(d) || (d < 0.0) || (d >= 18446744073709551616.0)) {
        ov_log_warning("ICE config: a limit is no valid number - the default "
                       "is used");
        return 0;
    }
    return (uint64_t)d;
}

/*----------------------------------------------------------------------------*/

ov_ice_config ov_ice_config_from_value(const ov_value *input) {

    ov_ice_config out = {0};

    if (!input)
        goto error;

    const ov_value *conf = ov_value_object_get(input, OV_KEY_ICE);
    if (!conf)
        conf = input;

    out.dtls = ov_ice_dtls_config_from_value(conf);

    ov_value *limits = ov_value_object_get(conf, OV_KEY_LIMITS);
    if (!limits)
        goto done;

    out.limits.transaction_lifetime_usecs = ice_value_to_u64(
        ov_value_pointer_get(limits, "/" OV_ICE_KEY_TRANSACTION_LIFETIME_USECS));

    out.limits.deny_private_candidates = ov_value_is_true(
        ov_value_pointer_get(limits, "/" OV_ICE_KEY_DENY_PRIVATE_CANDIDATES));

    out.limits.stun.session_timeout_usecs = ice_value_to_u64(ov_value_pointer_get(
        limits, "/" OV_KEY_STUN "/" OV_ICE_KEY_SESSION_TIMEOUT_USECS));

    out.limits.stun.connectivity_pace_usecs = ice_value_to_u64(
        ov_value_pointer_get(limits, "/" OV_KEY_STUN "/" OV_ICE_KEY_STUN_PACE_USECS));

    out.limits.stun.keepalive_usecs = ice_value_to_u64(
        ov_value_pointer_get(limits, "/" OV_KEY_STUN "/" OV_ICE_KEY_KEEPALIVE_USECS));
done:
    return out;
error:
    return (ov_ice_config){0};
}

/*----------------------------------------------------------------------------*/

bool ov_ice_add_server(ov_ice *self, ov_ice_server server) {

    ov_ice_server *srv = NULL;

    if (!self)
        goto error;

    if (0 == server.socket.host[0])
        goto error;
    if (0 == server.socket.port)
        goto error;

    switch (server.type) {

    case OV_ICE_STUN_SERVER:
        break;

    case OV_ICE_TURN_SERVER:

        if (0 == server.auth.user[0])
            goto error;

        if (0 == server.auth.pass[0])
            goto error;

        break;

    default:
        goto error;
    }

    srv = ov_ice_server_create(NULL);
    if (!srv)
        goto error;

    *srv = server;
    srv->node.type = OV_ICE_SERVER_MAGIC_BYTES;
    srv->loop = self->config.loop;
    srv->node.next = NULL;
    srv->node.prev = NULL;

    if (!ov_node_push((void **)&self->server, srv)) {
        srv = ov_ice_server_free(srv);
        goto error;
    }

    ov_arch_explicit_bzero(&server.auth, sizeof(server.auth));
    return true;
error:
    // the copy of this function, the caller has its own
    ov_arch_explicit_bzero(&server.auth, sizeof(server.auth));
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_update_server_auth(ov_ice *self, ov_ice_server server) {

    if (!self || (OV_ICE_TURN_SERVER != server.type) ||
        (0 == server.auth.user[0]) || (0 == server.auth.pass[0]))
        goto error;

    for (ov_ice_server *srv = self->server; srv; srv = ov_node_next(srv)) {

        if ((OV_ICE_TURN_SERVER != srv->type) ||
            (srv->socket.type != server.socket.type) ||
            (srv->socket.port != server.socket.port) ||
            (0 != strncmp(srv->socket.host, server.socket.host,
                          sizeof(srv->socket.host))))
            continue;

        // candidates hold a copy: only later gatherings use the new one
        ov_arch_explicit_bzero(&srv->auth, sizeof(srv->auth));
        memcpy(&srv->auth, &server.auth, sizeof(srv->auth));
        ov_arch_explicit_bzero(&server.auth, sizeof(server.auth));
        return true;
    }

error:
    ov_arch_explicit_bzero(&server.auth, sizeof(server.auth));
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_add_interface(ov_ice *self, const char *host) {

    char *key = NULL;

    if (!self || !host)
        goto error;

    self->autodiscovery = false;

    key = ov_string_dup(host);
    if (!key)
        goto error;

    if (!ov_dict_set(self->interfaces, key, NULL, NULL))
        goto error;

    return true;
error:
    key = ov_data_pointer_free(key);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_set_autodiscovery(ov_ice *self, bool on) {

    if (!self)
        return false;

    self->autodiscovery = on;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_set_debug_stun(ov_ice *self, bool on) {

    if (!self)
        return false;

    self->debug.stun = on;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_set_debug_ice(ov_ice *self, bool on) {

    if (!self)
        return false;

    self->debug.ice = on;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_set_debug_dtls(ov_ice *self, bool on) {

    if (!self)
        return false;

    self->debug.dtls = on;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_debug_stun(const ov_ice *self) {

    if (!self)
        return false;
    return self->debug.stun;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_debug_ice(const ov_ice *self) {

    if (!self)
        return false;
    return self->debug.ice;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_debug_dtls(const ov_ice *self) {

    if (!self)
        return false;
    return self->debug.dtls;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EXTERNAL USE FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

const char *ov_ice_create_session_offer(ov_ice *self, ov_sdp_session *sdp) {

    if (!self || !sdp)
        goto error;

    timers_retry(self);

    if (ov_dict_count(self->sessions) >= OV_ICE_SESSIONS_MAX) {
        ov_log_warning("ICE session limit (%u) reached", OV_ICE_SESSIONS_MAX);
        goto error;
    }

    ov_ice_session *session = ov_ice_session_create_offer(self, sdp);

    if (!session)
        goto error;

    char *key = ov_string_dup(session->uuid);
    if (!key || !ov_dict_set(self->sessions, key, session, NULL)) {

        key = ov_data_pointer_free(key);
        session = ov_ice_session_free(session);
        goto error;
    }

    return session->uuid;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

const char *ov_ice_create_session_answer(ov_ice *self, ov_sdp_session *sdp) {

    if (!self || !sdp)
        goto error;

    timers_retry(self);

    if (ov_dict_count(self->sessions) >= OV_ICE_SESSIONS_MAX) {
        ov_log_warning("ICE session limit (%u) reached", OV_ICE_SESSIONS_MAX);
        goto error;
    }

    ov_ice_session *session = ov_ice_session_create_answer(self, sdp);

    if (!session)
        goto error;

    char *key = ov_string_dup(session->uuid);
    if (!key || !ov_dict_set(self->sessions, key, session, NULL)) {

        key = ov_data_pointer_free(key);
        session = ov_ice_session_free(session);
        goto error;
    }

    return session->uuid;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_process_answer(ov_ice *self, const char *session_id,
                                   const ov_sdp_session *sdp) {

    if (!self || !session_id || !sdp)
        goto error;

    ov_ice_session *session = ov_dict_get(self->sessions, session_id);
    if (!session)
        goto error;

    return ov_ice_session_process_answer_in(session, sdp);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_drop_session(ov_ice *self, const char *uuid) {

    if (!self || !uuid)
        return false;

    if (0 < self->callbacks_running) {

        /* Called out of a callback of this ICE, or while the IO of the
         * session is processed: whatever called still uses the session,
         * it is dropped once that is done. */

        ov_ice_session *session = ov_dict_get(self->sessions, uuid);
        if (!session)
            return false;

        return ov_ice_session_drop_later(session);
    }

    return ov_dict_del(self->sessions, uuid);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_add_candidate(ov_ice *self, const char *session_uuid,
                          const int stream_id,
                          const ov_ice_candidate *candidate) {

    if (!self || !session_uuid || !candidate)
        goto error;

    ov_ice_session *session = ov_dict_get(self->sessions, session_uuid);
    return ov_ice_session_candidate(session, stream_id, candidate);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_add_end_of_candidates(ov_ice *self, const char *session_uuid,
                                  const int stream_id) {

    if (!self || !session_uuid)
        goto error;

    ov_ice_session *session = ov_dict_get(self->sessions, session_uuid);
    return ov_ice_session_end_of_candidates(session, stream_id);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

uint32_t ov_ice_get_stream_ssrc(ov_ice *self, const char *session_uuid,
                                const int stream_id) {

    if (!self || !session_uuid)
        return 0;

    ov_ice_session *session = ov_dict_get(self->sessions, session_uuid);
    return ov_ice_session_get_stream_ssrc(session, stream_id);
}

/*----------------------------------------------------------------------------*/

ssize_t ov_ice_stream_send(ov_ice *self, const char *session_uuid,
                           const int stream_id, uint8_t *buffer, size_t size) {

    if (!self || !session_uuid)
        return -1;

    ov_ice_session *session = ov_dict_get(self->sessions, session_uuid);
    return ov_ice_session_stream_send(session, stream_id, buffer, size);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_set_port_range(ov_ice *self, uint32_t min, uint32_t max) {

    if (!self)
        goto error;

    /* min 0: any free port. Otherwise min .. max, both included. */

    if ((0 != min) && ((max < min) || (max > UINT16_MAX))) {

        ov_log_error("ICE port range %" PRIu32 ":%" PRIu32 " is not valid", min,
                     max);
        goto error;
    }

    self->ports.min = min;
    self->ports.max = max;
    self->ports.next = min;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_event_loop *ov_ice_get_event_loop(const ov_ice *self) {

    if (!self)
        return NULL;
    return self->config.loop;
}

/*----------------------------------------------------------------------------*/

const char *ov_ice_get_fingerprint(const ov_ice *self) {

    if (!self)
        return NULL;
    return self->dtls.fingerprint;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_trickle_candidate(ov_ice *self, const char *session_uuid,
                              const char *ufrag, int stream_id,
                              const ov_ice_candidate *candidate) {

    if (!self || !session_uuid || !candidate)
        goto error;

    if (!self->config.callbacks.candidates.new)
        goto done;

    ov_ice_callback_enter(self);

    bool result = self->config.callbacks.candidates.new(
        self->config.callbacks.userdata, session_uuid, ufrag, stream_id,
        *candidate);

    ov_ice_callback_leave(self);

    return result;

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_trickle_end_of_candidates(ov_ice *self, const char *session_uuid,
                                      int stream_id) {

    if (!self || !session_uuid)
        goto error;

    if (!self->config.callbacks.candidates.end_of_candidates)
        goto done;

    ov_ice_callback_enter(self);

    bool result = self->config.callbacks.candidates.end_of_candidates(
        self->config.callbacks.userdata, session_uuid, stream_id);

    ov_ice_callback_leave(self);

    return result;

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_ice_session_state_callback(ov_ice *self, const char *session_uuid,
                                   ov_ice_state state) {

    if (!self || !session_uuid)
        return;

    if (!self->config.callbacks.session.state)
        return;

    ov_ice_callback_enter(self);

    self->config.callbacks.session.state(self->config.callbacks.userdata,
                                         session_uuid, state);

    ov_ice_callback_leave(self);
}

/*----------------------------------------------------------------------------*/

void ov_ice_stream_io_callback(ov_ice *self, const char *session_uuid,
                               int stream_id, uint8_t *buffer, size_t size) {

    if (!self || !session_uuid || !buffer)
        return;

    if (!self->config.callbacks.stream.io)
        return;

    ov_ice_callback_enter(self);

    self->config.callbacks.stream.io(self->config.callbacks.userdata,
                                     session_uuid, stream_id, buffer, size);

    ov_ice_callback_leave(self);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_drop_callback(ov_ice *self, const char *session_uuid) {

    if (!self || !session_uuid)
        goto error;

    if (self->config.callbacks.session.drop) {

        ov_ice_callback_enter(self);

        self->config.callbacks.session.drop(self->config.callbacks.userdata,
                                            session_uuid);

        ov_ice_callback_leave(self);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_ice_config ov_ice_get_config(const ov_ice *self) {

    if (!self)
        return (ov_ice_config){0};
    return self->config;
}

/*----------------------------------------------------------------------------*/

const ov_ice_config *ov_ice_config_of(const ov_ice *self) {

    static const ov_ice_config none = {0};

    if (!self)
        return &none;
    return &self->config;
}
