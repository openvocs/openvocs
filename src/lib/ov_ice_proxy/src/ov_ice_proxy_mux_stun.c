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
#include "ov_ice_proxy_multiplexing_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      #transaction FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static void txid_to_hex(const uint8_t txid[12], char out[25]) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < 12; i++) {
        out[2 * i] = hex[(txid[i] >> 4) & 0x0f];
        out[2 * i + 1] = hex[txid[i] & 0x0f];
    }
    out[24] = '\0';
}

/*----------------------------------------------------------------------------*/

static void transaction_unlink_pair(Transaction *t) {

    if (!t || !t->pair)
        return;

    if (t->pair_prev) {
        t->pair_prev->pair_next = t->pair_next;
    } else if (t->pair->transactions == t) {
        t->pair->transactions = t->pair_next;
    }

    if (t->pair_next) {
        t->pair_next->pair_prev = t->pair_prev;
    }

    t->pair_prev = NULL;
    t->pair_next = NULL;
    t->pair = NULL;
}

/*----------------------------------------------------------------------------*/

/* Makes room for one more transaction of the pair: the oldest goes, the
 * list has the newest first */
static void pair_bound_transactions(ov_ice_proxy *self, Pair *pair) {

    size_t count = 0;
    Transaction *oldest = NULL;

    for (Transaction *t = pair->transactions; t; t = t->pair_next) {
        oldest = t;
        count++;
    }

    if (count < OV_ICE_PROXY_PAIR_TRANSACTIONS_MAX)
        return;

    // the transaction is freed with its entry
    char key[25] = {0};
    memcpy(key, oldest->key, sizeof(key));
    ov_dict_del(self->transactions, key);
}

/*----------------------------------------------------------------------------*/

static bool transaction_create(ov_ice_proxy *self, Pair *pair) {

    Transaction *transaction = NULL;
    char *key = NULL;

    if (!self || !pair)
        goto error;

    pair_bound_transactions(self, pair);

    transaction = calloc(1, sizeof(Transaction));
    if (!transaction)
        goto error;

    transaction->created = ov_time_get_current_time_usecs();

    /* The request of the transaction is sent with the role of the session
     * as of now, see the 487 response in io_stun_error */
    transaction->controlling = pair->stream && pair->stream->session &&
                               pair->stream->session->controlling;

    if (!ov_stun_frame_generate_transaction_id((uint8_t *)pair->transaction_id))
        goto error;

    txid_to_hex((const uint8_t *)pair->transaction_id, transaction->key);
    key = ov_string_dup(transaction->key);
    if (!key)
        goto error;

    if (!ov_dict_set(self->transactions, key, transaction, NULL))
        goto error;

    transaction->pair = pair;
    transaction->pair_next = pair->transactions;
    if (pair->transactions)
        pair->transactions->pair_prev = transaction;
    pair->transactions = transaction;

    return true;
error:
    key = ov_data_pointer_free(key);
    transaction = ov_data_pointer_free(transaction);
    return false;
}

/*----------------------------------------------------------------------------*/

static Transaction *transaction_lookup(ov_ice_proxy *self,
                                       const uint8_t *transaction_id) {

    char key[25] = {0};

    if (!self || !transaction_id)
        return NULL;

    txid_to_hex(transaction_id, key);

    return ov_dict_get(self->transactions, key);
}

/*----------------------------------------------------------------------------*/

static Pair *transaction_get(ov_ice_proxy *self,
                             const uint8_t *transaction_id) {

    Transaction *t = transaction_lookup(self, transaction_id);
    if (!t)
        return NULL;

    return t->pair;
}

/*----------------------------------------------------------------------------*/

static Pair *transaction_unset(ov_ice_proxy *self, const char *transaction_id) {

    char key[25] = {0};

    if (!self || !transaction_id)
        goto error;

    txid_to_hex((const uint8_t *)transaction_id, key);

    Transaction *t = ov_dict_remove(self->transactions, key);
    if (!t)
        goto error;

    Pair *p = t->pair;
    transaction_unlink_pair(t);
    t = ov_data_pointer_free(t);
    return p;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL void *transaction_free(void *self) {

    if (!self)
        return NULL;
    transaction_unlink_pair((Transaction *)self);
    self = ov_data_pointer_free(self);
    return self;
}

/*----------------------------------------------------------------------------*/

struct container_timer {

    uint64_t now;
    uint64_t max;
    ov_list *list;
};

/*----------------------------------------------------------------------------*/

static bool del_key_list(void *key, void *data);

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool transactions_drop_pair(ov_ice_proxy *self, Pair *pair) {

    /* Each check of a pair is a transaction of its own, all of them point
     * to the pair. Unlink and delete them in O(k) via pair->transactions
     * rather than scanning the entire global transactions dictionary. */

    if (!self || !pair || !self->transactions)
        return false;

    while (pair->transactions) {
        Transaction *t = pair->transactions;
        char key[25] = {0};
        memcpy(key, t->key, sizeof(key));
        if (!ov_dict_del(self->transactions, key)) {
            transaction_unlink_pair(t);
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool create_timeout_key_list(const void *key, void *value, void *data) {

    if (!key)
        return true;

    if (!value || !data)
        goto error;

    struct container_timer *container = (struct container_timer *)data;
    Transaction *tdata = (Transaction *)value;

    if ((container->now < tdata->created) ||
        ((container->now - tdata->created) < container->max))
        return true;

    // add to delete list
    return ov_list_push(container->list, (void *)key);

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool del_key_list(void *key, void *data) {

    if (!key || !data)
        goto error;

    ov_dict *dict = ov_dict_cast(data);
    OV_ASSERT(dict);
    return ov_dict_del(dict, key);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool invalidate_transactions(uint32_t timer, void *self) {

    UNUSED(timer);
    ov_ice_proxy *proxy = as_ice_proxy(self);
    if (!proxy)
        return false;

    proxy->timer.transactions_invalidate = OV_TIMER_INVALID;

    ov_list *list = ov_list_create((ov_list_config){0});

    struct container_timer container = {

        .now = ov_time_get_current_time_usecs(),
        .max = proxy->public.config.config.limits.transaction_lifetime_usecs,
        .list = list,
    };

    /* An error used to return without the timer set again: no transaction
     * expired any longer, and the list leaked */

    bool result = list &&
                  ov_dict_for_each(proxy->transactions, &container,
                                   create_timeout_key_list) &&
                  ov_list_for_each(list, proxy->transactions, del_key_list);

    if (!result)
        ov_log_error("ICE proxy failed to expire transactions");

    list = ov_list_free(list);

    transactions_timer_set(proxy);
    sessions_timers_retry(proxy);
    return result;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool transactions_timer_set(ov_ice_proxy *self) {

    if (!self)
        return false;

    if (OV_TIMER_INVALID != self->timer.transactions_invalidate)
        return true;

    self->timer.transactions_invalidate = ov_event_loop_timer_set(
        self->public.config.loop,
        self->public.config.config.limits.transaction_lifetime_usecs, self,
        invalidate_transactions);

    if (OV_TIMER_INVALID != self->timer.transactions_invalidate) {
        self->timer.transactions_lost_usec = 0;
        return true;
    }

    // told once, not with each try
    if (0 == self->timer.transactions_lost_usec)
        ov_log_error("ICE proxy could not set the timer to expire "
                     "transactions, tried again with the next checks");

    self->timer.transactions_lost_usec = ov_time_get_current_time_usecs();
    return false;
}

/*----------------------------------------------------------------------------*/

/* No transaction expired any more once the timer was lost */
static void transactions_timer_retry(ov_ice_proxy *self) {

    if (0 == self->timer.transactions_lost_usec)
        return;

    const uint64_t now = ov_time_get_current_time_usecs();

    if ((now < self->timer.transactions_lost_usec) ||
        (now - self->timer.transactions_lost_usec >=
         OV_ICE_PROXY_TIMER_RETRY_USECS))
        transactions_timer_set(self);

    sessions_timers_retry(self);
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL void session_timer_lost(Session *session) {

    if (!session || !session->proxy)
        return;

    ov_ice_proxy *self = session->proxy;

    // told once, and the time of the next try is not put off by one more
    if (0 != self->timer.sessions_lost_usec)
        return;

    ov_log_error("ICE proxy could not set a timer of session %s, tried again "
                 "later",
                 session->uuid);

    self->timer.sessions_lost_usec = ov_time_get_current_time_usecs();
}

/*----------------------------------------------------------------------------*/

static bool consent_set_timer(Stream *stream);

/* (only timers are set, no session is changed or dropped) */
static bool session_timers_ensure(const void *key, void *value, void *data) {

    UNUSED(key);

    Session *session = (Session *)value;
    bool *ok = (bool *)data;

    if (!session)
        return true;

    if ((session->reported != session->state) &&
        (OV_TIMER_INVALID == session->timer.report) &&
        (OV_ICE_PROXY_GENERIC_RUNNING != session->state) &&
        (OV_ICE_PROXY_GENERIC_INIT != session->state)) {

        session->timer.report =
            ov_event_loop_timer_set(session->proxy->public.config.loop, 1,
                                    session, session_report_state);

        if (OV_TIMER_INVALID == session->timer.report)
            *ok = false;
    }

    if (OV_ICE_PROXY_GENERIC_FAILED == session->state)
        return true;

    for (Stream *stream = session->streams; stream;
         stream = ov_node_next(stream)) {

        if (!stream->selected ||
            (OV_ICE_PROXY_GENERIC_COMPLETED != stream->state_protocol.stun) ||
            (OV_TIMER_INVALID != stream->consent.timer))
            continue;

        /* The peer was not asked meanwhile, its consent is not lost: it has
         * half of the timeout to answer the checks which are sent again */
        const uint64_t half = session->proxy->consent.timeout_usecs / 2;
        const uint64_t now = ov_time_get_current_time_usecs();

        if ((now > half) && (stream->selected->consent_last < now - half))
            stream->selected->consent_last = now - half;

        if (!consent_set_timer(stream))
            *ok = false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL void sessions_timers_retry(ov_ice_proxy *self) {

    if (!self || (0 == self->timer.sessions_lost_usec))
        return;

    const uint64_t now = ov_time_get_current_time_usecs();

    if ((now >= self->timer.sessions_lost_usec) &&
        (now - self->timer.sessions_lost_usec < OV_ICE_PROXY_TIMER_RETRY_USECS))
        return;

    bool ok = true;
    ov_dict_for_each(self->sessions, &ok, session_timers_ensure);

    self->timer.sessions_lost_usec = ok ? 0 : now;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #pair FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool send_stun_binding_request(ov_ice_proxy *self, Pair *pair) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};

    if (!self || !pair)
        goto error;

    OV_ASSERT(pair->stream);
    OV_ASSERT(pair->stream->session);
    Stream *stream = pair->stream;
    Session *session = stream->session;

    /* A check of the peer may be faster than its answer, which has the
     * credentials: the pair failed for good, and with it the session. It is
     * checked once the answer is there. */
    if ((0 == stream->remote.user[0]) || (0 == stream->remote.pass[0])) {

        if (OV_ICE_PAIR_SUCCESS != pair->state)
            pair->state = OV_ICE_PAIR_WAITING;

        return true;
    }

    transactions_timer_retry(self);

    /* No memory for it right now: a check which got lost, as one which cannot
     * be sent (below). The pair failed at once. */
    if (!transaction_create(self, pair))
        goto sent;

    bool usecandidate = session->controlling ? pair->nominated : false;

    /* PRIORITY: the one of the local candidate as peer reflexive candidate
     * (RFC 8445 7.1.1), not the one of the pair, whose lower 32 bit are no
     * priority at all */
    uint32_t priority_prflx =
        (110u << 24) | ((uint32_t)pair->local.priority & 0x00FFFFFF);

    size_t encoded = ov_stun_ice_encode_binding_request(
        buffer, sizeof(buffer), (const uint8_t *)pair->transaction_id,
        stream->uuid, stream->remote.user, stream->remote.pass, priority_prflx,
        session->controlling, session->tiebreaker, usecandidate);

    if (0 == encoded) {
        transaction_unset(self, pair->transaction_id);
        goto error;
    }

    /* Not sent (the buffer of the socket is full, an interface just changes)
     * is like lost: checked again, and failed by the timeout of the pair. The
     * pair failed at once, with it each other pair, and the session. */
    if (pair_send(pair, buffer, encoded) <= 0)
        transaction_unset(self, pair->transaction_id);

sent:;
    uint64_t now = ov_time_get_current_time_usecs();

    // the first one without answer: of a pair which succeeded before, too
    if ((0 == pair->progress.started) ||
        ((OV_ICE_PAIR_SUCCESS != pair->state) &&
         (OV_ICE_PAIR_PROGRESS != pair->state)))
        pair->progress.started = now;

    if (pair->state != OV_ICE_PAIR_SUCCESS)
        pair->state = OV_ICE_PAIR_PROGRESS;

    pair->progress.last = now;
    return true;
error:
    if (pair)
        pair->state = OV_ICE_PAIR_FAILED;
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #state FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static bool send_nominated_update(uint32_t timer, void *s) {

    UNUSED(timer);

    Stream *stream = (Stream *)s;
    stream->timer.nominate = OV_TIMER_INVALID;

    Pair *pair = stream->pairs;
    while (pair) {

        if (pair->nominated)
            break;
        pair = ov_node_next(pair);
    }

    if (!pair)
        goto error;

    if (OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun)
        return true;

    // first, as a send may fail once (e.g. the buffer of the socket is full)
    stream->timer.nominate =
        ov_event_loop_timer_set(stream->session->proxy->public.config.loop,
                                stream->session->proxy->public.config.config
                                    .timeouts.stun.connectivity_pace_usecs,
                                stream, send_nominated_update);

    return send_stun_binding_request(stream->session->proxy, pair);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* We nominated the pair, and it does not answer any more: each pair is as good
 * as it is now */
static bool withdraw_nomination(Stream *stream, Pair *pair) {

    if (!stream->session->controlling || (0 == pair->progress.started) ||
        (ov_time_get_current_time_usecs() - pair->progress.started <
         OV_ICE_PROXY_NOMINATION_TIMEOUT_USECS))
        return false;

    ov_log_info("%s the pair nominated, %s:%i, does not answer any more",
                stream->uuid, pair->remote.socket.host,
                pair->remote.socket.port);

    pair->nominated = false;
    pair->success_count = 0;

    if (OV_TIMER_INVALID != stream->timer.nominate)
        ov_event_loop_timer_unset(stream->session->proxy->public.config.loop,
                                  stream->timer.nominate, NULL);

    stream->timer.nominate = OV_TIMER_INVALID;
    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool stream_update_stun(Stream *stream) {

    if (!stream)
        goto error;

    if (stream->state_protocol.stun == OV_ICE_PROXY_GENERIC_COMPLETED)
        return true;

    Session *session = stream->session;

    Pair *pair = NULL;
    Pair *valid = NULL;
    Pair *selected = NULL;

    /* Without any pair the peer is waited for, until the timeout of the
     * session (RFC 8863): its candidates may be names (mDNS) only, which are
     * ignored, and its checks tell its address */

    if (stream->remote.gathered && stream->pairs) {

        bool all_pairs_failed = true;

        pair = stream->pairs;
        while (pair) {

            if (pair->state != OV_ICE_PAIR_FAILED) {
                all_pairs_failed = false;
                break;
            }

            pair = ov_node_next(pair);
        }

        if (all_pairs_failed) {
            stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_FAILED;
            stream->state = OV_ICE_PROXY_GENERIC_FAILED;
            return true;
        }
    }

    bool nominated = false;

    void *next = stream->valid->iter(stream->valid);
    while (next) {

        next = stream->valid->next(stream->valid, next, (void **)&valid);

        if (valid->nominated && !withdraw_nomination(stream, valid)) {

            nominated = true;

        } else if (session->controlling) {

            if (valid->success_count >= 3) {

                if (!selected) {

                    selected = valid;

                } else if (selected->priority < valid->priority) {

                    selected = valid;
                }
            }
        }
    }

    /* One at a time. The pairs not checked yet stay: the one nominated may
     * never answer, and the peer has no reason to check a pair again which we
     * answered already. */
    if (nominated)
        selected = NULL;

    if (selected) {

        if (0 == ov_list_get_pos(stream->trigger, selected))
            if (!ov_list_queue_push(stream->trigger, selected))
                goto error;

        /* Selected with the answer to a request which had USE-CANDIDATE: the
         * answer to one without selected it before the peer did */
        transactions_drop_pair(session->proxy, selected);
        selected->nominated = true;

        if (OV_TIMER_INVALID != stream->timer.nominate)
            ov_event_loop_timer_unset(
                stream->session->proxy->public.config.loop,
                stream->timer.nominate, NULL);

        stream->timer.nominate =
            ov_event_loop_timer_set(stream->session->proxy->public.config.loop,
                                    stream->session->proxy->public.config.config
                                        .timeouts.stun.connectivity_pace_usecs,
                                    stream, send_nominated_update);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool session_unfreeze(Session *session) {

    Stream *stream = NULL;
    Pair *pair = NULL;

    if (!session)
        goto error;

    if (!session->streams)
        return true;

    /* We have only the Mutiplexed candidate as candidate for all
     * sessions and streams. So we do have just one foundation to use */

    stream = session->streams;

    /*
     *      For all pairs with the same foundation, it sets the state of
     *      the pair with the lowest component ID to Waiting.  If there is
     *      more than one such pair, the one with the highest priority is
     *      used.
     */

    while (stream) {

        // a stream without candidates has no pair
        pair = stream->pairs;
        if (pair && (OV_ICE_PAIR_FROZEN == pair->state))
            pair->state = OV_ICE_PAIR_WAITING;

        stream = ov_node_next(stream);
    }

    return true;
error:
    return false;
}
/*----------------------------------------------------------------------------*/

static bool perform_connectivity_check(Stream *stream);
OV_ICE_MUX_INTERNAL bool session_update_stun(Session *session);

/*----------------------------------------------------------------------------*/

static bool connectivity_check_send_next(uint32_t id, void *data) {

    Stream *stream = (Stream *)(data);

    OV_ASSERT(stream);
    OV_ASSERT(stream->session);

    Session *session = stream->session;
    if (!session)
        goto error;

    OV_ASSERT(id == session->timer.connectivity);

    session->timer.connectivity = OV_TIMER_INVALID;

    if (!perform_connectivity_check(stream)) {
        goto error;
    }

    // pairs may have failed by timeout
    session_update_stun(session);
    return true;
error:
    if (session) {
        session->state = OV_ICE_PROXY_GENERIC_FAILED;
        if (session->reported != session->state &&
            OV_TIMER_INVALID == session->timer.report) {
            session->timer.report = ov_event_loop_timer_set(
                session->proxy->public.config.loop, 1, session,
                session_report_state);
            if (OV_TIMER_INVALID == session->timer.report)
                session_timer_lost(session);
        }
    }
    return false;
}

/*----------------------------------------------------------------------------*/

static bool perform_connectivity_check(Stream *stream) {

    OV_ASSERT(stream);
    OV_ASSERT(stream->session);
    OV_ASSERT(stream->session->proxy);

    if (!stream)
        goto error;

    Session *session = stream->session;
    if (!session)
        goto error;

    ov_ice_proxy *proxy = session->proxy;
    if (!proxy)
        goto error;

    ov_event_loop *loop = proxy->public.config.loop;
    if (!loop)
        goto error;

    /*
     *      Search the next stream active state with
     *      pairs available.
     */

    while (stream) {

        if (OV_ICE_PROXY_GENERIC_RUNNING != stream->state_protocol.stun) {

            stream = ov_node_next(stream);
            continue;
        }

        if (!stream->pairs) {

            stream = ov_node_next(stream);
            continue;
        }

        break;
    }

    /*
     *      No stream in RUNNING state with pairs,
     *      reschedule next check for session,
     *      (async with ta delay offset)
     */

    if (!stream)
        goto reschedule_session;

    /*
     *      Send a connectivity check on the
     *      next pair waiting.
     */

    /* Pairs in progress were never failed: progress_count was never
     * counted, so an unreachable pair stayed in progress, and the stream
     * ended with the session timeout only. Checks without answer were
     * never sent again. */

    uint64_t now = ov_time_get_current_time_usecs();
    Pair *retransmit = NULL;

    Pair *pair = stream->pairs;
    while (pair) {

        if (OV_ICE_PAIR_PROGRESS == pair->state) {

            if (now - pair->progress.started >=
                OV_ICE_PROXY_PAIR_TIMEOUT_USECS) {

                pair->state = OV_ICE_PAIR_FAILED;

            } else if (!retransmit && (now - pair->progress.last >=
                                       OV_ICE_PROXY_PAIR_RETRANSMIT_USECS)) {

                retransmit = pair;
            }

        } else if ((OV_ICE_PAIR_SUCCESS == pair->state) &&
                   (0 != pair->progress.started) && !retransmit &&
                   (now - pair->progress.last >=
                    OV_ICE_PROXY_PAIR_RETRANSMIT_USECS)) {

            /* A check lost after the first success: the successes needed to
             * be nominated were never reached, or the nomination never
             * answered */
            retransmit = pair;
        }

        pair = ov_node_next(pair);
    }

    pair = ov_list_queue_pop(stream->trigger);

    // a failed pair is checked again if triggered only
    if (pair && (OV_ICE_PAIR_FAILED == pair->state))
        pair->state = OV_ICE_PAIR_WAITING;

    if (!pair) {

        pair = stream->pairs;

        while (pair) {

            if (pair->state == OV_ICE_PAIR_WAITING)
                break;

            pair = ov_node_next(pair);
        }
    }

    if (!pair)
        pair = retransmit;

    if (!pair) {

        /*
         *      Perform a connectivity check on the next
         *      stream in sync, otherwise restart at session async.
         */

        stream = ov_node_next(stream);

        if (!stream)
            goto reschedule_session;

        return perform_connectivity_check(stream);
    }

    if (!send_stun_binding_request(proxy, pair)) {

        /*
         *      Try connectivity check on next pair of
         *      stream.
         */

        pair->state = OV_ICE_PAIR_FAILED;
        return perform_connectivity_check(stream);
    }

    if (OV_TIMER_INVALID == session->timer.connectivity) {

        session->timer.connectivity = loop->timer.set(
            loop,
            proxy->public.config.config.timeouts.stun.connectivity_pace_usecs,
            stream, connectivity_check_send_next);

        if (OV_TIMER_INVALID == session->timer.connectivity)
            goto error;
    }

    return true;

reschedule_session:

    if (OV_TIMER_INVALID == session->timer.connectivity) {

        session->timer.connectivity = loop->timer.set(
            loop,
            proxy->public.config.config.timeouts.stun.connectivity_pace_usecs,
            session->streams, connectivity_check_send_next);

        if (OV_TIMER_INVALID == session->timer.connectivity)
            goto error;
    }

    session_unfreeze(session);
    return true;
error:

    return false;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool session_checklists_run(Session *session) {

    if (!session)
        goto error;

    /*
     *  We will start running the checklists,
     *  if the session state is NOT completted,
     *  and NOT in error.
     */

    switch (session->state) {

    case OV_ICE_PROXY_GENERIC_INIT:
    case OV_ICE_PROXY_GENERIC_RUNNING:
    case OV_ICE_PROXY_GENERIC_FAILED:
        break;

    case OV_ICE_PROXY_GENERIC_ERROR:
        goto error;
        break;

    case OV_ICE_PROXY_GENERIC_COMPLETED:
        return true;
    }

    if (OV_TIMER_INVALID == session->timer.connectivity) {

        if (!session->streams)
            return true;

        session_unfreeze(session);

        if (!perform_connectivity_check(session->streams))
            goto error;

        session->state = OV_ICE_PROXY_GENERIC_RUNNING;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool session_update_stun(Session *session) {

    if (!session)
        goto error;

    ov_event_loop *loop = session->proxy->public.config.loop;

    Stream *stream = session->streams;

    bool all_completed = true;
    bool any_running = false;

    while (stream) {

        if (stream->state_protocol.stun == OV_ICE_PROXY_GENERIC_RUNNING)
            stream_update_stun(stream);

        switch (stream->state_protocol.stun) {

        case OV_ICE_PROXY_GENERIC_COMPLETED:
            break;

        case OV_ICE_PROXY_GENERIC_RUNNING:
        case OV_ICE_PROXY_GENERIC_INIT:
            any_running = true;
            all_completed = false;
            break;

        default:
            all_completed = false;
            break;
        }

        stream = ov_node_next(stream);
    }

    if (all_completed) {

        if (OV_TIMER_INVALID != session->timer.connectivity) {

            loop->timer.unset(loop, session->timer.connectivity, NULL);

            session->timer.connectivity = OV_TIMER_INVALID;
        }

        /* Do not mark session->state COMPLETED or disarm session_timeout here:
         * DTLS and SRTP may still be pending. session_state_change() marks
         * the session COMPLETED and disarms session_timeout once all streams
         * finish STUN, DTLS, and SRTP. */
        session_state_change(session);

    } else if (!any_running) {

        session->state = OV_ICE_PROXY_GENERIC_FAILED;

        if (OV_TIMER_INVALID != session->timer.session_timeout) {

            loop->timer.unset(loop, session->timer.session_timeout, NULL);

            session->timer.session_timeout = OV_TIMER_INVALID;
        }

        if (OV_TIMER_INVALID != session->timer.connectivity) {

            loop->timer.unset(loop, session->timer.connectivity, NULL);

            session->timer.connectivity = OV_TIMER_INVALID;
        }

        session_state_change(session);

    } else {

        session_checklists_run(session);
    }

    return true;
error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #CONSENT freshness (RFC 7675)
 *
 *      Media goes to the pair selected as long as the peer answers our
 *      checks there. Without them, a peer which was gone (its network, its
 *      browser) kept the session completed forever, and its media went to
 *      an address nobody listens at.
 *
 *      ------------------------------------------------------------------------
 */

static bool consent_check(uint32_t timer, void *data);

/*----------------------------------------------------------------------------*/

static bool consent_set_timer(Stream *stream) {

    ov_ice_proxy *proxy = stream->session->proxy;

    uint64_t min = proxy->consent.interval_min_usecs;
    uint64_t max = proxy->consent.interval_max_usecs;

    // randomized, the checks of many sessions do not go out at once
    uint64_t interval = (max > min) ? ov_random_range(min, max) : min;

    stream->consent.timer = ov_event_loop_timer_set(
        proxy->public.config.loop, interval, stream, consent_check);

    return (OV_TIMER_INVALID != stream->consent.timer);
}

/*----------------------------------------------------------------------------*/

static bool consent_check(uint32_t timer, void *data) {

    UNUSED(timer);

    Stream *stream = (Stream *)data;
    if (!stream || !stream->session)
        return false;

    stream->consent.timer = OV_TIMER_INVALID;

    Pair *pair = stream->selected;
    Session *session = stream->session;
    ov_ice_proxy *proxy = session->proxy;

    if (!pair ||
        (OV_ICE_PROXY_GENERIC_COMPLETED != stream->state_protocol.stun) ||
        (OV_ICE_PROXY_GENERIC_FAILED == session->state))
        return true;

    uint64_t now = ov_time_get_current_time_usecs();

    if ((now >= pair->consent_last) &&
        (now - pair->consent_last >= proxy->consent.timeout_usecs)) {

        ov_log_error("Session %s stream %i consent of the peer lost at %s:%i "
                     "- failed",
                     session->uuid, stream->index, pair->remote.socket.host,
                     pair->remote.socket.port);

        // the failure is reported out of the loop (session_state_change)
        stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_FAILED;
        stream_state_change(stream);
        return true;
    }

    /* A send which fails is a check without answer: the consent is lost by
     * its timeout, not by one datagram */
    send_stun_binding_request(proxy, pair);

    // (set again later, the session goes on)
    if (!consent_set_timer(stream))
        session_timer_lost(session);

    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool stream_consent_start(Stream *stream) {

    if (!stream || !stream->session || !stream->selected)
        return false;

    // granted with the check which selected the pair
    stream->selected->consent_last = ov_time_get_current_time_usecs();

    if (OV_TIMER_INVALID != stream->consent.timer)
        return true;

    if (consent_set_timer(stream))
        return true;

    session_timer_lost(stream->session);
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #FOLLOW
 *
 *      The address of the peer changes while media runs (another network,
 *      a new port of its NAT). A completed stream does not run checks any
 *      more, so it gets to know with a Binding request of the peer from
 *      the new address. The pair of that address is checked, and
 *
 *      - controlled: selected once it answered, if the peer nominated it.
 *
 *      - controlling: nominated by us if the pair selected does not answer
 *        any more, and selected once it answered to that. A Binding request
 *        is not protected against being sent again from another address, and
 *        a peer sends them from all of its addresses: with the pair
 *        selected still alive nothing changes.
 *
 *      ------------------------------------------------------------------------
 */

static bool follow_tick(uint32_t timer, void *data);

/*----------------------------------------------------------------------------*/

static void follow_set_timer(Stream *stream, uint32_t ticks) {

    stream->follow.timer = ov_event_loop_timer_set(
        stream->session->proxy->public.config.loop,
        (uint64_t)ticks * OV_ICE_PROXY_FOLLOW_TICK_USECS, stream, follow_tick);
}

/*----------------------------------------------------------------------------*/

/* A late answer of a pair nominated before does not select it any more */
static void follow_drop_nominations(Stream *stream, uint64_t before) {

    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {

        if ((pair != stream->selected) && (pair->follow.nomination < before))
            pair->nominated = false;
    }
}

/*----------------------------------------------------------------------------*/

/* Ends the attempt, with whatever pair is selected now */
static void follow_end(Stream *stream) {

    if (OV_TIMER_INVALID != stream->follow.timer)
        ov_event_loop_timer_unset(stream->session->proxy->public.config.loop,
                                  stream->follow.timer, NULL);

    stream->follow.hold = true;
    follow_set_timer(stream, stream->session->controlling
                                 ? OV_ICE_PROXY_FOLLOW_HOLD_TICKS
                                 : 1);
}

/*----------------------------------------------------------------------------*/

static void pair_nominated_by_peer(Pair *pair) {

    pair->nominated = true;
    pair->follow.nomination = ++pair->stream->follow.nominations;
}

/*----------------------------------------------------------------------------*/

/* The peer asks for the pair: with a request from its address, or, if the
 * peer is the one to nominate, with USE-CANDIDATE */
static bool follow_is_wanted(const Stream *stream, const Pair *pair) {

    if (pair == stream->selected)
        return false;

    return stream->session->controlling ? (0 != pair->follow.asked)
                                        : pair->nominated;
}

/*----------------------------------------------------------------------------*/

static void follow_check(Stream *stream, Pair *pair) {

    pair->follow.checks++;
    pair->follow.last = stream->follow.tick;
    send_stun_binding_request(stream->session->proxy, pair);
}

/*----------------------------------------------------------------------------*/

static void follow_start(Stream *stream) {

    stream->follow.tick = 0;
    stream->follow.hold = false;

    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {
        pair->follow.checks = 0;
        pair->follow.last = 0;
        pair->follow.answered = false;
    }

    follow_tick(OV_TIMER_INVALID, stream);
}

/*----------------------------------------------------------------------------*/

/* The pair selected does not answer: nominate the one the peer used last,
 * of those which did */
static void follow_nominate(Stream *stream) {

    Pair *best = NULL;

    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {

        if (!follow_is_wanted(stream, pair) || !pair->follow.answered)
            continue;

        // one at a time: its answer is under way
        if (pair->nominated)
            return;

        if (!best || (pair->follow.asked > best->follow.asked))
            best = pair;
    }

    if (!best)
        return;

    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair))
        pair->nominated = false;

    /* Selected with the answer to a request which had USE-CANDIDATE: the
     * ones without are not waited for any more */
    transactions_drop_pair(stream->session->proxy, best);
    best->nominated = true;
}

/*----------------------------------------------------------------------------*/

static bool follow_tick(uint32_t timer, void *data) {

    UNUSED(timer);

    Stream *stream = (Stream *)data;
    if (!stream)
        return false;

    stream->follow.timer = OV_TIMER_INVALID;

    bool controlling = stream->session->controlling;

    if (stream->follow.hold) {

        stream->follow.hold = false;

        if (controlling)
            return true;

        // nominated by the peer meanwhile
        for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {

            if (follow_is_wanted(stream, pair)) {
                follow_start(stream);
                break;
            }
        }

        return true;
    }

    if (OV_ICE_PROXY_GENERIC_COMPLETED != stream->state_protocol.stun)
        return true;

    stream->follow.tick++;

    if ((stream->follow.tick > OV_ICE_PROXY_FOLLOW_MAX_TICKS) ||
        (controlling && stream->selected &&
         stream->selected->follow.answered)) {

        follow_drop_nominations(stream, UINT64_MAX);
        follow_end(stream);
        return true;
    }

    if (controlling) {

        if (stream->follow.tick > OV_ICE_PROXY_FOLLOW_DEAD_TICKS)
            follow_nominate(stream);

        if (stream->selected)
            follow_check(stream, stream->selected);
    }

    /* The ones with the fewest checks first: all of them have their turn,
     * however many addresses a captured request is sent from */

    for (size_t i = 0; i < OV_ICE_PROXY_FOLLOW_PAIRS; i++) {

        Pair *next = NULL;

        for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {

            if (!follow_is_wanted(stream, pair) ||
                (pair->follow.last == stream->follow.tick))
                continue;

            if (!next || (pair->nominated && !next->nominated) ||
                ((pair->nominated == next->nominated) &&
                 (pair->follow.checks < next->follow.checks)))
                next = pair;
        }

        if (!next)
            break;

        follow_check(stream, next);
    }

    follow_set_timer(stream, 1);
    return true;
}

/*----------------------------------------------------------------------------*/

/* An authenticated request of the peer came in at a pair of a completed
 * stream which is not the selected one. */
static void stream_follow_peer(Stream *stream, Pair *pair) {

    bool running = (OV_TIMER_INVALID != stream->follow.timer);

    if (running && stream->follow.hold)
        return;

    if (!running) {

        for (Pair *other = stream->pairs; other; other = ov_node_next(other))
            other->follow.asked = 0;

        pair->follow.asked = 1;
        follow_start(stream);
        return;
    }

    pair->follow.asked = stream->follow.tick + 1;

    // (pairs made for requests are bounded per second)
    if (0 == pair->follow.checks)
        follow_check(stream, pair);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #FINGERPRINT
 *
 *      ------------------------------------------------------------------------
 */

static void plain_stun_response(ov_ice_proxy *self, uint8_t *buffer,
                                size_t length, const ov_socket_data *remote) {

    /* The response was written into the request, within the length of the
     * request: XOR-MAPPED-ADDRESS needs up to 24 bytes behind the header,
     * and the rest was cleared with length - out, which wrapped around for
     * shorter requests. */

    uint8_t response[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *next = NULL;

    if (!self || !buffer || !remote || (length < 20))
        goto error;

    socklen_t len = sizeof(struct sockaddr_in);
    if (remote->sa.ss_family == AF_INET6)
        len = sizeof(struct sockaddr_in6);

    // header of the request with the transaction id
    memcpy(response, buffer, 20);

    if (!ov_stun_frame_set_success_response(response, sizeof(response)))
        goto error;

    if (!ov_stun_xor_mapped_address_encode(response + 20, sizeof(response) - 20,
                                           response, &next, &remote->sa))
        goto error;

    size_t out = (size_t)(next - response);

    if (!ov_stun_frame_set_length(response, sizeof(response), (uint16_t)(out - 20)))
        goto error;

    ssize_t send = sendto(self->socket, response, out, 0,
                          (const struct sockaddr *)&remote->sa, len);

    UNUSED(send);

error:
    return;
}

/*----------------------------------------------------------------------------*/

typedef struct proxy_auth_ctx {
    ov_ice_proxy *proxy;
    Stream *stream;
} proxy_auth_ctx;

static bool proxy_auth_lookup(void *userdata, const char *local_ufrag,
                              size_t local_ufrag_len,
                              ov_stun_ice_auth_credentials *out) {

    proxy_auth_ctx *ctx = userdata;
    if (!ctx || !ctx->proxy || !out)
        return false;

    Stream *stream =
        get_stream_by_ufrag(ctx->proxy, local_ufrag, local_ufrag_len);
    if (!stream || !stream->session)
        return false;

    ctx->stream = stream;
    out->local_pass = stream->local.pass;
    out->controlling = stream->session->controlling;
    out->tiebreaker = stream->session->tiebreaker;
    return true;
}

/*----------------------------------------------------------------------------*/

static void proxy_send_raw(ov_ice_proxy *self, const ov_socket_data *remote,
                           const uint8_t *buf, size_t len) {

    socklen_t salen = sizeof(struct sockaddr_in);
    if (remote->sa.ss_family == AF_INET6)
        salen = sizeof(struct sockaddr_in6);

    ssize_t bytes =
        sendto(self->socket, buf, len, 0, (const struct sockaddr *)&remote->sa,
               salen);
    UNUSED(bytes);
}

/*----------------------------------------------------------------------------*/

#define STUN_UNAUTH_BURST 64U
#define STUN_UNAUTH_REFILL_USEC 31250ULL /* 32 responses/sec */

/* Of one source address: a few each second, a sender which uses STUN
 * without ICE needs one at a time */
#define STUN_UNAUTH_SOURCE_BURST 8U
#define STUN_UNAUTH_SOURCE_REFILL_USEC 125000ULL /* 8 responses/sec */

/* Refills a bucket with the time, up to burst. Full with the first use. */
static void bucket_refill(uint64_t *last_refill_usec, uint32_t *tokens,
                          uint32_t burst, uint64_t refill_usec, uint64_t now) {

    if (0 == *last_refill_usec) {
        *last_refill_usec = now;
        *tokens = burst;
        return;
    }

    if (now <= *last_refill_usec)
        return;

    uint64_t add = (now - *last_refill_usec) / refill_usec;
    if (0 == add)
        return;

    if (add > burst)
        add = burst;

    *tokens += (uint32_t)add;
    if (*tokens > burst)
        *tokens = burst;

    *last_refill_usec = now;
}

/*----------------------------------------------------------------------------*/

static bool stun_unauth_allow(ov_ice_proxy *self) {

    if (!self)
        return false;

    bucket_refill(&self->stun_unauth.last_refill_usec,
                  &self->stun_unauth.tokens, STUN_UNAUTH_BURST,
                  STUN_UNAUTH_REFILL_USEC, ov_time_get_current_time_usecs());

    if (0 == self->stun_unauth.tokens)
        return false;

    self->stun_unauth.tokens--;
    return true;
}

/*----------------------------------------------------------------------------*/

/* The slot of the address of remote, without the port: the port is the
 * choice of the sender. The seed is secret: no sender picks the slot of
 * another one. */
static size_t stun_unauth_source_slot(ov_ice_proxy *self,
                                      const ov_socket_data *remote) {

    if (0 == self->stun_unauth_source.seed)
        self->stun_unauth_source.seed = ov_random_uint64() | 1;

    const uint8_t *bytes = NULL;
    size_t len = 0;

    if (AF_INET == remote->sa.ss_family) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)&remote->sa;
        bytes = (const uint8_t *)&in->sin_addr;
        len = sizeof(in->sin_addr);
    } else if (AF_INET6 == remote->sa.ss_family) {
        const struct sockaddr_in6 *in6 =
            (const struct sockaddr_in6 *)&remote->sa;
        bytes = (const uint8_t *)&in6->sin6_addr;
        len = sizeof(in6->sin6_addr);
    }

    // FNV-1a, started with the seed
    uint64_t hash = 0xcbf29ce484222325ULL ^ self->stun_unauth_source.seed;

    for (size_t i = 0; i < len; i++) {
        hash ^= bytes[i];
        hash *= 0x100000001b3ULL;
    }

    hash ^= hash >> 29;
    return (size_t)(hash % OV_ICE_PROXY_STUN_UNAUTH_SOURCE_SLOTS);
}

/*----------------------------------------------------------------------------*/

/* A response to remote within the limit of its source address: taken if
 * there is one left. */
static bool stun_source_allow(ov_ice_proxy *self, const ov_socket_data *remote,
                              uint64_t now) {

    size_t i = stun_unauth_source_slot(self, remote);

    bucket_refill(&self->stun_unauth_source.slot[i].last_refill_usec,
                  &self->stun_unauth_source.slot[i].tokens,
                  STUN_UNAUTH_SOURCE_BURST, STUN_UNAUTH_SOURCE_REFILL_USEC,
                  now);

    if (0 == self->stun_unauth_source.slot[i].tokens)
        return false;

    self->stun_unauth_source.slot[i].tokens--;
    return true;
}

/*----------------------------------------------------------------------------*/

/* An unauthenticated response to remote: within the limit of all, and of
 * the source address. Nothing is taken from the source if there is nothing
 * left for all. */
static bool stun_unauth_allow_from(ov_ice_proxy *self,
                                   const ov_socket_data *remote) {

    if (!self || !remote)
        return false;

    uint64_t now = ov_time_get_current_time_usecs();

    bucket_refill(&self->stun_unauth.last_refill_usec,
                  &self->stun_unauth.tokens, STUN_UNAUTH_BURST,
                  STUN_UNAUTH_REFILL_USEC, now);

    if (0 == self->stun_unauth.tokens)
        return false;

    if (!stun_source_allow(self, remote, now))
        return false;

    // there is one left: refilled right now
    return stun_unauth_allow(self);
}

/*----------------------------------------------------------------------------*/

static bool io_stun_request(ov_ice_proxy *self, uint8_t *buffer, size_t size,
                            const ov_socket_data *remote, size_t attr_size,
                            uint8_t *attr[]) {

    uint8_t response[OV_UDP_PAYLOAD_OCTETS] = {0};

    if (!ov_stun_attributes_get_type(attr, attr_size, ICE_PRIORITY)) {

        if (self->public.config.config.limits.allow_plain_stun &&
            ov_ice_candidate_ip_is_allowed(
                remote->host,
                self->public.config.config.limits.deny_private_candidates) &&
            stun_unauth_allow_from(self, remote))
            plain_stun_response(self, buffer, size, remote);
        goto ignore;
    }

    proxy_auth_ctx ctx = {.proxy = self, .stream = NULL};
    ov_stun_ice_auth_request auth = {0};
    ov_stun_ice_auth_status status = ov_stun_ice_auth_verify_request(
        buffer, size, attr, attr_size, true, proxy_auth_lookup, &ctx, &auth);

    if (OV_STUN_ICE_AUTH_OK != status) {

        bool is_authenticated_err =
            (OV_STUN_ICE_AUTH_ROLE_CONFLICT == status) &&
            (NULL != auth.local_pass) && (0 != auth.local_pass[0]);

        /* No response at all to a source deny_private_candidates refuses
         * (the source of a request may be spoofed), and authenticated
         * errors (a captured request may be sent again with the address of
         * a victim) within the limit of the source as well. Not within the
         * one of all: a flood of others does not keep a 487 from the peer. */
        if (!ov_ice_candidate_ip_is_allowed(
                remote->host,
                self->public.config.config.limits.deny_private_candidates))
            goto ignore;

        if (is_authenticated_err
                ? !stun_source_allow(self, remote,
                                     ov_time_get_current_time_usecs())
                : !stun_unauth_allow_from(self, remote))
            goto ignore;

        size_t err_len = ov_stun_ice_encode_error_response(
            response, sizeof(response), buffer, size, status,
            is_authenticated_err ? auth.local_pass : NULL);
        if (0 == err_len)
            goto error;

        proxy_send_raw(self, remote, response, err_len);
        goto ignore;
    }

    Stream *stream = ctx.stream;
    OV_ASSERT(stream && stream->session);

    /* The source of a request is a candidate (peer reflexive) as well: one
     * which deny_private_candidates refuses within the SDP is not answered,
     * and gets no pair whose checks would go there - the source of a
     * request with the credentials of the stream may be spoofed. */
    if (!ov_ice_candidate_ip_is_allowed(
            remote->host, stream->session->proxy->public.config.config.limits
                              .deny_private_candidates))
        goto ignore;

    if (auth.role_change_needed)
        session_change_role(stream->session, auth.peer_tiebreaker);

    size_t response_length = ov_stun_ice_encode_success_response(
        response, sizeof(response), buffer, size, &remote->sa, auth.local_pass);
    if (0 == response_length)
        goto error;

    Pair *pair = get_pair_by_remote(stream, remote);

    if (!pair) {

        /* NULL e.g. with the maximum of pairs reached: not answered. A
         * success response for a source no pair is formed with tells the
         * peer a path works which never carries media, and made whoever
         * knows the credentials send responses to any address (the
         * source of a request may be spoofed) without limit. */
        pair = stream_add_peer_reflexive_pair(stream, remote, auth.priority);
        if (!pair) goto ignore;

        pair->state = OV_ICE_PAIR_WAITING;

        stream_order(stream);
        stream_prune(stream);
    }

    // the peer at remote knows the credentials of the stream; if another
    // stream already owns this remote ip:port, do not nominate this pair
    // (incoming DTLS/SRTP would still demux to the other stream).
    if (!register_pair(pair)) goto ignore;

    /* A completed stream runs no checks, see stream_follow_peer */
    bool follow =
        (OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun) &&
        stream->selected && (pair != stream->selected);

    if (follow) {

        if (auth.use_candidate && !stream->session->controlling)
            pair_nominated_by_peer(pair);

        if (stream->session->controlling || pair->nominated)
            stream_follow_peer(stream, pair);

    } else if (auth.use_candidate && !stream->session->controlling) {

        /* Selected once a check of the pair succeeded (RFC 8445 7.3.1.5),
         * see the success response. A nominated pair of an address no
         * check succeeded for was selected at once: all outgoing media was
         * sent to whoever sent the request. */
        pair_nominated_by_peer(pair);

        if (OV_ICE_PAIR_SUCCESS == pair->state)
            stream->selected = pair;

        /* At most one immediate check of the pair per Ta: each request
         * with the credentials (the source may be spoofed) sent one at
         * once. A pair not checked now is checked by the trigger queue
         * below, paced. */
        uint64_t now = ov_time_get_current_time_usecs();
        if ((0 == pair->progress.last) ||
            (now - pair->progress.last >=
             self->public.config.config.timeouts.stun.connectivity_pace_usecs))
            send_stun_binding_request(self, pair);
    }

    switch (pair->state) {

    case OV_ICE_PAIR_SUCCESS:
        break;

    case OV_ICE_PAIR_WAITING:
    case OV_ICE_PAIR_FROZEN:
    case OV_ICE_PAIR_PROGRESS:
    case OV_ICE_PAIR_FAILED:

        if (!follow && (0 == ov_list_get_pos(stream->trigger, pair))) {

            if (ov_list_queue_push(stream->trigger, pair)) {

                pair->state = OV_ICE_PAIR_WAITING;

                if (OV_ICE_PROXY_GENERIC_FAILED ==
                    stream->state_protocol.stun) {
                    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_RUNNING;
                    stream_state_change(stream);
                }

            } else {
                pair->state = OV_ICE_PAIR_FAILED;
            }
        }

        break;
    }

    session_update_stun(stream->session);
    proxy_send_raw(self, remote, response, response_length);

ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_stun_success(ov_ice_proxy *self, uint8_t *buffer, size_t size,
                            const ov_socket_data *remote, size_t attr_size,
                            uint8_t *attr[]) {

    if (!self || !buffer || !size || !remote || !attr_size || !attr)
        goto ignore;

    Pair *pair =
        transaction_get(self, ov_stun_frame_get_transaction_id(buffer, size));

    if (!pair)
        goto ignore;

    if (!ov_stun_ice_auth_verify_response(buffer, size, attr, attr_size,
                                          pair->stream->remote.pass, true))
        goto ignore;

    /* Check if we get a symmetric response, before the transaction is
     * used up (RFC 8445 7.2.5.2.1) */

    if ((pair->remote.socket.port != remote->port) ||
        (0 !=
         strncmp(pair->remote.socket.host, remote->host, OV_HOST_NAME_MAX)))
        goto ignore;

    if (pair !=
        transaction_unset(
            self, (char *)ov_stun_frame_get_transaction_id(buffer, size)))
        goto ignore;

    // the peer answered at the address of the pair (RFC 7675)
    pair->consent_last = ov_time_get_current_time_usecs();

    ov_socket_data xor_mapped = {0};
    uint32_t priority = 0;

    if (!ov_stun_ice_auth_decode_success_attrs(buffer, size, attr, attr_size,
                                               &xor_mapped, &priority))
        goto ignore;

    Stream *stream = pair->stream;
    Session *session = stream->session;

    /* A mapped address other than the external one is a peer reflexive
     * candidate of ours (RFC 8445 7.2.5.3.1). There is one socket for all,
     * so the pair stays the same: a new pair was added here, with the
     * remote address of this pair, i.e. a duplicate, without a check
     * whether it was added at all. */

    UNUSED(xor_mapped);
    UNUSED(priority);

    /* The peer at remote knows the credentials of the stream, and receives
     * at remote: it takes the address over from a stream which registered
     * it on (maybe spoofed) requests only. If the address is registered for
     * another stream which was answered at it as well, this pair is not
     * nominated (incoming DTLS/SRTP would still demux to the other stream). */
    if (!register_pair_answered(pair))
        goto ignore;

    /* Succeeded once registered only. The pair of a refused address was
     * set to SUCCESS before: neither valid nor checked again, it never
     * failed, and the stream ran until the timeout of the session. It
     * stays in progress now, and fails by the timeout of the pair. */

    pair->state = OV_ICE_PAIR_SUCCESS;
    pair->success_count++;
    pair->progress.started = 0;
    pair->follow.answered = true;

    if (0 == ov_list_get_pos(stream->valid, pair)) {
        if (!ov_list_push(stream->valid, pair)) {
            pair->state = OV_ICE_PAIR_FAILED;
            goto error;
        }
    }

    /* add retriggered check to increase success count */
    if (0 == ov_list_get_pos(stream->trigger, pair))
        ov_list_queue_push(stream->trigger, pair);

    /* A success response on the nominated pair selects it: nominated by
     * us (controlling) or by the peer with USE-CANDIDATE (controlled). We
     * support one component id per stream. */

    if (pair->nominated) {

        bool pair_changed = (stream->selected != pair);
        bool follow = stream->selected && (OV_ICE_PROXY_GENERIC_COMPLETED ==
                                           stream->state_protocol.stun);
        stream->selected = pair;
        stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_COMPLETED;
        ov_log_debug("Stream %s completed STUN", stream->uuid);

        if (!stream_consent_start(stream))
            ov_log_error("Stream %s no consent checks", stream->uuid);

        /* The DTLS association of the peer moves to the pair selected, if
         * it was done over another pair - a verified one only, i.e. one
         * whose handshake is done with the certificate of the SDP
         * (srtp.ready, see get_profile). A handshake which is not done
         * stays with the pair it was started at: whoever got a pair
         * registered (a captured Binding request sent again from another
         * address) may have started it, and the ClientHello of the peer
         * given to the association of somebody else is never answered.
         * The peer starts its own at the pair selected (io_external_ssl),
         * and a handshake of the peer which is done later at another pair
         * moves then (stream_complete_dtls). */

        if (!pair->srtp.ready) {
            for (Pair *holder = stream->pairs; holder;
                 holder = ov_node_next(holder)) {
                if ((holder != pair) && holder->srtp.ready) {
                    pair_adopt_dtls(pair, holder);
                    break;
                }
            }
        }

        /* The keys in use stay in use if the association they are of is
         * gone (closed by the peer) */

        if ((stream->state_protocol.dtls == OV_ICE_PROXY_GENERIC_COMPLETED) &&
            ((pair_changed && pair->srtp.ready) ||
             (stream->state_protocol.srtp != OV_ICE_PROXY_GENERIC_COMPLETED)))
            stream_callback_selected_ready(stream);

        stream_state_change(stream);

        if (OV_TIMER_INVALID != stream->timer.nominate) {

            ov_event_loop_timer_unset(session->proxy->public.config.loop,
                                      stream->timer.nominate, NULL);

            stream->timer.nominate = OV_TIMER_INVALID;
        }

        if (pair_changed) {

            follow_drop_nominations(stream, session->controlling
                                                ? UINT64_MAX
                                                : pair->follow.nomination);
            if (follow)
                follow_end(stream);
        }
    }

    session_update_stun(session);
ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_stun_error(ov_ice_proxy *self, uint8_t *buffer, size_t size,
                          const ov_socket_data *remote, size_t attr_size,
                          uint8_t *attr[]) {

    if (!self || !buffer || !size || !remote || !attr_size || !attr)
        goto ignore;

    Transaction *transaction = transaction_lookup(
        self, ov_stun_frame_get_transaction_id(buffer, size));

    if (!transaction || !transaction->pair)
        goto ignore;

    Pair *pair = transaction->pair;

    /* The role the request was sent with, the transaction is gone below */
    bool request_controlling = transaction->controlling;

    /* An error response fails the pair of the transaction (RFC 8445
     * 7.2.5.2.2): it counts only from the address checked AND with a
     * valid MESSAGE-INTEGRITY signed with the peer password (the tx ID
     * alone is observable on-path). */

    if ((pair->remote.socket.port != remote->port) ||
        (0 !=
         strncmp(pair->remote.socket.host, remote->host, OV_HOST_NAME_MAX)))
        goto ignore;

    if (!pair->stream || !pair->stream->session)
        goto ignore;

    if (!ov_stun_ice_auth_verify_response(buffer, size, attr, attr_size,
                                          pair->stream->remote.pass, false))
        goto ignore;

    if (pair !=
        transaction_unset(
            self, (char *)ov_stun_frame_get_transaction_id(buffer, size)))
        goto ignore;

    uint16_t errorcode = 0;
    if (ov_stun_ice_auth_decode_error_code(buffer, size, attr, attr_size,
                                           &errorcode) &&
        (ICE_ROLE_CONFLICT == errorcode)) {

        /* The role is switched if it still is the one the request was
         * sent with (RFC 8445 7.2.5.1). Several checks are open at a time:
         * the 487 of a second one, sent before the switch, switched the
         * role back into the conflict, and a peer which answered each
         * check with 487 turned the role with each of them.
         *
         * The role is the one of the transaction, not of the pair: a pair
         * has several checks open, and the role of its last request said
         * nothing about the request this response answers. */
        if (request_controlling == pair->stream->session->controlling)
            session_change_role(pair->stream->session,
                                pair->stream->session->tiebreaker);

        goto ignore;
    }

    pair->state = OV_ICE_PAIR_FAILED;
    pair->progress.started = 0;

    OV_ASSERT(pair->stream);
    OV_ASSERT(pair->stream->session);

    session_update_stun(pair->stream->session);

ignore:
    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool io_external_stun(ov_ice_proxy *self, uint8_t *buffer, size_t size,
                             const ov_socket_data *remote) {

    size_t attr_size = IMPL_STUN_ATTR_FRAMES;
    uint8_t *attr[attr_size];
    memset(attr, 0, attr_size * sizeof(uint8_t *));

    if (!self || !buffer || !size || !remote)
        goto error;

    // the peers go on with their checks if we do not
    sessions_timers_retry(self);

    uint16_t method = ov_stun_frame_get_method(buffer, size);

    if (!ov_stun_frame_is_valid(buffer, size))
        goto ignore;

    if (!ov_stun_frame_has_magic_cookie(buffer, size))
        goto ignore;

    if (!ov_stun_frame_slice(buffer, size, attr, attr_size))
        goto ignore;

    if (!ov_stun_check_fingerprint(buffer, size, attr, attr_size, false))
        goto ignore;

    switch (method) {

    case STUN_BINDING:
        break;

    default:
        goto ignore;
    }

    if (ov_stun_frame_class_is_indication(buffer, size))
        goto ignore;

    if (ov_stun_frame_class_is_request(buffer, size)) {

        return io_stun_request(self, buffer, size, remote, attr_size, attr);

    } else if (ov_stun_frame_class_is_success_response(buffer, size)) {

        return io_stun_success(self, buffer, size, remote, attr_size, attr);

    } else if (ov_stun_frame_class_is_error_response(buffer, size)) {

        return io_stun_error(self, buffer, size, remote, attr_size, attr);
    }

ignore:
    return true;

error:
    return false;
}

/*---------------------------------------------------------------------------*/

