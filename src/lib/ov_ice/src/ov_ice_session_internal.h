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
#ifndef ov_ice_session_internal_h
#define ov_ice_session_internal_h

#include "../include/ov_ice_session.h"
#include <ov_base/ov_random.h>
#include <ov_base/ov_time.h>
#include <ov_sdp/ov_sdp_attribute.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

bool ov_ice_session_i_change_tie_breaker(ov_ice_session *session, uint64_t min,
                                         uint64_t max);
bool ov_ice_session_restart(ov_ice_session *session);

/* The session failed: no more checks, the user is told, and the session is
 * dropped out of the loop. Once only, a second call does nothing. */
void ov_ice_session_i_fail(ov_ice_session *session);

/* The first check of the session is sent out of the loop: by an agent which
 * has the credentials and candidates of its peer, without waiting for a
 * check of the peer. Nothing is reported before the user knows the session.
 * Nothing is done if the checks run already. */
bool ov_ice_session_i_checks_schedule(ov_ice_session *session);

/* Set the timers of the session (and of its pairs) which are not set, but
 * should be: the start of trickling and nomination, the consent checks and
 * keepalives of the pairs selected, the TURN permissions. Nothing else is
 * done, no check is sent.
 * @returns false if one could not be set */
bool ov_ice_session_i_timers_ensure(ov_ice_session *session);

/* ... the ones of a pair */
bool ov_ice_pair_i_timers_ensure(ov_ice_pair *pair);

/* The peer answered a check of the pair: its consent is fresh (RFC 7675) */
void ov_ice_pair_i_consent_granted(ov_ice_pair *pair);

// true if a local candidate of the stream has the gathering state
bool ov_ice_session_i_has_gathering(const ov_ice_stream *stream,
                                    ov_ice_candidate_gathering gathering);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_session_internal_h */
