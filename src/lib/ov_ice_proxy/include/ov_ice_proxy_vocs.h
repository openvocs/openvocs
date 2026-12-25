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
        @file           ov_ice_proxy_vocs.h
        @author         Markus Toepfer

        @date           2024-05-08

        Implementation of a VOCS conform ICE proxy with internal and 
        external connection handling. 

        ------------------------------------------------------------------------
*/
#ifndef ov_ice_proxy_vocs_h
#define ov_ice_proxy_vocs_h

#include "ov_ice_proxy_generic.h"
#include "ov_ice_proxy_vocs_session_data.h"

#include <ov_loop/ov_mc_loop_data.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Opaque VOCS ICE proxy instance managing internal/external media sessions. */
typedef struct ov_ice_proxy_vocs ov_ice_proxy_vocs;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_ice_proxy_vocs instance. */
typedef struct ov_ice_proxy_vocs_config {

    ov_event_loop *loop; /**< Event loop driving proxy sockets and timers. */

    bool multiplexing; /**< If true, use single-port multiplexing proxy instead of dynamic ports. */

    /** Internal network socket configuration. */
    struct {

        /** Internal socket configuration facing VOCS mixers/multicast.
         *  Each session gets a socket of this configuration; whatever RTP
         *  arrives there, from whichever sender, is forwarded to the peer of
         *  the session (the address of the mixer is not known to the proxy).
         *  The host MUST be an address reachable from the internal network
         *  only. */
        ov_socket_configuration internal;

    } socket; /**< Internal network socket configuration. */

    ov_ice_proxy_generic_config proxy; /**< Underlying generic ICE proxy configuration. */

    /** Signaling callbacks invoked by the VOCS ICE proxy. */
    struct {

        void *userdata; /**< Opaque userdata pointer passed to callbacks. */
        /** Invoked to emit a newly gathered local ICE candidate message. */
        bool (*send_candidate)(void *userdata, ov_value *out);
        /** Invoked when local candidate gathering finishes for a session. */
        bool (*send_end_of_candidates)(void *userdata, const char *session_id);
        /** Invoked when an ICE session reaches a terminal or completed state. */
        bool (*session_completed)(void *userdata, const char *uuid,
                                  ov_ice_state state);

    } callback; /**< Signaling callbacks invoked by the VOCS ICE proxy. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_ice_proxy_vocs_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a VOCS ICE proxy instance with the given configuration. */
ov_ice_proxy_vocs *ov_ice_proxy_vocs_create(ov_ice_proxy_vocs_config config);
/** Free a VOCS ICE proxy instance and all active sessions. */
ov_ice_proxy_vocs *ov_ice_proxy_vocs_free(ov_ice_proxy_vocs *self);
/** Safely cast an opaque pointer to ov_ice_proxy_vocs. */
ov_ice_proxy_vocs *ov_ice_proxy_vocs_cast(const void *data);

/*----------------------------------------------------------------------------*/

/** Parse an ov_ice_proxy_vocs_config from an ov_value configuration object. */
ov_ice_proxy_vocs_config
ov_ice_proxy_vocs_config_from_value(const ov_value *input);

/*
 *      ------------------------------------------------------------------------
 *
 *      EXTERNAL FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new VOCS ICE session and return its session metadata and SDP offer. */
ov_ice_proxy_vocs_session_data
ov_ice_proxy_vocs_create_session(ov_ice_proxy_vocs *self);

/*----------------------------------------------------------------------------*/

/** Drop and clean up the VOCS ICE session identified by uuid. */
bool ov_ice_proxy_vocs_drop_session(ov_ice_proxy_vocs *self, const char *uuid);

/*----------------------------------------------------------------------------*/

/**
 * Drops all sessions, e.g. when the manager which created them is gone.
 * They are not reported as completed.
 */
bool ov_ice_proxy_vocs_drop_sessions(ov_ice_proxy_vocs *self);

/*----------------------------------------------------------------------------*/

/** @return the number of sessions of the proxy */
size_t ov_ice_proxy_vocs_count_sessions(const ov_ice_proxy_vocs *self);

/*----------------------------------------------------------------------------*/

/** Apply a remote SDP answer to an existing VOCS ICE session. */
bool ov_ice_proxy_vocs_update_answer(ov_ice_proxy_vocs *self,
                                     const char *session_id,
                                     ov_sdp_session *sdp);

/*----------------------------------------------------------------------------*/

/** Feed a remote trickle ICE candidate into a VOCS session stream. */
bool ov_ice_proxy_vocs_candidate_in(ov_ice_proxy_vocs *self,
                                    const char *session_id, uint32_t stream_id,
                                    const ov_ice_candidate *candidate);

/*----------------------------------------------------------------------------*/

/** Signal end-of-candidates for a VOCS session stream. */
bool ov_ice_proxy_vocs_end_of_candidates_in(ov_ice_proxy_vocs *self,
                                            const char *session_id,
                                            uint32_t stream_id);

/*----------------------------------------------------------------------------*/

/** Enable or disable outbound audio forwarding (talk) from a session to a multicast loop. */
bool ov_ice_proxy_vocs_talk(ov_ice_proxy_vocs *self, const char *session_id,
                            bool on, ov_mc_loop_data data);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_proxy_vocs_h */
