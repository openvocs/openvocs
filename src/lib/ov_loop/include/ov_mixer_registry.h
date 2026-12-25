/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mixer_registry.h
        @author         Töpfer, Markus

        @date           2026-01-14


        ------------------------------------------------------------------------
*/
#ifndef ov_mixer_registry_h
#define ov_mixer_registry_h

#include <inttypes.h>
#include <ov_net/ov_socket.h>
#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque mixer registry handle tracking available and assigned audio mixers.
 *
 * Thread-safe. Each function waits for the lock of the registry (a warning is
 * logged per limits.threadlock_timeout_usec it waits). If the lock cannot be
 * taken at all (an error of the lock, e.g. a call while the same thread holds
 * it), a warning is logged and the function returns as without mixer: an
 * empty user (acquire_user, get_user), socket 0 (get_socket), false
 * (register, unregister, release_user) or zero counts. A caller cannot tell
 * that from a registry without (free) mixer. */
typedef struct ov_mixer_registry ov_mixer_registry;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_mixer_registry instance. */
typedef struct ov_mixer_registry_config {

    struct {

        uint64_t threadlock_timeout_usec; /**< Thread lock acquisition timeout in microseconds. */

    } limits; /**< Concurrency limits for the registry. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_mixer_registry_config;

/*----------------------------------------------------------------------------*/

/** Metadata describing a registered mixer and its assigned user. */
typedef struct ov_mixer_data {

    int socket;                  /**< Control socket descriptor of the mixer. */
    ov_socket_data remote;       /**< Remote socket address of the mixer. */
    char user[OV_HOST_NAME_MAX]; /**< UUID or name of the user currently assigned to this mixer. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_mixer_data;

/*----------------------------------------------------------------------------*/

/** Summary counts of total and in-use mixers in the registry. */
typedef struct ov_mixer_registry_count {

    size_t mixers; /**< Total number of registered mixers. */
    size_t used;   /**< Number of mixers currently assigned to users. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_mixer_registry_count;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new mixer registry with the given configuration. */
ov_mixer_registry *ov_mixer_registry_create(ov_mixer_registry_config config);
/**
 * Free a mixer registry.
 *
 * The caller stops all users of the registry (threads which may call any
 * other function of it) before: the lock taken here protects against a call
 * running at the same time, not against one after the free.
 *
 * @returns NULL if freed (or self was NULL); self, still allocated and in
 * use, if it is no mixer registry or its lock could not be taken (the
 * registry is not freed then, a warning is logged).
 */
ov_mixer_registry *ov_mixer_registry_free(ov_mixer_registry *self);

/*----------------------------------------------------------------------------*/

/** Register a mixer control socket and its remote address in the registry. */
bool ov_mixer_registry_register_mixer(ov_mixer_registry *self, int socket,
                                      const ov_socket_data *remote);

/*----------------------------------------------------------------------------*/

/** Remove the mixer identified by socket from the registry. */
bool ov_mixer_registry_unregister_mixer(ov_mixer_registry *self, int socket);

/*----------------------------------------------------------------------------*/

/** Assign an available mixer to user uuid and return its metadata. The user of
 * it is empty if there is none, or on error: check user, not socket. */
ov_mixer_data ov_mixer_registry_acquire_user(ov_mixer_registry *self,
                                             const char *uuid);

/*----------------------------------------------------------------------------*/

/** Look up the mixer metadata currently assigned to user uuid. The user of it is
 * empty if there is none. */
ov_mixer_data ov_mixer_registry_get_user(ov_mixer_registry *self,
                                         const char *uuid);

/*----------------------------------------------------------------------------*/

/** Look up the mixer metadata registered for socket. Its socket is another one
 * (0) if there is none. */
ov_mixer_data ov_mixer_registry_get_socket(ov_mixer_registry *self, int socket);

/*----------------------------------------------------------------------------*/

/** Release the mixer currently assigned to user uuid back to the free pool. */
bool ov_mixer_registry_release_user(ov_mixer_registry *self, const char *uuid);

/*----------------------------------------------------------------------------*/

/** Return counts of total and currently assigned mixers in the registry. */
ov_mixer_registry_count ov_mixer_registry_count_mixers(ov_mixer_registry *self);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mixer_registry_h */
