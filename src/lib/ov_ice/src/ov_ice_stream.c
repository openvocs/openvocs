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
        @file           ov_ice_stream.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_stream.h"
#include "ov_ice_internal.h"
#include "ov_ice_session_internal.h"

#include <arpa/inet.h>
#include <inttypes.h>
#include <openssl/crypto.h>

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_encryption/ov_dtls_cookie.h>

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

ov_ice_stream *ov_ice_stream_create(ov_ice_session *session, int index) {

    ov_ice_stream *stream = NULL;
    if (!session)
        goto error;

    stream = calloc(1, sizeof(ov_ice_stream));
    if (!stream)
        goto error;

    stream->node.type = OV_ICE_STREAM_MAGIC_BYTES;
    stream->session = session;
    stream->index = index;
    stream->type = OV_ICE_DTLS_PASSIVE;

    if (!ov_node_push((void **)&session->streams, stream))
        goto error;

    stream->local.ssrc = create_ssrc();
    ov_id_fill_with_uuid(stream->uuid);

    stream->valid = ov_linked_list_create((ov_list_config){0});
    stream->trigger = ov_linked_list_create((ov_list_config){0});
    if (!stream->valid || !stream->trigger)
        goto error;

    if (!ov_ice_string_fill_random(stream->local.pass, OV_ICE_STUN_PASS_LOCAL))
        goto error;

    if (!ov_ice_gather_candidates(session->ice, stream))
        goto error;

    stream->state = OV_ICE_RUNNING;
    return stream;
error:
    ov_ice_stream_free(stream);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice_stream *ov_ice_stream_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) == OV_ICE_STREAM_MAGIC_BYTES)
        return (ov_ice_stream *)data;

    return NULL;
}

/*----------------------------------------------------------------------------*/

void *ov_ice_stream_free(void *self) {

    ov_ice_stream *stream = ov_ice_stream_cast(self);
    if (!stream)
        return self;

    if (stream->session) {

        ov_node_remove_if_included((void **)&stream->session->streams, stream);
    }

    if (stream->session && (OV_TIMER_INVALID != stream->timer.nominate)) {

        ov_event_loop_timer_unset(ov_ice_get_event_loop(stream->session->ice),
                                  stream->timer.nominate, NULL);

        stream->timer.nominate = OV_TIMER_INVALID;
    }

    if (stream->session && (OV_TIMER_INVALID != stream->follow.timer)) {

        ov_event_loop_timer_unset(ov_ice_get_event_loop(stream->session->ice),
                                  stream->follow.timer, NULL);

        stream->follow.timer = OV_TIMER_INVALID;
    }

    /* The pairs first: they point to the candidates, and the candidates to
     * the bases */

    ov_ice_pair *pair = NULL;

    while (stream->pairs) {

        pair = ov_node_pop((void **)&stream->pairs);
        pair = ov_ice_pair_free(pair);
    }

    stream->valid = ov_list_free(stream->valid);
    stream->trigger = ov_list_free(stream->trigger);

    // a base removes itself from the list
    while (stream->bases)
        ov_ice_base_free(stream->bases);

    ov_ice_srtp_probe_free(&stream->remote.ssrc_probe);
    OPENSSL_cleanse(stream->local.key, sizeof(stream->local.key));
    OPENSSL_cleanse(stream->remote.key, sizeof(stream->remote.key));
    ov_arch_explicit_bzero(stream->local.pass, sizeof(stream->local.pass));
    ov_arch_explicit_bzero(stream->remote.pass, sizeof(stream->remote.pass));

    ov_ice_candidate *candidate = NULL;

    while (stream->candidates.local) {

        candidate = ov_node_pop((void **)&stream->candidates.local);
        candidate = ov_ice_candidate_free(candidate);
    }

    while (stream->candidates.remote) {

        candidate = ov_node_pop((void **)&stream->candidates.remote);
        candidate = ov_ice_candidate_free(candidate);
    }

    stream->node.type = 0;
    stream = ov_data_pointer_free(stream);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_ice_candidate *
ov_ice_stream_select_default_candidate(const ov_ice_stream *stream) {

    OV_ASSERT(stream);
    if (!stream)
        goto error;

    ov_ice_candidate *candidate = stream->candidates.local;
    ov_ice_candidate *selected = NULL;

    while (candidate) {

        if (candidate->gathering != OV_ICE_GATHERING_SUCCESS) {

            candidate = ov_node_next(candidate);
            continue;
        }

        if (!selected) {
            selected = candidate;
            candidate = ov_node_next(candidate);
            continue;
        }

        switch (candidate->type) {

        case OV_ICE_RELAYED:

            if (selected->type != OV_ICE_RELAYED)
                selected = candidate;

            break;

        case OV_ICE_PEER_REFLEXIVE:

            selected = candidate;
            break;

        case OV_ICE_SERVER_REFLEXIVE:

            if (selected->type == OV_ICE_HOST)
                selected = candidate;

            break;

        case OV_ICE_HOST:

            if (selected->type == OV_ICE_INVALID)
                selected = candidate;

            break;

        default:
            break;
        }

        candidate = ov_node_next(candidate);
    }

    return selected;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sdp_connection ov_ice_stream_get_connection(ov_ice_stream *stream,
                                               ov_sdp_description *desc) {

    ov_sdp_connection c = {0};

    if (!stream || !desc)
        goto error;

    ov_ice_candidate *candidate =
        ov_ice_stream_select_default_candidate(stream);

    // a stream without an interface has none
    if (!candidate || !candidate->base)
        goto error;

    switch (candidate->base->local.data.sa.ss_family) {

    case AF_INET:
        c.addrtype = "IP4";
        break;

    case AF_INET6:
        c.addrtype = "IP6";
        break;

    default:
        goto error;
    }

    desc->media.port = candidate->port;
    c.nettype = "IN";
    c.address = candidate->addr;

    return c;
error:
    return (ov_sdp_connection){0};
}

/*----------------------------------------------------------------------------*/

/* true if the DTLS association of the pair shows the peer at the address of
 * the pair: we started it (active), its handshake is done, or the peer
 * returned our cookie (it received at the address). A passive association
 * of a DTLS 1.3 ClientHello without cookie is started by anybody, with any
 * source address, and kept until its deadline: one per address of a
 * captured Binding request sent again kept all of them for good. */
static bool dtls_shows_peer(const ov_ice_pair *pair) {

    if (!pair->dtls.ssl)
        return false;

    return (OV_ICE_DTLS_ACTIVE == pair->dtls.type) || pair->dtls.verified ||
           ov_dtls_cookie_is_returned(pair->dtls.ssl);
}

/*----------------------------------------------------------------------------*/

/* Peer reflexive candidates whose check was not answered, protected by a
 * returned cookie only: at most this many per stream, and per host */
#define COOKIE_PROTECTED_MAX 4
#define COOKIE_PROTECTED_PER_HOST_MAX 2

/* What protects a peer reflexive candidate from being dropped */
typedef enum {

    PROTECTION_NONE = 0,
    PROTECTION_COOKIE, // only an unfinished association with our cookie
    PROTECTION_PEER    // answered, selected, or an association of the peer

} Protection;

/* The protection of a peer reflexive candidate by its pairs: one answered,
 * the selected one, or a DTLS association which shows the peer (the peer
 * may start its handshake before the check of the pair was answered; an
 * unfinished one has a deadline of its own). An association which shows
 * our cookie returned and nothing else is told apart: whoever receives at
 * the address returns the cookie (a captured Binding request sent again
 * from many ports of its own host). */
static Protection candidate_protection(const ov_ice_stream *stream,
                                       const ov_ice_candidate *candidate) {

    Protection protection = PROTECTION_NONE;

    for (const ov_ice_pair *pair = stream->pairs; pair;
         pair = ov_node_next((void *)pair)) {

        if (pair->remote != candidate)
            continue;

        if ((pair == stream->selected) || (0 != pair->success_count) ||
            pair->srtp.ready)
            return PROTECTION_PEER;

        if (!dtls_shows_peer(pair))
            continue;

        if ((OV_ICE_DTLS_ACTIVE == pair->dtls.type) || pair->dtls.verified)
            return PROTECTION_PEER;

        protection = PROTECTION_COOKIE;
    }

    return protection;
}

/*----------------------------------------------------------------------------*/

/* true if the remote candidate is a peer reflexive one which may go: not
 * protected (candidate_protection), or protected by a returned cookie only
 * beyond the bounds: in the order the candidates came in, such a candidate
 * keeps its protection if fewer than COOKIE_PROTECTED_MAX older ones kept
 * theirs, and fewer than COOKIE_PROTECTED_PER_HOST_MAX of its host. The
 * older ones keep it: a handshake of the peer under way is not taken from
 * it by a flood which comes later, and a flood of one host holds two
 * candidates at most. */
static bool candidate_may_make_room(const ov_ice_stream *stream,
                                    const ov_ice_candidate *candidate) {

    if (OV_ICE_PEER_REFLEXIVE != candidate->type)
        return false;

    switch (candidate_protection(stream, candidate)) {

    case PROTECTION_NONE:
        return true;

    case PROTECTION_COOKIE:
        break;

    default:
        return false;
    }

    const ov_ice_candidate *kept[COOKIE_PROTECTED_MAX] = {0};
    size_t count = 0;

    for (const ov_ice_candidate *c = stream->candidates.remote; c;
         c = ov_node_next((void *)c)) {

        if ((OV_ICE_PEER_REFLEXIVE != c->type) ||
            (PROTECTION_COOKIE != candidate_protection(stream, c)))
            continue;

        size_t host = 0;

        for (size_t i = 0; i < count; i++) {
            if (0 == strncmp(kept[i]->addr, c->addr, sizeof(c->addr)))
                host++;
        }

        bool keeps =
            (count < COOKIE_PROTECTED_MAX) &&
            (host < COOKIE_PROTECTED_PER_HOST_MAX);

        if (c == candidate)
            return !keeps;

        if (keeps)
            kept[count++] = c;
    }

    // (not in the candidates of the stream)
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_drop_unanswered_candidate(ov_ice_stream *stream) {

    /* A Binding request is not protected against being sent again: a
     * captured one, sent from other addresses, made a peer reflexive
     * candidate for each of them, up to the maximum, and the stream took
     * none any more for as long as it lived. The candidates are in the
     * order they came in: the first one which may go is the oldest. */

    if (!stream)
        return false;

    for (ov_ice_candidate *c = stream->candidates.remote; c;
         c = ov_node_next(c)) {

        if (!candidate_may_make_room(stream, c))
            continue;

        ov_log_debug("ICE stream %s dropped the unanswered peer reflexive "
                     "candidate %s:%i",
                     stream->uuid, c->addr, c->port);

        // frees its pairs as well
        ov_ice_candidate_free(c);
        return true;
    }

    /* A completed stream which followed the peer to as many addresses as
     * there are candidates: each of them was answered once. The ones left
     * behind go, the one without request of the peer for the longest time
     * first. (An association which is not done keeps its pair.) */

    if (!stream->selected || (OV_ICE_COMPLETED != stream->state))
        return false;

    ov_ice_candidate *drop = NULL;
    uint32_t drop_asked = 0;

    for (ov_ice_candidate *c = stream->candidates.remote; c;
         c = ov_node_next(c)) {

        bool keep = false;
        uint32_t asked = 0;

        for (const ov_ice_pair *pair = stream->pairs; pair;
             pair = ov_node_next((void *)pair)) {

            if (pair->remote != c)
                continue;

            if ((pair == stream->selected) || pair->dtls.ssl ||
                pair->nominated)
                keep = true;

            if (pair->follow.asked > asked)
                asked = pair->follow.asked;
        }

        if (keep)
            continue;

        if (!drop || (asked < drop_asked)) {
            drop = c;
            drop_asked = asked;
        }
    }

    if (!drop)
        return false;

    ov_ice_candidate_free(drop);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_candidate(ov_ice_stream *stream, const ov_ice_candidate *c) {

    ov_ice_candidate *candidate = NULL;

    if (!stream || !c)
        goto error;

    /*
     *      Check input candidate,
     *      first check additional ov_ice_candidate functions,
     *      to avoid to add some wrong candidate
     */

    if (c->transport != UDP)
        if (c->transport != DTLS)
            goto done;

    if (OV_ICE_INVALID == c->type)
        goto error;

    if (0 == c->addr[0])
        goto error;

    // nothing can be sent to port 0
    if (0 == c->port)
        goto error;

    if (0 == c->foundation[0])
        goto error;

    if (0 != c->server.socket.host[0])
        goto error;

    if (0 == c->component_id)
        goto error;

    /* Candidates with something else than an IP address (names, mDNS
     * names of browsers) are ignored: to resolve a name of a peer blocks
     * the loop, and lets the peer choose what is resolved. */

    if (AF_UNSPEC == ov_ice_candidate_address_family(c))
        goto done;

    bool deny_private = false;
    if (stream->session && stream->session->ice)
        deny_private = ov_ice_config_of(stream->session->ice)
                           ->limits.deny_private_candidates;

    /* Spelled as the source of the packets of the peer, which it is
     * compared with */

    char addr[OV_HOST_NAME_MAX] = {0};
    char raddr[OV_HOST_NAME_MAX] = {0};

    if (!ov_ice_candidate_address_canonical(c->addr, addr, sizeof(addr)) ||
        !ov_ice_candidate_address_canonical(c->raddr, raddr, sizeof(raddr)))
        goto error;

    if (!ov_ice_candidate_ip_is_allowed(addr, deny_private))
        goto done;

    /*
     *      Finaly check of the candidate is already included.
     */

    size_t count = 0;

    ov_ice_candidate *next = stream->candidates.remote;
    ov_ice_candidate *test = NULL;
    while (next) {

        test = next;
        next = ov_node_next(next);
        count++;

        if (test == c)
            return true;

        if (test->port != c->port)
            continue;

        if (0 != strncmp(test->addr, addr, OV_HOST_NAME_MAX))
            continue;

        if (test->rport != c->rport)
            continue;

        if (0 != test->raddr[0]) {

            if (0 != raddr[0])
                if (0 != strncmp(test->raddr, raddr, OV_HOST_NAME_MAX))
                    continue;
        }

        return true;
    }

    /* A peer may send candidates as long as the session lives */

    if ((count >= OV_ICE_REMOTE_CANDIDATES_MAX) &&
        ov_ice_stream_drop_unanswered_candidate(stream))
        count--;

    if (count >= OV_ICE_REMOTE_CANDIDATES_MAX)
        goto error;

    /* The candidate of the stream is a copy of its own: `c` and what it
     * owns is freed by the caller. */

    candidate = ov_ice_candidate_copy(c, stream);
    if (!candidate)
        goto error;

    memcpy(candidate->addr, addr, sizeof(addr));
    memcpy(candidate->raddr, raddr, sizeof(raddr));

    if (!ov_node_push((void **)&stream->candidates.remote, candidate))
        goto error;

    /*
     *      The new remote candidate MUST be paired with the local
     *      candidates of the component.
     */

    ov_ice_candidate *local = stream->candidates.local;
    ov_ice_pair *pair = NULL;

    while (local) {

        /* Candidates which wait for their server have no address yet:
         * they are paired once they have */

        if ((local->component_id != candidate->component_id) ||
            (OV_ICE_GATHERING_SUCCESS != local->gathering)) {
            local = ov_node_next(local);
            continue;
        }

        /*
         *      Try to create a new pair,
         *      this is expected to fail,
         *      if remote and local use
         *      different IP versions.
         */

        pair = ov_ice_pair_create(stream, local, candidate);

        if (!pair) {
            local = ov_node_next(local);
            continue;
        }

        /*
         *      Find pairs with the same foundation.
         */

        pair->state = OV_ICE_PAIR_FROZEN;

        if (!ov_ice_session_set_state_on_foundation(stream->session, pair)) {
            pair = ov_ice_pair_free(pair);
            return false;
        }

        local = ov_node_next(local);
    }

    if (!ov_ice_stream_order(stream))
        return false;

    if (!ov_ice_stream_prune(stream))
        return false;

done:
    return true;
error:
    // frees the pairs of the candidate as well
    ov_ice_candidate_free(candidate);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_end_of_candidates(ov_ice_stream *stream) {

    if (!stream)
        return false;
    stream->remote.gathered = true;
    return true;
}

/*----------------------------------------------------------------------------*/

uint32_t ov_ice_stream_get_stream_ssrc(ov_ice_stream *stream) {

    if (!stream)
        return 0;
    return stream->local.ssrc;
}

/*----------------------------------------------------------------------------*/

ssize_t ov_ice_stream_send_stream(ov_ice_stream *stream, const uint8_t *buffer,
                                  size_t size) {

    /* RTP in, SRTP out: with the keys of the DTLS association and the SSRC
     * announced for the stream. Nothing leaves before the keys are there -
     * the RTP had been sent as it came, in clear. */

    uint8_t out[OV_UDP_PAYLOAD_OCTETS + SRTP_MAX_TRAILER_LEN] = {0};

    if (!stream || !buffer)
        goto error;

    // RTP header, and room for the authentication tag
    if ((size < 12) || (size > OV_UDP_PAYLOAD_OCTETS))
        goto error;

    if (!stream->selected)
        goto error;

    if ((OV_ICE_COMPLETED != stream->srtp) || !stream->session->srtp.session)
        goto error;

    memcpy(out, buffer, size);

    uint32_t ssrc = htonl(stream->local.ssrc);
    memcpy(out + 8, &ssrc, 4);

    // a continuous sequence for libsrtp, see ov_ice_rtp_sender
    ov_ice_rtp_sender_rebase(&stream->rtp_out, out, size);

    int length = (int)size;

    srtp_err_status_t r =
        srtp_protect(stream->session->srtp.session, out, &length);

    if (srtp_err_status_ok != r) {

        uint64_t suppressed = 0;

        if (ov_ice_rtp_sender_error_log_due(&stream->rtp_out,
                                            ov_time_get_current_time_usecs(),
                                            &suppressed)) {

            ov_log_error("ICE %s|%i SRTP protect error %i (%" PRIu64
                         " more not logged)",
                         stream->session->uuid, stream->index, r, suppressed);
        }

        goto error;
    }

    return ov_ice_pair_send(stream->selected, out, (size_t)length);
error:
    return -1;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_set_active(ov_ice_stream *stream, const char *fingerprint) {

    if (!stream || !fingerprint)
        return false;

    size_t len = strlen(fingerprint);
    if (len >= sizeof(stream->remote.fingerprint))
        return false;

    memset(stream->remote.fingerprint, 0, sizeof(stream->remote.fingerprint));
    memcpy(stream->remote.fingerprint, fingerprint, len + 1);

    stream->type = OV_ICE_DTLS_ACTIVE;
    return true;
}

/*
 *      #FOLLOW the peer to another address, see ov_ice_stream_follow_peer
 */

#define OV_ICE_FOLLOW_TICK_USECS 250000
/* without answer of the pair selected for this long, the stream moves */
#define OV_ICE_FOLLOW_DEAD_TICKS 8
/* without any pair selected by then, it is given up until the next request */
#define OV_ICE_FOLLOW_MAX_TICKS 40
/* time between two attempts, if this side is the controlling one */
#define OV_ICE_FOLLOW_HOLD_TICKS 8
/* pairs checked per tick, besides the one selected */
#define OV_ICE_FOLLOW_PAIRS 4

static bool follow_tick(uint32_t timer, void *data);

/*----------------------------------------------------------------------------*/

static void follow_set_timer(ov_ice_stream *stream, uint32_t ticks) {

    stream->follow.timer = ov_event_loop_timer_set(
        ov_ice_get_event_loop(stream->session->ice),
        (uint64_t)ticks * OV_ICE_FOLLOW_TICK_USECS, stream, follow_tick);
}

/*----------------------------------------------------------------------------*/

/* A late answer of a pair nominated before does not select it any more */
static void follow_drop_nominations(ov_ice_stream *stream, uint64_t before) {

    for (ov_ice_pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {

        if ((pair != stream->selected) && (pair->follow.nomination < before))
            pair->nominated = false;
    }
}

/*----------------------------------------------------------------------------*/

/* Ends the attempt, with whatever pair is selected now */
static void follow_end(ov_ice_stream *stream) {

    if (OV_TIMER_INVALID != stream->follow.timer)
        ov_event_loop_timer_unset(ov_ice_get_event_loop(stream->session->ice),
                                  stream->follow.timer, NULL);

    stream->follow.hold = true;
    follow_set_timer(stream, stream->session->controlling
                                 ? OV_ICE_FOLLOW_HOLD_TICKS
                                 : 1);
}

/*----------------------------------------------------------------------------*/

void ov_ice_stream_nominated_by_peer(ov_ice_stream *stream, ov_ice_pair *pair) {

    if (!stream || !pair)
        return;

    pair->nominated = true;
    pair->follow.nomination = ++stream->follow.nominations;
}

/*----------------------------------------------------------------------------*/

/* The peer asks for the pair: with a request from its address, or, if the
 * peer is the one to nominate, with USE-CANDIDATE */
static bool follow_is_wanted(const ov_ice_stream *stream,
                             const ov_ice_pair *pair) {

    if (pair == stream->selected)
        return false;

    return stream->session->controlling ? (0 != pair->follow.asked)
                                        : pair->nominated;
}

/*----------------------------------------------------------------------------*/

static void follow_check(ov_ice_stream *stream, ov_ice_pair *pair) {

    pair->follow.checks++;
    pair->follow.last = stream->follow.tick;
    ov_ice_pair_send_stun_binding_request(pair);
}

/*----------------------------------------------------------------------------*/

static void follow_start(ov_ice_stream *stream) {

    stream->follow.tick = 0;
    stream->follow.hold = false;

    for (ov_ice_pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {
        pair->follow.checks = 0;
        pair->follow.last = 0;
        pair->follow.answered = false;
        pair->progress_count = 0;
    }

    follow_tick(OV_TIMER_INVALID, stream);
}

/*----------------------------------------------------------------------------*/

/* The pair selected does not answer: nominate the one the peer used last,
 * of those which did */
static void follow_nominate(ov_ice_stream *stream) {

    ov_ice_pair *best = NULL;

    for (ov_ice_pair *pair = stream->pairs; pair; pair = ov_node_next(pair)) {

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

    for (ov_ice_pair *pair = stream->pairs; pair; pair = ov_node_next(pair))
        pair->nominated = false;

    /* Selected with the answer to a request which had USE-CANDIDATE: the
     * ones without are not waited for any more */
    ov_ice_transaction_drop(stream->session->ice, best);
    best->nominated = true;

    // a permission request under way was dropped as well
    if (best->local && (OV_ICE_RELAYED == best->local->type))
        ov_ice_pair_create_turn_permission(best);
}

/*----------------------------------------------------------------------------*/

static bool follow_tick(uint32_t timer, void *data) {

    UNUSED(timer);

    ov_ice_stream *stream = ov_ice_stream_cast(data);
    if (!stream)
        return false;

    stream->follow.timer = OV_TIMER_INVALID;

    bool controlling = stream->session->controlling;

    if (stream->follow.hold) {

        stream->follow.hold = false;

        if (controlling)
            return true;

        // nominated by the peer meanwhile
        for (ov_ice_pair *pair = stream->pairs; pair;
             pair = ov_node_next(pair)) {

            if (follow_is_wanted(stream, pair)) {
                follow_start(stream);
                break;
            }
        }

        return true;
    }

    if (OV_ICE_COMPLETED != stream->state)
        return true;

    stream->follow.tick++;

    if ((stream->follow.tick > OV_ICE_FOLLOW_MAX_TICKS) ||
        (controlling && stream->selected &&
         stream->selected->follow.answered)) {

        follow_drop_nominations(stream, UINT64_MAX);
        follow_end(stream);
        return true;
    }

    if (controlling) {

        if (stream->follow.tick > OV_ICE_FOLLOW_DEAD_TICKS)
            follow_nominate(stream);

        if (stream->selected)
            follow_check(stream, stream->selected);
    }

    /* The ones with the fewest checks first: all of them have their turn,
     * however many addresses a captured request is sent from */

    for (size_t i = 0; i < OV_ICE_FOLLOW_PAIRS; i++) {

        ov_ice_pair *next = NULL;

        for (ov_ice_pair *pair = stream->pairs; pair;
             pair = ov_node_next(pair)) {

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

void ov_ice_stream_follow_peer(ov_ice_stream *stream, ov_ice_pair *pair,
                               bool nominated) {

    if (!stream || !pair || (pair->stream != stream) ||
        (pair == stream->selected) || (OV_ICE_COMPLETED != stream->state))
        return;

    if (!stream->session->controlling) {

        if (nominated)
            ov_ice_stream_nominated_by_peer(stream, pair);

        if (!pair->nominated)
            return;
    }

    bool running = (OV_TIMER_INVALID != stream->follow.timer);

    if (running && stream->follow.hold)
        return;

    if (!running) {

        for (ov_ice_pair *other = stream->pairs; other;
             other = ov_node_next(other))
            other->follow.asked = 0;

        pair->follow.asked = 1;
        follow_start(stream);
        return;
    }

    pair->follow.asked = stream->follow.tick + 1;

    if (0 == pair->follow.checks)
        follow_check(stream, pair);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_select_pair(ov_ice_stream *stream, ov_ice_pair *pair) {

    if (!stream || !pair || (pair->stream != stream))
        goto error;

    if (stream->selected == pair)
        return true;

    bool follow = (OV_ICE_COMPLETED == stream->state);

    stream->selected = pair;
    stream->stun = OV_ICE_COMPLETED;

    follow_drop_nominations(stream, stream->session->controlling
                                        ? UINT64_MAX
                                        : pair->follow.nomination);
    if (follow)
        follow_end(stream);

    if (ov_ice_debug_stun(stream->session->ice))
        ov_log_debug("ICE session %s|%i selected pair %s:%i - %s:%i",
                     stream->session->uuid, stream->index, pair->local->addr,
                     pair->local->port, pair->remote->addr, pair->remote->port);

    /* The DTLS association of the peer is used over the selected pair. An
     * association of another pair is taken over if it is
     *
     *  - verified: the handshake is done with the certificate of the SDP,
     *  - our own handshake as client, or
     *  - started from the address of the selected pair (over another local
     *    candidate).
     *
     * A handshake as server which somebody started from another address,
     * and which is not done, stays where it is. It may be the one of
     * whoever got a pair for its address (a captured Binding request sent
     * again from there): taken over, the ClientHello of the peer was given
     * to it and never answered. The peer starts its own at the selected
     * pair, or completes the one it started elsewhere, which moves then
     * (handshake_done in ov_ice_pair.c). */

    if (!pair->dtls.ssl || !pair->dtls.verified) {

        ov_ice_pair *holder = NULL;

        for (ov_ice_pair *p = stream->pairs; p; p = ov_node_next(p)) {

            if ((p == pair) || !p->dtls.ssl)
                continue;

            if (p->dtls.verified) {
                holder = p;
                break;
            }

            if (holder || pair->dtls.ssl)
                continue;

            if ((OV_ICE_DTLS_ACTIVE == p->dtls.type) ||
                (p->remote && pair->remote &&
                 (p->remote->port == pair->remote->port) &&
                 (0 == strncmp(p->remote->addr, pair->remote->addr,
                               OV_HOST_NAME_MAX))))
                holder = p;
        }

        if (holder) {

            ov_ice_pair_adopt_dtls(pair, holder);

        } else if ((OV_ICE_DTLS_ACTIVE == stream->type) && !pair->dtls.ssl) {

            ov_ice_pair_handshake_active(pair);
        }
    }

    if (pair->dtls.verified && pair->srtp.ready)
        ov_ice_stream_cb_selected_srtp_ready(stream);

    ov_ice_pair_keepalive_start(pair);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_set_passive(ov_ice_stream *stream) {

    if (!stream)
        return false;
    stream->type = OV_ICE_DTLS_PASSIVE;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_order(ov_ice_stream *stream) {

    if (!stream)
        goto error;

    ov_ice_pair *pair = NULL;
    ov_ice_pair *next = stream->pairs;
    ov_ice_pair *walk = NULL;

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

static bool pairs_are_redundant(ov_ice_pair *pair, ov_ice_pair *check) {

    OV_ASSERT(pair);
    OV_ASSERT(check);

    if (!pair || !check)
        return false;

    if (pair == check)
        return false;

    if (pair->local != check->local)
        return false;

    if (pair->remote != check->remote)
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_prune(ov_ice_stream *stream) {

    OV_ASSERT(stream);
    if (!stream)
        goto error;

    ov_ice_pair *pair = stream->pairs;
    ov_ice_pair *next = NULL;
    ov_ice_pair *drop = NULL;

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

            if (pairs_are_redundant(pair, drop))
                drop = ov_ice_pair_free(drop);
        }

        pair = ov_node_next(pair);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_trickle_candidates(ov_ice_stream *stream) {

    bool all_trickled = true;

    if (!stream)
        goto error;

    if (!stream->session->trickling_started)
        goto done;

    ov_ice *ice = stream->session->ice;

    ov_ice_candidate *candidate = stream->candidates.local;
    while (candidate) {

        if (candidate->trickled) {

            candidate = ov_node_next(candidate);
            continue;
        }

        switch (candidate->gathering) {

        case OV_ICE_GATHERING_SUCCESS:

            if (NULL == candidate->string)
                candidate->string = ov_ice_candidate_to_string(candidate);

            ov_ice_trickle_candidate(ice, stream->session->uuid, stream->uuid,
                                     stream->index, candidate);

            candidate->trickled = true;

            break;
        default:
            all_trickled = false;
            break;
        }

        candidate = ov_node_next(candidate);
    }

    if (all_trickled) {

        stream->local.gathered = true;

        // told once
        if (stream->local.ended)
            goto done;

        stream->local.ended = true;

        ov_ice_trickle_end_of_candidates(ice, stream->session->uuid,
                                         stream->index);
    }

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool pair_new_remote_gathered(ov_ice_stream *stream,
                                     ov_ice_candidate *candidate) {

    if (!stream || !candidate)
        goto error;

    ov_ice_candidate *remote = stream->candidates.remote;
    ov_ice_pair *pair = NULL;

    while (remote) {

        if (candidate->component_id != remote->component_id) {
            remote = ov_node_next(remote);
            continue;
        }

        pair = ov_ice_pair_create(stream, candidate, remote);

        if (!pair) {
            remote = ov_node_next(remote);
            continue;
        }

        switch (candidate->type) {

        case OV_ICE_SERVER_REFLEXIVE:
            break;

        case OV_ICE_RELAYED:

            // the permission is requested when the pair is created
            break;

        default:
            pair = ov_ice_pair_free(pair);
            goto error;
        };

        pair->state = OV_ICE_PAIR_WAITING;

        if (!ov_ice_session_set_state_on_foundation(stream->session, pair)) {

            pair = ov_ice_pair_free(pair);

        } else if (0 == ov_list_get_pos(stream->trigger, pair)) {

            ov_list_push(stream->trigger, pair);
        }

        remote = ov_node_next(remote);
    }

    if (!ov_ice_stream_order(stream))
        goto error;

    if (!ov_ice_stream_prune(stream))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_process_remote_gathered(ov_ice_stream *stream,
                                           ov_ice_candidate *candidate) {

    if (!stream || !candidate)
        goto error;

    switch (candidate->type) {

    case OV_ICE_SERVER_REFLEXIVE:
    case OV_ICE_RELAYED:
        break;
    default:
        goto error;
    };

    ov_ice_stream_trickle_candidates(stream);
    pair_new_remote_gathered(stream, candidate);
    ov_ice_stream_update(stream);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_update(ov_ice_stream *stream) {

    if (!stream)
        goto error;

    if ((OV_ICE_COMPLETED == stream->stun) &&
        (OV_ICE_COMPLETED == stream->dtls) &&
        (OV_ICE_COMPLETED == stream->srtp))
        stream->state = OV_ICE_COMPLETED;

    if (!stream->local.gathered) {

        ov_ice_stream_trickle_candidates(stream);
        return true;

    } else if (stream->remote.gathered && stream->pairs &&
               !ov_ice_session_i_has_gathering(stream, OV_ICE_GATHERING)) {

        /* (Without any pair the peer is waited for, until the timeout of
         * the session, RFC 8863: its candidates may be names (mDNS) only,
         * which are ignored, and its checks tell its address) */
        bool all_pairs_failed = true;

        ov_ice_pair *pair = stream->pairs;
        while (pair) {

            if (pair->state != OV_ICE_PAIR_FAILED) {
                all_pairs_failed = false;
                break;
            }

            pair = ov_node_next(pair);
        }

        if (all_pairs_failed) {
            stream->state = OV_ICE_FAILED;
            goto done;
        }
    }

    ov_ice_pair *pair = NULL;
    ov_ice_pair *valid = NULL;
    ov_ice_pair *selected = NULL;

    /* Once a pair is nominated no other one is (RFC 8445 8.1.1): the
     * nomination is not repeated with another pair of the valid list. */
    bool nominated = false;

    void *next = stream->valid->iter(stream->valid);
    while (next) {

        next = stream->valid->next(stream->valid, next, (void **)&valid);

        if (valid->nominated) {

            nominated = true;

            /*
             *      Remove all frozen and waiting
             *      pairs for the same component from the checks.
             *
             *      They are not freed here: whoever called may work on
             *      them, and so may the list which is iterated. The pairs
             *      which are not selected are freed once the session is
             *      completed.
             */

            pair = stream->pairs;
            while (pair) {

                switch (pair->state) {

                case OV_ICE_PAIR_FROZEN:
                case OV_ICE_PAIR_WAITING:

                    if ((pair != valid) && (pair != stream->selected)) {
                        pair->state = OV_ICE_PAIR_FAILED;
                        ov_list_remove_if_included(stream->trigger, pair);
                    }
                    break;

                default:
                    break;
                }

                pair = ov_node_next(pair);
            }

        } else if (stream->session->controlling &&
                   stream->session->nominate_started) {

            /*
             *  We nominate a pair after some successfull exchanges.
             */

            if (valid->success_count >= 5) {

                if (!selected) {

                    selected = valid;

                } else if (selected->priority < valid->priority) {

                    selected = valid;
                }
            }
        }
    }

    if (selected && !nominated) {

        if (0 == ov_list_get_pos(stream->trigger, selected))
            if (!ov_list_queue_push(stream->trigger, selected))
                goto error;

        selected->nominated = true;
    }

done:
    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_sort_priority(ov_ice_stream *stream) {

    if (!stream)
        goto error;

    ov_ice_candidate *next = stream->candidates.local;
    ov_ice_candidate *cand = NULL;
    ov_ice_candidate *walk = NULL;

    while (next) {

        cand = next;
        next = ov_node_next(next);

        walk = stream->candidates.local;
        while (walk) {

            if (walk == cand)
                break;

            if (walk->priority < cand->priority) {

                if (!ov_node_insert_before((void **)&stream->candidates.local,
                                           cand, walk))
                    goto error;

                break;
            }

            walk = ov_node_next(walk);
        }
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_recalculate_priorities(ov_ice_stream *stream) {

    if (!stream)
        goto error;

    ov_ice_pair *pair = stream->pairs;
    while (pair) {

        if (!ov_ice_pair_calculate_priority(pair, stream->session))
            goto error;

        pair = ov_node_next(pair);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_srtp_policy_from_profile(const char *profile,
                                     srtp_crypto_policy_t *rtp,
                                     srtp_crypto_policy_t *rtcp) {

    if (!profile || !rtp || !rtcp)
        return false;

    if (0 == ov_string_compare("SRTP_AEAD_AES_256_GCM", profile)) {

        srtp_crypto_policy_set_aes_gcm_256_16_auth(rtp);
        srtp_crypto_policy_set_aes_gcm_256_16_auth(rtcp);

    } else if (0 == ov_string_compare("SRTP_AEAD_AES_128_GCM", profile)) {

        srtp_crypto_policy_set_aes_gcm_128_16_auth(rtp);
        srtp_crypto_policy_set_aes_gcm_128_16_auth(rtcp);

    } else if (0 == ov_string_compare("SRTP_AES128_CM_SHA1_80", profile)) {

        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(rtp);
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(rtcp);

    } else {

        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool crypto_policy_is_same(const srtp_crypto_policy_t *a,
                                  const srtp_crypto_policy_t *b) {

    return (a->cipher_type == b->cipher_type) &&
           (a->cipher_key_len == b->cipher_key_len) &&
           (a->auth_type == b->auth_type) &&
           (a->auth_key_len == b->auth_key_len) &&
           (a->auth_tag_len == b->auth_tag_len) && (a->sec_serv == b->sec_serv);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_srtp_policy_is_same(const srtp_policy_t *a,
                                const srtp_policy_t *b) {

    if (!a || !b || !a->key || !b->key)
        return false;

    if ((a->ssrc.type != b->ssrc.type) || (a->ssrc.value != b->ssrc.value))
        return false;

    if (!crypto_policy_is_same(&a->rtp, &b->rtp) ||
        !crypto_policy_is_same(&a->rtcp, &b->rtcp))
        return false;

    return 0 == CRYPTO_memcmp(a->key, b->key, (size_t)a->rtp.cipher_key_len);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_srtp_policies_from_dtls(
    const char *profile, bool active, uint32_t key_len, uint32_t salt_len,
    const uint8_t *client_key, const uint8_t *client_salt,
    const uint8_t *server_key, const uint8_t *server_salt, srtp_policy_t *in,
    uint8_t *in_key, srtp_policy_t *out, uint8_t *out_key, size_t key_size) {

    if (!profile || !client_key || !client_salt || !server_key ||
        !server_salt || !in || !in_key || !out || !out_key)
        return false;

    if (((size_t)key_len + (size_t)salt_len > key_size) ||
        (key_len > OV_ICE_SRTP_KEY_MAX) || (salt_len > OV_ICE_SRTP_SALT_MAX))
        return false;

    if (!ov_ice_srtp_policy_from_profile(profile, &in->rtp, &in->rtcp) ||
        !ov_ice_srtp_policy_from_profile(profile, &out->rtp, &out->rtcp))
        return false;

    /* Each side sends with the keys of its role: the client with the
     * client write keys, the server with the server write keys */

    const uint8_t *peer_key = active ? server_key : client_key;
    const uint8_t *peer_salt = active ? server_salt : client_salt;
    const uint8_t *own_key = active ? client_key : server_key;
    const uint8_t *own_salt = active ? client_salt : server_salt;

    memset(in_key, 0, key_size);
    memset(out_key, 0, key_size);

    memcpy(in_key, peer_key, key_len);
    memcpy(out_key, own_key, key_len);

    srtp_append_salt_to_key(in_key, key_len, (uint8_t *)peer_salt, salt_len);
    srtp_append_salt_to_key(out_key, key_len, (uint8_t *)own_salt, salt_len);

    in->key = in_key;
    out->key = out_key;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_srtp_probe(srtp_t *probe, const srtp_policy_t *policy,
                       const uint8_t *buffer, size_t size) {

    uint8_t copy[OV_UDP_PAYLOAD_OCTETS + SRTP_MAX_TRAILER_LEN];

    if (!probe || !policy || !policy->key || !buffer)
        return false;

    if ((size < 12) || (size > OV_UDP_PAYLOAD_OCTETS))
        return false;

    /* The keys are derived once, for an SRTP session of its own whose
     * keys are taken for any SSRC (a template within libsrtp). libsrtp
     * checks the authentication tag with the template, and keeps nothing
     * of a packet which fails: no stream is added or removed for it. So
     * each packet costs what one of a known SSRC costs, and none is
     * skipped - a peer's first packet is never crowded out by garbage of
     * a spoofed address. */

    if (!*probe) {

        srtp_policy_t any = *policy;
        any.ssrc.type = ssrc_any_inbound;
        any.ssrc.value = 0;
        any.next = NULL;

        if (srtp_err_status_ok != srtp_create(probe, &any)) {
            *probe = NULL;
            return false;
        }
    }

    // unprotected in place: a copy keeps the packet for the caller
    memcpy(copy, buffer, size);
    int l = (int)size;

    bool ok = (srtp_err_status_ok == srtp_unprotect(*probe, copy, &l));

    OPENSSL_cleanse(copy, size);
    return ok;
}

/*----------------------------------------------------------------------------*/

void ov_ice_srtp_probe_free(srtp_t *probe) {

    if (!probe || !*probe)
        return;

    srtp_dealloc(*probe);
    *probe = NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_srtp_learn(srtp_t session, srtp_t *probe,
                       const srtp_policy_t *policy, uint8_t *buffer,
                       int *size) {

    if (!session || !probe || !policy || !buffer || !size || (*size < 12))
        return false;

    // the probe adds nothing to libsrtp for a packet which fails
    if (!ov_ice_srtp_probe(probe, policy, buffer, (size_t)*size))
        return false;

    uint32_t ssrc = 0;
    memcpy(&ssrc, buffer + 8, sizeof(ssrc));

    srtp_policy_t learned = *policy;
    learned.ssrc.type = ssrc_specific;
    learned.ssrc.value = ntohl(ssrc);
    learned.next = NULL;

    if (srtp_err_status_ok != srtp_add_stream(session, &learned))
        return false;

    int l = *size;

    /* The probe passed, but the packet may fail here still: e.g. as a
     * replay within the window of the session. Its keys go with it. */
    if (srtp_err_status_ok != srtp_unprotect(session, buffer, &l)) {
        srtp_remove_stream(session, ssrc);
        return false;
    }

    *size = l;
    ov_ice_srtp_probe_free(probe);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_cb_selected_srtp_ready(ov_ice_stream *stream) {

    /* local is for what the peer sends, remote for what is sent to the
     * peer: both are of the profile negotiated. */

    srtp_policy_t local = {0};
    srtp_policy_t remote = {0};
    uint8_t local_key[OV_ICE_SRTP_KEY_MAX] = {0};
    uint8_t remote_key[OV_ICE_SRTP_KEY_MAX] = {0};

    // keys of the stream within libsrtp, to be removed on error
    bool in_use = false;

    if (!stream || !stream->selected)
        goto error;

    in_use = (OV_ICE_COMPLETED == stream->srtp);

    const ov_ice_pair *pair = stream->selected;

    if (!pair->srtp.ready || !pair->dtls.verified)
        goto error;

    if (pair->srtp.key_len + pair->srtp.salt_len > OV_ICE_SRTP_KEY_MAX)
        goto error;

    srtp_t srtp_session = stream->session->srtp.session;
    if (!srtp_session)
        goto error;

    /* Step 1 - prepare policies and keys */

    if ((OV_ICE_DTLS_ACTIVE != pair->dtls.type) &&
        (OV_ICE_DTLS_PASSIVE != pair->dtls.type))
        goto error;

    if (!ov_ice_srtp_policies_from_dtls(
            pair->srtp.profile, OV_ICE_DTLS_ACTIVE == pair->dtls.type,
            pair->srtp.key_len, pair->srtp.salt_len, pair->srtp.client.key,
            pair->srtp.client.salt, pair->srtp.server.key,
            pair->srtp.server.salt, &local, local_key, &remote, remote_key,
            sizeof(local_key)))
        goto error;

    if (0 != stream->remote.ssrc) {

        local.ssrc.type = ssrc_specific;
        local.ssrc.value = stream->remote.ssrc;

    } else {

        /* The peer did not announce its SSRC: the policy is kept here,
         * and added for the SSRC of the first packet it authenticates
         * (io_external_rtp). It is not added as "any SSRC": libsrtp has
         * one such entry for an SRTP session, which is shared by the
         * streams of the ICE session, and it cannot be removed again -
         * the second stream without SSRC failed, and so did new keys. */
        local.ssrc.type = ssrc_any_inbound;
        local.ssrc.value = 0;
    }

    remote.ssrc.type = ssrc_specific;
    remote.ssrc.value = stream->local.ssrc;

    /* Step 3 prepare streams
     *
     * A stream of libsrtp whose keys and SSRC stay the same is left as it
     * is, e.g. if another pair is selected with the same DTLS association.
     * It holds the rollover counter and the replay window: added anew, the
     * media of both sides fails after the first wrap of the sequence
     * number, packets are encrypted twice with the same key stream, and
     * old ones are accepted again. */

    bool keep_in =
        in_use && ov_ice_srtp_policy_is_same(&stream->local.policy, &local);
    bool keep_out =
        in_use && ov_ice_srtp_policy_is_same(&stream->remote.policy, &remote);

    if (in_use && !keep_in) {

        /* Keys of a new DTLS association replace the ones in use: of the
         * SSRC the peer announced, or of the one it was seen with */

        if (0 != stream->remote.ssrc)
            srtp_remove_stream(srtp_session, htonl(stream->remote.ssrc));

        if (stream->remote.ssrc_is_seen) {
            srtp_remove_stream(srtp_session, htonl(stream->remote.ssrc_seen));
            stream->remote.ssrc_seen = 0;
            stream->remote.ssrc_is_seen = false;
        }
    }

    if (!keep_in)
        ov_ice_srtp_probe_free(&stream->remote.ssrc_probe);

    if (in_use && !keep_out)
        srtp_remove_stream(srtp_session, htonl(stream->local.ssrc));

    stream->srtp = OV_ICE_INIT;

    stream->local.policy = local;
    stream->remote.policy = remote;
    memcpy(stream->local.key, local_key, sizeof(stream->local.key));
    memcpy(stream->remote.key, remote_key, sizeof(stream->remote.key));
    stream->local.policy.key = stream->local.key;
    stream->remote.policy.key = stream->remote.key;

    if (!keep_out && (srtp_err_status_ok !=
                      srtp_add_stream(srtp_session, &stream->remote.policy)))
        goto error;

    if (!keep_in && (ssrc_specific == stream->local.policy.ssrc.type) &&
        (srtp_err_status_ok !=
         srtp_add_stream(srtp_session, &stream->local.policy))) {

        srtp_remove_stream(srtp_session, htonl(stream->local.ssrc));
        goto error;
    }

    OPENSSL_cleanse(local_key, sizeof(local_key));
    OPENSSL_cleanse(remote_key, sizeof(remote_key));

    stream->srtp = OV_ICE_COMPLETED;

    ov_log_info("ICE %s|%i completed srtp.", stream->session->uuid,
                stream->index);

    if ((OV_ICE_COMPLETED == stream->stun) &&
        (OV_ICE_COMPLETED == stream->dtls))
        stream->state = OV_ICE_COMPLETED;

    return true;
error:
    OPENSSL_cleanse(local_key, sizeof(local_key));
    OPENSSL_cleanse(remote_key, sizeof(remote_key));

    if (stream) {

        /* Nothing of keys which were in use is left behind, kept ones
         * included (in_use: the state is INIT while keys are added). An
         * SSRC without keys is not found by libsrtp. */
        if (in_use && stream->session && stream->session->srtp.session) {

            srtp_t srtp = stream->session->srtp.session;

            if (0 != stream->remote.ssrc)
                srtp_remove_stream(srtp, htonl(stream->remote.ssrc));

            if (stream->remote.ssrc_is_seen)
                srtp_remove_stream(srtp, htonl(stream->remote.ssrc_seen));

            srtp_remove_stream(srtp, htonl(stream->local.ssrc));

            stream->remote.ssrc_seen = 0;
            stream->remote.ssrc_is_seen = false;
        }

        ov_ice_srtp_probe_free(&stream->remote.ssrc_probe);
        stream->srtp = OV_ICE_FAILED;
    }
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_stream_gathering_stop(ov_ice_stream *stream) {

    if (!stream)
        goto error;

    ov_ice_candidate *next = stream->candidates.local;
    ov_ice_candidate *cand = NULL;

    while (next) {

        cand = next;
        next = ov_node_next(next);

        if (OV_ICE_GATHERING_SUCCESS != cand->gathering) {

            ov_log_debug("Dropping candidate type %s addr %s:%i raddr %s:%i",
                         ov_ice_candidate_type_to_string(cand->type),
                         cand->addr, cand->port, cand->raddr, cand->rport);

            cand = ov_ice_candidate_free(cand);
        }
    }

    ov_ice_stream_trickle_candidates(stream);

    return true;
error:
    return false;
}
/*
 *      ------------------------------------------------------------------------
 *
 *      OUTBOUND RTP
 *
 *      ------------------------------------------------------------------------
 */

bool ov_ice_rtp_sender_rebase(ov_ice_rtp_sender *sender, uint8_t *packet,
                              size_t size) {

    if (!sender || !packet || (size < 12))
        return false;

    uint16_t seq = (uint16_t)(((uint16_t)packet[2] << 8) | packet[3]);
    uint32_t ts = ((uint32_t)packet[4] << 24) | ((uint32_t)packet[5] << 16) |
                  ((uint32_t)packet[6] << 8) | (uint32_t)packet[7];

    bool advance = true;

    if (!sender->started) {

        sender->started = true;
        sender->seq_offset = 0;
        sender->ts_offset = 0;

    } else {

        int32_t delta = (int16_t)(uint16_t)(seq - sender->last_in_seq);
        int64_t dts = (int32_t)(uint32_t)(ts - sender->last_in_ts);

        uint64_t step = sender->ts_step;
        if (0 == step)
            step = OV_ICE_RTP_SENDER_DEFAULT_TS_STEP;

        if ((delta > 0) && (delta <= OV_ICE_RTP_SENDER_MAX_FORWARD) &&
            (dts >= 0) &&
            ((uint64_t)dts <= (uint64_t)delta * step * 4 +
                                  OV_ICE_RTP_SENDER_MAX_TS_GAP)) {

            /* packets lost (or a pause of the sender, which keeps its
             * timestamps running): taken as is */

            if (1 == delta) {

                if ((dts > 0) && (dts <= 48000))
                    sender->ts_step = (uint32_t)dts;
            }

        } else if ((delta <= 0) && (delta > -OV_ICE_RTP_SENDER_MAX_REORDER) &&
                   (dts <= 0) &&
                   ((uint64_t)(-dts) <= (uint64_t)(-delta) * step * 4)) {

            /* reordered (or a duplicate, which libsrtp refuses): within the
             * replay window of libsrtp, the state stays at the newest */
            advance = false;

        } else {

            /* A jump of the sequence, or a timestamp which does not fit
             * the jump of the sequence (a sender restarted with a new
             * random sequence and timestamp close to the old ones): the
             * packet follows the last one sent, marked as the start of a
             * talkspurt (RFC 3551 4.1). */

            sender->seq_offset =
                (uint16_t)(sender->last_out_seq + 1u - (uint32_t)seq);
            sender->ts_offset =
                (uint32_t)(sender->last_out_ts + (uint32_t)step - ts);
            sender->rebased++;
            packet[1] |= 0x80;
        }
    }

    uint16_t out_seq = (uint16_t)(seq + sender->seq_offset);
    uint32_t out_ts = ts + sender->ts_offset;

    packet[2] = (uint8_t)(out_seq >> 8);
    packet[3] = (uint8_t)(out_seq & 0xff);
    packet[4] = (uint8_t)(out_ts >> 24);
    packet[5] = (uint8_t)((out_ts >> 16) & 0xff);
    packet[6] = (uint8_t)((out_ts >> 8) & 0xff);
    packet[7] = (uint8_t)(out_ts & 0xff);

    if (advance) {
        sender->last_in_seq = seq;
        sender->last_in_ts = ts;
        sender->last_out_seq = out_seq;
        sender->last_out_ts = out_ts;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_rtp_sender_error_log_due(ov_ice_rtp_sender *sender,
                                     uint64_t now_usecs, uint64_t *suppressed) {

    if (suppressed)
        *suppressed = 0;

    if (!sender)
        return true;

    if ((0 != sender->error_logged_usecs) &&
        (now_usecs >= sender->error_logged_usecs) &&
        (now_usecs - sender->error_logged_usecs <
         OV_ICE_RTP_SENDER_ERROR_LOG_USECS)) {

        sender->errors_suppressed++;
        return false;
    }

    if (suppressed)
        *suppressed = sender->errors_suppressed;

    sender->errors_suppressed = 0;
    sender->error_logged_usecs = now_usecs ? now_usecs : 1;
    return true;
}
