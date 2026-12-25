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
*//**
        @file           ov_ice_base_stun.c
        @author         Markus

        @date           2024-09-18

        ICE STUN binding requests, peer-reflexive candidates and STUN response handling.

        ------------------------------------------------------------------------
*/
#include "ov_ice_base_internal.h"

#include <ov_base/ov_random.h>
#include "ov_ice_internal.h"
#include "ov_ice_session_internal.h"

static bool set_unique_remote_foundation(ov_ice_candidate *candidate,
                                         ov_ice_stream *stream) {

    OV_ASSERT(candidate);
    OV_ASSERT(stream);

    if (!candidate || !stream)
        goto error;

    ov_ice_candidate *next = NULL;
    bool unique = true;

    do {

        unique = true;

        if (!ov_ice_string_fill_random((char *)candidate->foundation, 32))
            goto error;

        next = stream->candidates.remote;

        while (next) {

            if (0 == memcmp(next->foundation, candidate->foundation, 32)) {

                unique = false;
                break;
            }

            next = ov_node_next(next);
        }

    } while (!unique);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static size_t count_nodes(const void *list) {

    size_t count = 0;
    const ov_node *node = list;

    while (node) {
        count++;
        node = node->next;
    }

    return count;
}

/*----------------------------------------------------------------------------*/

/* Whether a request of remote may change anything: from a remote candidate,
 * or from an address a peer reflexive candidate may have (pair_for_new_peer
 * refuses others, without an answer) */
static bool sender_is_allowed(ov_ice_base *base, const ov_socket_data *remote) {

    ov_ice_stream *stream = base->stream;

    for (ov_ice_candidate *c = stream->candidates.remote; c;
         c = ov_node_next(c)) {

        if ((c->port == remote->port) &&
            (0 == strncmp(c->addr, remote->host, OV_HOST_NAME_MAX)))
            return true;
    }

    /* the session is set: the caller took its ice already */
    bool deny_private = false;
    if (stream->session->ice)
        deny_private = ov_ice_config_of(stream->session->ice)
                           ->limits.deny_private_candidates;

    return ov_ice_candidate_ip_is_allowed(remote->host, deny_private);
}

/*----------------------------------------------------------------------------*/

/* true if the peer was seen at the host of remote: the host of a pair whose
 * check was answered, or of the pair selected. A candidate of the SDP of the
 * peer, not checked, is not taken: its host is known to whoever knows the
 * address of the peer. */
static bool host_is_of_peer(const ov_ice_stream *stream,
                            const ov_socket_data *remote) {

    for (const ov_ice_pair *pair = stream->pairs; pair;
         pair = ov_node_next((void *)pair)) {

        if (!pair->remote)
            continue;

        if ((0 == pair->success_count) && (pair != stream->selected))
            continue;

        if (0 == strncmp(pair->remote->addr, remote->host, OV_HOST_NAME_MAX))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static ov_ice_pair *pair_for_new_peer(ov_ice_base *base,
                                      const ov_socket_data *remote,
                                      uint32_t priority) {

    /* A request of an address which is no remote candidate so far, with
     * the credentials of the stream: a peer reflexive candidate. */

    ov_ice_stream *stream = base->stream;

    /* As a candidate of the SDP: one deny_private_candidates refuses gets
     * no pair and no answer (the source of a request may be spoofed) */
    /* the session is set: the caller took its ice already */
    bool deny_private = false;
    if (stream->session->ice)
        deny_private = ov_ice_config_of(stream->session->ice)
                           ->limits.deny_private_candidates;

    if (!ov_ice_candidate_ip_is_allowed(remote->host, deny_private))
        return NULL;

    /* With one bound for all, whoever sent a captured request again from
     * as many (spoofed) addresses at the start of each second used it up:
     * the address the peer moved to got no pair and no answer. An address
     * of a host the peer was seen at (a new port of its NAT) has a bound of
     * its own, used up only by whoever sends with the address of that host
     * (as ov_ice_proxy, see stream_add_peer_reflexive_pair). */

    uint64_t sec = ov_time_get_current_time_usecs() / 1000000ULL;
    if (stream->prflx.second != sec) {
        stream->prflx.second = sec;
        stream->prflx.count = 0;
        stream->prflx.known = 0;
    }

    uint32_t *prflx_count = host_is_of_peer(stream, remote)
                                ? &stream->prflx.known
                                : &stream->prflx.count;

    if (*prflx_count >= OV_ICE_PRFLX_PAIRS_PER_SECOND)
        return NULL;

    /* Room is made by dropping the oldest peer reflexive candidate whose
     * check was never answered, see ov_ice_stream_drop_unanswered_candidate. */

    if ((count_nodes(stream->candidates.remote) >=
         OV_ICE_REMOTE_CANDIDATES_MAX) ||
        (count_nodes(stream->pairs) >= OV_ICE_PAIRS_MAX))
        ov_ice_stream_drop_unanswered_candidate(stream);

    if (count_nodes(stream->candidates.remote) >= OV_ICE_REMOTE_CANDIDATES_MAX)
        return NULL;

    if (count_nodes(stream->pairs) >= OV_ICE_PAIRS_MAX)
        return NULL;

    if (ov_ice_debug_stun(stream->session->ice))
        ov_log_debug("New PEER-REFLEXIVE candidate from %s:%i", remote->host,
                     remote->port);

    ov_ice_candidate *local_candidate = base->relay;

    if (!local_candidate)
        local_candidate = ov_list_get(base->candidates, 1);

    if (!local_candidate)
        return NULL;

    ov_ice_candidate *remote_candidate = ov_ice_candidate_create(stream);
    if (!remote_candidate)
        return NULL;

    remote_candidate->type = OV_ICE_PEER_REFLEXIVE;
    remote_candidate->priority = priority;
    remote_candidate->port = remote->port;
    remote_candidate->component_id = 1;
    snprintf(remote_candidate->addr, OV_HOST_NAME_MAX, "%s", remote->host);
    remote_candidate->transport = UDP;

    if (!set_unique_remote_foundation(remote_candidate, stream))
        goto error;

    if (!ov_node_push((void **)&stream->candidates.remote, remote_candidate))
        goto error;

    ov_ice_pair *pair =
        ov_ice_pair_create(stream, local_candidate, remote_candidate);

    if (!pair)
        goto error;

    /*
     *      Set the pair to success to avoid pruning
     */

    pair->state = OV_ICE_PAIR_SUCCESS;

    if (!ov_ice_stream_order(stream))
        goto error;

    if (!ov_ice_stream_prune(stream))
        goto error;

    pair->state = OV_ICE_PAIR_WAITING;
    (*prflx_count)++;

    return pair;

error:
    // frees the pairs of the candidate as well
    remote_candidate = ov_ice_candidate_free(remote_candidate);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool ice_base_auth_lookup(void *userdata, const char *local_ufrag,
                                 size_t local_ufrag_len,
                                 ov_stun_ice_auth_credentials *out) {

    ov_ice_stream *stream = userdata;
    if (!stream || !out || (0 == stream->uuid[0]))
        return false;

    if (strlen(stream->uuid) != local_ufrag_len)
        return false;

    if (0 != memcmp(stream->uuid, local_ufrag, local_ufrag_len))
        return false;

    out->local_pass = stream->local.pass;
    out->controlling = stream->session->controlling;
    out->tiebreaker = stream->session->tiebreaker;
    return true;
}

/*----------------------------------------------------------------------------*/

#define ICE_STUN_UNAUTH_BURST 64U
#define ICE_STUN_UNAUTH_REFILL_USEC 31250ULL /* 32 responses/sec */

static bool stun_unauth_bucket_refill_check(uint64_t now,
                                            uint64_t *last_refill_usec,
                                            uint32_t *tokens) {

    if (0 == *last_refill_usec) {
        *last_refill_usec = now;
        *tokens = ICE_STUN_UNAUTH_BURST;
    } else if (now > *last_refill_usec) {
        uint64_t elapsed = now - *last_refill_usec;
        uint64_t add = elapsed / ICE_STUN_UNAUTH_REFILL_USEC;
        if (add > 0) {
            if (add > ICE_STUN_UNAUTH_BURST)
                add = ICE_STUN_UNAUTH_BURST;
            *tokens += (uint32_t)add;
            if (*tokens > ICE_STUN_UNAUTH_BURST)
                *tokens = ICE_STUN_UNAUTH_BURST;
            *last_refill_usec = now;
        }
    }

    return (*tokens > 0);
}

#define ICE_STUN_UNAUTH_SOURCE_BURST 8U
#define ICE_STUN_UNAUTH_SOURCE_REFILL_USEC 125000ULL /* 8 responses/sec */

/* The slot of the source address of remote, without the port (the choice of
 * the sender). The seed is secret: no sender picks the slot of another. */
static size_t stun_unauth_source_slot(ov_ice *ice, const ov_socket_data *remote) {

    if (0 == ice->stun_unauth_source.seed)
        ice->stun_unauth_source.seed = ov_random_uint64() | 1;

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
    uint64_t hash = 0xcbf29ce484222325ULL ^ ice->stun_unauth_source.seed;
    for (size_t i = 0; i < len; i++) {
        hash ^= bytes[i];
        hash *= 0x100000001b3ULL;
    }

    hash ^= hash >> 29;
    return (size_t)(hash % OV_ICE_STUN_UNAUTH_SOURCE_SLOTS);
}

/*----------------------------------------------------------------------------*/

static bool stun_unauth_source_check(uint64_t now, uint64_t *last_refill_usec,
                                     uint32_t *tokens) {

    if (0 == *last_refill_usec) {
        *last_refill_usec = now;
        *tokens = ICE_STUN_UNAUTH_SOURCE_BURST;
    } else if (now > *last_refill_usec) {
        uint64_t add = (now - *last_refill_usec) / ICE_STUN_UNAUTH_SOURCE_REFILL_USEC;
        if (add > 0) {
            if (add > ICE_STUN_UNAUTH_SOURCE_BURST)
                add = ICE_STUN_UNAUTH_SOURCE_BURST;
            *tokens += (uint32_t)add;
            if (*tokens > ICE_STUN_UNAUTH_SOURCE_BURST)
                *tokens = ICE_STUN_UNAUTH_SOURCE_BURST;
            *last_refill_usec = now;
        }
    }

    return (*tokens > 0);
}

/*----------------------------------------------------------------------------*/

/* An authenticated error response (487 Role Conflict) to remote: within the
 * limit of the source address. A captured request, sent again with the
 * address of a victim as source, is answered at most as often as an
 * unauthenticated one. Not under the limits of the base and of the
 * instance: whoever floods those does not keep the peer from its 487. */
static bool ice_stun_source_allow(ov_ice_base *base,
                                  const ov_socket_data *remote) {

    ov_ice *ice = (base && base->stream && base->stream->session)
                      ? base->stream->session->ice
                      : NULL;

    if (!ice || !remote)
        return false;

    size_t slot = stun_unauth_source_slot(ice, remote);
    if (!stun_unauth_source_check(
            ov_time_get_current_time_usecs(),
            &ice->stun_unauth_source.slot[slot].last_refill_usec,
            &ice->stun_unauth_source.slot[slot].tokens))
        return false;

    ice->stun_unauth_source.slot[slot].tokens--;
    return true;
}

/*----------------------------------------------------------------------------*/

/* An unauthenticated response to remote: within the limits of the base, of
 * the instance and of the source address. Nothing is taken if one is out. */
static bool ice_stun_unauth_allow(ov_ice_base *base,
                                  const ov_socket_data *remote) {

    if (!base)
        return false;

    uint64_t now = ov_time_get_current_time_usecs();

    if (!stun_unauth_bucket_refill_check(now, &base->stun_unauth_refill_usec,
                                         &base->stun_unauth_tokens))
        return false;

    ov_ice *ice = (base->stream && base->stream->session)
                      ? base->stream->session->ice
                      : NULL;

    if (ice && !stun_unauth_bucket_refill_check(
                   now, &ice->stun_unauth.last_refill_usec,
                   &ice->stun_unauth.tokens))
        return false;

    size_t slot = 0;

    if (ice && remote) {
        slot = stun_unauth_source_slot(ice, remote);
        if (!stun_unauth_source_check(
                now, &ice->stun_unauth_source.slot[slot].last_refill_usec,
                &ice->stun_unauth_source.slot[slot].tokens))
            return false;
        ice->stun_unauth_source.slot[slot].tokens--;
    }

    base->stun_unauth_tokens--;
    if (ice)
        ice->stun_unauth.tokens--;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool io_process_stun_request(ov_ice_base *base,
                                    const ov_socket_data *remote,
                                    const uint8_t *buffer, size_t length,
                                    uint8_t *attr[], size_t attr_size) {

    ov_list *pair_list = NULL;

    size_t response_length = OV_UDP_PAYLOAD_OCTETS;
    uint8_t response[OV_UDP_PAYLOAD_OCTETS];
    memset(response, 0, response_length);

    if (!base || !remote || !buffer || !length || !attr || !attr_size)
        goto error;

    ov_ice_pair *pair = NULL;
    ov_ice_stream *stream = base->stream;
    ov_ice_session *session = stream->session;
    ov_ice *ice = session->ice;

    ov_stun_ice_auth_request auth = {0};
    ov_stun_ice_auth_status status = ov_stun_ice_auth_verify_request(
        buffer, length, attr, attr_size, true, ice_base_auth_lookup, stream,
        &auth);

    if (OV_STUN_ICE_AUTH_OK != status) {

        bool is_authenticated_err =
            (OV_STUN_ICE_AUTH_ROLE_CONFLICT == status) &&
            (NULL != auth.local_pass) && (0 != auth.local_pass[0]);

        /* No response at all to a source which gets no answer to a
         * request that passes (deny_private_candidates): the source of a
         * request may be spoofed. Authenticated errors, the request may be
         * a captured one sent again, are limited per source as well. */
        if (!sender_is_allowed(base, remote))
            goto done;

        if (is_authenticated_err ? !ice_stun_source_allow(base, remote)
                                 : !ice_stun_unauth_allow(base, remote))
            goto done;

        response_length = ov_stun_ice_encode_error_response(
            response, sizeof(response), buffer, length, status,
            is_authenticated_err ? auth.local_pass : NULL);
        if (0 == response_length)
            goto error;

        if (-1 == ov_ice_base_i_send(base, remote, response, response_length))
            ov_log_error("Failed to send response.");

        goto done;
    }

    /* a source which gets no answer changes no role either (as the ICE
     * proxy: the source of a request may be spoofed) */
    if (!sender_is_allowed(base, remote))
        goto done;

    if (auth.role_change_needed)
        ov_ice_session_change_role(session, auth.peer_tiebreaker);

    uint32_t priority = auth.priority;
    const char *pass = auth.local_pass;

    /*
     *      Find the pairs of this socket and the sender.
     *
     *      Not before the roles are settled: a change of the role keeps
     *      the pairs, but recalculates their priorities and orders them
     *      anew (ov_ice_session_change_role), and the nominations of the
     *      former role are void.
     */

    pair_list = ov_linked_list_create((ov_list_config){0});
    if (!pair_list)
        goto error;

    pair = stream->pairs;
    while (pair) {

        if (pair->local && pair->remote && ov_ice_base_i_pair_on_path(base, pair) &&
            (pair->local->gathering == OV_ICE_GATHERING_SUCCESS) &&
            (pair->remote->port == remote->port) &&
            (0 ==
             strncmp(pair->remote->addr, remote->host, OV_HOST_NAME_MAX))) {

            if (!ov_list_push(pair_list, pair))
                goto error;
        }

        pair = ov_node_next(pair);
    }

    if (ov_list_is_empty(pair_list)) {

        pair = pair_for_new_peer(base, remote, priority);

        // no pair, no answer
        if (!pair)
            goto done;

        if (!ov_list_push(pair_list, pair))
            goto error;
    }

    /*
     *      No conflicts, no errors,
     *      generate a success reponse
     *
     */

    response_length = ov_stun_ice_encode_success_response(
        response, sizeof(response), buffer, length, &remote->sa, pass);
    if (0 == response_length)
        goto error;

    /*
     *      One request, one response: from the socket the request arrived
     *      at to its sender. The pairs of the list are in order of their
     *      priority.
     */

    ov_ice_pair *first = ov_list_get(pair_list, 1);

    if (-1 == ov_ice_pair_send(first, response, response_length))
        ov_log_error("Failed to send response.");

    bool nominate = (!session->controlling && auth.use_candidate);

    pair = ov_list_pop(pair_list);

    if (OV_ICE_COMPLETED == stream->state) {

        /* No checks are run any more, see ov_ice_stream_follow_peer. The
         * pairs of the list are the same path, the first one stands for
         * them. */

        bool selected = (pair == stream->selected);

        for (ov_ice_pair *p = ov_list_pop(pair_list); p;
             p = ov_list_pop(pair_list)) {

            if (p == stream->selected)
                selected = true;
        }

        if (!selected)
            ov_ice_stream_follow_peer(stream, pair, auth.use_candidate);

        goto done;
    }

    while (pair) {

        switch (pair->state) {

        case OV_ICE_PAIR_SUCCESS:

            /* (A request of the peer is no answer to our check, which is
             * repeated if it was lost) */
            break;

        case OV_ICE_PAIR_WAITING:
        case OV_ICE_PAIR_FROZEN:
        case OV_ICE_PAIR_PROGRESS:
        case OV_ICE_PAIR_FAILED:

            if (0 == ov_list_get_pos(stream->trigger, pair)) {

                if (ov_list_queue_push(stream->trigger, pair)) {

                    pair->state = OV_ICE_PAIR_WAITING;

                    if (OV_ICE_FAILED == stream->state)
                        stream->state = OV_ICE_RUNNING;

                } else {
                    pair->state = OV_ICE_PAIR_FAILED;
                }
            }

            break;
        }

        if (nominate) {

            /* USE-CANDIDATE of the controlling peer (RFC 8445 7.3.1.5):
             * the pair is selected if its check succeeded already,
             * otherwise once it does. */

            nominate = false;
            ov_ice_stream_nominated_by_peer(stream, pair);

            if (OV_ICE_PAIR_SUCCESS == pair->state)
                ov_ice_stream_select_pair(stream, pair);
        }

        if (ov_ice_debug_stun(ice))
            ov_log_debug("STUN request at %s %s:%i from %s:%i - state %s",
                         ov_ice_candidate_type_to_string(pair->local->type),
                         pair->local->addr, pair->local->port,
                         pair->remote->addr, pair->remote->port,
                         ov_ice_pair_state_to_string(pair->state));

        pair = ov_list_pop(pair_list);
    }

    ov_ice_session_update(session);
    ov_ice_session_checklists_run(session);

done:
    ov_list_free(pair_list);
    return true;
error:
    ov_list_free(pair_list);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool send_keepalive_to_server(uint32_t timer_id, void *data);

static void server_keepalive_ensure(ov_ice_candidate *candidate) {

    if (OV_TIMER_INVALID != candidate->server.timer.keepalive)
        return;

    uint64_t interval = candidate->server.limits.keepalive_time_usecs;
    if (0 == interval)
        interval = OV_ICE_DEFAULT_KEEPALIVE_USECS;

    candidate->server.timer.keepalive = ov_event_loop_timer_set(
        ov_ice_get_event_loop(candidate->base->stream->session->ice), interval,
        candidate, send_keepalive_to_server);

    if (OV_TIMER_INVALID == candidate->server.timer.keepalive)
        ov_log_error("ICE could not set the timer for the keepalive of a "
                     "STUN server, tried again with its next answer");
}

/*----------------------------------------------------------------------------*/

static bool send_keepalive_to_server(uint32_t timer_id, void *data) {

    ov_ice_candidate *candidate = ov_ice_candidate_cast(data);
    if (!candidate)
        goto error;
    UNUSED(timer_id);

    candidate->server.timer.keepalive = OV_TIMER_INVALID;

    // first: a send may fail once, the binding has to be kept still
    server_keepalive_ensure(candidate);

    if (!ov_ice_base_send_stun_binding_request(candidate->base, candidate))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_process_stun_candidate_success_response(
    ov_ice_base *base, ov_ice_candidate *candidate,
    const ov_socket_data *remote, const uint8_t *buffer, size_t length,
    uint8_t *attr[], size_t attr_size) {

    if (!base || !candidate || !remote || !buffer || !length || !attr ||
        !attr_size)
        goto error;

    ov_event_loop *loop = ov_ice_get_event_loop(base->stream->session->ice);
    const ov_ice_config *config = ov_ice_config_of(base->stream->session->ice);

    if (OV_ICE_SERVER_REFLEXIVE != candidate->type)
        goto ignore;

    if (candidate->gathering == OV_ICE_GATHERING_SUCCESS) {

        /* The answer to a keepalive, whose timer could not be set again when
         * it was sent */
        server_keepalive_ensure(candidate);
        goto ignore;
    }

    uint8_t *xmap =
        ov_stun_attributes_get_type(attr, attr_size, STUN_XOR_MAPPED_ADDRESS);

    if (!xmap)
        goto ignore;

    ov_socket_data xor_mapped = {0};
    struct sockaddr_storage *xor_ptr = &xor_mapped.sa;

    if (!ov_stun_xor_mapped_address_decode(xmap, length - ((size_t)(xmap - buffer)),
                                           buffer, &xor_ptr))
        goto ignore;

    xor_mapped = ov_socket_data_from_sockaddr_storage(&xor_mapped.sa);

    if (0 == xor_mapped.host[0])
        goto ignore;

    // gathered once the address is known
    candidate->gathering = OV_ICE_GATHERING_SUCCESS;

    memcpy(candidate->addr, xor_mapped.host, OV_HOST_NAME_MAX);
    candidate->port = xor_mapped.port;

    memcpy(candidate->raddr, base->local.data.host, OV_HOST_NAME_MAX);
    candidate->rport = base->local.data.port;

    if (OV_TIMER_INVALID == candidate->server.timer.keepalive)
        candidate->server.timer.keepalive =
            loop->timer.set(loop, config->limits.stun.keepalive_usecs,
                            candidate, send_keepalive_to_server);

    ov_ice_stream_process_remote_gathered(base->stream, candidate);

ignore:
    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* The pair with the remote candidate whose local candidate is of the address
 * our base was seen with */
static ov_ice_pair *pair_of_mapped_address(const ov_ice_base *base,
                                           const ov_ice_candidate *remote,
                                           const ov_socket_data *mapped) {

    for (ov_ice_pair *pair = base->stream->pairs; pair;
         pair = ov_node_next(pair)) {

        if (!pair->local || (pair->remote != remote) ||
            (pair->local->base != base) ||
            (pair->local->type == OV_ICE_RELAYED) ||
            (pair->local->port != mapped->port) ||
            (0 != strncmp(pair->local->addr, mapped->host, OV_HOST_NAME_MAX)))
            continue;

        return pair;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool io_process_stun_pair_success_response(
    ov_ice_base *base, ov_ice_pair *pair, const ov_socket_data *remote,
    const uint8_t *buffer, size_t length, uint8_t *attr[], size_t attr_size) {

    ov_ice_candidate *candidate = NULL;
    ov_ice_pair *checked = pair;

    if (!base || !pair || !remote || !buffer || !length || !attr || !attr_size)
        goto error;

    if (!ov_stun_ice_auth_verify_response(buffer, length, attr, attr_size,
                                          base->stream->remote.pass, false)) {
        pair = NULL;
        goto ignore;
    }

    /* Consume transaction only after MESSAGE-INTEGRITY is verified so an
     * unauthenticated spoofed packet cannot race-delete a live transaction. */
    ov_ice_transaction_get(base->stream->session->ice,
                           ov_stun_frame_get_transaction_id(buffer, length));

    ov_socket_data xor_mapped = {0};
    uint32_t priority = 0;

    if (!ov_stun_ice_auth_decode_success_attrs(buffer, length, attr, attr_size,
                                               &xor_mapped, &priority))
        goto ignore;

    /*
     *      Check if we get a symetric response
     */

    if ((pair->remote->port != remote->port) ||
        (0 != strncmp(pair->remote->addr, remote->host, OV_HOST_NAME_MAX)))
        goto ignore;

    /* Sent by the TURN server: whatever address the peer saw (the server may
     * be behind a NAT), it is none of our socket. The pair of a peer reflexive
     * candidate of our base sends to the peer directly, which may not be
     * possible at all: it was selected, and no media arrived. */
    const bool relayed = (OV_ICE_RELAYED == pair->local->type);

    if (!relayed &&
        ((xor_mapped.port != pair->local->port) ||
         (0 != strncmp(xor_mapped.host, pair->local->addr,
                       OV_HOST_NAME_MAX)))) {

        /*
         *      We received some PEER_REFLEXIVE
         *      response.
         */

        /* Known already from an earlier check, or gathered at a server:
         * the pair of that candidate is the valid one (RFC 8445
         * 7.2.5.3.2). There is one candidate for an address, so its pair
         * gathers the successes needed to be nominated. */

        pair = pair_of_mapped_address(base, checked->remote, &xor_mapped);
        if (pair)
            goto succeeded;

        pair = checked;

        if (ov_ice_debug_stun(base->stream->session->ice))
            ov_log_debug("New PEER-REFLEXIVE candidate from %s:%i",
                         remote->host, remote->port);

        if (count_nodes(base->stream->pairs) >= OV_ICE_PAIRS_MAX)
            goto ignore;

        candidate = ov_ice_candidate_create(base->stream);
        if (!candidate)
            goto ignore;

        candidate->type = OV_ICE_PEER_REFLEXIVE;
        candidate->base = base;
        candidate->component_id = 1;
        candidate->gathering = OV_ICE_GATHERING_SUCCESS;
        candidate->rport = base->local.data.port;
        memcpy(candidate->raddr, base->local.data.host, OV_HOST_NAME_MAX);
        candidate->port = xor_mapped.port;
        memcpy(candidate->addr, xor_mapped.host, OV_HOST_NAME_MAX);
        candidate->priority = priority;
        candidate->server.timer.keepalive = OV_TIMER_INVALID;

        if (!ov_ice_session_set_foundation(base->stream->session, candidate))
            goto error;

        if (!ov_node_push((void **)&base->stream->candidates.local, candidate))
            goto error;

        if (!ov_list_push(base->candidates, candidate))
            goto error;

        ov_ice_candidate_calculate_priority(
            candidate, (uint32_t)ov_ice_get_interfaces(base->stream->session->ice));

        if (!ov_ice_stream_sort_priority(base->stream))
            goto error;

        pair = ov_ice_pair_create(base->stream, candidate, pair->remote);

        if (!pair) {
            candidate = ov_ice_candidate_free(candidate);
            goto ignore;
        };

        /*
         *      Set the pair to success to avoid pruning
         */

        pair->state = OV_ICE_PAIR_SUCCESS;

        if (!ov_ice_stream_order(base->stream))
            goto error;

        if (!ov_ice_stream_prune(base->stream))
            goto error;

        if (!ov_list_queue_push(base->stream->trigger, pair))
            goto error;
    }

succeeded:

    pair->state = OV_ICE_PAIR_SUCCESS;
    pair->success_count++;
    pair->progress_count = 0;
    pair->follow.answered = true;

    // the check went over the pair it was sent with
    ov_ice_pair_i_consent_granted(checked);
    ov_ice_pair_i_consent_granted(pair);

    if (pair != checked) {

        checked->follow.answered = true;
        checked->progress_count = 0;

        /* The nomination is the one of the pair the check showed to be
         * valid (RFC 8445 7.2.5.3.4) */

        if (checked->nominated) {
            pair->nominated = true;
            pair->follow.nomination = checked->follow.nomination;
        }
    }

    if (0 == ov_list_get_pos(base->stream->valid, pair)) {
        if (!ov_list_push(base->stream->valid, pair)) {
            pair->state = OV_ICE_PAIR_FAILED;
            goto error;
        }
    }

    /* add retriggered check to increase success count */
    if (0 == ov_list_get_pos(base->stream->trigger, pair))
        ov_list_queue_push(base->stream->trigger, pair);

    ov_ice_session_unfreeze_foundation(base->stream->session,
                                       pair->local->foundation);

    /* A pair which is nominated and has a check which succeeded is the
     * selected pair: nominated by us (controlling), or by the peer with a
     * request which had USE-CANDIDATE (controlled). */

    if (pair->nominated)
        ov_ice_stream_select_pair(base->stream, pair);

    ov_ice_session_update(base->stream->session);

ignore:
    return true;

error:

    if (candidate) {

        /* The peer reflexive candidate which was about to be added, and
         * with it the pair created for it */

        if (pair && (pair->local == candidate))
            pair = NULL;

        candidate = ov_ice_candidate_free(candidate);
    }

    if (pair)
        pair->state = OV_ICE_PAIR_FAILED;
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_process_stun_success_response(ov_ice_base *base,
                                             const ov_socket_data *remote,
                                             const uint8_t *buffer,
                                             size_t length, uint8_t *attr[],
                                             size_t attr_size) {

    if (!base || !remote || !buffer || !length || !attr || !attr_size)
        goto error;

    ov_ice *ice = base->stream->session->ice;

    const uint8_t *id = ov_stun_frame_get_transaction_id(buffer, length);
    void *data = ov_ice_transaction_peek(ice, id);

    if (data && !ov_ice_base_i_response_is_for_base(base, data, remote)) {

        if (ov_ice_debug_stun(ice))
            ov_log_debug("STUN response not from the destination of the "
                         "request - ignoring");

        return true;
    }

    if (ov_ice_candidate_cast(data)) {
        data = ov_ice_transaction_get(ice, id);
        return io_process_stun_candidate_success_response(
            base, data, remote, buffer, length, attr, attr_size);
    }

    if (ov_ice_pair_cast(data))
        return io_process_stun_pair_success_response(base, data, remote, buffer,
                                                     length, attr, attr_size);

    if (ov_ice_debug_stun(ice))
        ov_log_debug("Transaction ID invalid - ignoring");

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_process_stun_candidate_error_response(
    ov_ice_base *base, ov_ice_candidate *candidate,
    const ov_socket_data *remote, const uint8_t *buffer, size_t length,
    uint8_t *attr[], size_t attr_size) {

    if (!candidate || !base || !remote || !buffer || !length || !attr ||
        !attr_size)
        goto error;

    // an error which is late, or sent again: the address is known already
    if (OV_ICE_GATHERING_SUCCESS != candidate->gathering)
        candidate->gathering = OV_ICE_GATHERING_FAILED;

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_process_stun_pair_error_response(
    ov_ice_base *base, ov_ice_pair *pair, const ov_socket_data *remote,
    const uint8_t *buffer, size_t length, uint8_t *attr[], size_t attr_size) {

    if (!pair || !base || !remote || !buffer || !length || !attr || !attr_size)
        goto error;

    if (!ov_stun_ice_auth_verify_response(buffer, length, attr, attr_size,
                                          base->stream->remote.pass, false))
        goto ignore;

    ov_ice_session *session = base->stream->session;
    const uint8_t *transaction_id =
        ov_stun_frame_get_transaction_id(buffer, length);

    // the role the request was sent with, the transaction is gone below
    int request_controlling =
        ov_ice_transaction_controlling(session->ice, transaction_id);

    /* Consume transaction only after MESSAGE-INTEGRITY is verified. */
    ov_ice_transaction_get(session->ice, transaction_id);

    uint16_t errorcode = 0;
    if (!ov_stun_ice_auth_decode_error_code(buffer, length, attr, attr_size,
                                            &errorcode))
        goto ignore;

    /*
     *      Check role conflict
     */

    if (ICE_ROLE_CONFLICT == errorcode) {

        /* The role becomes the opposite of the one the request was sent
         * with (RFC 8445 7.2.5.1), if it is not already. Several checks are
         * open at a time: the 487 of a second one, sent before the switch,
         * switched the role back into the conflict. */

        if ((0 <= request_controlling) &&
            ((1 == request_controlling) == session->controlling)) {

            ov_ice_session_change_role(session, session->tiebreaker);

        } else if (0 == ov_list_get_pos(base->stream->trigger, pair)) {

            // checked again with the role of now (RFC 8445 7.2.5.1)
            ov_list_queue_push(base->stream->trigger, pair);
        }

    } else {

        pair->state = OV_ICE_PAIR_FAILED;

        if (pair->nominated && base->stream->session->controlling) {

            /* A completed stream stays with the pair it has, see
             * ov_ice_stream_follow_peer */

            pair->nominated = false;

            if (OV_ICE_COMPLETED != base->stream->state)
                base->stream->state = OV_ICE_FAILED;
        }
    }

    ov_ice_session_update(base->stream->session);

ignore:
    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_process_stun_error_response(ov_ice_base *base,
                                           const ov_socket_data *remote,
                                           const uint8_t *buffer, size_t length,
                                           uint8_t *attr[], size_t attr_size) {

    if (!base || !remote || !buffer || !length || !attr || !attr_size)
        goto error;

    ov_ice *ice = base->stream->session->ice;

    const uint8_t *id = ov_stun_frame_get_transaction_id(buffer, length);
    void *data = ov_ice_transaction_peek(ice, id);

    if (data && !ov_ice_base_i_response_is_for_base(base, data, remote)) {

        if (ov_ice_debug_stun(ice))
            ov_log_debug("STUN response not from the destination of the "
                         "request - ignoring");

        return true;
    }

    if (ov_ice_candidate_cast(data)) {
        data = ov_ice_transaction_get(ice, id);
        return io_process_stun_candidate_error_response(
            base, data, remote, buffer, length, attr, attr_size);
    }

    if (ov_ice_pair_cast(data))
        return io_process_stun_pair_error_response(base, data, remote, buffer,
                                                   length, attr, attr_size);

    if (ov_ice_debug_stun(ice))
        ov_log_debug("Transaction ID invalid - ignoring");

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_stun_process(ov_ice_base *base,
                                 const ov_socket_data *remote,
                                 const uint8_t *buffer, size_t length,
                                 uint8_t *attr[], size_t attr_size) {

    if (!base || !remote || !buffer || !length || !attr || !attr_size)
        goto error;

    ov_ice *ice = base->stream->session->ice;

    /*
     *      (1)     Check the outer framing format,
     *              as well as the STUN method.
     */

    if (STUN_BINDING != ov_stun_frame_get_method(buffer, length))
        goto ignore;

    /*
     *      (2)     Any indication is dropped silently.
     */

    if (ov_stun_frame_class_is_indication(buffer, length))
        return true;

    /*
     *      (3)     We received some actual STUN request
     *              or response.
     */

    if (ov_stun_frame_class_is_request(buffer, length)) {

        if (ov_ice_debug_stun(ice))
            ov_log_debug("STUN binding request at %s:%i from %s:%i",
                         base->local.data.host, base->local.data.port,
                         remote->host, remote->port);

        return io_process_stun_request(base, remote, buffer, length, attr,
                                       attr_size);

    } else if (ov_stun_frame_class_is_success_response(buffer, length)) {

        if (ov_ice_debug_stun(ice))
            ov_log_debug("STUN binding success at %s:%i from %s:%i",
                         base->local.data.host, base->local.data.port,
                         remote->host, remote->port);

        return io_process_stun_success_response(base, remote, buffer, length,
                                                attr, attr_size);

    } else if (ov_stun_frame_class_is_error_response(buffer, length)) {

        if (ov_ice_debug_stun(ice))
            ov_log_debug("STUN binding error at %s:%i from %s:%i",
                         base->local.data.host, base->local.data.port,
                         remote->host, remote->port);

        return io_process_stun_error_response(base, remote, buffer, length,
                                              attr, attr_size);

    } else {

        ov_log_warning("ICE STUN unknown message class on %s:%i from %s:%i "
                       "(length %zu) - ignoring",
                       base->local.data.host, base->local.data.port,
                       remote->host, remote->port, length);
        goto ignore;
    }

ignore:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_base_send_stun_binding_request(ov_ice_base *base,
                                           ov_ice_candidate *candidate) {

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint8_t *ptr = buffer;
    uint8_t *nxt = NULL;

    if (!base || !candidate)
        goto error;

    if (candidate->base != base)
        goto error;

    if (!ov_ice_transaction_create(base->stream->session->ice,
                                   candidate->transaction_id, 13, candidate))
        goto error;

    if (!ov_stun_generate_binding_request_plain(ptr, OV_UDP_PAYLOAD_OCTETS,
                                                &nxt, candidate->transaction_id,
                                                NULL, 0, false)) {

        ov_ice_transaction_unset(base->stream->session->ice,
                                 candidate->transaction_id);

        goto error;
    }

    struct sockaddr_storage dest = {0};

    if (!ov_socket_fill_sockaddr_storage(&dest, base->local.data.sa.ss_family,
                                         candidate->server.socket.host,
                                         candidate->server.socket.port)) {

        ov_ice_transaction_unset(base->stream->session->ice,
                                 candidate->transaction_id);
        goto error;
    }

    socklen_t len = sizeof(struct sockaddr_in);
    if (dest.ss_family == AF_INET6)
        len = sizeof(struct sockaddr_in6);

    ssize_t out =
        sendto(base->socket, ptr, (size_t)(nxt - ptr), 0, (struct sockaddr *)&dest, len);

    if (out <= 0) {

        ov_ice_transaction_unset(base->stream->session->ice,
                                 candidate->transaction_id);

        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/
