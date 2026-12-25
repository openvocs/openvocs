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
        @file           ov_ice_base.h
        @author         Markus Töpfer

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_base_h
#define ov_ice_base_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** ICE base transport address (local socket) associated with a stream. */
typedef struct ov_ice_base ov_ice_base;

#include "ov_ice_candidate.h"
#include "ov_ice_stream.h"

#include <ov_base/ov_id.h>
#include <ov_base/ov_node.h>
#include <ov_net/ov_socket.h>

/**
 * ICE base transport socket and associated gathered candidates.
 *
 * Allocated by the library only: members are appended in later versions,
 * sizeof is no contract.
 */
struct ov_ice_base {

    ov_node node; /**< Intrusive list node for linking bases in a stream. */
    ov_id uuid;   /**< Unique identifier of this base. */

    ov_ice_stream *stream; /**< Owning ICE stream. */

    int socket; /**< Bound local UDP socket file descriptor. */

    struct {

        ov_socket_data data; /**< Local bound socket address information. */

    } local; /**< Local socket endpoint data. */

    ov_list *candidates; /**< List of local candidates gathered through this base. */

    /** Set while a packet is processed which arrived within a Data
     * indication of the TURN server of this (relayed) candidate: whatever
     * is answered goes the same way. */
    ov_ice_candidate *relay;

    uint64_t stun_unauth_refill_usec; /**< Last unauth STUN token refill (usec). */
    uint32_t stun_unauth_tokens;      /**< Remaining unauth STUN response tokens. */

    struct {

        uint64_t logged_usec; /**< Time of the last log message. */
        uint64_t count;       /**< Packets since. */

    } foreign; /**< DTLS packets of addresses which are no candidates. */
};

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new ICE base for the given stream and local socket. */
ov_ice_base *ov_ice_base_create(ov_ice_stream *stream, int socket);
/** Cast a generic pointer to ov_ice_base after verifying magic bytes. */
ov_ice_base *ov_ice_base_cast(const void *data);
/** Free an ov_ice_base instance and close its socket. */
void *ov_ice_base_free(void *self);

/** Send a STUN Binding request from base to gather a server-reflexive candidate. */
bool ov_ice_base_send_stun_binding_request(ov_ice_base *base,
                                           ov_ice_candidate *candidate);
/** Send a TURN Allocate request from base to gather a relayed candidate. */
bool ov_ice_base_send_turn_allocate_request(ov_ice_base *base,
                                            ov_ice_candidate *candidate);

/**
 *  Take realm and nonce of a challenge (401, 438) of a TURN server and
 *  derive the key of the long term credential for `candidate`.
 */
bool ov_ice_base_turn_challenge(ov_ice_candidate *candidate,
                                const uint8_t *buffer, size_t length,
                                uint8_t *attr[], size_t attr_size);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_base_h */
