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
        @file           ov_ice_session.h
        @author         Markus Töpfer

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_session_h
#define ov_ice_session_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Forward declaration of an ICE session. */
typedef struct ov_ice_session ov_ice_session;

#include "ov_ice.h"
#include "ov_ice_candidate.h"
#include "ov_ice_state.h"
#include "ov_ice_stream.h"

#include <ov_base/ov_id.h>
#include <ov_base/ov_node.h>

#include <srtp2/srtp.h>

/**
 * ICE session managing streams, role, timers, and SRTP session state.
 *
 * Allocated by the library only: members are appended in later versions,
 * sizeof is no contract. Internal fields reference distribution libsrtp2
 * handles; external modules MUST use the opaque ov_ice API rather than
 * accessing struct members directly.
 */
struct ov_ice_session {

    ov_node node; /**< Intrusive list node for linking sessions in ov_ice. */
    ov_id uuid;   /**< Unique session identifier. */

    ov_ice_state state;     /**< Current overall ICE session state. */
    bool controlling;       /**< True if acting in the ICE controlling role. */
    bool nominate_started;  /**< True once nomination has started. */
    bool trickling_started; /**< True once local candidate trickling has started. */

    /** True when scheduled to be dropped out of the loop (see ov_ice_session_drop_later). */
    bool drop_pending;

    uint64_t tiebreaker; /**< 64-bit ICE role-conflict tie-breaker value. */

    ov_ice *ice; /**< Owning ov_ice engine instance. */

    struct {

        srtp_t session; /**< libsrtp2 session context shared by streams. */

    } srtp; /**< SRTP session state. */

    struct {

        uint32_t session_timeout;  /**< Timer ID for overall session timeout. */
        uint32_t nominate_timeout; /**< Timer ID for nomination timeout. */
        uint32_t trickling;        /**< Timer ID for trickling gathered candidates. */
        uint32_t connectivity;     /**< Timer ID for connectivity check pacing. */
        uint32_t cleanup;          /**< Timer ID for deferred cleanup tasks. */

        /** of ov_ice_session_drop_later, of its own: a session which
         * completes unsets session_timeout, the drop stays */
        uint32_t drop;

    } timer; /**< Event loop timer IDs owned by this session. */

    ov_ice_stream *streams; /**< Linked list of ICE media streams in this session. */
};

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new ICE session as the SDP offerer and populate ICE SDP attributes. */
ov_ice_session *ov_ice_session_create_offer(ov_ice *ice, ov_sdp_session *sdp);
/** Create a new ICE session as the SDP answerer and populate ICE SDP attributes. */
ov_ice_session *ov_ice_session_create_answer(ov_ice *ice, ov_sdp_session *sdp);
/** Cast a generic pointer to ov_ice_session after verifying magic bytes. */
ov_ice_session *ov_ice_session_cast(const void *data);
/** Free an ov_ice_session and all its streams and timers. */
void *ov_ice_session_free(void *self);

/**
 *  Drop the session with the next run of the loop instead of right now:
 *  for whatever is called while the session is worked on.
 */
bool ov_ice_session_drop_later(ov_ice_session *session);

/** Process an incoming SDP answer for an offer session. */
bool ov_ice_session_process_answer_in(ov_ice_session *self,
                                      const ov_sdp_session *sdp);

/** Add a remote candidate to the stream identified by stream_id. */
bool ov_ice_session_candidate(ov_ice_session *session, int stream_id,
                              const ov_ice_candidate *candidate);
/** Mark remote candidate gathering complete for the stream identified by stream_id. */
bool ov_ice_session_end_of_candidates(ov_ice_session *session, int stream_id);

/** Return the local SSRC for the stream identified by stream_id. */
uint32_t ov_ice_session_get_stream_ssrc(ov_ice_session *session, int stream_id);
/** Encrypt and send media data over the stream identified by stream_id. */
ssize_t ov_ice_session_stream_send(ov_ice_session *session, int stream_id,
                                   const uint8_t *buffer, size_t size);

/** Assign a foundation string to a local candidate across the session. */
bool ov_ice_session_set_foundation(ov_ice_session *session,
                                   ov_ice_candidate *candidate);
/** Set the initial frozen/waiting state of pair based on its foundation. */
bool ov_ice_session_set_state_on_foundation(ov_ice_session *self,
                                            ov_ice_pair *pair);
/** Unfreeze candidate pairs matching foundation across streams in the session. */
bool ov_ice_session_unfreeze_foundation(ov_ice_session *session,
                                        const uint8_t *foundation);

/** Update session state, checklists, and nomination progress. */
bool ov_ice_session_update(ov_ice_session *session);

/** Switch the ICE controlling/controlled role on a role conflict using tiebreaker. */
bool ov_ice_session_change_role(ov_ice_session *session, uint64_t tiebreaker);

/** Start or run connectivity check checklists for all streams in the session. */
bool ov_ice_session_checklists_run(ov_ice_session *session);

/** Log all candidate pairs of the session for debugging. */
void ov_ice_session_dump_pairs(ov_ice_session *session);

/** Evaluate and emit a session state change if the aggregate stream state changed. */
void ov_ice_session_state_change(ov_ice_session *session);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_session_h */
