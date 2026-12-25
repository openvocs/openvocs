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
        @file           ov_ice_definitions.h
        @author         Markus Töpfer

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_definitions_h
#define ov_ice_definitions_h

#include "ov_ice_dtls_config.h"
#include "ov_ice_string.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_ICE_MAGIC_BYTES 0x1ce0           /**< Magic bytes for ov_ice. */
#define OV_ICE_SESSION_MAGIC_BYTES 0x1ce1   /**< Magic bytes for ov_ice_session. */
#define OV_ICE_STREAM_MAGIC_BYTES 0x1ce2    /**< Magic bytes for ov_ice_stream. */
#define OV_ICE_PAIR_MAGIC_BYTES 0x1ce3      /**< Magic bytes for ov_ice_pair. */
#define OV_ICE_CANDIDATE_MAGIC_BYTES 0x1ce4 /**< Magic bytes for ov_ice_candidate. */
#define OV_ICE_BASE_MAGIC_BYTES 0x1ce5      /**< Magic bytes for ov_ice_base. */
#define OV_ICE_SERVER_MAGIC_BYTES 0x1ce6    /**< Magic bytes for ov_ice_server. */

#define OV_ICE_DEFAULT_TRANSACTION_LIFETIME_USECS 30000000 /**< Default transaction lifetime (30 s). */
#define OV_ICE_DEFAULT_CONNECTIVITY_PACE_USECS 50000       /**< Default connectivity check pacing interval (50 ms, RFC default). */
#define OV_ICE_CONNECTIVITY_PACE_MIN_USECS 5000           /**< Least connectivity check pacing interval (5 ms, RFC 8445 14.2), a lower one is raised. */
#define OV_ICE_DEFAULT_SESSION_TIMEOUT_USECS 60000000      /**< Default ICE session timeout (60 s). */
#define OV_ICE_DEFAULT_KEEPALIVE_USECS 15000000            /**< Default STUN keepalive interval (15 s, RFC default). */

#define OV_ICE_KEY_TRANSACTION_LIFETIME_USECS "transaction_usecs" /**< JSON config key for transaction lifetime. */
#define OV_ICE_KEY_STUN_PACE_USECS "pace_usecs"                   /**< JSON config key for connectivity check pacing. */
#define OV_ICE_KEY_SESSION_TIMEOUT_USECS "session_timeout_usecs"  /**< JSON config key for session timeout. */
#define OV_ICE_KEY_KEEPALIVE_USECS "keepalive_usecs"              /**< JSON config key for keepalive interval. */
#define OV_ICE_KEY_DENY_PRIVATE_CANDIDATES "deny_private_candidates" /**< JSON config key to block private/loopback/link-local remote ICE candidates. */
#define OV_ICE_KEY_ALLOW_PLAIN_STUN "allow_plain_stun"               /**< JSON config key to allow unauthenticated non-ICE STUN binding responses. */

/** Global maximum concurrent ICE sessions per ov_ice instance. */
#define OV_ICE_SESSIONS_MAX 4096
/** Maximum peer-reflexive candidate pairs created per stream and second. */
#define OV_ICE_PRFLX_PAIRS_PER_SECOND 8

#define OV_ICE_STUN_USER_MAX 513 /**< Maximum STUN/ICE username buffer length (RFC 5389). */
#define OV_ICE_STUN_PASS_MAX 513 /**< Maximum STUN/ICE password buffer length. */

#define OV_ICE_STUN_USER_MIN 4 /**< Minimum STUN/ICE username length. */
#define OV_ICE_STUN_PASS_MIN 4 /**< Minimum STUN/ICE password length. */

/** Local ice-pwd length: at least 128 bit of randomness (RFC 8445 5.3); 24 ice-chars are 144 bit. */
#define OV_ICE_STUN_PASS_LOCAL 24

/** Maximum remote candidates accepted per stream. */
#define OV_ICE_REMOTE_CANDIDATES_MAX 32
/** Maximum candidate pairs per stream (RFC 8445 6.1.2.5 recommends 100). */
#define OV_ICE_PAIRS_MAX 100

#define OV_ICE_STRING_TURN "turn" /**< String identifier for TURN servers. */
#define OV_ICE_STRING_STUN "stun" /**< String identifier for STUN servers. */

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_definitions_h */
