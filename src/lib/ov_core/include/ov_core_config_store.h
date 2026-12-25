/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 Spacecomms GmbH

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
        @file           ov_core_config_store.h
        @author         Markus Töpfer

        @date           2026-11-20


        ------------------------------------------------------------------------
*/
#ifndef ov_core_config_store_h
#define ov_core_config_store_h

#include <ov_net/ov_event_loop.h>

#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Default directory of the store. */
#define OV_CORE_CONFIG_STORE_PATH "/var/lib/openvocs/ov_cc"
/** Name of the file within the directory. */
#define OV_CORE_CONFIG_STORE_FILE "config_store.json"

/*----------------------------------------------------------------------------*/

/** Opaque store instance. */
typedef struct ov_core_config_store ov_core_config_store;

/*----------------------------------------------------------------------------*/

/** Configuration of ov_core_config_store_create. */
typedef struct ov_core_config_store_config {

    ov_event_loop *loop; /**< Event loop of the application. */

    struct {

        uint64_t threadlock_timeout_usec; /**< Time to wait for a lock. */

    } limits; /**< Limits, 0: defaults. */

    char path[PATH_MAX]; /**< Directory of the file, empty: the default. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_core_config_store_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create the store, and read the configs of its file.
 *
 * A file which has no configs in it (damaged) is kept beside it, the store
 * starts empty.
 *
 * @returns NULL on error, also if the file is there but cannot be read (an I/O
 * error, no permission, no memory, a link): it is left as it is. */
ov_core_config_store *ov_core_config_store_create(ov_core_config_store_config config);
/** @returns NULL, or self if self is no store */
ov_core_config_store *ov_core_config_store_free(ov_core_config_store *self);
/** self as ov_core_config_store, NULL if it is none. */
ov_core_config_store *ov_core_config_store_cast(const void *self);

/*
 *      ------------------------------------------------------------------------
 *
 *      CONFIG FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Copy of the config of a daemon, an empty object if there is none. NULL on
 * error only. */
ov_value *ov_core_config_store_get(ov_core_config_store *self, 
    const char *type, const char *name);

/*----------------------------------------------------------------------------*/

/** Set the config of a daemon, and write the file. input is copied. */
bool ov_core_config_store_set(ov_core_config_store *self, 
    const char *type, const char *name, const ov_value *input);

/*----------------------------------------------------------------------------*/

/** Copy of all configs: { "<type>" : { "<name>" : { config } } }, NULL on
 * error. */
ov_value *ov_core_config_store_get_all(ov_core_config_store *self);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_core_config_store_h */
