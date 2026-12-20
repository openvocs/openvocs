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

/** Opaque mixer registry handle tracking available and assigned audio mixers. */
typedef struct ov_mixer_registry ov_mixer_registry;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_mixer_registry instance. */
typedef struct ov_mixer_registry_config {

    struct {

        uint64_t threadlock_timeout_usec; /**< Thread lock acquisition timeout in microseconds. */

    } limits; /**< Concurrency limits for the registry. */

} ov_mixer_registry_config;

/*----------------------------------------------------------------------------*/

/** Metadata describing a registered mixer and its assigned user. */
typedef struct ov_mixer_data {

    int socket;                  /**< Control socket descriptor of the mixer. */
    ov_socket_data remote;       /**< Remote socket address of the mixer. */
    char user[OV_HOST_NAME_MAX]; /**< UUID or name of the user currently assigned to this mixer. */

} ov_mixer_data;

/*----------------------------------------------------------------------------*/

/** Summary counts of total and in-use mixers in the registry. */
typedef struct ov_mixer_registry_count {

    size_t mixers; /**< Total number of registered mixers. */
    size_t used;   /**< Number of mixers currently assigned to users. */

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
/** Free a mixer registry and return NULL. */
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

#endif /* ov_mixer_registry_h */
