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
        @file           ov_turn_permission.h
        @author         Markus Töpfer

        @date           2022-01-30

        ov_turn_permission is a list of permissions enabled at some connection.

        ------------------------------------------------------------------------
*/
#ifndef ov_turn_permission_h
#define ov_turn_permission_h

#include <inttypes.h>

#include <ov_base/ov_node.h>
#include <ov_net/ov_socket.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * TURN peer permission entry tracking a permitted peer host and expiration.
 *
 * Allocated by the library only: members are appended in later versions,
 * sizeof is no contract.
 */
typedef struct ov_turn_permission {

    ov_node node;           /**< Intrusive list node for linking permissions. */
    uint64_t updated;       /**< Timestamp in microseconds when the permission was last refreshed. */
    uint64_t lifetime_usec; /**< Permission lifetime duration in microseconds. */

    char host[OV_HOST_NAME_MAX]; /**< Permitted peer IP address or host string. */

} ov_turn_permission;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Allocate and initialize a new TURN permission for host with lifetime expire_usec. */
ov_turn_permission *ov_turn_permission_create(const char *host,
                                              uint64_t expire_usec);

/*----------------------------------------------------------------------------*/

/** Free an ov_turn_permission instance. */
ov_turn_permission *ov_turn_permission_free(ov_turn_permission *self);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_turn_permission_h */
