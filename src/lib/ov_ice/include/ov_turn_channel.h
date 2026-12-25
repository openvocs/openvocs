/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_turn_channel.h
        @author         Markus Töpfer

        @date           2022-01-31

        ov_turn_channel is a list of channels enabled within some connection.

        ------------------------------------------------------------------------
*/
#ifndef ov_turn_channel_h
#define ov_turn_channel_h

#include <inttypes.h>
#include <ov_base/ov_node.h>
#include <ov_net/ov_socket.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
 * TURN channel binding entry mapping a channel number to a remote peer address.
 *
 * Allocated by the library only: members are appended in later versions,
 * sizeof is no contract.
 */
typedef struct ov_turn_channel {

    ov_node node;          /**< Intrusive list node for linking bound channels. */
    uint16_t number;       /**< Bound TURN channel number (0x4000-0x7FFF). */
    ov_socket_data remote; /**< Remote peer socket address associated with the channel. */

} ov_turn_channel;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Allocate and initialize a new ov_turn_channel binding number to remote. */
ov_turn_channel *ov_turn_channel_create(uint16_t number, ov_socket_data remote);

/*----------------------------------------------------------------------------*/

/** Free an ov_turn_channel instance. */
ov_turn_channel *ov_turn_channel_free(ov_turn_channel *self);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_turn_channel_h */
