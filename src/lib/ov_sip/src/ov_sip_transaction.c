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
        @file           ov_sip_transaction.c
        @author         Markus Töpfer

        @date           2026-12-10

        The four transaction state machines of RFC 3261 section 17, as
        corrected by RFC 6026.

        Timers: each transaction has (at most) two points in time, the
        next retransmission (timer A, E, G) and the end of its current
        state (timer B, D, F, H, I, J, K, L, M). The layer uses ONE timer
        of the event loop, set to the earliest of all of them.

        ------------------------------------------------------------------------
*/
#include "../include/ov_sip_transaction.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include <ov_base/ov_random.h>
#include <ov_base/ov_utils.h>

#include "ov_sip_timer_internal.h"

#define OV_SIP_TRANSACTIONS_MAGIC_BYTE 0x7a11

#define IMPL_BUCKETS 1024

/* Timer G sends a final response which is no 2xx this often at most. The
 * client sends its INVITE again until it got a response, which is answered
 * with the response each time (17.2.1): whatever got lost is sent again
 * without them. Up to 64 * T1 they made each INVITE with a spoofed source
 * (UDP) one of 10 packets towards that address. */
#define IMPL_RESPONSE_RETRANSMITS 3

/* Retransmissions of a request which a server transaction answers with its
 * last response: a client retransmits at most 11 times (Timer E up to Timer F,
 * 64 * T1, with T2 between them; Timer A 7 times). Whatever comes beyond that
 * is absorbed: no source gets one response for each request it sends, from
 * the address of another one too. */
#define IMPL_REQUEST_ANSWERS 16

/* Stateless 503s (table or share of a source full) within one second: what
 * floods the table with spoofed sources gets no answer for each request */
#define IMPL_REJECTS_PER_SECOND 50

/*----------------------------------------------------------------------------*/

typedef enum {

    CLIENT_INVITE = 1,
    CLIENT_NON_INVITE,
    SERVER_INVITE,
    SERVER_NON_INVITE

} Kind;

/*----------------------------------------------------------------------------*/

/* The server transactions of one source address */
typedef struct Source {

    struct Source *next;
    size_t count;
    char host[OV_HOST_NAME_MAX];

} Source;

/*----------------------------------------------------------------------------*/

typedef struct Transaction {

    struct Transaction *next;
    struct Transaction *prev;
    struct Transaction *bucket_next;
    struct Transaction *id_next;

    uint64_t id;
    Kind kind;
    ov_sip_transaction_state state;

    /* what a message is matched with (17.1.3, 17.2.3) */
    char *key;

    /* a server transaction of a request without the magic cookie */
    bool rfc2543;

    ov_sip_message *request;

    /* client: the ACK for a final response which is no 2xx
     * server: the last response sent */
    ov_sip_message *last;

    ov_sip_peer peer;
    bool reliable;

    /* server: the counter of its source address */
    Source *source;

    void *context;

    /* points in time (monotonic, usec), 0 for none */
    uint64_t retransmit_at;
    uint64_t retransmit_interval;
    uint64_t timeout_at;

    /* retransmissions which could not be sent, one after the other */
    size_t send_failed;

    /* server INVITE: no provisional response extends timeout_at beyond it */
    uint64_t limit_at;

    /* server INVITE: retransmissions of the final response by Timer G */
    size_t retransmits;

    /* server: retransmissions of the request answered, IMPL_REQUEST_ANSWERS */
    size_t answered;

    /* client INVITE: the TU was told that the time for the final response
     * ran out (OV_SIP_TRANSACTION_EXPIRED), or cancelled it: provisional
     * responses do not extend timeout_at any more */
    bool expired;

} Transaction;

/*----------------------------------------------------------------------------*/

struct ov_sip_transactions {

    uint16_t magic_byte;
    ov_sip_transactions_config config;

    Transaction *first;
    Transaction *last;
    size_t count;

    Transaction *bucket[IMPL_BUCKETS];
    Transaction *id_bucket[IMPL_BUCKETS];
    Source *source_bucket[IMPL_BUCKETS];
    uint64_t seed;

    uint64_t next_id;

    uint32_t timer;
    uint64_t timer_at;

    /* The earliest deadline set since the timer was set last (0: none),
     * see schedule: nothing is searched for each message */
    uint64_t pending_at;

    /* times all transactions were searched for the earliest deadline */
    uint64_t scans;
    bool timer_failed;
    ov_sip_timer spare;

    /* stateless rejects within the second since reject_at */
    uint64_t reject_at;
    uint32_t rejects;

    size_t depth;
    bool freed;
};

static void transactions_release(ov_sip_transactions *self);

static void transactions_enter(ov_sip_transactions *self) { self->depth++; }

static void transactions_leave(ov_sip_transactions *self) {
    if ((0 == --self->depth) && self->freed)
        transactions_release(self);
}

/*----------------------------------------------------------------------------*/

static uint64_t now_usec(void) {

    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}

/*----------------------------------------------------------------------------*/

static bool is_reliable(ov_sip_transport_type type) {

    /* Not the function of the transport: the layer works with any
     * transport which sends for it, and without one too. */

    return (OV_SIP_TRANSPORT_TCP == type) || (OV_SIP_TRANSPORT_TLS == type);
}

/*----------------------------------------------------------------------------*/

static bool is_client(const Transaction *txn) {

    return (CLIENT_INVITE == txn->kind) || (CLIENT_NON_INVITE == txn->kind);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TABLE OF TRANSACTIONS
 *
 *      ------------------------------------------------------------------------
 */

static size_t bucket_of(const ov_sip_transactions *self, const char *key) {

    /* FNV-1a with a seed of the process: keys are (partly) chosen by
     * the peers */

    uint64_t hash = 0xcbf29ce484222325ULL ^ self->seed;

    for (const unsigned char *c = (const unsigned char *)key; *c; c++) {
        hash ^= *c;
        hash *= 0x100000001b3ULL;
    }

    hash ^= hash >> 32;

    return hash % IMPL_BUCKETS;
}

/*----------------------------------------------------------------------------*/

static Transaction *find_key(const ov_sip_transactions *self,
                             const char *key) {

    if (!key)
        return NULL;

    Transaction *txn = self->bucket[bucket_of(self, key)];

    while (txn) {

        if (0 == strcmp(txn->key, key))
            return txn;

        txn = txn->bucket_next;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static size_t id_bucket_of(uint64_t id) {

    uint64_t h = id ^ (id >> 16) ^ (id >> 32);
    return (size_t)(h % IMPL_BUCKETS);
}

/*----------------------------------------------------------------------------*/

static Transaction *find_id(const ov_sip_transactions *self, uint64_t id) {

    if (!self || (0 == id))
        return NULL;

    for (Transaction *txn = self->id_bucket[id_bucket_of(id)]; txn;
         txn = txn->id_next) {

        if (txn->id == id)
            return txn;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The counter of a source address, NULL if there is none */
static Source *source_find(const ov_sip_transactions *self, const char *host,
                           Source ***slot_out) {

    Source **slot = (Source **)&self->source_bucket[bucket_of(self, host)];

    while (*slot) {

        if (0 == strcmp((*slot)->host, host))
            break;

        slot = &(*slot)->next;
    }

    if (slot_out)
        *slot_out = slot;

    return *slot;
}

/*----------------------------------------------------------------------------*/

/* Whether a server transaction of a source address may be created */
static bool source_has_room(const ov_sip_transactions *self,
                            const ov_sip_peer *source) {

    if (!memchr(source->host, 0, sizeof(source->host)))
        return false;

    const Source *counter = source_find(self, source->host, NULL);

    return !counter || (counter->count < self->config.max_per_source);
}

/*----------------------------------------------------------------------------*/

/* A server transaction of its source address: counted */
static bool source_add(ov_sip_transactions *self, Transaction *txn) {

    Source **slot = NULL;
    Source *counter = source_find(self, txn->peer.host, &slot);

    if (!counter) {

        counter = calloc(1, sizeof(Source));
        if (!counter)
            return false;

        memcpy(counter->host, txn->peer.host, sizeof(counter->host));
        *slot = counter;
    }

    counter->count++;
    txn->source = counter;
    return true;
}

/*----------------------------------------------------------------------------*/

static void source_remove(ov_sip_transactions *self, Transaction *txn) {

    Source *counter = txn->source;
    txn->source = NULL;

    if (!counter)
        return;

    if (counter->count > 0)
        counter->count--;

    if (counter->count > 0)
        return;

    Source **slot = NULL;
    if (counter == source_find(self, counter->host, &slot))
        *slot = counter->next;

    free(counter);
}

/*----------------------------------------------------------------------------*/

static void transaction_free(Transaction *txn) {

    if (!txn)
        return;

    txn->request = ov_sip_message_free(txn->request);
    txn->last = ov_sip_message_free(txn->last);

    free(txn->key);
    free(txn);
}

/*----------------------------------------------------------------------------*/

static void unlink_transaction(ov_sip_transactions *self, Transaction *txn) {

    if (txn->prev) {
        txn->prev->next = txn->next;
    } else {
        self->first = txn->next;
    }

    if (txn->next) {
        txn->next->prev = txn->prev;
    } else {
        self->last = txn->prev;
    }

    Transaction **slot = &self->bucket[bucket_of(self, txn->key)];

    while (*slot) {

        if (*slot == txn) {
            *slot = txn->bucket_next;
            break;
        }

        slot = &(*slot)->bucket_next;
    }

    Transaction **id_slot = &self->id_bucket[id_bucket_of(txn->id)];

    while (*id_slot) {

        if (*id_slot == txn) {
            *id_slot = txn->id_next;
            txn->id_next = NULL;
            break;
        }

        id_slot = &(*id_slot)->id_next;
    }

    source_remove(self, txn);

    self->count--;
}

/*----------------------------------------------------------------------------*/

static void terminate(ov_sip_transactions *self, Transaction *txn) {

    unlink_transaction(self, txn);
    transaction_free(txn);
}

/*----------------------------------------------------------------------------*/

/* A new transaction, key is taken over (and freed on error) */
static Transaction *transaction_create(ov_sip_transactions *self, Kind kind,
                                       char *key,
                                       const ov_sip_message *request,
                                       const ov_sip_peer *peer) {

    Transaction *txn = NULL;

    if (!key)
        goto error;

    txn = calloc(1, sizeof(Transaction));
    if (!txn)
        goto error;

    txn->request = ov_sip_message_copy(request);
    if (!txn->request)
        goto error;

    txn->key = key;
    txn->kind = kind;
    txn->peer = *peer;
    txn->reliable = is_reliable(peer->transport);

    self->next_id++;
    txn->id = self->next_id;

    txn->prev = self->last;

    if (self->last) {
        self->last->next = txn;
    } else {
        self->first = txn;
    }

    self->last = txn;

    size_t bucket = bucket_of(self, key);

    txn->bucket_next = self->bucket[bucket];
    self->bucket[bucket] = txn;

    size_t id_bkt = id_bucket_of(txn->id);
    txn->id_next = self->id_bucket[id_bkt];
    self->id_bucket[id_bkt] = txn;

    self->count++;

    return txn;

error:
    free(key);
    free(txn);
    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      KEYS
 *
 *      ------------------------------------------------------------------------
 */

static char *key_format(const char *format, ...)
    __attribute__((format(printf, 1, 2)));

static char *key_format(const char *format, ...) {

    char *key = NULL;

    va_list args;
    va_list copy;

    va_start(args, format);
    va_copy(copy, args);

    int bytes = vsnprintf(NULL, 0, format, args);

    if (bytes > 0) {

        key = calloc(1, (size_t)bytes + 1);

        if (key && (bytes != vsnprintf(key, (size_t)bytes + 1, format, copy))) {
            free(key);
            key = NULL;
        }
    }

    va_end(copy);
    va_end(args);

    return key;
}

/*----------------------------------------------------------------------------*/

static bool has_magic_cookie(ov_memory_pointer branch) {

    const size_t len = strlen(OV_SIP_BRANCH_COOKIE);

    return branch.start && (branch.length > len) &&
           (0 == memcmp(branch.start, OV_SIP_BRANCH_COOKIE, len));
}

/*----------------------------------------------------------------------------*/

static ov_memory_pointer branch_of(const ov_sip_via *via) {

    const ov_sip_param *branch = ov_sip_params_get(&via->params, "branch");

    if (!branch || !branch->value.start)
        return (ov_memory_pointer){0};

    return branch->value;
}

/*----------------------------------------------------------------------------*/

/* Key of the client transaction of a request or response (17.1.3):
 * the branch of the topmost Via and the method of CSeq. */
static char *client_key(const ov_sip_message *msg) {

    ov_sip_via via = {0};
    ov_sip_cseq cseq = {0};

    if (!ov_sip_message_get_via(msg, &via) ||
        !ov_sip_message_get_cseq(msg, &cseq))
        return NULL;

    ov_memory_pointer branch = branch_of(&via);

    if (!branch.start || (0 == branch.length))
        return NULL;

    char *key = key_format("c|%.*s|%.*s", (int)branch.length,
                           (const char *)branch.start, (int)cseq.method.length,
                           (const char *)cseq.method.start);
    /* Via branch is a case-insensitive token (RFC 3261 7.3.1) */
    if (key) {
        char *end = strchr(key + 2, '|');
        for (char *c = key + 2; end && (c < end); c++)
            *c = (char)tolower((unsigned char)*c);
    }
    return key;
}

/*----------------------------------------------------------------------------*/

static ov_memory_pointer tag_of(const ov_sip_address *address) {

    const ov_sip_param *tag = ov_sip_params_get(&address->params, "tag");

    if (!tag || !tag->value.start)
        return (ov_memory_pointer){.start = (const uint8_t *)"", .length = 0};

    return tag->value;
}

/*----------------------------------------------------------------------------*/

/* Key of the server transaction of a request (17.2.3).
 *
 * With the magic cookie: branch, sent-by and method, where an ACK is of
 * the transaction of its INVITE.
 *
 * Without (RFC 2543): Request-URI, From tag, Call-ID, CSeq number, the
 * topmost Via and the method. The To tag is no part of the key, as the
 * one of an ACK is the one of the response: it is compared on its own.
 *
 * method       NULL for the method of the request */
static char *server_key(const ov_sip_message *msg, const char *method,
                        bool *rfc2543) {

    ov_sip_via via = {0};
    ov_memory_pointer m = {0};

    if (!ov_sip_message_get_via(msg, &via) || !ov_sip_message_method(msg, &m))
        return NULL;

    if (method) {

        m = ov_sip_pointer_from_string(method);

    } else if (ov_sip_pointer_equals(m, OV_SIP_METHOD_ACK)) {

        m = ov_sip_pointer_from_string(OV_SIP_METHOD_INVITE);
    }

    ov_memory_pointer branch = branch_of(&via);

    if (has_magic_cookie(branch)) {

        if (rfc2543)
            *rfc2543 = false;

        char *key =
            key_format("s|%.*s|%.*s:%u|%.*s", (int)branch.length,
                       (const char *)branch.start, (int)via.host.length,
                       (const char *)via.host.start, via.port, (int)m.length,
                       (const char *)m.start);

        /* branch and sent-by are compared without case (RFC 3261 7.3.1) */

        if (key) {

            char *end = strrchr(key, '|');

            for (char *c = key + 2; end && (c < end); c++)
                *c = (char)tolower((unsigned char)*c);
        }

        return key;
    }

    if (rfc2543)
        *rfc2543 = true;

    ov_sip_address from = {0};
    ov_sip_cseq cseq = {0};
    ov_memory_pointer call_id = {0};
    ov_sip_value_iterator iter = {0};
    ov_memory_pointer top_via = {0};

    if (!ov_sip_message_get_from(msg, &from) ||
        !ov_sip_message_get_cseq(msg, &cseq) ||
        !ov_sip_message_get_call_id(msg, &call_id) ||
        !ov_sip_message_value_next(msg, OV_SIP_VIA, &iter, &top_via))
        return NULL;

    ov_memory_pointer from_tag = tag_of(&from);

    /* Each part which may hold a '|' (an URI, a quoted tag, a Call-ID, a
     * Via with a quoted parameter) is written with its length in front.
     * Joined with '|' alone, requests which differ in two of the parts
     * (tag "x|t" and Call-ID "c", tag "x" and Call-ID "t|c") had the same
     * key, the second was taken as a retransmission of the first.
     *
     * (The keys of RFC 3261 above need none: sent-by and method hold no
     * '|', what is in front of the last two '|' is the branch.) */

    return key_format(
        "o|%zu:%.*s|%zu:%.*s|%zu:%.*s|%u|%zu:%.*s|%.*s",
        msg->request.uri.length, (int)msg->request.uri.length,
        (const char *)msg->request.uri.start, from_tag.length,
        (int)from_tag.length, (const char *)from_tag.start, call_id.length,
        (int)call_id.length, (const char *)call_id.start, cseq.number,
        top_via.length, (int)top_via.length, (const char *)top_via.start,
        (int)m.length, (const char *)m.start);
}

/*----------------------------------------------------------------------------*/

static bool to_tag_matches(const ov_sip_message *a, const ov_sip_message *b) {

    ov_sip_address to_a = {0};
    ov_sip_address to_b = {0};

    if (!ov_sip_message_get_to(a, &to_a) || !ov_sip_message_get_to(b, &to_b))
        return false;

    return ov_sip_pointer_match(tag_of(&to_a), tag_of(&to_b));
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TIMER
 *
 *      ------------------------------------------------------------------------
 */

static bool timer_callback(uint32_t id, void *data);

/*----------------------------------------------------------------------------*/

/* Set the timer of the loop to at, which replaces the one which was set */
static void timer_set_at(ov_sip_transactions *self, uint64_t at) {

    if (OV_TIMER_INVALID != self->timer) {

        ov_event_loop_timer_unset(self->config.loop, self->timer, NULL);
        self->timer = OV_TIMER_INVALID;
        self->timer_at = 0;
    }

    self->timer_failed = false;

    if (0 == at)
        return;

    uint64_t now = now_usec();
    uint64_t relative = (at > now) ? (at - now) : 1;

    self->timer = ov_sip_timer_set(&self->spare, relative, self,
                                   timer_callback);

    self->timer_failed = (OV_TIMER_INVALID == self->timer);

    if (self->timer_failed) {

        ov_log_error("SIP transactions: no timer, retransmissions and "
                     "timeouts are not done until the next message");
        return;
    }

    self->timer_at = at;
}

/*----------------------------------------------------------------------------*/

/* Set the timer of the loop to the earliest point in time any transaction
 * waits for, searched within all of them. Done when the timer expired only
 * (and if there is no timer): a deadline which moved later, or of a
 * transaction which is gone, makes the timer expire too early, which finds
 * nothing to do and sets it again. */
static void schedule_all(ov_sip_transactions *self) {

    uint64_t earliest = 0;

    self->scans++;
    self->pending_at = 0;

    for (Transaction *txn = self->first; txn; txn = txn->next) {

        if ((0 != txn->retransmit_at) &&
            ((0 == earliest) || (txn->retransmit_at < earliest)))
            earliest = txn->retransmit_at;

        if ((0 != txn->timeout_at) &&
            ((0 == earliest) || (txn->timeout_at < earliest)))
            earliest = txn->timeout_at;
    }

    if ((OV_TIMER_INVALID != self->timer) && (earliest == self->timer_at))
        return;

    timer_set_at(self, earliest);
}

/*----------------------------------------------------------------------------*/

/* The timer for the deadlines set since it was set last (see set_timeout,
 * set_retransmit): moved to an earlier one only. O(1), as it is done for
 * each message received (also for each one rejected statelessly). */
static void schedule(ov_sip_transactions *self) {

    ov_sip_timer_restore(&self->spare);

    /* A timer which could not be set lost the deadlines it was for */
    if (self->timer_failed) {
        schedule_all(self);
        return;
    }

    uint64_t earliest = self->pending_at;
    self->pending_at = 0;

    /* Nothing waits any more */
    if (0 == self->count) {
        timer_set_at(self, 0);
        return;
    }

    if (0 == earliest)
        return;

    if ((OV_TIMER_INVALID != self->timer) && (earliest >= self->timer_at))
        return;

    timer_set_at(self, earliest);
}

/*----------------------------------------------------------------------------*/

static void deadline_noted(ov_sip_transactions *self, uint64_t at) {

    if ((0 != at) && ((0 == self->pending_at) || (at < self->pending_at)))
        self->pending_at = at;
}

static void set_timeout(ov_sip_transactions *self, Transaction *txn,
                        uint64_t at) {

    txn->timeout_at = at;
    deadline_noted(self, at);
}

static void set_retransmit(ov_sip_transactions *self, Transaction *txn,
                           uint64_t at) {

    txn->retransmit_at = at;
    deadline_noted(self, at);
}

/*----------------------------------------------------------------------------*/

static bool send_message(ov_sip_transactions *self, Transaction *txn,
                         const ov_sip_message *msg) {

    return self->config.transport.send(self->config.transport.userdata, msg,
                                       &txn->peer);
}

/*----------------------------------------------------------------------------*/

/* Time an INVITE has for its final response, counted from the last
 * provisional one (Timer C, RFC 3261 16.6: more than 3 minutes), and the
 * time a server transaction has with all of its provisional responses */

static uint64_t invite_time(const ov_sip_transactions *self) {

    return 360 * self->config.timer.t1_usec;
}

/*----------------------------------------------------------------------------*/

static uint64_t invite_time_total(const ov_sip_transactions *self) {

    return 4 * invite_time(self);
}

/*----------------------------------------------------------------------------*/

/* The time for the final response of an INVITE in Proceeding ran out. The
 * transaction is still there when the TU is told: it answers a server
 * transaction, or sends the CANCEL for a client one. */
static void expire(ov_sip_transactions *self, Transaction *txn) {

    uint64_t id = txn->id;
    void *context = txn->context;
    bool client = is_client(txn);

    if (client) {

        /* The response for the CANCEL, or a 2xx which crossed it, is
         * waited for (9.1) */

        txn->expired = true;
        set_timeout(self, txn, now_usec() + 64 * self->config.timer.t1_usec);
    }

    self->config.tu.error(self->config.tu.userdata, id, context, client,
                          OV_SIP_TRANSACTION_EXPIRED);

    if (client || self->freed)
        return;

    /* Not answered by the TU */

    txn = find_id(self, id);

    if (txn && (OV_SIP_TRANSACTION_PROCEEDING == txn->state))
        terminate(self, txn);
}

/*----------------------------------------------------------------------------*/

/* The transaction failed: it is gone before the TU is told */
static void fail(ov_sip_transactions *self, Transaction *txn,
                 ov_sip_transaction_error error) {

    uint64_t id = txn->id;
    void *context = txn->context;
    bool client = is_client(txn);
    bool tell = client || (SERVER_INVITE == txn->kind);

    terminate(self, txn);

    if (tell)
        self->config.tu.error(self->config.tu.userdata, id, context, client,
                              error);
}

/*----------------------------------------------------------------------------*/

static void retransmit(ov_sip_transactions *self, Transaction *txn,
                       uint64_t now) {

    const ov_sip_message *msg = NULL;

    switch (txn->kind) {

    case CLIENT_INVITE:

        /* Timer A: the INVITE, in Calling only, each time after twice
         * the time */

        if (OV_SIP_TRANSACTION_CALLING != txn->state) {
            txn->retransmit_at = 0;
            return;
        }

        msg = txn->request;
        txn->retransmit_interval *= 2;
        break;

    case CLIENT_NON_INVITE:

        /* Timer E: the request, in Trying each time after twice the
         * time up to T2, in Proceeding each T2 */

        if (OV_SIP_TRANSACTION_TRYING == txn->state) {

            txn->retransmit_interval *= 2;

            if (txn->retransmit_interval > self->config.timer.t2_usec)
                txn->retransmit_interval = self->config.timer.t2_usec;

        } else if (OV_SIP_TRANSACTION_PROCEEDING == txn->state) {

            txn->retransmit_interval = self->config.timer.t2_usec;

        } else {

            txn->retransmit_at = 0;
            return;
        }

        msg = txn->request;
        break;

    case SERVER_INVITE:

        /* Timer G: the final response which is no 2xx, until the ACK */

        if ((OV_SIP_TRANSACTION_COMPLETED != txn->state) ||
            (txn->retransmits >= IMPL_RESPONSE_RETRANSMITS)) {
            txn->retransmit_at = 0;
            return;
        }

        txn->retransmits++;
        msg = txn->last;
        txn->retransmit_interval *= 2;

        if (txn->retransmit_interval > self->config.timer.t2_usec)
            txn->retransmit_interval = self->config.timer.t2_usec;

        break;

    default:
        txn->retransmit_at = 0;
        return;
    }

    set_retransmit(self, txn, now + txn->retransmit_interval);

    if (msg && send_message(self, txn, msg)) {
        txn->send_failed = 0;
        return;
    }

    /* Retransmissions are there because messages get lost: one which is not
     * sent (a full buffer, a route which is changed) is one of them */

    if (!msg || (++txn->send_failed >= OV_SIP_SEND_FAILURES_MAX))
        fail(self, txn, OV_SIP_TRANSACTION_TRANSPORT_ERROR);
}

/*----------------------------------------------------------------------------*/

static void timeout(ov_sip_transactions *self, Transaction *txn) {

    switch (txn->state) {

    case OV_SIP_TRANSACTION_CALLING:
    case OV_SIP_TRANSACTION_TRYING:
    case OV_SIP_TRANSACTION_PROCEEDING:

        if ((OV_SIP_TRANSACTION_PROCEEDING == txn->state) && !txn->expired &&
            ((CLIENT_INVITE == txn->kind) || (SERVER_INVITE == txn->kind))) {
            expire(self, txn);
            return;
        }

        /* Timer B and F: no (final) response */

        if (is_client(txn)) {
            fail(self, txn, OV_SIP_TRANSACTION_TIMEOUT);
            return;
        }

        break;

    case OV_SIP_TRANSACTION_COMPLETED:

        /* Timer H: no ACK. (Timer D, J, K just end the transaction.) */

        if (SERVER_INVITE == txn->kind) {
            fail(self, txn, OV_SIP_TRANSACTION_TIMEOUT);
            return;
        }

        break;

    default:

        /* Timer I, L, M */
        break;
    }

    terminate(self, txn);
}

/*----------------------------------------------------------------------------*/

static bool timer_callback(uint32_t id, void *data) {

    UNUSED(id);

    ov_sip_transactions *self = ov_sip_transactions_cast(data);
    if (!self)
        return false;

    self->timer = OV_TIMER_INVALID;
    self->timer_at = 0;

    transactions_enter(self);

    uint64_t now = now_usec();

    /* The ids of all transactions which are due: the TU is called and
     * may start or drop any transaction meanwhile. */

    uint64_t *due = NULL;
    size_t count = 0;

    if (self->count > 0)
        due = calloc(self->count, sizeof(uint64_t));

    for (Transaction *txn = self->first; due && txn; txn = txn->next) {

        if (((0 != txn->retransmit_at) && (txn->retransmit_at <= now)) ||
            ((0 != txn->timeout_at) && (txn->timeout_at <= now)))
            due[count++] = txn->id;
    }

    for (size_t i = 0; i < count && !self->freed; i++) {

        Transaction *txn = find_id(self, due[i]);
        if (!txn)
            continue;

        /* The end of the state first: what ends is not sent again */

        if ((0 != txn->timeout_at) && (txn->timeout_at <= now)) {
            timeout(self, txn);
            continue;
        }

        if ((0 != txn->retransmit_at) && (txn->retransmit_at <= now))
            retransmit(self, txn, now);
    }

    free(due);

    if (!self->freed)
        schedule_all(self);

    transactions_leave(self);
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_sip_transactions *ov_sip_transactions_cast(const void *self) {

    if (!self)
        return NULL;

    if (ov_magic_u16(self) == OV_SIP_TRANSACTIONS_MAGIC_BYTE)
        return (ov_sip_transactions *)self;

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The timer which was not to be had */
static void timer_wake(void *owner) {

    ov_sip_transactions *self = ov_sip_transactions_cast(owner);

    if (self && self->timer_failed)
        schedule_all(self);
}

/*----------------------------------------------------------------------------*/

ov_sip_transactions *
ov_sip_transactions_create(ov_sip_transactions_config config) {

    if (!config.loop || !config.transport.send || !config.tu.request ||
        !config.tu.response || !config.tu.error)
        return NULL;

    if (0 == config.timer.t1_usec)
        config.timer.t1_usec = OV_SIP_TIMER_T1_USEC;

    if (0 == config.timer.t2_usec)
        config.timer.t2_usec = OV_SIP_TIMER_T2_USEC;

    if (0 == config.timer.t4_usec)
        config.timer.t4_usec = OV_SIP_TIMER_T4_USEC;

    if (0 == config.timer.d_usec)
        config.timer.d_usec = OV_SIP_TIMER_D_USEC;

    if (config.timer.t2_usec < config.timer.t1_usec)
        config.timer.t2_usec = config.timer.t1_usec;

    if (0 == config.max)
        config.max = OV_SIP_TRANSACTIONS_MAX_DEFAULT;

    /* (no limit of its own by default: behind a proxy all requests come
     * from one address) */
    if ((0 == config.max_per_source) || (config.max_per_source > config.max))
        config.max_per_source = config.max;

    ov_sip_transactions *self = calloc(1, sizeof(ov_sip_transactions));
    if (!self)
        return NULL;

    self->magic_byte = OV_SIP_TRANSACTIONS_MAGIC_BYTE;
    self->config = config;
    self->seed = ov_random_uint64();
    self->timer = OV_TIMER_INVALID;

    ov_sip_timer_init(&self->spare, config.loop, self, timer_wake);

    return self;
}

/*----------------------------------------------------------------------------*/

static void transactions_release(ov_sip_transactions *self) {

    ov_sip_timer_clear(&self->spare);

    if (OV_TIMER_INVALID != self->timer) {
        ov_event_loop_timer_unset(self->config.loop, self->timer, NULL);
        self->timer = OV_TIMER_INVALID;
    }

    Transaction *txn = self->first;

    while (txn) {

        Transaction *next = txn->next;
        transaction_free(txn);
        txn = next;
    }

    for (size_t i = 0; i < IMPL_BUCKETS; i++) {

        while (self->source_bucket[i]) {
            Source *next = self->source_bucket[i]->next;
            free(self->source_bucket[i]);
            self->source_bucket[i] = next;
        }
    }

    self->magic_byte = 0;
    free(self);
}

/*----------------------------------------------------------------------------*/

ov_sip_transactions *ov_sip_transactions_free(ov_sip_transactions *self) {

    if (!ov_sip_transactions_cast(self))
        return self;

    if (OV_TIMER_INVALID != self->timer) {
        ov_event_loop_timer_unset(self->config.loop, self->timer, NULL);
        self->timer = OV_TIMER_INVALID;
    }

    self->freed = true;
    self->magic_byte = 0;

    if (self->depth > 0)
        return NULL;

    transactions_release(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

size_t ov_sip_transactions_count(const ov_sip_transactions *self) {

    if (!ov_sip_transactions_cast(self))
        return 0;

    return self->count;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CLIENT
 *
 *      ------------------------------------------------------------------------
 */

uint64_t ov_sip_transactions_request(ov_sip_transactions *self,
                                     const ov_sip_message *request,
                                     const ov_sip_peer *peer, void *context) {

    if (!ov_sip_transactions_cast(self) || !request || !peer)
        return 0;

    if (ov_sip_message_is_response(request) ||
        ov_sip_message_method_is(request, OV_SIP_METHOD_ACK))
        return 0;

    if (!ov_sip_message_validate(request, NULL))
        return 0;

    ov_sip_via via = {0};

    if (!ov_sip_message_get_via(request, &via) ||
        !has_magic_cookie(branch_of(&via)))
        return 0;

    if (self->count >= self->config.max)
        return 0;

    char *key = client_key(request);

    /* The branch is to be unique: a second transaction with the key of
     * another one would take its responses */

    if (!key || find_key(self, key)) {
        free(key);
        return 0;
    }

    bool invite = ov_sip_message_method_is(request, OV_SIP_METHOD_INVITE);

    Transaction *txn = transaction_create(
        self, invite ? CLIENT_INVITE : CLIENT_NON_INVITE, key, request, peer);

    if (!txn)
        return 0;

    txn->context = context;
    txn->state =
        invite ? OV_SIP_TRANSACTION_CALLING : OV_SIP_TRANSACTION_TRYING;

    if (!send_message(self, txn, txn->request)) {
        terminate(self, txn);
        return 0;
    }

    uint64_t now = now_usec();

    /* Timer A / E, over unreliable transports only. Timer B / F. */

    if (!txn->reliable) {
        txn->retransmit_interval = self->config.timer.t1_usec;
        set_retransmit(self, txn, now + txn->retransmit_interval);
    }

    set_timeout(self, txn, now + 64 * self->config.timer.t1_usec);

    uint64_t id = txn->id;

    schedule(self);

    return id;
}

/*----------------------------------------------------------------------------*/

/* The ACK for a final response which is no 2xx (17.1.1.3) */
static ov_sip_message *create_ack(const ov_sip_message *request,
                                  const ov_sip_message *response) {

    ov_sip_message *ack = NULL;
    char *uri = NULL;

    ov_sip_cseq cseq = {0};
    ov_sip_value_iterator iter = {0};
    ov_memory_pointer top_via = {0};

    const ov_sip_header *from = ov_sip_message_header(request, OV_SIP_FROM);
    const ov_sip_header *call_id =
        ov_sip_message_header(request, OV_SIP_CALL_ID);
    const ov_sip_header *to = ov_sip_message_header(response, OV_SIP_TO);

    if (!from || !call_id || !to ||
        !ov_sip_message_get_cseq(request, &cseq) ||
        !ov_sip_message_value_next(request, OV_SIP_VIA, &iter, &top_via))
        goto error;

    uri = ov_sip_pointer_dup(request->request.uri);
    if (!uri)
        goto error;

    ack = ov_sip_create_request(request->config, OV_SIP_VERSION,
                                OV_SIP_METHOD_ACK, uri);
    if (!ack)
        goto error;

    /* A single Via, the topmost one of the request */

    if (!ov_sip_message_add_ptr_header(ack, OV_SIP_VIA, &top_via))
        goto error;

    /* The Route of the request */

    size_t index = 0;
    const ov_sip_header *route = NULL;

    while ((route = ov_sip_message_header_next(request, OV_SIP_ROUTE,
                                               &index))) {

        if (!ov_sip_message_add_header_copy(ack, route))
            goto error;
    }

    if (!ov_sip_message_add_header(ack, OV_SIP_MAX_FORWARDS, "70") ||
        !ov_sip_message_add_header_copy(ack, from) ||
        !ov_sip_message_add_header_copy(ack, to) ||
        !ov_sip_message_add_header_copy(ack, call_id) ||
        !ov_sip_message_add_header_format(ack, OV_SIP_CSEQ, "%u %s",
                                          cseq.number, OV_SIP_METHOD_ACK))
        goto error;

    free(uri);

    return ov_sip_message_finish(ack, NULL, (ov_memory_pointer){0});

error:
    free(uri);
    ov_sip_message_free(ack);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void pass_response(ov_sip_transactions *self, uint64_t id,
                          void *context, const ov_sip_message *response,
                          const ov_sip_peer *source) {

    /* The state of the transaction is set already: the TU may do
     * whatever it wants with the layer, the transaction included. */

    self->config.tu.response(self->config.tu.userdata, id, context, response,
                             source);
}

/*----------------------------------------------------------------------------*/

static void client_invite_response(ov_sip_transactions *self,
                                   Transaction *txn,
                                   const ov_sip_message *response,
                                   const ov_sip_peer *source) {

    uint32_t code = response->status.code;
    uint64_t now = now_usec();

    uint64_t id = txn->id;
    void *context = txn->context;

    switch (txn->state) {

    case OV_SIP_TRANSACTION_CALLING:
    case OV_SIP_TRANSACTION_PROCEEDING:

        txn->retransmit_at = 0;

        if (code < 200) {

            /* Timer B ends on 1xx; bound Proceeding with Timer C (180 s at
             * default T1=500ms, RFC 3261 16.7) so stalled txns cannot pin slots. */

            txn->state = OV_SIP_TRANSACTION_PROCEEDING;

            if (!txn->expired)
                set_timeout(self, txn, now + invite_time(self));

        } else if (code < 300) {

            /* RFC 6026: Accepted, to take the retransmissions of the 2xx
             * (and those of other branches) for timer M */

            txn->state = OV_SIP_TRANSACTION_ACCEPTED;
            set_timeout(self, txn, now + 64 * self->config.timer.t1_usec);

        } else {

            /* The ACK is sent by the transaction, for timer D the
             * retransmissions of the response are answered with it */

            txn->state = OV_SIP_TRANSACTION_COMPLETED;
            set_timeout(self, txn,
                        txn->reliable ? now : now + self->config.timer.d_usec);

            txn->last = ov_sip_message_free(txn->last);
            txn->last = create_ack(txn->request, response);

            /* Not sent: the response is there nevertheless (the call needs it,
             * a 407 is answered with credentials), and its retransmission is
             * answered with the ACK again */
            if (!txn->last || !send_message(self, txn, txn->last))
                ov_log_error("SIP: ACK of a response %u not sent", code);
        }

        pass_response(self, id, context, response, source);
        return;

    case OV_SIP_TRANSACTION_COMPLETED:

        if ((code >= 300) && txn->last && !send_message(self, txn, txn->last))
            ov_log_error("SIP: ACK of a response %u not sent", code);

        return;

    case OV_SIP_TRANSACTION_ACCEPTED:

        if ((code >= 200) && (code < 300))
            pass_response(self, id, context, response, source);

        return;

    default:
        return;
    }
}

/*----------------------------------------------------------------------------*/

static void client_non_invite_response(ov_sip_transactions *self,
                                       Transaction *txn,
                                       const ov_sip_message *response,
                                       const ov_sip_peer *source) {

    uint32_t code = response->status.code;
    uint64_t now = now_usec();

    uint64_t id = txn->id;
    void *context = txn->context;

    switch (txn->state) {

    case OV_SIP_TRANSACTION_TRYING:
    case OV_SIP_TRANSACTION_PROCEEDING:

        if (code < 200) {

            txn->state = OV_SIP_TRANSACTION_PROCEEDING;

        } else {

            /* Timer K: to take the retransmissions of the response */

            txn->state = OV_SIP_TRANSACTION_COMPLETED;
            txn->retransmit_at = 0;
            set_timeout(self, txn,
                        txn->reliable ? now : now + self->config.timer.t4_usec);
        }

        pass_response(self, id, context, response, source);
        return;

    default:
        return;
    }
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SERVER
 *
 *      ------------------------------------------------------------------------
 */

static void send_stateless(ov_sip_transactions *self,
                           const ov_sip_message *request, uint16_t code,
                           const ov_sip_peer *source) {

    uint64_t now = now_usec();

    if ((0 == self->reject_at) || (now < self->reject_at) ||
        (now - self->reject_at >= 1000000)) {
        self->reject_at = now;
        self->rejects = 0;
    }

    if (self->rejects >= IMPL_REJECTS_PER_SECOND) return;
    self->rejects++;

    ov_sip_message *response =
        ov_sip_message_create_response(request, code, NULL, NULL);

    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});

    if (!response)
        return;

    ov_sip_peer peer = *source;

    self->config.transport.send(self->config.transport.userdata, response,
                                &peer);

    ov_sip_message_free(response);
}

/*----------------------------------------------------------------------------*/

/* A request for a server transaction which exists: a retransmission, or
 * the ACK of an INVITE */
static void server_request(ov_sip_transactions *self, Transaction *txn,
                           const ov_sip_message *request,
                           const ov_sip_peer *source) {

    uint64_t now = now_usec();

    if (ov_sip_message_method_is(request, OV_SIP_METHOD_ACK)) {

        if (SERVER_INVITE != txn->kind)
            return;

        switch (txn->state) {

        case OV_SIP_TRANSACTION_COMPLETED:

            /* Timer I: to take the retransmissions of the ACK */

            txn->state = OV_SIP_TRANSACTION_CONFIRMED;
            txn->retransmit_at = 0;
            set_timeout(self, txn,
                        txn->reliable ? now : now + self->config.timer.t4_usec);

            schedule(self);
            return;

        case OV_SIP_TRANSACTION_ACCEPTED:

            /* RFC 6026: the ACK of a 2xx is one for the TU */

            self->config.tu.request(self->config.tu.userdata, 0, request,
                                    source);
            return;

        default:
            return;
        }
    }

    switch (txn->state) {

    case OV_SIP_TRANSACTION_PROCEEDING:
    case OV_SIP_TRANSACTION_COMPLETED:

        /* The last response again. Not sent is like lost, see retransmit. */

        if (!txn->last || (txn->answered >= IMPL_REQUEST_ANSWERS))
            return;

        txn->answered++;

        if (send_message(self, txn, txn->last))
            txn->send_failed = 0;
        else if (++txn->send_failed >= OV_SIP_SEND_FAILURES_MAX)
            fail(self, txn, OV_SIP_TRANSACTION_TRANSPORT_ERROR);

        return;

    default:

        /* Trying: no response yet. Accepted, Confirmed: absorbed. */
        return;
    }
}

/*----------------------------------------------------------------------------*/

/* How long a server transaction absorbs retransmissions once it answered
 * (Timer H, J): 64 * T1, but 8 * T1 with half of the table taken, as
 * transactions which wait for nothing but a retransmission take the slots
 * of new requests of a flood */
static uint64_t completed_time(const ov_sip_transactions *self) {

    if (self->count >= self->config.max / 2)
        return 8 * self->config.timer.t1_usec;

    return 64 * self->config.timer.t1_usec;
}

/*----------------------------------------------------------------------------*/

static void server_new_request(ov_sip_transactions *self,
                               const ov_sip_message *request, char *key,
                               bool rfc2543, const ov_sip_peer *source) {

    /* The table is full, or the share of the source address: what one
     * address sends can not take every slot */

    /* Some are kept for the requests of this side: whoever floods it must not
     * end its registration */
    const size_t reserved = self->config.max / 8;

    if ((self->count >= self->config.max - reserved) ||
        !source_has_room(self, source)) {

        free(key);
        send_stateless(self, request, 503, source);
        return;
    }

    bool invite = ov_sip_message_method_is(request, OV_SIP_METHOD_INVITE);

    Transaction *txn = transaction_create(
        self, invite ? SERVER_INVITE : SERVER_NON_INVITE, key, request, source);

    if (!txn)
        return;

    if (!source_add(self, txn)) {
        terminate(self, txn);
        return;
    }

    txn->rfc2543 = rfc2543;

    uint64_t id = txn->id;

    uint64_t now = now_usec();
    uint64_t stall_non_invite = 64 * self->config.timer.t1_usec;

    if (invite) {

        /* 100 at once: nobody knows whether the TU answers within
         * 200 ms (17.2.1) */

        txn->state = OV_SIP_TRANSACTION_PROCEEDING;
        set_timeout(self, txn, now + invite_time(self));
        txn->limit_at = now + invite_time_total(self);

        txn->last = ov_sip_message_create_response(request, 100, NULL, NULL);
        txn->last =
            ov_sip_message_finish(txn->last, NULL, (ov_memory_pointer){0});

        if (txn->last && !send_message(self, txn, txn->last)) {
            terminate(self, txn);
            return;
        }

    } else {

        txn->state = OV_SIP_TRANSACTION_TRYING;
        set_timeout(self, txn, now + stall_non_invite);
    }

    self->config.tu.request(self->config.tu.userdata, id, request, source);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transactions_receive(ov_sip_transactions *self,
                                 const ov_sip_message *msg,
                                 const ov_sip_peer *source) {

    char *key = NULL;
    bool result = false;

    if (!ov_sip_transactions_cast(self) || !msg || !source)
        return false;

    transactions_enter(self);

    if (!ov_sip_message_validate(msg, NULL))
        goto done;

    if (ov_sip_message_is_response(msg)) {

        key = client_key(msg);

        Transaction *txn = find_key(self, key);

        /* A response without transaction is dropped (RFC 6026 7.3) */

        if (!txn)
            goto done;

        if (CLIENT_INVITE == txn->kind) {
            client_invite_response(self, txn, msg, source);
        } else {
            client_non_invite_response(self, txn, msg, source);
        }

        result = true;
        goto done;
    }

    bool rfc2543 = false;
    bool ack = ov_sip_message_method_is(msg, OV_SIP_METHOD_ACK);

    key = server_key(msg, NULL, &rfc2543);
    if (!key)
        goto done;

    Transaction *txn = find_key(self, key);

    if (txn && rfc2543) {

        /* RFC 2543: the To tag is the one of the request, for an ACK
         * the one of the response sent (17.2.3) */

        const ov_sip_message *other = ack ? txn->last : txn->request;

        if (!other || !to_tag_matches(msg, other))
            txn = NULL;
    }

    result = true;

    if (txn) {

        server_request(self, txn, msg, source);

    } else if (ack) {

        /* The ACK of a 2xx, which is no part of a transaction */

        self->config.tu.request(self->config.tu.userdata, 0, msg, source);

    } else {

        server_new_request(self, msg, key, rfc2543, source);
        key = NULL;
    }

done:
    free(key);

    if (!self->freed)
        schedule(self);

    transactions_leave(self);
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transactions_respond(ov_sip_transactions *self,
                                 uint64_t transaction,
                                 const ov_sip_message *response) {

    Transaction *txn = find_id(ov_sip_transactions_cast(self), transaction);

    if (!txn || is_client(txn) || !ov_sip_message_is_response(response))
        return false;

    uint32_t code = response->status.code;
    uint64_t now = now_usec();

    if ((code < 100) || (code > 699))
        return false;

    bool invite = (SERVER_INVITE == txn->kind);

    if (invite && (OV_SIP_TRANSACTION_ACCEPTED == txn->state)) {

        /* The 2xx again, sent by the TU until it gets the ACK */

        if ((code < 200) || (code >= 300))
            return false;

        return send_message(self, txn, response);
    }

    if ((OV_SIP_TRANSACTION_TRYING != txn->state) &&
        (OV_SIP_TRANSACTION_PROCEEDING != txn->state))
        return false;

    ov_sip_message *copy = ov_sip_message_copy(response);
    if (!copy)
        return false;

    // to be as it was if this cannot be sent
    ov_sip_message *former = txn->last;
    const ov_sip_transaction_state former_state = txn->state;
    const uint64_t former_timeout_at = txn->timeout_at;

    txn->last = copy;

    if (code < 200) {

        txn->state = OV_SIP_TRANSACTION_PROCEEDING;

        if (invite) {

            /* The TU is still at it: as long again, within the limit */

            uint64_t at = now + invite_time(self);
            set_timeout(self, txn, (at > txn->limit_at) ? txn->limit_at : at);
        }

    } else if (!invite) {

        /* Timer J: to answer the retransmissions of the request */

        txn->state = OV_SIP_TRANSACTION_COMPLETED;
        set_timeout(self, txn,
                    txn->reliable ? now : now + completed_time(self));

    } else if (code < 300) {

        /* RFC 6026: Accepted for timer L, to absorb the retransmissions
         * of the INVITE */

        txn->state = OV_SIP_TRANSACTION_ACCEPTED;
        set_timeout(self, txn, now + 64 * self->config.timer.t1_usec);

    } else {

        /* Timer G (retransmission until the ACK) and H (no ACK) */

        txn->state = OV_SIP_TRANSACTION_COMPLETED;
        set_timeout(self, txn, now + completed_time(self));
        txn->retransmits = 0;

        if (!txn->reliable) {
            txn->retransmit_interval = self->config.timer.t1_usec;
            set_retransmit(self, txn, now + txn->retransmit_interval);
        }
    }

    bool sent = send_message(self, txn, txn->last);

    /* An INVITE which is not answered yet does not end here: the TU was not
     * told, and had a call nobody was able to answer or to cancel. */

    if (!sent && !invite) {

        ov_sip_message_free(former);
        terminate(self, txn);
        schedule(self);
        return false;
    }

    if (!sent && (code >= 200)) {

        if (txn->reliable) {

            // the TU may try again, or is told when the time is over

            ov_sip_message_free(txn->last);
            txn->last = former;
            txn->state = former_state;
            set_timeout(self, txn, former_timeout_at);

            schedule(self);
            return false;
        }

        /* A message which is lost, as one lost on its way: it is sent again
         * with timer G, a 2xx by the TU */

        txn->send_failed++;
        sent = true;
    }

    ov_sip_message_free(former);
    schedule(self);

    return sent;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_sip_transactions_find_cancelled(const ov_sip_transactions *self,
                                            const ov_sip_message *cancel) {

    if (!ov_sip_transactions_cast(self) || !cancel)
        return 0;

    if (!ov_sip_message_method_is(cancel, OV_SIP_METHOD_CANCEL) ||
        ov_sip_message_is_response(cancel))
        return 0;

    /* The transaction of a request with the key of the CANCEL, but any
     * method other than CANCEL and ACK: INVITE first. */

    bool rfc2543 = false;
    uint64_t id = 0;

    char *key = server_key(cancel, OV_SIP_METHOD_INVITE, &rfc2543);

    const Transaction *txn = find_key(self, key);

    if (txn && rfc2543 && !to_tag_matches(cancel, txn->request))
        txn = NULL;

    if (txn) {
        id = txn->id;
        goto done;
    }

    /* Some other method: the key up to the method */

    char *method = key ? strrchr(key, '|') : NULL;
    if (!method)
        goto done;

    size_t prefix = (size_t)(method - key) + 1;

    for (txn = self->first; txn; txn = txn->next) {

        if (is_client(txn) || (0 != strncmp(txn->key, key, prefix)))
            continue;

        if (0 == strcmp(txn->key + prefix, OV_SIP_METHOD_CANCEL))
            continue;

        if (rfc2543 && !to_tag_matches(cancel, txn->request))
            continue;

        id = txn->id;
        break;
    }

done:
    free(key);
    return id;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      BOTH
 *
 *      ------------------------------------------------------------------------
 */

ov_sip_transaction_state
ov_sip_transactions_state(const ov_sip_transactions *self,
                          uint64_t transaction) {

    const Transaction *txn =
        find_id(ov_sip_transactions_cast(self), transaction);

    if (!txn)
        return OV_SIP_TRANSACTION_NONE;

    return txn->state;
}

/*----------------------------------------------------------------------------*/

const ov_sip_message *
ov_sip_transactions_get_request(const ov_sip_transactions *self,
                                uint64_t transaction) {

    const Transaction *txn =
        find_id(ov_sip_transactions_cast(self), transaction);

    if (!txn)
        return NULL;

    return txn->request;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transactions_get_peer(const ov_sip_transactions *self,
                                  uint64_t transaction, ov_sip_peer *out) {

    const Transaction *txn =
        find_id(ov_sip_transactions_cast(self), transaction);

    if (!txn || !out)
        return false;

    *out = txn->peer;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transactions_is_pending(const ov_sip_transactions *self,
                                    uint64_t transaction) {

    const Transaction *txn =
        find_id(ov_sip_transactions_cast(self), transaction);

    if (!txn || is_client(txn))
        return false;

    return (OV_SIP_TRANSACTION_TRYING == txn->state) ||
           (OV_SIP_TRANSACTION_PROCEEDING == txn->state);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transactions_cancelled(ov_sip_transactions *self,
                                   uint64_t transaction) {

    Transaction *txn = find_id(ov_sip_transactions_cast(self), transaction);

    if (!txn || (CLIENT_INVITE != txn->kind) ||
        ((OV_SIP_TRANSACTION_CALLING != txn->state) &&
         (OV_SIP_TRANSACTION_PROCEEDING != txn->state)))
        return false;

    txn->expired = true;
    set_timeout(self, txn, now_usec() + 64 * self->config.timer.t1_usec);
    schedule(self);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_transactions_drop(ov_sip_transactions *self,
                              uint64_t transaction) {

    Transaction *txn = find_id(ov_sip_transactions_cast(self), transaction);

    if (!txn)
        return false;

    terminate(self, txn);
    schedule(self);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool same_peer(const ov_sip_peer *a, const ov_sip_peer *b) {

    if ((a->transport != b->transport) || (a->port != b->port))
        return false;

    if (0 != strcasecmp(a->host, b->host))
        return false;

    /* The same connection, if both know theirs */

    if ((0 != a->connection) && (0 != b->connection) &&
        (a->connection != b->connection))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_sip_transactions_peer_closed(ov_sip_transactions *self,
                                     const ov_sip_peer *peer) {

    if (!ov_sip_transactions_cast(self) || !peer)
        return;

    if (!is_reliable(peer->transport))
        return;

    transactions_enter(self);

    uint64_t *lost = NULL;
    size_t count = 0;

    if (self->count > 0)
        lost = calloc(self->count, sizeof(uint64_t));

    for (Transaction *txn = self->first; lost && txn; txn = txn->next) {

        if (!is_client(txn) || !same_peer(&txn->peer, peer))
            continue;

        /* Those which still wait for a response */

        if ((OV_SIP_TRANSACTION_CALLING == txn->state) ||
            (OV_SIP_TRANSACTION_TRYING == txn->state) ||
            (OV_SIP_TRANSACTION_PROCEEDING == txn->state))
            lost[count++] = txn->id;
    }

    for (size_t i = 0; i < count && !self->freed; i++) {

        Transaction *txn = find_id(self, lost[i]);

        if (txn)
            fail(self, txn, OV_SIP_TRANSACTION_TRANSPORT_ERROR);
    }

    free(lost);

    if (!self->freed)
        schedule(self);

    transactions_leave(self);
}
