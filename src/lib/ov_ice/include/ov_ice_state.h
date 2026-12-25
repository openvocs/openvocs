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
        @file           ov_ice_state.h
        @author         Markus Töpfer

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_state_h
#define ov_ice_state_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** State of an ICE session, stream, or sub-layer (STUN, DTLS, SRTP). */
typedef enum {

    OV_ICE_ERROR = -1,    /**< Error state. */
    OV_ICE_INIT = 0,      /**< Initialized, not yet started. */
    OV_ICE_RUNNING = 1,   /**< Actively performing checks or handshakes. */
    OV_ICE_COMPLETED = 2, /**< Completed successfully. */
    OV_ICE_FAILED = 3     /**< Failed to establish connectivity. */

} ov_ice_state;

/*----------------------------------------------------------------------------*/

/** Connectivity check state of an ICE candidate pair (RFC 8445). */
typedef enum {

    OV_ICE_PAIR_FROZEN = 0,   /**< Pair is frozen awaiting unfreeze. */
    OV_ICE_PAIR_WAITING = 1,  /**< Pair is waiting to be checked. */
    OV_ICE_PAIR_PROGRESS = 2, /**< Connectivity check is in progress. */
    OV_ICE_PAIR_SUCCESS = 4,  /**< Connectivity check succeeded. */
    OV_ICE_PAIR_FAILED = 8    /**< Connectivity check failed. */

} ov_ice_pair_state;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Convert an ov_ice_state value to its string representation. */
const char *ov_ice_state_to_string(ov_ice_state state);
/** Parse an ov_ice_state value from a string. */
ov_ice_state ov_ice_state_from_string(const char *state);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_state_h */
