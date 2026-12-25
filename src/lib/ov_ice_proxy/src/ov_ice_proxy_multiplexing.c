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
*/
#include "ov_ice_proxy_multiplexing_internal.h"
#include "ov_ice_proxy_recv.h"

#include <ov_arch/ov_arch_memory.h>
#include <ov_encryption/ov_dtls_cookie.h>
#include <ov_ice/ov_ice.h>

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL ov_ice_proxy *as_ice_proxy(const void *data) {

    ov_ice_proxy_generic *generic = ov_ice_proxy_generic_cast(data);
    if (!generic)
        return NULL;

    if (generic->type == OV_ICE_PROXY_MAGIC_BYTES)
        return (ov_ice_proxy *)data;

    return NULL;
}

static bool init_config(ov_ice_proxy_generic_config *config) {

    if (!ov_ptr_valid(config,
                      "Cannot initialize ICE Proxy Config - no config") ||
        !ov_ptr_valid(config->loop,
                      "Cannot initialize ICE Proxy Config - no loop") ||
        !ov_cond_valid(0 != config->external.host[0],
                       "Cannot initialize ICE Proxy Config - no host given") ||
        !ov_cond_valid(0 != config->config.dtls.cert[0],
                       "Cannot initialize ICE Proxy Config - no certificate "
                       "given") ||
        !ov_cond_valid(0 != config->config.dtls.key[0],
                       "Cannot initialize ICE Proxy Config - no key given")) {

        return false;
    }

    if (0 == config->config.limits.transaction_lifetime_usecs)
        config->config.limits.transaction_lifetime_usecs =
            OV_ICE_PROXY_TRANSACTIONS_LIFETIME_DEFAULT;

    if (0 == config->config.timeouts.stun.connectivity_pace_usecs)
        config->config.timeouts.stun.connectivity_pace_usecs =
            OV_ICE_PROXY_CONNECTIVITY_PACE_USECS;

    /* Checks without a pause were a busy loop, and a flood for the peer */
    if (OV_ICE_CONNECTIVITY_PACE_MIN_USECS >
        config->config.timeouts.stun.connectivity_pace_usecs) {

        ov_log_warning("ICE proxy: connectivity pace %" PRIu64
                       " usecs taken as %i usecs",
                       config->config.timeouts.stun.connectivity_pace_usecs,
                       OV_ICE_CONNECTIVITY_PACE_MIN_USECS);

        config->config.timeouts.stun.connectivity_pace_usecs =
            OV_ICE_CONNECTIVITY_PACE_MIN_USECS;
    }

    if (0 == config->config.timeouts.stun.session_timeout_usecs)
        config->config.timeouts.stun.session_timeout_usecs =
            OV_ICE_PROXY_SESSION_TIMEOUT_USECS;

    if (0 == config->config.dtls.dtls.keys.quantity)
        config->config.dtls.dtls.keys.quantity =
            OV_ICE_PROXY_DTLS_KEYS_QUANTITY_DEFAULT;

    if (0 == config->config.dtls.dtls.keys.length)
        config->config.dtls.dtls.keys.length =
            OV_ICE_PROXY_DTLS_KEYS_LENGTH_DEFAULT;

    if (DTLS1_COOKIE_LENGTH < config->config.dtls.dtls.keys.length)
        config->config.dtls.dtls.keys.length = DTLS1_COOKIE_LENGTH;

    if (0 == config->config.dtls.dtls.keys.lifetime_usec)
        config->config.dtls.dtls.keys.lifetime_usec =
            OV_ICE_PROXY_DTLS_KEYS_LIFETIME_DEFAULT;

    if (0 == config->config.dtls.srtp.profile[0])
        snprintf(config->config.dtls.srtp.profile,
                 sizeof(config->config.dtls.srtp.profile), "%s",
                 ov_ice_proxy_generic_dtls_SRTP_PROFILES);

    /* A profile without SRTP policy (see ov_ice_srtp_policy_from_profile)
     * was offered if configured, and its keys exported: the stream failed
     * after the handshake. */

    if (!srtp_profiles_supported(config->config.dtls.srtp.profile)) {

        ov_log_error("Cannot initialize ICE Proxy Config - SRTP profiles %s "
                     "not supported, supported are %s",
                     config->config.dtls.srtp.profile,
                     ov_ice_proxy_generic_dtls_SRTP_PROFILES);
        return false;
    }

    return true;
}

/* keepalive_usecs of the configuration is the mean time between consent
 * checks (RFC 7675 5.1: randomized by +-20 %), bounded so that at least three
 * checks fall within the time consent is lost without answer */
OV_ICE_MUX_INTERNAL void consent_intervals_from_keepalive(ov_ice_proxy *self,
                                                          uint64_t keepalive) {

    if (!self || (0 == keepalive))
        return;

    uint64_t max = self->consent.timeout_usecs / 3;
    uint64_t interval = keepalive;

    if (interval < OV_ICE_PROXY_MULTIPLEXING_KEEPALIVE_MIN_USECS)
        interval = OV_ICE_PROXY_MULTIPLEXING_KEEPALIVE_MIN_USECS;

    if (interval > max)
        interval = max;

    if (interval != keepalive) {
        ov_log_warning("ICE proxy: keepalive %" PRIu64
                       " usecs taken as %" PRIu64 " usecs",
                       keepalive, interval);
    }

    self->consent.interval_min_usecs = interval - interval / 5;
    self->consent.interval_max_usecs = interval + interval / 5;
}

/*----------------------------------------------------------------------------*/

static bool remote_key(const ov_socket_data *remote, char *key, size_t size) {

    int len = snprintf(key, size, "%s:%i", remote->host, remote->port);
    return (len > 0) && ((size_t)len < size);
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool register_pair(Pair *pair) {

    /* The address of a pair is registered for its stream once a STUN
     * message of the check of the pair was authenticated, i.e. the peer at
     * the address knows the credentials of the stream. DTLS and SRTP are
     * accepted from registered addresses only.
     *
     * Addresses were registered with the candidates of the SDP: whoever
     * announced the address of someone else first got the DTLS and RTP of
     * that address, and the candidate of the owner was refused. */

    char key[OV_HOST_NAME_MAX + 20] = {0};

    if (!pair || !pair->stream)
        goto error;

    if (0 == pair->remote.socket.host[0])
        goto error;

    if (!remote_key(&pair->remote.socket, key, sizeof(key)))
        goto error;

    ov_dict *remote = pair->stream->session->proxy->remote;

    Stream *existing = ov_dict_get(remote, key);
    if (pair->stream == existing)
        return true;

    if (existing) {
        ov_log_error("remote %s already registered for another stream", key);
        goto error;
    }

    char *k = ov_string_dup(key);
    if (!k)
        goto error;

    if (!ov_dict_set(remote, k, pair->stream, NULL)) {
        k = ov_data_pointer_free(k);
        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool register_pair_answered(Pair *pair) {

    /* A check of the pair was answered at its address, authenticated, with
     * our transaction id: the peer receives at the address. A request alone
     * does not show this, its source may be spoofed: whoever had credentials
     * of a stream of its own registered the address of another peer for
     * that stream first, and kept the peer out (its pair was never selected).
     * Such a registration is taken over, one whose pair was answered at the
     * address as well stays. */

    if (register_pair(pair))
        return true;

    char key[OV_HOST_NAME_MAX + 20] = {0};

    if (!pair || !pair->stream || (0 == pair->remote.socket.host[0]) ||
        !remote_key(&pair->remote.socket, key, sizeof(key)))
        return false;

    ov_dict *remote = pair->stream->session->proxy->remote;
    Stream *existing = ov_dict_get(remote, key);
    if (!existing || (existing == pair->stream))
        return false;

    Pair *other = get_pair_by_remote(existing, &pair->remote.socket);
    if (other && (0 < other->success_count))
        return false;

    ov_log_info("remote %s registered for another stream without an answer "
                "at it: taken over",
                key);

    ov_dict_del(remote, key);
    return register_pair(pair);
}

/*----------------------------------------------------------------------------*/

static bool unregister_pair(Pair *pair) {

    char key[OV_HOST_NAME_MAX + 20] = {0};

    if (!pair)
        goto error;
    if (!pair->stream)
        goto error;
    if (0 == pair->remote.socket.host[0])
        goto error;

    if (!remote_key(&pair->remote.socket, key, sizeof(key)))
        goto error;

    ov_dict *remote = pair->stream->session->proxy->remote;

    // the address may be registered for another stream by now
    if (pair->stream != ov_dict_get(remote, key))
        return true;

    ov_dict_del(remote, key);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL void *pair_free(void *self) {

    if (!self)
        return NULL;
    Pair *pair = (Pair *)self;

    if (!pair->stream)
        goto done;

    transactions_drop_pair(pair->stream->session->proxy, pair);

    unregister_pair(pair);

    /* The pair was left in the lists of the stream */

    if (pair->stream->valid)
        ov_list_remove_if_included(pair->stream->valid, pair);

    if (pair->stream->trigger)
        ov_list_remove_if_included(pair->stream->trigger, pair);

    dtls_drop(pair);

    if (pair->dtls.ctx) {
        SSL_CTX_free(pair->dtls.ctx);
        pair->dtls.ctx = NULL;
    }

    ov_node_unplug((void **)&pair->stream->pairs, pair);
    if (pair == pair->stream->selected)
        pair->stream->selected = NULL;

done:
    pair = ov_data_pointer_free(pair);
    return pair;
}

/*----------------------------------------------------------------------------*/

/* true if the DTLS association of the pair shows the peer at the address of
 * the pair: we started it (active), its handshake is done, or the peer
 * returned our cookie (it received at the address). A passive association
 * of a DTLS 1.3 ClientHello without cookie is started by anybody, with any
 * source address, and kept until its deadline: one per address of a
 * captured Binding request sent again kept all pairs of the stream. */
static bool dtls_shows_peer(const Pair *pair) {

    if (!pair->dtls.ssl)
        return false;

    return (OV_ICE_PROXY_GENERIC_DTLS_ACTIVE == pair->dtls.type) ||
           pair->dtls.handshaked || ov_dtls_cookie_is_returned(pair->dtls.ssl);
}

/*----------------------------------------------------------------------------*/

/* Pairs made for a Binding request whose check was not answered, protected
 * by a returned cookie only: at most this many per stream, and per host */
#define COOKIE_PROTECTED_MAX 4
#define COOKIE_PROTECTED_PER_HOST_MAX 2

/* true if the pair is one made for a Binding request whose check was never
 * answered, which is not the selected one and has no keys */
static bool pair_is_unanswered_peer_reflexive(const Pair *pair) {

    return (OV_ICE_PEER_REFLEXIVE == pair->local.type) &&
           (0 == pair->success_count) && (pair != pair->stream->selected) &&
           !pair->srtp.ready;
}

/*----------------------------------------------------------------------------*/

/* true if the pair (pair_is_unanswered_peer_reflexive) has an association
 * which shows the peer by a returned cookie only, and for the first time:
 * whoever receives at the address returns the cookie (a captured Binding
 * request sent again from many ports of its own host), and starts its
 * association again at the deadline. */
static bool pair_has_cookie_only(const Pair *pair) {

    return pair->dtls.ssl &&
           (OV_ICE_PROXY_GENERIC_DTLS_ACTIVE != pair->dtls.type) &&
           !pair->dtls.handshaked && !pair->dtls.cookie_protection_spent &&
           ov_dtls_cookie_is_returned(pair->dtls.ssl);
}

/*----------------------------------------------------------------------------*/

/* true if the pair, protected by a returned cookie only, keeps it: in the
 * order the pairs were made, fewer than COOKIE_PROTECTED_MAX older ones kept
 * theirs, and fewer than COOKIE_PROTECTED_PER_HOST_MAX of its host. The
 * older ones keep it: a handshake of the peer under way is not taken from it
 * by a flood which comes later, and a flood of one host holds two pairs at
 * most. */
static bool pair_keeps_cookie_protection(const Pair *pair) {

    const Pair *protected[OV_ICE_PROXY_PAIRS_MAX] = {0};
    size_t count = 0;

    // the ones protected so, in the order they were made (stable)
    for (const Pair *p = pair->stream->pairs;
         p && (count < OV_ICE_PROXY_PAIRS_MAX); p = ov_node_next((void *)p)) {

        if (!pair_is_unanswered_peer_reflexive(p) || !pair_has_cookie_only(p))
            continue;

        size_t at = count;

        while ((at > 0) && (protected[at - 1]->created > p->created)) {
            protected[at] = protected[at - 1];
            at--;
        }

        protected[at] = p;
        count++;
    }

    const Pair *kept[COOKIE_PROTECTED_MAX] = {0};
    size_t kept_count = 0;

    for (size_t i = 0; i < count; i++) {

        const Pair *p = protected[i];
        size_t host = 0;

        for (size_t k = 0; k < kept_count; k++) {
            if (0 == strncmp(kept[k]->remote.socket.host, p->remote.socket.host,
                             sizeof(p->remote.socket.host)))
                host++;
        }

        bool keeps = (kept_count < COOKIE_PROTECTED_MAX) &&
                     (host < COOKIE_PROTECTED_PER_HOST_MAX);

        if (p == pair)
            return keeps;

        if (keeps)
            kept[kept_count++] = p;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* true if the pair may make room: made for the address of a Binding request
 * (peer reflexive), no check of it was ever answered, not the selected one,
 * and without a DTLS association which shows the peer. The peer may start
 * its handshake at a pair before the check of the pair was answered (once
 * its own check succeeded): the pair was dropped with the handshake of the
 * peer. A handshake which is not done is dropped at its deadline, the pair
 * may go then.
 *
 * An association which shows the peer by a returned cookie only protects
 * its pair once (cookie_protection_spent), and within bounds
 * (pair_keeps_cookie_protection): whoever received at many ports of its
 * host returned the cookie at each, 8 pairs a second with 15 seconds each
 * kept all pairs of the stream, and the address the peer moved to got
 * none. */
static bool pair_may_make_room(const Pair *pair) {

    if (!pair_is_unanswered_peer_reflexive(pair))
        return false;

    if (!dtls_shows_peer(pair))
        return true;

    if (!pair_has_cookie_only(pair)) {

        // active or done: of the peer; a cookie returned once more: none
        return !((OV_ICE_PROXY_GENERIC_DTLS_ACTIVE == pair->dtls.type) ||
                 pair->dtls.handshaked);
    }

    return !pair_keeps_cookie_protection(pair);
}

/*----------------------------------------------------------------------------*/

/* true if the pair may make room (pair_may_make_room), and the time a check
 * is given is over: nobody showed to be reachable at that address. */
static bool pair_is_unanswered(const Pair *pair, uint64_t now) {

    if (!pair_may_make_room(pair))
        return false;

    // (no subtraction which wraps with a clock set back)
    if (now < pair->created)
        return false;

    return (now - pair->created) >= OV_ICE_PROXY_PAIR_TIMEOUT_USECS;
}

/*----------------------------------------------------------------------------*/

/* Makes room within a stream which has its maximum of pairs.
 *
 * A Binding request is not protected against being sent again: a captured
 * one, sent from other addresses, makes a pair for each of them, up to the
 * maximum. Those pairs stayed (failed, at best), and the stream took no pair
 * any more: not for an address the peer moves to, not for a candidate
 * signaled later. Done when room is needed only, so nothing changes for a
 * stream which has room. */
static void stream_drop_unanswered_pairs(Stream *stream) {

    uint64_t now = ov_time_get_current_time_usecs();

    Pair *pair = stream->pairs;

    while (pair) {

        Pair *next = ov_node_next(pair);

        if (pair_is_unanswered(pair, now)) {

            ov_log_debug("%s dropped unanswered pair of %s:%i", stream->uuid,
                         pair->remote.socket.host, pair->remote.socket.port);

            pair_free(pair);
        }

        pair = next;
    }
}

/*----------------------------------------------------------------------------*/

/* Makes room within a stream which has its maximum of pairs, none of which
 * is over the time of its check (stream_drop_unanswered_pairs): the oldest
 * pair made for a Binding request whose check was never answered goes.
 *
 * Expiry alone did not do: the captured request sent again from fresh
 * addresses every few seconds kept the stream full of pairs within their
 * time, and an address the peer moved to got no pair. The pair of the
 * peer is answered within a round trip, so it is not the oldest one without
 * answer for long; the number of pairs made per second is bounded
 * (stream_add_peer_reflexive_pair). Never the selected pair, never one
 * with an association which shows the peer (pair_may_make_room). */
static void stream_drop_oldest_unanswered_pair(Stream *stream) {

    Pair *oldest = NULL;

    for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {

        if (!pair_may_make_room(pair))
            continue;

        if (!oldest || (pair->created < oldest->created))
            oldest = pair;
    }

    /* A completed stream which followed the peer to as many addresses as
     * there are pairs: each of them was answered once. The pairs left
     * behind go, the one without request of the peer for the longest time
     * first. (An association which is not done keeps its pair.) */

    if (!oldest && stream->selected &&
        (OV_ICE_PROXY_GENERIC_COMPLETED == stream->state_protocol.stun)) {

        for (Pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {

            if ((pair == stream->selected) || pair->dtls.ssl ||
                pair->nominated)
                continue;

            if (!oldest || (pair->follow.asked < oldest->follow.asked) ||
                ((pair->follow.asked == oldest->follow.asked) &&
                 (pair->created < oldest->created)))
                oldest = pair;
        }
    }

    if (!oldest)
        return;

    ov_log_debug("%s dropped the oldest unanswered pair of %s:%i",
                 stream->uuid, oldest->remote.socket.host,
                 oldest->remote.socket.port);

    pair_free(oldest);
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL Pair *pair_create(Stream *stream) {

    Pair *pair = NULL;
    if (!stream)
        goto error;

    if (ov_node_count(stream->pairs) >= OV_ICE_PROXY_PAIRS_MAX)
        stream_drop_unanswered_pairs(stream);

    if (ov_node_count(stream->pairs) >= OV_ICE_PROXY_PAIRS_MAX)
        stream_drop_oldest_unanswered_pair(stream);

    if (ov_node_count(stream->pairs) >= OV_ICE_PROXY_PAIRS_MAX) {

        ov_log_debug("%s reached the maximum of %i pairs", stream->uuid,
                     OV_ICE_PROXY_PAIRS_MAX);
        goto error;
    }

    pair = calloc(1, sizeof(Pair));
    if (!pair)
        goto error;

    if (!ov_node_push((void **)&stream->pairs, pair))
        goto error;

    pair->stream = stream;
    pair->dtls.timer = OV_TIMER_INVALID;
    pair->created = ov_time_get_current_time_usecs();

    return pair;
error:
    pair_free(pair);
    return NULL;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL ssize_t pair_send(Pair *pair, const uint8_t *buffer, size_t size) {

    if (!pair || !buffer || (0 == size))
        goto error;

    OV_ASSERT(pair->stream);
    OV_ASSERT(pair->stream->session);
    Stream *stream = pair->stream;
    Session *session = stream->session;
    ov_ice_proxy *proxy = session->proxy;
    OV_ASSERT(proxy);

    if (-1 == proxy->socket)
        goto error;

    if (!pair->remote.cached_valid ||
        (pair->remote.cached_socket != proxy->socket) ||
        (pair->remote.cached_port != pair->remote.socket.port) ||
        (0 != strncmp(pair->remote.cached_host, pair->remote.socket.host,
                      OV_HOST_NAME_MAX))) {

        struct sockaddr_storage local_address = {0};
        socklen_t len = sizeof(local_address);
        if (0 != getsockname(proxy->socket, (struct sockaddr *)&local_address,
                             &len))
            goto error;

        struct sockaddr_storage dest = {0};

        if (!ov_socket_fill_sockaddr_storage(&dest, local_address.ss_family,
                                             pair->remote.socket.host,
                                             pair->remote.socket.port)) {
            pair->remote.cached_valid = false;
            goto error;
        }

        len = sizeof(struct sockaddr_in);
        if (dest.ss_family == AF_INET6)
            len = sizeof(struct sockaddr_in6);

        pair->remote.cached_dest = dest;
        pair->remote.cached_dest_len = len;
        memset(pair->remote.cached_host, 0, sizeof(pair->remote.cached_host));
        snprintf(pair->remote.cached_host, sizeof(pair->remote.cached_host),
                 "%s", pair->remote.socket.host);
        pair->remote.cached_port = pair->remote.socket.port;
        pair->remote.cached_socket = proxy->socket;
        pair->remote.cached_valid = true;
    }

    ssize_t out = sendto(proxy->socket, buffer, size, 0,
                         (struct sockaddr *)&pair->remote.cached_dest,
                         pair->remote.cached_dest_len);
    /*
        ov_log_debug("pair %p send %zi bytes to %s:%i",
            pair, out, pair->remote.socket.host, pair->remote.socket.port);
    */
    return out;
error:
    return -1;
}

/*----------------------------------------------------------------------------*/

static uint32_t type_preference(ov_ice_candidate_type type) {

    uint32_t preference = 0;

    // 0 (lowest) - 126 (MAX)

    switch (type) {

    case OV_ICE_HOST:

        preference = 126;
        break;

    case OV_ICE_SERVER_REFLEXIVE:

        preference = 100;
        break;

    case OV_ICE_PEER_REFLEXIVE:

        // MUST be higher than ICE_SERVER_REFLEXIVE
        preference = 110;
        break;

    case OV_ICE_RELAYED:

        preference = 0;
        break;

    default:
        preference = 0;
        break;
    }

    return preference;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool pair_calculate_local_priority(Pair *pair) {

    if (!pair)
        return false;

    /*
     *      This is an implementation of RFC 8445 5.1.2.1,
     *      using
     *
     *      RFC 8421 Guidelines for Multihomed and IPv4/IPv6 Dual-Stack
     *               Interactive Connectivity Establishment (ICE)
     *
     */

    pair->local.priority = (1 << 24) * type_preference(pair->local.type) +
                           (1 << 8) * 65535 + (1) * (256 - 1);

    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool pair_calculate_priority(Pair *pair) {

    if (!pair)
        return false;

    OV_ASSERT(pair->stream);
    OV_ASSERT(pair->stream->session);

    Session *session = pair->stream->session;

    uint32_t g = 0;
    uint32_t d = 0;
    uint32_t min = 0;
    uint32_t max = 0;
    uint32_t add = 0;

    if (!session->controlling) {

        g = (uint32_t)pair->remote.priority;
        d = (uint32_t)pair->local.priority;

    } else {

        d = (uint32_t)pair->remote.priority;
        g = (uint32_t)pair->local.priority;
    }

    min = d;
    max = d;
    add = 0;

    if (g > d) {

        add = 1;
        max = g;
        min = d;

    } else {

        max = d;
        min = g;
    }

    pair->priority = (((uint64_t)1 << 32) * min) + (2ULL * max) + add;
    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL Pair *get_pair_by_remote(Stream *stream, const ov_socket_data *remote) {

    if (!stream || !remote)
        goto error;

    Pair *pair = stream->pairs;
    while (pair) {

        if ((pair->remote.socket.port == remote->port) &&
            (0 == ov_string_compare(pair->remote.socket.host, remote->host))) {

            break;
        }

        pair = ov_node_next(pair);
    }

    return pair;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL Pair *get_pair_by_candidate(Stream *stream, const ov_ice_candidate *c) {

    char addr[OV_HOST_NAME_MAX] = {0};

    if (!stream || !c ||
        !ov_ice_candidate_address_canonical(c->addr, addr, sizeof(addr)))
        goto error;

    Pair *pair = stream->pairs;
    while (pair) {

        if ((pair->remote.socket.port == c->port) &&
            (0 == ov_string_compare(pair->remote.socket.host, addr))) {

            break;
        }

        pair = ov_node_next(pair);
    }

    return pair;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool session_report_state(uint32_t timer, void *data) {

    UNUSED(timer);

    Session *session = (Session *)data;
    if (!session)
        return false;

    session->timer.report = OV_TIMER_INVALID;

    if (session->reported == session->state)
        return true;

    session->reported = session->state;

    // the callback may drop the session, it is not used after
    if (session->proxy->public.config.callbacks.session.state)
        session->proxy->public.config.callbacks.session.state(
            session->proxy->public.config.callbacks.userdata, session->uuid,
            session->state);

    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL void session_state_change(Session *session) {

    if (!session)
        goto error;

    Stream *stream = session->streams;
    if (!stream)
        goto error;

    bool completed = true;
    bool failed = false;

    while (stream) {

        switch (stream->state) {

        case OV_ICE_PROXY_GENERIC_RUNNING:
            completed = false;
            break;

        case OV_ICE_PROXY_GENERIC_FAILED:
            failed = true;
            break;

        default:
            break;
        }

        stream = ov_node_next(stream);
    }

    if (failed) {

        session->state = OV_ICE_PROXY_GENERIC_FAILED;
        ov_log_debug("session %s - failed", session->uuid);

    } else if (completed) {

        session->state = OV_ICE_PROXY_GENERIC_COMPLETED;
        ov_log_debug("session %s - completed", session->uuid);

    } else {

        goto error;
    }

    if (OV_TIMER_INVALID != session->timer.session_timeout) {
        ov_event_loop_timer_unset(session->proxy->public.config.loop,
                                  session->timer.session_timeout, NULL);
        session->timer.session_timeout = OV_TIMER_INVALID;
    }

    /* A failed session was never reported. Each state is reported once,
     * from the event loop: the callback may drop the session, which was
     * used after the callback returned. */

    if (session->reported == session->state)
        goto error;

    if (OV_TIMER_INVALID != session->timer.report)
        goto error;

    session->timer.report = ov_event_loop_timer_set(
        session->proxy->public.config.loop, 1, session, session_report_state);

    // never reported, a session which failed stayed for good
    if (OV_TIMER_INVALID == session->timer.report)
        session_timer_lost(session);

error:
    return;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL void stream_state_change(Stream *stream) {

    if (!stream)
        goto error;

    if (stream->selected) {

        if (!stream->selected->srtp.profile)
            get_profile(stream->selected);
    }

    if ((stream->state_protocol.stun == OV_ICE_PROXY_GENERIC_COMPLETED) &&
        (stream->state_protocol.dtls == OV_ICE_PROXY_GENERIC_COMPLETED) &&
        (stream->state_protocol.srtp == OV_ICE_PROXY_GENERIC_COMPLETED)) {

        stream->state = OV_ICE_PROXY_GENERIC_COMPLETED;

        ov_log_debug("Session %s stream %i|%s - completed",
                     stream->session->uuid, stream->index, stream->uuid);
    }

    if ((stream->state_protocol.stun == OV_ICE_PROXY_GENERIC_FAILED) ||
        (stream->state_protocol.dtls == OV_ICE_PROXY_GENERIC_FAILED) ||
        (stream->state_protocol.srtp == OV_ICE_PROXY_GENERIC_FAILED)) {

        stream->state = OV_ICE_PROXY_GENERIC_FAILED;

        ov_log_debug("Session %s stream %i|%s - failed", stream->session->uuid,
                     stream->index, stream->uuid);
    }

    session_state_change(stream->session);
error:
    return;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #stream FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

static Stream *stream_free(Stream *self) {

    if (!self)
        return NULL;

    /* The stream stayed in the streams of the proxy: a STUN request with
     * its ufrag used the stream freed */

    if (self->session) {

        if (self == ov_dict_get(self->session->proxy->streams, self->uuid))
            ov_dict_del(self->session->proxy->streams, self->uuid);

        ov_node_unplug((void **)&self->session->streams, self);
    }

    self->valid = ov_list_free(self->valid);
    self->trigger = ov_list_free(self->trigger);

    if (OV_TIMER_INVALID != self->timer.nominate) {

        if (self->session && self->session->proxy) {
            ov_event_loop_timer_unset(self->session->proxy->public.config.loop,
                                      self->timer.nominate, NULL);
        }

        self->timer.nominate = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != self->follow.timer) {

        if (self->session && self->session->proxy) {
            ov_event_loop_timer_unset(self->session->proxy->public.config.loop,
                                      self->follow.timer, NULL);
        }

        self->follow.timer = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != self->consent.timer) {

        if (self->session && self->session->proxy) {
            ov_event_loop_timer_unset(self->session->proxy->public.config.loop,
                                      self->consent.timer, NULL);
        }

        self->consent.timer = OV_TIMER_INVALID;
    }

    Pair *pair = NULL;
    while (self->pairs) {

        pair = (Pair *)ov_node_pop((void **)&self->pairs);
        pair = pair_free(pair);
    }

    ov_ice_srtp_probe_free(&self->remote.ssrc_probe);
    OPENSSL_cleanse(self->local.key, sizeof(self->local.key));
    OPENSSL_cleanse(self->remote.key, sizeof(self->remote.key));
    ov_arch_explicit_bzero(self->local.pass, sizeof(self->local.pass));
    ov_arch_explicit_bzero(self->remote.pass, sizeof(self->remote.pass));
    self = ov_data_pointer_free(self);
    return self;
}

/*----------------------------------------------------------------------------*/

static uint32_t create_ssrc(void) {

    uint32_t ssrc = 0;

    for (size_t attempt = 0; (ssrc <= OV_MAX_ANALOG_SSRC) && (attempt < 16);
         ++attempt) {
        ssrc = ov_random_uint32();
    }

    if (ssrc <= OV_MAX_ANALOG_SSRC) {
        ssrc = (uint32_t)OV_MAX_ANALOG_SSRC + 1;
    }

    return ssrc;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL Stream *stream_create(Session *session, int i) {

    Stream *stream = NULL;

    if (!session)
        goto error;

    stream = calloc(1, sizeof(Stream));
    if (!stream)
        goto error;

    stream->session = session;
    stream->index = i;
    stream->local.ssrc = create_ssrc();
    stream->state = OV_ICE_PROXY_GENERIC_RUNNING;
    stream->state_protocol.stun = OV_ICE_PROXY_GENERIC_RUNNING;
    stream->state_protocol.dtls = OV_ICE_PROXY_GENERIC_INIT;
    stream->state_protocol.srtp = OV_ICE_PROXY_GENERIC_INIT;

    stream->valid = ov_linked_list_create((ov_list_config){0});
    stream->trigger = ov_linked_list_create((ov_list_config){0});
    if (!stream->valid || !stream->trigger)
        goto error;

    ov_id_fill_with_uuid(stream->uuid);

    if (!ov_ice_string_fill_random(stream->local.pass, OV_ICE_PASS_MIN))
        goto error;

    if (!ov_node_push((void **)&session->streams, stream))
        goto error;

    char *key = ov_string_dup(stream->uuid);
    if (!key)
        goto error;

    if (!ov_dict_set(session->proxy->streams, key, stream, NULL)) {
        key = ov_data_pointer_free(key);
        goto error;
    }

    return stream;
error:
    stream_free(stream);
    return NULL;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL Stream *get_stream_by_remote(ov_ice_proxy *self,
                                    const ov_socket_data *remote) {

    char key[OV_HOST_NAME_MAX + 20] = {0};
    if (!self || !remote)
        goto error;

    snprintf(key, OV_HOST_NAME_MAX + 20, "%s:%i", remote->host, remote->port);
    return ov_dict_get(self->remote, key);
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/



/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL Stream *get_stream_by_ufrag(ov_ice_proxy *self, const char *ufrag,
                                   size_t ufrag_in_len) {

    /* The ufrag is part of the USERNAME of a STUN frame, without a
     * terminating zero: it was read with "%s", up to the next zero
     * anywhere behind. */

    char key[OV_ICE_UFRAG_MAX] = {0};

    if (!self || !ufrag || (0 == ufrag_in_len))
        goto error;

    if (ufrag_in_len >= sizeof(key))
        goto error;

    memcpy(key, ufrag, ufrag_in_len);
    return ov_dict_get(self->streams, key);
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* true if the peer was seen at the host of remote: the host of an address
 * (host and port) whose check was answered, or of the pair selected. A
 * candidate of the SDP of the peer, not checked, was taken as well: its
 * host is known to whoever knows the address of the peer (a private
 * address of the LAN of the peer, the public one of a NAT shared with
 * others), who used up the bound of the peer with that host and any
 * port. */
static bool host_is_of_peer(const Stream *stream, const ov_socket_data *remote) {

    for (const Pair *pair = stream->pairs; pair;
         pair = ov_node_next((void *)pair)) {

        if ((0 == pair->success_count) && (pair != stream->selected))
            continue;

        if (0 == strncmp(pair->remote.socket.host, remote->host,
                         sizeof(remote->host)))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL Pair *stream_add_peer_reflexive_pair(Stream *stream,
                                            const ov_socket_data *remote,
                                            uint64_t priority) {

    Pair *pair = NULL;
    if (!stream || !remote)
        goto error;

    /* Whoever captured a Binding request sends it again from as many
     * addresses as it likes, each makes a pair: the pairs made per second
     * are bounded, so the pair of the peer is not the oldest one without
     * answer before its check was answered (pair_create).
     *
     * With one bound for all, whoever sent the request again from as many
     * (spoofed) addresses at the start of each second used it up: the
     * address the peer moved to got its success response, but no pair. An
     * address of a host the peer was seen at (a new port of its NAT) has a
     * bound of its own, which is used up only by whoever sends with the
     * address of the host of the peer. */

    uint64_t now = ov_time_get_current_time_usecs();

    // (no subtraction which wraps with a clock set back)
    if ((now < stream->prflx.since) ||
        (now - stream->prflx.since >= 1000000ULL)) {

        stream->prflx.since = now;
        stream->prflx.count = 0;
        stream->prflx.known = 0;
    }

    uint32_t *count = host_is_of_peer(stream, remote) ? &stream->prflx.known
                                                      : &stream->prflx.count;

    if (*count >= OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND) {

        ov_log_debug("%s no peer reflexive pair for %s:%i, %i made within "
                     "this second",
                     stream->uuid, remote->host, remote->port,
                     OV_ICE_PROXY_PRFLX_PAIRS_PER_SECOND);
        goto error;
    }

    pair = pair_create(stream);
    if (!pair)
        goto error;

    (*count)++;

    pair->remote.socket = *remote;
    pair->remote.priority = priority;
    pair->local.type = OV_ICE_PEER_REFLEXIVE;
    pair->state = OV_ICE_PAIR_SUCCESS;

    pair_calculate_local_priority(pair);
    pair_calculate_priority(pair);

    ov_log_debug("%s added peer reflexive pair from %s:%i", stream->uuid,
                 remote->host, remote->port);

    return pair;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool stream_order(Stream *stream) {

    if (!stream)
        goto error;

    Pair *pair = NULL;
    Pair *next = stream->pairs;
    Pair *walk = NULL;

    while (next) {

        pair = next;
        next = ov_node_next(next);

        OV_ASSERT(pair);

        /*
         *      Inline order to position based on
         *      priority.
         */

        walk = stream->pairs;
        while (walk != pair) {

            if (walk->priority > pair->priority) {
                walk = ov_node_next(walk);
                continue;
            }

            if (walk == pair)
                break;

            if (!ov_node_insert_before((void **)&stream->pairs, pair, walk))
                goto error;

            break;
        }
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool pairs_are_redundant(Pair *pair, Pair *check) {

    OV_ASSERT(pair);
    OV_ASSERT(check);

    if (!pair || !check)
        return false;

    if (pair == check)
        return false;

    /* local is always the same */

    if (pair->remote.socket.port != check->remote.socket.port)
        return false;

    if (0 != strncmp(pair->remote.socket.host, check->remote.socket.host,
                     OV_HOST_NAME_MAX))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool stream_prune(Stream *stream) {

    if (!stream)
        goto error;

    Pair *pair = stream->pairs;
    Pair *next = NULL;
    Pair *drop = NULL;

    while (pair) {

        if (pair == stream->selected) {

            pair = ov_node_next(pair);
            continue;
        }

        switch (pair->state) {

        case OV_ICE_PAIR_FROZEN:
        case OV_ICE_PAIR_WAITING:
            break;

        default:
            pair = ov_node_next(pair);
            continue;
        }

        /*
         *      We check redundancy for the rest of the
         *      pairs. Pairs are expected to be priority
         *      ordered, so we remove the lower priority.
         */

        next = ov_node_next(pair);

        while (next) {

            drop = next;
            next = ov_node_next(next);

            if (drop == stream->selected)
                continue;

            if (pairs_are_redundant(pair, drop)) {

                ov_node_unplug((void **)&stream->pairs, drop);
                drop = pair_free(drop);
            }
        }

        pair = ov_node_next(pair);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool change_tie_breaker(Session *session, uint64_t min, uint64_t max) {

    if (!session || (min >= max))
        goto error;

    uint64_t next_val = session->tiebreaker;

    for (int i = 0; (i < 16) && (next_val == session->tiebreaker); i++) {
        next_val = ov_random_range(min, max);
    }

    if (next_val == session->tiebreaker)
        next_val = (session->tiebreaker < max) ? (session->tiebreaker + 1) : min;

    session->tiebreaker = next_val;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static void *session_free(void *data) {

    if (!data)
        return NULL;
    Session *session = (Session *)data;

    if (OV_TIMER_INVALID != session->timer.session_timeout) {

        ov_event_loop_timer_unset(session->proxy->public.config.loop,
                                  session->timer.session_timeout, NULL);

        session->timer.session_timeout = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != session->timer.connectivity) {

        ov_event_loop_timer_unset(session->proxy->public.config.loop,
                                  session->timer.connectivity, NULL);

        session->timer.connectivity = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != session->timer.report) {

        ov_event_loop_timer_unset(session->proxy->public.config.loop,
                                  session->timer.report, NULL);

        session->timer.report = OV_TIMER_INVALID;
    }

    if (!session->unreturned &&
        session->proxy->public.config.callbacks.session.drop)
        session->proxy->public.config.callbacks.session.drop(
            session->proxy->public.config.callbacks.userdata, session->uuid);

    if (session->srtp.in) {

        if (srtp_err_status_ok != srtp_dealloc(session->srtp.in))
            ov_log_error("ICE %s failed to deallocate SRTP in session",
                         session->uuid);

        session->srtp.in = NULL;
    }

    if (session->srtp.out) {

        if (srtp_err_status_ok != srtp_dealloc(session->srtp.out))
            ov_log_error("ICE %s failed to deallocate SRTP out session",
                         session->uuid);

        session->srtp.out = NULL;
    }

    Stream *stream = NULL;
    while (session->streams) {

        stream = (Stream *)ov_node_pop((void **)&session->streams);
        stream = stream_free(stream);
    }

    session = ov_data_pointer_free(session);
    return session;
}

/*----------------------------------------------------------------------------*/

static bool timeout_session(uint32_t id, void *s) {

    UNUSED(id);

    Session *session = (Session *)s;
    session->timer.session_timeout = OV_TIMER_INVALID;

    OV_ASSERT(session->proxy);

    ov_dict_del(session->proxy->sessions, session->uuid);
    return true;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL Session *session_create(ov_ice_proxy *self) {

    Session *session = NULL;
    if (!self)
        goto error;

    /* Bound concurrent sessions to prevent unbounded state growth under flood. */
    if (ov_dict_count(self->sessions) >=
        OV_ICE_PROXY_MULTIPLEXING_SESSIONS_MAX) {
        ov_log_error("ICE proxy session limit %i reached",
                     OV_ICE_PROXY_MULTIPLEXING_SESSIONS_MAX);
        goto error;
    }

    session = calloc(1, sizeof(Session));
    if (!session)
        goto error;

    session->proxy = self;
    session->state = OV_ICE_PROXY_GENERIC_RUNNING;
    session->controlling = true;

    ov_id_fill_with_uuid(session->uuid);
    change_tie_breaker(session, UINT32_MAX, UINT64_MAX);

    srtp_err_status_t r = srtp_create(&session->srtp.in, NULL);
    if (srtp_err_status_ok != r) {
        ov_log_error("ICE session %s srtp in failed %i", session->uuid, r);
        goto error;
    }

    r = srtp_create(&session->srtp.out, NULL);
    if (srtp_err_status_ok != r) {
        ov_log_error("ICE session %s srtp out failed %i", session->uuid, r);
        goto error;
    }

    session->timer.session_timeout = ov_event_loop_timer_set(
        self->public.config.loop,
        self->public.config.config.timeouts.stun.session_timeout_usecs, session,
        timeout_session);

    if (OV_TIMER_INVALID == session->timer.session_timeout) {
        ov_log_error("ICE session %s failed to arm session timeout timer",
                     session->uuid);
        goto error;
    }

    char *key = ov_string_dup(session->uuid);
    if (!key || !ov_dict_set(self->sessions, key, session, NULL)) {
        key = ov_data_pointer_free(key);
        goto error;
    }

    return session;
error:
    /* The drop was reported with an id the caller never got */
    if (session)
        session->unreturned = true;

    session_free(session);
    return NULL;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool session_change_role(Session *self, uint64_t remote_tiebreaker) {

    if (!self)
        goto error;

    UNUSED(remote_tiebreaker);

    /* Per RFC 8445 §7.3.1.1, resolve role conflict by switching roles and
     * recomputing pair priorities (never spin trying to beat remote_tiebreaker). */
    self->controlling = !self->controlling;

    Stream *stream = self->streams;
    Pair *pair = NULL;

    while (stream) {

        pair = stream->pairs;
        while (pair) {

            pair_calculate_priority(pair);
            pair = ov_node_next(pair);
        }

        stream = ov_node_next(stream);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool session_ssrc_in_use(const Session *session,
                                             const Stream *except,
                                             uint32_t ssrc) {

    if (!session)
        return false;

    for (const Stream *stream = session->streams; stream;
         stream = ov_node_next((void *)stream)) {

        if (ssrc == stream->local.ssrc)
            return true;

        // the peer's own SSRC of `except` is no SSRC of another stream
        if (stream == except)
            continue;

        if (stream->remote.ssrc_known && (ssrc == stream->remote.ssrc))
            return true;

        if (stream->remote.ssrc_is_seen && (ssrc == stream->remote.ssrc_seen))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_external_rtp(ov_ice_proxy *self, uint8_t *buffer, size_t size,
                            const ov_socket_data *remote) {

    if (!self || !buffer || !size || !remote)
        goto error;

    // RTP header
    if (size < 12)
        goto ignore;

    /* RTCP (RFC 5761 4) is not forwarded. It was unprotected as RTP, which
     * failed, and SSRC was overwritten within its header. */

    if ((buffer[1] >= 192) && (buffer[1] <= 223))
        goto ignore;

    Stream *stream = get_stream_by_remote(self, remote);
    if (!stream)
        goto ignore;

    // keys of the stream are set with the selected pair
    if (OV_ICE_PROXY_GENERIC_COMPLETED != stream->state_protocol.srtp)
        goto ignore;

    int l = (int)size;

    srtp_t srtp_session = stream->session->srtp.in;

    if (!srtp_session)
        goto error;

    /* Media of the SSRC of the peer only (prevents reflection). A peer
     * which did not announce its SSRC is taken with the first one
     * authenticated with the keys of the stream: libsrtp keeps a state for
     * each SSRC, with a new one in each packet they grew without end. */

    uint32_t ssrc = 0;
    memcpy(&ssrc, buffer + 8, sizeof(ssrc));
    ssrc = ntohl(ssrc);

    // unprotected while its SSRC is learned
    bool learned = false;

    if (stream->remote.ssrc_known) {

        if (ssrc != stream->remote.ssrc)
            goto ignore;

    } else if (stream->remote.ssrc_is_seen) {

        if (ssrc != stream->remote.ssrc_seen)
            goto ignore;

    } else {

        /* The SRTP session is shared by the streams of the session: an
         * SSRC in use by one of them is not taken (libsrtp removes
         * whichever entry of an SSRC it finds). The address is one the
         * peer authenticated with STUN (get_stream_by_remote). */

        if (session_ssrc_in_use(stream->session, NULL, ssrc))
            goto ignore;

        /* The address is no proof of the peer (UDP is spoofed). The packet
         * is probed with the keys of the stream, which costs no key
         * derivation and changes nothing within libsrtp for a packet which
         * fails. No packet is skipped, so garbage of a spoofed address
         * cannot crowd out the peer's first one (see ov_ice_srtp_probe).
         * Only an SSRC the peer authenticated gets keys of its own. */

        if (!ov_ice_srtp_learn(srtp_session, &stream->remote.ssrc_probe,
                               &stream->local.policy, buffer, &l))
            goto ignore;

        /* The SSRC learned is kept in remote.ssrc_seen, and local.policy
         * is the entry within libsrtp: stream_update_remote_ssrc removes
         * the keys of policy.ssrc when an answer changes the SSRC. ov_ice
         * keeps it in remote.ssrc_seen only, see ov_ice/README. */

        stream->remote.ssrc_seen = ssrc;
        stream->remote.ssrc_is_seen = true;
        stream->local.policy.ssrc.type = ssrc_specific;
        stream->local.policy.ssrc.value = ssrc;
        learned = true;
    }

    if (!learned &&
        (srtp_err_status_ok != srtp_unprotect(srtp_session, buffer, &l)))
        goto ignore;

    if (l < 12)
        goto ignore;

    /* We change the SSRC to the proxy SSRC and forward the RTP Frame
     * internal */

    uint32_t u32 = htonl(stream->local.ssrc);
    memcpy(buffer + 8, &u32, 4);

    /* Forward to callback */

    ov_ice_proxy *proxy = stream->session->proxy;

    if (proxy->public.config.callbacks.stream.io)
        proxy->public.config.callbacks.stream.io(
            proxy->public.config.callbacks.userdata, stream->session->uuid,
            stream->index, buffer, (size_t)l);

ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_external(int socket, uint8_t events, void *userdata) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS + SRTP_MAX_TRAILER_LEN] = {0};
    ov_socket_data remote = {};

    ov_ice_proxy *self = as_ice_proxy(userdata);
    if (!self)
        goto error;

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {

        // the socket stays in use: not called again for the same error
        ov_log_debug("%i - error %i", socket, ov_socket_take_error(socket));
        return true;
    }

    OV_ASSERT(events & OV_EVENT_IO_IN);

    bool truncated = false;
    ssize_t bytes = ov_ice_proxy_recv_datagram(socket, buffer, sizeof(buffer),
                                               &remote.sa, &truncated);

    if (bytes < 1) {
        if ((bytes < 0) &&
            ((errno == EAGAIN) || (errno == EWOULDBLOCK) || (errno == EINTR)))
            return true;
        goto error;
    }

    if (truncated) {
        ov_log_debug("%i - dropped datagram larger than %zu bytes", socket,
                     sizeof(buffer));
        return true;
    }

    if (!ov_socket_parse_sockaddr_storage(&remote.sa, remote.host,
                                          OV_HOST_NAME_MAX, &remote.port))
        goto error;

    /*  -----------------------------------------------------------------
     *      RFC 7983 paket forwarding
     *
     *                        BYTE 1
     *                  +----------------+
     *                  |        [0..3] -+--> forward to STUN
     *                  |                |
     *                  |      [16..19] -+--> forward to ZRTP
     *                  |                |
     *      packet -->  |      [20..63] -+--> forward to DTLS
     *                  |                |
     *                  |      [64..79] -+--> forward to TURN Channel
     *                  |                |
     *                  |    [128..191] -+--> forward to RTP/RTCP
     *                  +----------------+
     *   -----------------------------------------------------------------
     *
     *      We will get ANY non STUN non DTLS data here.
     *
     *      If some SSL header is present,
     *      process SSL
     */

    if (buffer[0] <= 3)
        return io_external_stun(self, buffer, (size_t)bytes, &remote);

    if (buffer[0] <= 63 && buffer[0] >= 20) {

        return io_external_ssl(self, buffer, (size_t)bytes, &remote);
    }

    if (buffer[0] <= 191 && buffer[0] >= 128) {

        return io_external_rtp(self, buffer, (size_t)bytes, &remote);
    }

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

static void free_ice_proxy_internal(ov_ice_proxy *self) {

    if (!self)
        return;

    /* The sessions call the drop callback, which may drop the session
     * again, while the dict is cleared */

    ov_dict *sessions = self->sessions;
    self->sessions = NULL;
    sessions = ov_dict_free(sessions);

    self->streams = ov_dict_free(self->streams);
    self->remote = ov_dict_free(self->remote);
    self->transactions = ov_dict_free(self->transactions);

    self->candidate.string = ov_data_pointer_free(self->candidate.string);

    if (-1 != self->socket) {

        ov_event_loop_unset(self->public.config.loop, self->socket, NULL);
        close(self->socket);
        self->socket = -1;
    }

    /* The check was inverted: the timer of the keys was never unset, nor
     * the timer of the transactions, both ran with the proxy freed */

    if (OV_TIMER_INVALID != self->timer.dtls_key_renew) {

        ov_event_loop_timer_unset(self->public.config.loop,
                                  self->timer.dtls_key_renew, NULL);

        self->timer.dtls_key_renew = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != self->timer.transactions_invalidate) {

        ov_event_loop_timer_unset(self->public.config.loop,
                                  self->timer.transactions_invalidate, NULL);

        self->timer.transactions_invalidate = OV_TIMER_INVALID;
    }

    if (self->dtls.ctx) {
        SSL_CTX_free(self->dtls.ctx);
        self->dtls.ctx = NULL;
    }

    self->dtls.cookies =
        ov_ice_proxy_generic_dtls_cookie_store_free(self->dtls.cookies);

    /* EVP_cleanup, RAND_cleanup, ERR_free_strings ... were called here, for
     * the whole process, with other users of OpenSSL around. */

    if (self->dtls_filter)
        dtls_filter_deinit();

    self->public.magic_bytes = 0;
    free(self);
}

/*----------------------------------------------------------------------------*/

static ov_ice_proxy_generic *ov_ice_proxy_free(ov_ice_proxy_generic *in) {

    ov_ice_proxy *self = as_ice_proxy(in);
    if (!self)
        return in;

    free_ice_proxy_internal(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static uint32_t ov_ice_proxy_stream_get_ssrc(ov_ice_proxy_generic *generic,
                                             const char *uuid,
                                             uint32_t stream_id) {

    ov_ice_proxy *self = as_ice_proxy(generic);
    if (!self || !uuid)
        goto error;

    Session *session = ov_dict_get(self->sessions, uuid);
    if (!session)
        goto error;

    Stream *stream = ov_node_get(session->streams, stream_id + 1);
    if (!stream)
        goto error;

    return stream->local.ssrc;
error:
    return 0;
}

/*----------------------------------------------------------------------------*/

static ssize_t ov_ice_proxy_stream_send(ov_ice_proxy_generic *generic,
                                        const char *session_id,
                                        uint32_t stream_id, uint8_t *buffer,
                                        size_t bytes) {

    /* SRTP appends its tag behind the packet: it was protected within the
     * buffer of the caller, which had no room for it, and the header was
     * written without a check of the size. The packet is protected in a
     * copy, the buffer of the caller is not changed any longer. */

    uint8_t packet[OV_UDP_PAYLOAD_OCTETS + SRTP_MAX_TRAILER_LEN] = {0};

    ov_ice_proxy *self = as_ice_proxy(generic);
    if (!self || !session_id || !buffer || !bytes)
        goto error;

    if ((bytes < 12) || (bytes > OV_UDP_PAYLOAD_OCTETS))
        goto error;

    Session *session = ov_dict_get(self->sessions, session_id);
    if (!session)
        goto error;

    Stream *stream = ov_node_get(session->streams, stream_id + 1);
    if (!stream)
        goto error;

    if (!stream->selected)
        goto error;

    // keys of the stream are set with the selected pair
    if (OV_ICE_PROXY_GENERIC_COMPLETED != stream->state_protocol.srtp)
        goto error;

    srtp_t srtp_session = session->srtp.out;
    if (!srtp_session)
        goto error;

    memcpy(packet, buffer, bytes);

    uint32_t u32 = htonl(stream->local.ssrc);
    memcpy(packet + 8, &u32, 4);

    // we set payload type to format
    packet[1] = 0x80 & packet[1];
    packet[1] |= (uint8_t)stream->format;

    /* The sequence of the internal sender may jump (a mixer restarts, a
     * second sender): libsrtp would refuse every packet behind its window.
     * The sequence sent is kept continuous, see ov_ice_rtp_sender. */
    ov_ice_rtp_sender_rebase(&stream->rtp_out, packet, bytes);

    int out = (int)bytes;

    srtp_err_status_t r = srtp_protect(srtp_session, packet, &out);

    if (srtp_err_status_ok != r) {

        uint64_t suppressed = 0;

        if (ov_ice_rtp_sender_error_log_due(&stream->rtp_out,
                                            ov_time_get_current_time_usecs(),
                                            &suppressed)) {

            ov_log_error("%s|%" PRIu32 " SRTP protect error %i (%" PRIu64
                         " more not logged)",
                         session_id, stream_id, r, suppressed);
        }

        goto error;
    }

    return pair_send(stream->selected, packet, (size_t)out);

error:
    return -1;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_generic *
ov_ice_proxy_multiplexing_create(ov_ice_proxy_generic_config config) {

    ov_ice_proxy *self = NULL;

    if (!ov_cond_valid(init_config(&config),
                       "Cannot create ICE Proxy - Config invalid"))
        goto error;

    self = calloc(1, sizeof(ov_ice_proxy));
    if (!self)
        goto error;

    self->public.magic_bytes = OV_ICE_PROXY_GENERIC_MAGIC_BYTES;
    self->public.type = OV_ICE_PROXY_MAGIC_BYTES;
    self->public.config = config;

    self->consent.interval_min_usecs = OV_ICE_PROXY_CONSENT_INTERVAL_MIN_USECS;
    self->consent.interval_max_usecs = OV_ICE_PROXY_CONSENT_INTERVAL_MAX_USECS;
    self->consent.timeout_usecs = OV_ICE_PROXY_CONSENT_TIMEOUT_USECS;

    consent_intervals_from_keepalive(
        self, config.config.timeouts.stun.keepalive_usecs);

    if (!config.config.limits.deny_private_candidates) {

        ov_log_warning("ICE proxy %s: limits/deny_private_candidates is false, "
                       "remote candidates of private, loopback and link-local "
                       "addresses are taken - set it true for a proxy facing "
                       "the internet",
                       config.external.host);
    }

    // was 0 from calloc, the error path closed stdin
    self->socket = -1;

    self->dtls_filter = dtls_filter_init();
    if (!self->dtls_filter)
        goto error;

    if (!ov_cond_valid(configure_dtls(self),
                       "Cannot create ICE Proxy - Configuring DTLS failed"))
        goto error;

    if (!ov_cond_valid(
            create_fingerprint_cert(self->public.config.config.dtls.cert,
                                    OV_HASH_SHA256, self->dtls.fingerprint),
            "Cannot create ICE Proxy - Could not create fingerprint cert"))
        goto error;

    self->socket = ov_socket_create(self->public.config.external, false, NULL);

    if (-1 == self->socket) {

        ov_log_error("Could not open socket %s:%i",
                     self->public.config.external.host,
                     self->public.config.external.port);
        goto error;
    }

    if (!ov_socket_ensure_nonblocking(self->socket))
        goto error;

    /* Best-effort larger socket buffers to absorb short UDP bursts on the
     * single-threaded event loop without dropping SRTP/ICE packets. */
    int buf_size = 2 * 1024 * 1024;
    if (0 != setsockopt(self->socket, SOL_SOCKET, SO_RCVBUF, &buf_size,
                        sizeof(buf_size))) {
        ov_log_debug("Could not increase external UDP SO_RCVBUF to %i",
                     buf_size);
    }
    if (0 != setsockopt(self->socket, SOL_SOCKET, SO_SNDBUF, &buf_size,
                        sizeof(buf_size))) {
        ov_log_debug("Could not increase external UDP SO_SNDBUF to %i",
                     buf_size);
    }

    ov_log_debug("opened socket %s:%i", self->public.config.external.host,
                 self->public.config.external.port);

    uint8_t event = OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE;

    if (!ov_event_loop_set(config.loop, self->socket, event, self, io_external))
        goto error;

    ov_dict_config d_config = ov_dict_string_key_config(255);

    self->remote = ov_dict_create(d_config);
    if (!self->remote)
        goto error;

    self->streams = ov_dict_create(d_config);
    if (!self->streams)
        goto error;

    d_config.value.data_function.free = session_free;
    self->sessions = ov_dict_create(d_config);
    if (!self->sessions)
        goto error;

    d_config.value.data_function.free = transaction_free;
    self->transactions = ov_dict_create(d_config);
    if (!self->transactions)
        goto error;

    if (!transactions_timer_set(self))
        goto error;

    ov_socket_get_data(self->socket, &self->local, NULL);
    self->candidate.type = OV_ICE_HOST;
    self->candidate.transport = UDP;
    self->candidate.component_id = 1;
    self->candidate.priority = (1 << 24) * type_preference(OV_ICE_HOST) +
                               (1 << 8) * 65535 + (1) * (256 - 1);

    if (!ov_ice_string_fill_random((char *)self->candidate.foundation, 32))
        goto error;

    memcpy(self->candidate.addr, self->local.host, OV_HOST_NAME_MAX);
    self->candidate.port = self->local.port;

    self->candidate.string = ov_ice_candidate_to_string(&self->candidate);
    if (!self->candidate.string)
        goto error;

    self->public.free = ov_ice_proxy_free;

    self->public.session.create = ov_ice_proxy_create_session;
    self->public.session.drop = ov_ice_proxy_session_drop;
    self->public.session.update = ov_ice_proxy_session_update;

    self->public.stream.candidate_in = ov_ice_proxy_stream_candidate_in;
    self->public.stream.end_of_candidates_in =
        ov_ice_proxy_stream_end_of_candidates_in;
    self->public.stream.get_ssrc = ov_ice_proxy_stream_get_ssrc;
    self->public.stream.send = ov_ice_proxy_stream_send;

    if (!ov_ice_init_srtp())
        goto error;

    return ov_ice_proxy_generic_cast(self);
error:
    free_ice_proxy_internal(self);
    return NULL;
}
