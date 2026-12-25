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
        @file           ov_ice_server.h
        @author         Markus Töpfer

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_server_h
#define ov_ice_server_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Forward declaration of a STUN/TURN server descriptor. */
typedef struct ov_ice_server ov_ice_server;

#include <ov_net/ov_event_loop.h>
#include <ov_base/ov_node.h>
#include <ov_net/ov_socket.h>

#include "ov_ice_definitions.h"

/*----------------------------------------------------------------------------*/

/** Protocol type of an ICE server (STUN or TURN). */
typedef enum {

    OV_ICE_STUN_SERVER = 0, /**< STUN server for server-reflexive gathering. */
    OV_ICE_TURN_SERVER = 1  /**< TURN server for relayed candidate allocation. */

} ov_ice_server_type;

/*----------------------------------------------------------------------------*/

/** Configuration and runtime state of a STUN or TURN server. */
struct ov_ice_server {

    ov_node node;            /**< Intrusive list node for linking servers. */
    ov_ice_server_type type; /**< Server type (STUN or TURN). */
    ov_event_loop *loop;     /**< Event loop associated with server timers. */

    ov_socket_configuration socket; /**< Server address, port, and transport configuration. */

    struct {

        char user[OV_ICE_STUN_USER_MAX]; /**< Authentication username. */
        char pass[OV_ICE_STUN_PASS_MAX]; /**< Authentication password. */

    } auth; /**< TURN/STUN authentication credentials. */

    struct {

        uint64_t keepalive_time_usecs; /**< Keepalive interval in microseconds. */

    } limits; /**< Server timing limits. */

    struct {

        uint32_t keepalive; /**< Event loop timer ID for server keepalives. */

    } timer; /**< Event loop timer IDs. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
};

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Allocate and initialize a new ov_ice_server bound to loop. */
ov_ice_server *ov_ice_server_create(ov_event_loop *loop);
/** Cast a generic pointer to ov_ice_server after verifying magic bytes. */
ov_ice_server *ov_ice_server_cast(const void *data);
/** Free an ov_ice_server instance. */
void *ov_ice_server_free(void *self);

/*----------------------------------------------------------------------------*/

/** Serialize an ov_ice_server configuration to an ov_value object. */
ov_value *ov_ice_server_config_to_value(const ov_ice_server *config);

/*----------------------------------------------------------------------------*/

/** Parse an ov_ice_server configuration from an ov_value object. */
ov_ice_server ov_ice_server_config_from_value(ov_value *value);

/*----------------------------------------------------------------------------*/

/** Parse an ov_ice_server_type from a string ("stun" or "turn"). */
ov_ice_server_type ov_ice_server_type_from_string(const char *string);

/*----------------------------------------------------------------------------*/

/** Convert an ov_ice_server_type to its string representation. */
const char *ov_ice_server_type_to_string(ov_ice_server_type type);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_server_h */
