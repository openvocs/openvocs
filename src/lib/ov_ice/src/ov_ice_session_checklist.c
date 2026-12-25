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
#include "ov_ice_internal.h"
#include "ov_ice_session_internal.h"

/* A pair which succeeded is checked again after this time without answer
 * (RFC 8489 6.2.1 RTO) */
#define RETRANSMIT_USECS 500000

/* Checks without an answer after which our nomination of a pair is withdrawn,
 * some 3 s: as the multiplexing proxy does */
#define NOMINATION_CHECKS_MAX 6

static bool perform_connectivity_check(ov_ice_stream *stream);

static bool have_same_foundation(const ov_ice_candidate *a,
                                 const ov_ice_candidate *b) {

    OV_ASSERT(a);
    OV_ASSERT(b);

    /*      An arbitrary string that is the same for two candidates
     *      that have the same type, base IP address, protocol
     *      (UDP, TCP, etc.), and STUN or TURN server.
     *      If any of these are different,
     *      then the foundation will be different.
     *
     *      Two candidate pairs with the same foundation pairs are
     *      likely to have similar network characteristics.
     *      Foundations are used in the frozen algorithm.
     */

    if (a->type != b->type)
        return false;

    if (a->transport != b->transport)
        return false;

    if (0 != strncmp(a->addr, b->addr, OV_HOST_NAME_MAX))
        return false;

    if ((0 == a->server.socket.host[0]) && (0 == b->server.socket.host[0]))
        return true;

    /*
     *      One of the bases has STUN or TURN enabled.
     *
     *      Check if both use the same STUN / TURN SERVER
     */

    if (a->server.type != b->server.type)
        return false;

    if ((0 != a->server.socket.host[0]) && (0 != b->server.socket.host[0])) {

        if (0 == strncmp(a->server.socket.host, b->server.socket.host,
                         OV_HOST_NAME_MAX))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* The foundation of a pair is the one of both of its candidates (RFC 8445
 * 6.1.2.6): a pair with another remote candidate waited for the check of one
 * which never was answered. */
static bool pairs_have_same_foundation(const ov_ice_pair *a,
                                       const ov_ice_pair *b) {

    if (!a->local || !b->local || !a->remote || !b->remote)
        return false;

    if ((a->local != b->local) && !have_same_foundation(a->local, b->local))
        return false;

    return (a->remote == b->remote) ||
           (0 == strncmp((const char *)a->remote->foundation,
                         (const char *)b->remote->foundation,
                         sizeof(a->remote->foundation)));
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_set_state_on_foundation(ov_ice_session *self,
                                            ov_ice_pair *pair) {

    if (!self || !pair)
        goto error;

    ov_ice_stream *stream = self->streams;
    ov_ice_pair *test = NULL;

    bool foundation_active = false;
    bool foundation_success = false;

    while (stream) {

        test = stream->pairs;

        while (test) {

            if (test == pair) {
                test = ov_node_next(test);
                continue;
            }

            if (pairs_have_same_foundation(pair, test)) {

                foundation_active = true;

                if (test->state == OV_ICE_PAIR_SUCCESS) {
                    foundation_success = true;
                    break;
                }
            }

            if (foundation_success)
                break;

            test = ov_node_next(test);
        }

        if (foundation_success)
            break;

        stream = ov_node_next(stream);
    }

    if (foundation_success || !foundation_active)
        pair->state = OV_ICE_PAIR_WAITING;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_ice_session_dump_pairs(ov_ice_session *session) {

    if (!session)
        return;

    ov_ice_stream *stream = session->streams;
    ov_ice_pair *pair = NULL;
    while (stream) {

        pair = stream->pairs;
        while (pair) {

            if (!pair->local || !pair->remote) {
                pair = ov_node_next(pair);
                continue;
            }

            ov_log_debug("ICE %s|%i %p %s %" PRIu64 " %s:%i <-> %s:%i %s",
                         session->uuid, stream->index, pair,
                         ov_ice_candidate_type_to_string(pair->local->type),
                         pair->priority, pair->local->addr, pair->local->port,
                         pair->remote->addr, pair->remote->port,
                         ov_ice_pair_state_to_string(pair->state));

            pair = ov_node_next(pair);
        }

        stream = ov_node_next(stream);
    }

    return;
}

/*----------------------------------------------------------------------------*/

static bool drop_unselected(uint32_t id, void *data) {

    /* Out of the loop, once the session is completed: whatever led to the
     * completion still worked on the pairs. */

    UNUSED(id);

    ov_ice_session *session = ov_ice_session_cast(data);
    if (!session)
        return false;

    session->timer.cleanup = OV_TIMER_INVALID;

    if (OV_ICE_COMPLETED != session->state)
        return true;

    ov_ice_stream *stream = session->streams;
    ov_ice_pair *pair = NULL;
    ov_ice_pair *drop = NULL;

    while (stream) {

        pair = stream->pairs;
        while (pair) {

            drop = pair;
            pair = ov_node_next(pair);

            if (drop == stream->selected)
                continue;

            drop = ov_ice_pair_free(drop);
        }

        // no candidate is needed any longer: the servers are not asked again
        if (ov_ice_session_i_has_gathering(stream, OV_ICE_GATHERING))
            ov_ice_stream_gathering_stop(stream);

        stream = ov_node_next(stream);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_ice_session_i_fail(ov_ice_session *session) {

    if (!session)
        return;

    // told once: the drop is pending for a session which failed before
    if ((OV_ICE_FAILED == session->state) && session->drop_pending)
        return;

    ov_event_loop *loop = ov_ice_get_event_loop(session->ice);

    if (loop && (OV_TIMER_INVALID != session->timer.connectivity)) {

        loop->timer.unset(loop, session->timer.connectivity, NULL);

        session->timer.connectivity = OV_TIMER_INVALID;
    }

    session->state = OV_ICE_FAILED;

    /* Whoever called works on the session: it is dropped out of the
     * loop. */

    ov_ice_session_drop_later(session);

    ov_ice_session_state_callback(session->ice, session->uuid, session->state);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_update(ov_ice_session *session) {

    if (!session)
        goto error;

    if (session->state != OV_ICE_RUNNING)
        return true;

    bool all_completed = true;
    bool failed = false;

    ov_ice_stream *stream = session->streams;
    ov_event_loop *loop = ov_ice_get_event_loop(session->ice);

    // a session without streams does not complete
    if (!stream)
        all_completed = false;

    while (stream) {

        if (stream->state == OV_ICE_RUNNING) {

            ov_ice_stream_update(stream);

            /* All pairs failed, but there are more to come as long as a
             * candidate waits for its server */

            if ((OV_ICE_FAILED == stream->state) &&
                ov_ice_session_i_has_gathering(stream, OV_ICE_GATHERING))
                stream->state = OV_ICE_RUNNING;
        }

        switch (stream->state) {

        case OV_ICE_COMPLETED:
            break;

        case OV_ICE_RUNNING:
            all_completed = false;
            break;

        case OV_ICE_FAILED:
            failed = true;
            break;

        default:
            break;
        }

        stream = ov_node_next(stream);
    }

    if (failed) {
        ov_ice_session_i_fail(session);
        goto done;
    }

    if (all_completed) {

        if (OV_TIMER_INVALID != session->timer.trickling) {

            loop->timer.unset(loop, session->timer.trickling, NULL);

            session->timer.trickling = OV_TIMER_INVALID;
        }

        if (OV_TIMER_INVALID != session->timer.nominate_timeout) {

            loop->timer.unset(loop, session->timer.nominate_timeout, NULL);

            session->timer.nominate_timeout = OV_TIMER_INVALID;
        }

        if (OV_TIMER_INVALID != session->timer.session_timeout) {

            loop->timer.unset(loop, session->timer.session_timeout, NULL);

            session->timer.session_timeout = OV_TIMER_INVALID;
        }

        if (OV_TIMER_INVALID != session->timer.connectivity) {

            loop->timer.unset(loop, session->timer.connectivity, NULL);

            session->timer.connectivity = OV_TIMER_INVALID;
        }

        session->state = OV_ICE_COMPLETED;
        ov_log_info("ICE %s completed.", session->uuid);

        if (OV_TIMER_INVALID == session->timer.cleanup)
            session->timer.cleanup =
                loop->timer.set(loop, 1000, session, drop_unselected);

        ov_ice_session_state_callback(session->ice, session->uuid,
                                      session->state);
    }

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_set_foundation(ov_ice_session *session,
                                   ov_ice_candidate *candidate) {

    if (!session || !candidate)
        goto error;

    ov_ice_stream *stream = session->streams;
    ov_ice_candidate *cand = NULL;

    while (stream) {

        cand = stream->candidates.local;
        while (cand) {

            if (cand == candidate) {
                cand = ov_node_next(cand);
                continue;
            }

            if (have_same_foundation(candidate, cand)) {

                if (0 == cand->foundation[0])
                    goto done;

                memcpy(candidate->foundation, cand->foundation, 32);

                return true;
            }

            cand = ov_node_next(cand);
        }

        stream = ov_node_next(stream);
    }

done:
    return ov_ice_string_fill_random((char *)candidate->foundation, 32);

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_unfreeze_foundation(ov_ice_session *session,
                                        const uint8_t *foundation) {

    if (!session || !foundation)
        goto error;

    ov_ice_stream *stream = session->streams;
    ov_ice_pair *pair = NULL;

    while (stream) {

        pair = stream->pairs;
        while (pair) {

            if (!pair->local) {
                pair = ov_node_next(pair);
                continue;
            }

            if (pair->state == OV_ICE_PAIR_FROZEN)
                if (0 == memcmp(foundation, pair->local->foundation, 32))
                    pair->state = OV_ICE_PAIR_WAITING;

            pair = ov_node_next(pair);
        }

        stream = ov_node_next(stream);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_restart(ov_ice_session *session) {

    if (!session)
        goto error;

    ov_ice_pair *pair = NULL;
    ov_ice_pair *next = NULL;

    ov_ice_stream *stream = session->streams;
    while (stream) {

        ov_list_clear(stream->valid);
        ov_list_clear(stream->trigger);
        next = stream->pairs;

        /* reset all pairs, but selected one */

        while (next) {

            if (next == stream->selected) {
                next = ov_node_next(next);
                continue;
            }

            pair = next;
            next = ov_node_next(next);

            ov_node_unplug((void **)&stream->pairs, pair);
            pair = ov_ice_pair_free(pair);
        }

        ov_ice_candidate *remote = stream->candidates.remote;
        ov_ice_candidate *local = stream->candidates.local;

        while (remote) {

            local = stream->candidates.local;

            while (local) {

                if ((local->component_id != remote->component_id) ||
                    (OV_ICE_GATHERING_SUCCESS != local->gathering)) {
                    local = ov_node_next(local);
                    continue;
                }

                // the selected pair was kept: no second one for it
                if (stream->selected && (stream->selected->local == local) &&
                    (stream->selected->remote == remote)) {
                    local = ov_node_next(local);
                    continue;
                }

                /*
                 *      Try to create a new pair,
                 *      this is expected to fail,
                 *      if remote and local use
                 *      different IP versions.
                 */

                pair = ov_ice_pair_create(stream, local, remote);

                if (!pair) {
                    local = ov_node_next(local);
                    continue;
                }

                /*
                 *      Find pairs with the same foundation.
                 */

                pair->state = OV_ICE_PAIR_FROZEN;

                if (!ov_ice_session_set_state_on_foundation(stream->session,
                                                            pair)) {
                    pair = ov_ice_pair_free(pair);
                    goto error;
                }

                local = ov_node_next(local);
            }

            remote = ov_node_next(remote);
        }

        if (!ov_ice_stream_order(stream))
            goto error;

        if (!ov_ice_stream_prune(stream))
            goto error;

        stream->state = OV_ICE_RUNNING;
        stream = ov_node_next(stream);
    }

    session->state = OV_ICE_RUNNING;
    return ov_ice_session_checklists_run(session);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_change_role(ov_ice_session *session,
                                uint64_t remote_tiebreaker) {

    if (!session)
        goto error;

    session->controlling = !session->controlling;

    if (session->controlling) {

        ov_ice_session_i_change_tie_breaker(session, remote_tiebreaker, UINT64_MAX);

    } else {

        ov_ice_session_i_change_tie_breaker(session, 0, remote_tiebreaker);
    }

    /* The priorities of the pairs for the new role (RFC 8445 7.3.1.1).
     * The pairs stay, with their checks and DTLS associations: all pairs
     * but the selected one were freed and the checklist made again, a
     * handshake the peer had started at a pair not selected so far was
     * lost. Nominations of the former role are void. */

    for (ov_ice_stream *stream = session->streams; stream;
         stream = ov_node_next(stream)) {

        ov_ice_stream_recalculate_priorities(stream);

        for (ov_ice_pair *pair = stream->pairs; pair;
             pair = ov_node_next(pair)) {

            if (pair != stream->selected)
                pair->nominated = false;
        }

        ov_ice_stream_order(stream);
    }

    ov_ice_session_checklists_run(session);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool foundation_is_checked(const ov_ice_session *session,
                                  const ov_ice_pair *pair) {

    for (ov_ice_stream *stream = session->streams; stream;
         stream = ov_node_next(stream)) {

        for (ov_ice_pair *test = stream->pairs; test;
             test = ov_node_next(test)) {

            // one which waits with a lower priority is not waited for
            if ((test != pair) &&
                ((OV_ICE_PAIR_PROGRESS == test->state) ||
                 ((OV_ICE_PAIR_WAITING == test->state) &&
                  (test->priority >= pair->priority))) &&
                pairs_have_same_foundation(pair, test))
                return true;
        }
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Nothing is left to be checked at once. Of each foundation none of which is
 * waiting or checked right now one frozen pair is (RFC 8445 6.1.4.2), the one
 * with the highest priority: the pairs are ordered by it.
 *
 * In all streams, and whatever became of the others: a pair stayed frozen
 * for good if the one it waited for failed. */
static bool session_unfreeze(ov_ice_session *session) {

    if (!session)
        return false;

    for (ov_ice_stream *stream = session->streams; stream;
         stream = ov_node_next(stream)) {

        for (ov_ice_pair *pair = stream->pairs; pair;
             pair = ov_node_next(pair)) {

            if ((OV_ICE_PAIR_FROZEN == pair->state) && pair->local &&
                pair->remote && !foundation_is_checked(session, pair))
                pair->state = OV_ICE_PAIR_WAITING;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool connectivity_check_send_next(uint32_t id, void *data) {

    ov_ice_stream *stream = ov_ice_stream_cast(data);

    OV_ASSERT(stream);

    /* What is no stream has no session to mark as failed */

    if (!stream)
        return false;

    ov_ice_session *session = stream->session;
    if (!session)
        goto error;

    OV_ASSERT(id == session->timer.connectivity);

    session->timer.connectivity = OV_TIMER_INVALID;

    if (!perform_connectivity_check(stream)) {
        goto error;
    }

    return true;
error:
    /* No check is sent any more: the session never completes. It fails as
     * any other one, it was kept until its timeout and nobody was told. */
    ov_ice_session_i_fail(session);
    return false;
}

/*----------------------------------------------------------------------------*/

/* A peer reflexive pair is formed with a request of an address which was no
 * candidate, whose source may be spoofed. Never answered, its check is sent
 * once more only (the first one may be lost), not until the pair fails with
 * its many checks: whoever spoofed the sources made each address it named
 * get all of them. A request of the peer at the pair triggers a check of it
 * again. */
#define PRFLX_UNANSWERED_CHECKS_MAX 2

static bool is_unanswered_prflx(const ov_ice_pair *pair) {

    return pair->remote && (OV_ICE_PEER_REFLEXIVE == pair->remote->type) &&
           (0 == pair->success_count);
}

/*----------------------------------------------------------------------------*/

/* A check of a pair which succeeded before may be lost, too: the successes
 * needed to be nominated were never reached, or the nomination never
 * answered, and the session ended with its timeout */
static bool wants_check_again(const ov_ice_pair *pair, uint64_t now) {

    switch (pair->state) {

    case OV_ICE_PAIR_PROGRESS:
        // its last checks could not be sent
        return (0 == pair->send.not_before_usec) ||
               (now >= pair->send.not_before_usec) ||
               (now < pair->last_check_usec);

    case OV_ICE_PAIR_SUCCESS:
        return (0 != pair->progress_count) &&
               (now - pair->last_check_usec >= RETRANSMIT_USECS);

    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

/* The next check, of stream (the config is some 17 KB: it is on the stack here
 * only) */
static bool schedule_connectivity_check(ov_ice_session *session,
                                        ov_ice_stream *stream) {

    if (OV_TIMER_INVALID != session->timer.connectivity)
        return true;

    ov_event_loop *loop = ov_ice_get_event_loop(session->ice);
    if (!loop)
        return false;

    const ov_ice_config *config = ov_ice_config_of(session->ice);

    session->timer.connectivity =
        loop->timer.set(loop, config->limits.stun.connectivity_pace_usecs,
                        stream, connectivity_check_send_next);

    return (OV_TIMER_INVALID != session->timer.connectivity);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_i_checks_schedule(ov_ice_session *session) {

    if (!session || (OV_ICE_RUNNING != session->state))
        return false;

    if (!session->streams)
        return true;

    return schedule_connectivity_check(session, session->streams);
}

/*----------------------------------------------------------------------------*/

/* The pair to check next: one of the triggered, one which waits, or the one
 * whose check is the oldest (it was always the first one in progress, the others
 * were not checked again until it failed) */
static bool next_pair(ov_ice_stream *stream, ov_ice_pair **out) {

    ov_ice_pair *pair = ov_list_queue_pop(stream->trigger);
    *out = pair;

    if (pair) {
        OV_ASSERT(ov_ice_pair_cast(pair));
        return NULL != ov_ice_pair_cast(pair);
    }

    ov_ice_pair *again = NULL;
    uint64_t now = ov_time_get_current_time_usecs();

    for (pair = stream->pairs; pair; pair = ov_node_next(pair)) {

        if (pair->state == OV_ICE_PAIR_WAITING)
            break;

        if (wants_check_again(pair, now) &&
            (!again || (pair->last_check_usec < again->last_check_usec)))
            again = pair;
    }

    *out = pair ? pair : again;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Send one check, of the first pair possible from stream on.
 *
 * Called itself for each pair which could not be checked: with many of them
 * (no route to any candidate of the peer) the stack was used up. Each round
 * ends with the next stream or with one pair failed, so there is an end. */
static bool perform_connectivity_check(ov_ice_stream *stream) {

    OV_ASSERT(stream);

    if (!stream || !stream->session)
        return false;

    ov_ice_session *session = stream->session;

    if (!ov_ice_get_event_loop(session->ice))
        return false;

    while (stream) {

        ov_ice_pair *pair = NULL;

        if ((OV_ICE_RUNNING != stream->state) || !stream->pairs) {

            stream = ov_node_next(stream);
            continue;
        }

        if (!next_pair(stream, &pair))
            return false;

        if (!pair) {

            stream = ov_node_next(stream);
            continue;
        }

        if (((OV_ICE_PAIR_SUCCESS == pair->state) ||
             (OV_ICE_PAIR_PROGRESS == pair->state)) &&
            (pair->progress_count > 100)) {

            pair->state = OV_ICE_PAIR_FAILED;
            stream = session->streams;
            continue;
        }

        /* We nominated the pair, and it does not answer any more: another
         * valid one is nominated, or this one once it answers again. It
         * blocked all others until the timeout of the session. */
        if (session->controlling && pair->nominated &&
            (pair != stream->selected) &&
            (pair->progress_count >= NOMINATION_CHECKS_MAX)) {

            pair->nominated = false;
            pair->success_count = 0;
            ov_ice_stream_update(stream);
        }

        if ((OV_ICE_PAIR_PROGRESS == pair->state) &&
            is_unanswered_prflx(pair) &&
            (pair->progress_count >= PRFLX_UNANSWERED_CHECKS_MAX)) {

            pair->state = OV_ICE_PAIR_FAILED;
            stream = session->streams;
            continue;
        }

        if (!ov_ice_pair_send_stun_binding_request(pair)) {

            // the next pair of the stream
            pair->state = OV_ICE_PAIR_FAILED;
            continue;
        }

        /* The next check is one of the next stream: with checks of the first
         * one in progress the others were not checked at all */
        ov_ice_stream *next = ov_node_next(stream);
        if (!next)
            next = session->streams;

        return schedule_connectivity_check(session, next);
    }

    /* No stream in RUNNING state with a pair to check: later on again */

    if (!schedule_connectivity_check(session, session->streams))
        return false;

    session_unfreeze(session);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_checklists_run(ov_ice_session *session) {

    if (!session)
        goto error;

    /*
     *  We will start running the checklists,
     *  if the session state is NOT completted,
     *  and NOT in error.
     */

    switch (session->state) {

    case OV_ICE_INIT:
    case OV_ICE_RUNNING:
    case OV_ICE_FAILED:
        break;

    case OV_ICE_ERROR:
        goto error;
        break;

    case OV_ICE_COMPLETED:
        return true;
    }

    if (OV_TIMER_INVALID == session->timer.connectivity) {

        if (!session->streams)
            return true;

        session_unfreeze(session);

        if (!perform_connectivity_check(session->streams))
            goto error;

        session->state = OV_ICE_RUNNING;
    }

    return true;
error:
    ov_ice_session_i_fail(session);
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_ice_session_state_change(ov_ice_session *session) {

    if (!session)
        goto error;

    ov_ice_stream *stream = session->streams;

    bool completed = true;
    bool failed = false;

    while (stream) {

        switch (stream->state) {

        case OV_ICE_RUNNING:
            completed = false;
            break;

        case OV_ICE_FAILED:
            failed = true;
            break;

        default:
            break;
        }

        stream = ov_node_next(stream);
    }

    ov_event_loop *loop = ov_ice_get_event_loop(session->ice);

    if (failed) {

        if (loop && (OV_TIMER_INVALID != session->timer.connectivity)) {

            loop->timer.unset(loop, session->timer.connectivity, NULL);

            session->timer.connectivity = OV_TIMER_INVALID;
        }

        session->state = OV_ICE_FAILED;

    } else if (completed) {

        if (loop && (OV_TIMER_INVALID != session->timer.connectivity)) {

            loop->timer.unset(loop, session->timer.connectivity, NULL);

            session->timer.connectivity = OV_TIMER_INVALID;
        }

        session->state = OV_ICE_COMPLETED;

        ov_ice_session_state_callback(session->ice, session->uuid,
                                      session->state);
    }

error:
    return;
}