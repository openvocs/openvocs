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
        @file           ov_vocs_db_persistance.h
        @author         Markus Töpfer

        @date           2022-07-26


        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_db_persistance_h
#define ov_vocs_db_persistance_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Filename of the JSON configuration file inside each persisted domain/project directory. */
#define OV_VOCS_DB_PERSISTANCE_CONFIG_FILE "config.json"

#include <ov_net/ov_event_loop.h>
#include <ov_base/ov_result.h>
#include <ov_ldap/ov_ldap.h>

/*----------------------------------------------------------------------------*/

/** Opaque handle for VOCS DB disk persistence and snapshot management. */
typedef struct ov_vocs_db_persistance ov_vocs_db_persistance;

#include "ov_vocs_db.h"

#include <stdint.h>

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_vocs_db_persistance instance. */
typedef struct ov_vocs_db_persistance_config {

    ov_event_loop *loop; /**< Event loop driving snapshot timers and LDAP import completion */
    ov_vocs_db *db;      /**< Target VOCS database instance to load and save */

    /** Root directory path storing auth/ and state.json, empty:
     * /var/lib/openvocs/db */
    char path[PATH_MAX];

    /** Timeout and periodic snapshot interval settings. */
    struct {

        uint64_t thread_lock_usec;  /**< Thread lock acquisition timeout in microseconds */
        uint64_t ldap_request_usec; /**< LDAP import request timeout in microseconds */

        uint64_t state_snapshot_seconds; /**< Interval in seconds between automatic state.json snapshots */
        uint64_t auth_snapshot_seconds;  /**< Interval in seconds between automatic auth tree snapshots */

    } timeout; /**< Timeout and periodic snapshot interval settings */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vocs_db_persistance_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new ov_vocs_db_persistance instance. */
ov_vocs_db_persistance *
ov_vocs_db_persistance_create(ov_vocs_db_persistance_config config);

/** Free an ov_vocs_db_persistance instance. */
ov_vocs_db_persistance *
ov_vocs_db_persistance_free(ov_vocs_db_persistance *self);

/** Cast a generic pointer to ov_vocs_db_persistance if its magic bytes match, else NULL. */
ov_vocs_db_persistance *ov_vocs_db_persistance_cast(const void *self);

/** Result of ov_vocs_db_persistance_load */
typedef enum ov_vocs_db_load_result {

    OV_VOCS_DB_LOAD_FAILED = 0, /**< There is a DB which cannot be loaded (or not be told): do not run without it */
    OV_VOCS_DB_LOAD_OK = 1,     /**< The DB was loaded */
    OV_VOCS_DB_LOAD_EMPTY = 2,  /**< Nothing was saved yet (first start): the DB of the instance is unchanged */
    OV_VOCS_DB_LOAD_NO_STATE = 3 /**< auth was loaded, the state cannot: do not run without it if it holds the authenticators of the users (MFA) */

} ov_vocs_db_load_result;

/**
    Load config.path/auth and config.path/state.json into the DB.

    Directories of auth (and of its domains) which are links, or start
    with '.', are ignored, as are files. Each domain directory and each
    project directory must contain a config.json with an id. If anything
    fails, nothing is injected and OV_VOCS_DB_LOAD_FAILED is returned.

    If auth exists but cannot be loaded, or the DB refuses its data, saving
    is refused (ov_vocs_db_persistance_save and the snapshots return false)
    until a load succeeds: a save would replace the data on disk with
    whatever the DB contains. The same if config.path cannot be read or is
    used by another process, or if auth is missing, but there is something
    else of a DB: a state.json, or the former auth of an interrupted save
    (auth.old.*, to be restored by hand).

    If there is nothing of a DB at config.path (or no config.path),
    OV_VOCS_DB_LOAD_EMPTY is returned and saving is not refused.

    A missing state.json is no error. If there is an invalid one, the auth
    data is injected and OV_VOCS_DB_LOAD_NO_STATE is returned. The state is
    not saved then until a load succeeds, the file is kept as it is.

    Must be called by the thread of the event loop (the DB is not locked).

    @returns OV_VOCS_DB_LOAD_FAILED is 0, as a condition the others are true:
    check for OV_VOCS_DB_LOAD_NO_STATE as well
*/
ov_vocs_db_load_result
ov_vocs_db_persistance_load(ov_vocs_db_persistance *self);

/**
    Save the DB to config.path.

    The auth tree is written to a new directory next to auth, files with
    mode 0600, directories with mode 0700, synced, and swapped with auth
    afterwards. On any error the existing auth is left as it was.

    A domain or project whose id is not usable as name of a directory
    (empty, starting with '.', containing '/', '\\' or control
    characters, longer than 255 octets) fails the whole save.

    state.json is written to a temporary file which replaces state.json.
    A DB without state saves no state and keeps an existing state.json.

    Thread safe, but waits for the disk: use ov_vocs_db_persistance_save_later
    within an event loop.
*/
bool ov_vocs_db_persistance_save(ov_vocs_db_persistance *self);

/**
    Save the DB as ov_vocs_db_persistance_save does, if it was changed, but by
    a thread: whether it was saved is logged only. Done at the latest by
    ov_vocs_db_persistance_free.

    @returns false if there is no thread to do it
*/
bool ov_vocs_db_persistance_save_later(ov_vocs_db_persistance *self);

/**
    Save the state (state.json, e.g. the user data with WebAuthn
    credentials and their signature counters) now, not with the next
    snapshot: a restart within the snapshot interval lost it (a counter
    rolled back accepts a cloned authenticator again).

    Thread safe. Not to be called while holding the lock of the DB.
*/
bool ov_vocs_db_persistance_save_state(ov_vocs_db_persistance *self);

/**
    Config from JSON (the object itself or its member "db").

    Timeouts which are no numbers, negative or too large are logged and
    left 0 (the default). A path which does not fit into config.path is
    logged and returned without terminating zero, which
    ov_vocs_db_persistance_create refuses.
*/
ov_vocs_db_persistance_config
ov_vocs_db_persistance_config_from_value(const ov_value *val);

/*
 *      ------------------------------------------------------------------------
 *
 *      LDAP IMPORT
 *
 *      A thread does the LDAP I/O (connect with TLS as ov_ldap_connect does,
 *      simple bind as user, which requires a password, search). The result
 *      is applied to the domain of the DB by the thread of the event loop,
 *      saved by the thread again, and the event loop calls the callback with
 *      uuid.
 *
 *      Users and roles imported are marked with "ldap" : true. Users and
 *      roles marked so which are no longer in LDAP are removed from the
 *      domain, unmarked (local) ones are never removed. A local role with
 *      the id of an LDAP group gets its members added. The domain must
 *      exist in the DB. No entry found in LDAP is an error (not "remove
 *      all").
 *
 *      If callback is set, uuid is required. The callback is called once
 *      for each request: with the result, or with OV_ERROR_TIMEOUT if no
 *      result arrives within 2 * timeout.ldap_request_usec + 30 seconds
 *      (the import may still be applied after that, its result is told to
 *      nobody). It is dropped without call if the instance is freed before.
 *
 *      The uuid is not a key of the request, it is only given back: a uuid
 *      used for a request still pending (or timed out) is accepted, and each
 *      of these requests calls its callback with the same uuid. A caller
 *      which keys its own state by uuid gets several callbacks for one key
 *      then; it has to use a uuid of its own for each request, or count
 *      them.
 *
 *      ------------------------------------------------------------------------
 */

/**
    Import the users of base at host, with StartTLS (no TLS settings are
    given here, ov_vocs_db_persistance_ldap_import allows all of them).
*/
bool ov_vocs_db_persistance_ldap_user_import(
    ov_vocs_db_persistance *self, const char *host, const char *base,
    const char *user, const char *pass, const char *domain, const char *uuid,
    void *userdata,
    void (*callback)(void *userdata, const char *uuid, ov_result result));

/**
    Import the users of config.user_dn_tree, and if config.roles the roles
    of config.role_dn_tree (filter config.filter, if set), into the domain
    config.domain.
*/
bool ov_vocs_db_persistance_ldap_import(
    ov_vocs_db_persistance *self, ov_ldap_config config, const char *uuid,
    void *userdata,
    void (*callback)(void *userdata, const char *uuid, ov_result result));


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_db_persistance_h */
