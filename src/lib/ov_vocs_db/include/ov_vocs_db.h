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
        @file           ov_vocs_db.h
        @author         Markus Töpfer

        @date           2022-07-23

        ov_vocs_db is the central database for vocs authentication and state
        management. It is some RBAC data store for authentication and state data
        used and required within a vocs system.

        Authentication structure is as follows. Users Roles and Loops may be
        clustered in domains and/or projects.

        The database ensures unique:
            1. domain IDs
            2. project IDs
            3. loop IDs
            4. role IDs
            5. user IDs

        Exception: each domain and project has a role "admin" of its own,
        its users are the admins of the domain or project. The role "admin"
        authorizes any admin of some domain or project (see
        ov_vocs_db_authorize), and grants no loop.

        IDs are 1 to 255 octets, without '/', '\\' and control characters,
        not starting with '.'. The "id" of an entity is its key. A role
        "data" is refused (the state of a user keeps its data under "data").

        A change of the structure (create, delete, update) is made as a
        whole or not at all: a change, which would use some ID twice, is
        refused. References to users in roles and to roles in loops, whose
        entities do not exist anymore, are dropped.

        Thread safe: each function locks the DB. What is returned is a copy.
        Use ov_vocs_db_lock for several calls which belong together. Create and
        free are to be called while no other thread uses the DB.

        {
            "domain1":
            {
                "id":"domain1",
                "projects":
                {
                    "project1":
                    {
                        "id":"project1",
                        "loops": { ... },
                        "roles" : { ... },
                        "users" : { ... }
                    }
                }
                "loops": { ... },
                "roles" : { ... },
                "users" : { ... }
            }
        }

        Within the structures any content may be set and persisted. The db
        verifies the overall structure of domains containing projects containing
        Role based Access Control data items.

    },


        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_db_h
#define ov_vocs_db_h

#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <ov_value/ov_value.h>
#include <ov_net/ov_socket.h>
#include <ov_auth/ov_password.h>
#include <ov_sip/ov_sip_permission.h>
#include <ov_ldap/ov_ldap.h>

#include "ov_vocs_json.h"
#include "ov_vocs_permission.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Event key for LDAP update notifications. */
#define OV_VOCS_DB_KEY_LDAP_UPDATE "db_ldap_update"
/** Event name for full database updates. */
#define OV_VOCS_DB_UPDATE_DB "db_update"
/**
    Event name for updating a user password:

        "parameter" : {
            "user"             : "<id of the user>",
            "password"         : "<new password>",
            "current_password" : "<the password of the user logged in>"
        }

    current_password is required if user is the user logged in, and not used
    for the password of somebody else, which is up to an admin of that user.
    The new password has to pass ov_vocs_db_check_password. If it is refused,
    or current_password is missing or wrong, "errors" of the response tells
    so: { "<parameter>" : "<what is wrong>" }. Wrong current passwords are
    throttled as failed logins of the user are.
*/
#define OV_VOCS_DB_UPDATE_PASSWORD "db_update_password"

/** Key of a user: true allows its first authenticator with the password alone
 * (see ov_webauthn). Set only by whoever may set its password. */
#define OV_VOCS_DB_KEY_MFA_ENROL "mfa_enrol"
/** Event name for querying domains administered by a user. */
#define OV_VOCS_DB_ADMIN_DOMAINS "db_get_admin_domains"
/** Event name for querying projects administered by a user. */
#define OV_VOCS_DB_ADMIN_PROJECTS "db_get_admin_projects"
/** Event name for checking whether an entity ID exists. */
#define OV_VOCS_DB_ID_EXISTS "db_check_id_exists"
/** Event name for retrieving an entity. */
#define OV_VOCS_DB_GET "db_get"
/** Event name for deleting an entity. */
#define OV_VOCS_DB_DELETE "db_delete"
/** Event name for creating an entity. */
#define OV_VOCS_DB_CREATE "db_create"
/** Event name for verifying an entity payload. */
#define OV_VOCS_DB_VERIFY "db_verify"
/** Event name for updating an entity. */
#define OV_VOCS_DB_UPDATE "db_update"
/** Event name for loading the database from storage. */
#define OV_VOCS_DB_LOAD "db_load"
/** Event name for saving the database to storage. */
#define OV_VOCS_DB_SAVE "db_save"
/** Event name for setting a role layout. */
#define OV_VOCS_DB_SET_LAYOUT "db_set_layout"
/** Event name for getting a role layout. */
#define OV_VOCS_DB_GET_LAYOUT "db_get_layout"
/** Event name for getting a single entity key. */
#define OV_VOCS_DB_GET_KEY "db_get_key"
/** Event name for updating a single entity key. */
#define OV_VOCS_DB_UPDATE_KEY "db_update_key"
/** Event name for deleting a single entity key. */
#define OV_VOCS_DB_DELETE_KEY "db_delete_key"
/** Event name for adding a domain administrator. */
#define OV_VOCS_DB_ADD_DOMAIN_ADMIN "db_add_domain_admin"
/** Event name for adding a project administrator. */
#define OV_VOCS_DB_ADD_PROJECT_ADMIN "db_add_project_admin"
/** Event name for triggering an LDAP import. */
#define OV_VOCS_DB_LDAP_IMPORT "db_ldap_import"

/** Default volume of loops without an explicit volume set. */
#define OV_VOCS_DB_DEFAULT_VOLUME 50

/** Event name for setting a domain keyset layout. */
#define OV_VOCS_DB_SET_KEYSET_LAYOUT "db_set_keyset_layout"
/** Event name for getting a domain keyset layout. */
#define OV_VOCS_DB_GET_KEYSET_LAYOUT "db_get_keyset_layout"

/** Event name for setting per-user state data. */
#define OV_VOCS_DB_SET_USER_DATA "db_set_user_data"
/** Event name for getting per-user state data. */
#define OV_VOCS_DB_GET_USER_DATA "db_get_user_data"

/*----------------------------------------------------------------------------*/

/** Hierarchy scope under which a VOCS DB entity resides. */
typedef enum ov_vocs_db_scope {

    OV_VOCS_DB_SCOPE_DOMAIN = 0,  /**< Domain-level scope */
    OV_VOCS_DB_SCOPE_PROJECT = 1  /**< Project-level scope */

} ov_vocs_db_scope;

/*----------------------------------------------------------------------------*/

/** Parent container reference for a VOCS DB entity.
 * The layout is frozen: no member is added. */
typedef struct ov_vocs_db_parent {

    ov_vocs_db_scope scope; /**< Scope of the parent (domain or project) */
    char *id;               /**< Heap-allocated parent identifier, freed via ov_vocs_db_parent_clear */

} ov_vocs_db_parent;

/*----------------------------------------------------------------------------*/

/** Dataset partition stored inside an ov_vocs_db instance. */
typedef enum ov_vocs_db_type {

    OV_VOCS_DB_TYPE_AUTH = 0,  /**< Authentication and RBAC structure dataset */
    OV_VOCS_DB_TYPE_STATE = 1  /**< Runtime user/loop state dataset */

} ov_vocs_db_type;

/*----------------------------------------------------------------------------*/

/** Entity kind managed by ov_vocs_db. */
typedef enum ov_vocs_db_entity {

    OV_VOCS_DB_ENTITY_ERROR = -1, /**< Invalid or unknown entity kind */
    OV_VOCS_DB_DOMAIN = 0,        /**< Domain entity */
    OV_VOCS_DB_PROJECT = 1,       /**< Project entity */
    OV_VOCS_DB_LOOP = 2,          /**< Audio loop entity */
    OV_VOCS_DB_ROLE = 3,          /**< RBAC role entity */
    OV_VOCS_DB_USER = 4           /**< User entity */

} ov_vocs_db_entity;

/*----------------------------------------------------------------------------*/

/** Opaque VOCS authentication and state database handle. */
typedef struct ov_vocs_db ov_vocs_db;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_vocs_db instance. */
typedef struct ov_vocs_db_config {

    /** Timeout configuration values in microseconds. */
    struct {

        uint64_t thread_lock_usec;  /**< Unused legacy lock timeout field in microseconds */
        uint64_t ldap_request_usec; /**< Timeout for LDAP requests in microseconds (0 = default 5 s) */

    } timeout; /**< Timeout configuration values */

    /** Password hashing parameters for stored user credentials. */
    struct {

        ov_password_hash_parameter params; /**< Key derivation / hash parameters */
        size_t length;                     /**< Derived password hash length in bytes (0 = default) */

        /** Characters a new password has at least (0 = default 12), see
         * ov_vocs_db_check_password. */
        size_t min_length;

        /** false: the hash of a user who logs in with a hash weaker than
         * params and length (see ov_password_needs_rehash) is replaced by
         * one of them, and saved. true: it stays as it is - for a DB which
         * is a copy of another one, where a hash set here was a change
         * nobody asked for. */
        bool no_upgrade;

    } password; /**< Password hashing parameters and rules for new passwords */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vocs_db_config;

/** Opaque handle for VOCS DB disk persistence and snapshots. */
typedef struct ov_vocs_db_persistance ov_vocs_db_persistance;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new ov_vocs_db instance. */
ov_vocs_db *ov_vocs_db_create(ov_vocs_db_config config);

/** Free an ov_vocs_db instance. */
ov_vocs_db *ov_vocs_db_free(ov_vocs_db *self);

/**
    Number of password hashes replaced at a login by one of the current
    parameters, since the DB was created. Such a change is made by the DB
    itself: whoever distributes the DB (ov_core) compares this number to the
    one it saw last, and distributes the DB if it grew.

    @param self     instance
    @returns        the number, 0 without self
*/
uint64_t ov_vocs_db_rehashed(ov_vocs_db *self);

/** Cast a generic pointer to ov_vocs_db if its magic bytes match, else NULL. */
ov_vocs_db *ov_vocs_db_cast(const void *self);

/*----------------------------------------------------------------------------*/

/**
 *      Lock the DB for several calls of this thread, e.g. to change what was
 *      read. May be called repeatedly, with one unlock for each lock.
 *
 *      NOTE To be held for short only, other threads wait. Nothing which may
 *      wait for another lock is to be called meanwhile: no persistance, and
 *      no update of an entity (it is saved by the persistance).
 */
bool ov_vocs_db_lock(ov_vocs_db *self);

/** Release one recursive lock acquired with ov_vocs_db_lock. */
bool ov_vocs_db_unlock(ov_vocs_db *self);

/*----------------------------------------------------------------------------*/

/** Dump the current database contents to stream as JSON. */
bool ov_vocs_db_dump(FILE *stream, ov_vocs_db *self);

/*----------------------------------------------------------------------------*/

/**
    Parse an ov_vocs_db_config from a JSON/value configuration object, all
    of it optional:

        "db" : {
            "timeout"  : { "ldap_request_usec" : 5000000 },
            "password" : {
                "length"     : 32,
                "workfactor" : 600000,
                "blocksize"  : 0,
                "parallel"   : 0,
                "min_length" : 12,
                "upgrade"    : true
            }
        }

    "upgrade" false is password.no_upgrade. A workfactor below 1024 is
    raised to it by ov_vocs_db_create.
*/
ov_vocs_db_config ov_vocs_db_config_from_value(const ov_value *value);

/** Convert an entity type name string to ov_vocs_db_entity. */
ov_vocs_db_entity ov_vocs_db_entity_from_string(const char *string);

/** Attach a persistence handler to the database instance. */
bool ov_vocs_db_set_persistance(ov_vocs_db *self,
                                ov_vocs_db_persistance *persistance);

/**
 *      Save the state with the persistance of the DB now (see
 *      ov_vocs_db_persistance_save_state), true without a persistance.
 *      Not to be called while holding the lock of the DB.
 */
bool ov_vocs_db_save_state(ov_vocs_db *self);

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC DB FUNCTIONS
 *
 *      {
 *          "key" : <val>,
 *          "id" : {},          // predef key containing id
 *          "name" : {},        // predef key containing name
 *      }
 *
 *      What is changed is saved, with a persistance set
 *      (ov_vocs_db_set_persistance):
 *
 *      - at once: ov_vocs_db_delete_entity, ov_vocs_db_delete_entity_key,
 *        ov_vocs_db_update_entity_key, ov_vocs_db_update_entity_item,
 *        ov_vocs_db_set_password, ov_vocs_db_add_domain_admin,
 *        ov_vocs_db_add_project_admin and ov_vocs_db_ldap_import. The first
 *        seven return whether the DB was changed, not whether it was saved:
 *        a save which fails is logged and left to the next snapshot (the
 *        one of the state, if there are none of auth).
 *      - by the next snapshot or ov_vocs_db_persistance_save only: anything
 *        else (ov_vocs_db_create_entity, ov_vocs_db_inject, layouts, SIP
 *        permissions, ...). Without snapshots of auth (the default, see
 *        ov_vocs_db_persistance_config) the caller has to save, nothing is
 *        saved when the persistance is freed.
 *
 *      Ids of domains, and of the projects of one domain, are names of
 *      directories of the persistance: a change which adds one that differs
 *      from another one only in ASCII case is refused (ones loaded are kept,
 *      logged). One the file system takes for another (case, normalization
 *      of Unicode, APFS e.g.) is saved to a directory "~<n>-..." of its
 *      own, it is loaded by the "id" of its config.json.
 *
 *      ------------------------------------------------------------------------
 */

/**
 *      Get parent information of an entity.
 *
 *      @param self     instance pointer
 *      @param entity   entity type
 *      @param id       entity id
 */
ov_vocs_db_parent ov_vocs_db_get_parent(ov_vocs_db *self,
                                        ov_vocs_db_entity entity,
                                        const char *id);

/*----------------------------------------------------------------------------*/

/** Free resources held by an ov_vocs_db_parent struct and reset its fields. */
bool ov_vocs_db_parent_clear(ov_vocs_db_parent *parent);

/*----------------------------------------------------------------------------*/

/**
 *      Get a copy of the entity.
 *
 *      @param self     instance pointer
 *      @param entity   entity type
 *      @param id       entity id
 */
ov_value *ov_vocs_db_get_entity(ov_vocs_db *self, ov_vocs_db_entity entity,
                                     const char *id);

/*----------------------------------------------------------------------------*/

/**
 *      Get domain of the entity.
 *
 *      @param self     instance pointer
 *      @param entity   entity type
 *      @param id       entity id
 */
ov_value *ov_vocs_db_get_entity_domain(ov_vocs_db *self,
                                            ov_vocs_db_entity entity,
                                            const char *id);

/**
 *      Whether user (the exact id) is a user of the domain itself, not of
 *      one of its projects or of another domain: the users an import from
 *      LDAP creates and updates.
 *
 *      @param self     instance pointer
 *      @param user     user id
 *      @param domain   domain id, NULL: the domain of the db, if it has just one
 *      @returns true if there is such a user
 */
bool ov_vocs_db_user_is_of_domain(ov_vocs_db *self, const char *user,
                                  const char *domain);

/**
 *      Whether user (the exact id) is marked "ldap" : true, i.e. was created
 *      by an import from LDAP and logs in with the password of the directory.
 *      Local users (unmarked) log in with the password of the DB.
 *
 *      @param self     instance pointer
 *      @param user     user id
 *      @returns true if there is such a user and it is marked
 */
bool ov_vocs_db_user_is_ldap(ov_vocs_db *self, const char *user);

/**
 *      Set the names an LDAP import never takes: users a service gives
 *      rights of their own by name (e.g. control/admins, daemon_users and
 *      vocs_users of ov_cc). A user of the directory with one of them
 *      (without regard to ASCII case) is ignored by each import, with an
 *      error logged, whether there is such a user in the DB or not: a uid of
 *      the directory is never one of them. One imported before ("ldap" :
 *      true) is dropped at once (with an error logged and saved like
 *      ov_vocs_db_delete_entity), not by the next import only: its owner in
 *      the directory logged in until then with the rights of the user of
 *      the config. Dropped, not made a local user, which kept what the
 *      import gave it. A local one is kept. Auth data injected later
 *      (ov_vocs_db_inject, a load of the persistance) is filtered the same
 *      way: its users of LDAP with one of the names are dropped (logged).
 *
 *      @param self     DB
 *      @param names    array of strings (copied), NULL or empty: none
 *      @returns false for an invalid self or names (nothing changed)
 */
bool ov_vocs_db_set_ldap_reserved_users(ov_vocs_db *self,
                                        const ov_value *names);

/**
 *      Whether user is one of the names of ov_vocs_db_set_ldap_reserved_users
 *      (in any ASCII case): a login of it is never one of LDAP.
 *
 *      @param self     DB
 *      @param user     user id
 */
bool ov_vocs_db_user_is_ldap_reserved(ov_vocs_db *self, const char *user);

/*----------------------------------------------------------------------------*/

/**
 *      Get a copy of the entity key.
 *
 *      @param self     instance pointer
 *      @param entity   entity type
 *      @param id       entity id
 *      @param key      key to get
 */
ov_value *ov_vocs_db_get_entity_key(ov_vocs_db *self,
                                         ov_vocs_db_entity entity,
                                         const char *id, const char *key);

/*----------------------------------------------------------------------------*/

/**
 *      Delete an entity
 *
 *      With a persistance set (ov_vocs_db_set_persistance) the auth data is
 *      saved at once. The return value tells the deletion, not the save: a
 *      save which fails is logged and left to the next snapshot.
 *
 *      @param self     instance pointer
 *      @param entity   entity type
 *      @param id       entity id
 */
bool ov_vocs_db_delete_entity(ov_vocs_db *self, ov_vocs_db_entity entity,
                              const char *id);

/*----------------------------------------------------------------------------*/

/**
 *      Create an entity
 *
 *      @param self     instance pointer
 *      @param entity   entity type
 *      @param id       id to create
 *      @param scope    domain or project scope for user role and loop,
 *                      MUST be OV_VOCS_DB_SCOPE_DOMAIN for domain and projects
 *      @param scope_id domain or project id
 */
bool ov_vocs_db_create_entity(ov_vocs_db *self, ov_vocs_db_entity entity,
                              const char *id, ov_vocs_db_scope scope,
                              const char *scope_id);

/*----------------------------------------------------------------------------*/

/**
 *      Update an entity key
 *
 *      Saved at once as ov_vocs_db_delete_entity.
 *
 *      @param self     instance pointer
 *      @param entity   entity type
 *      @param id       id to create
 *      @param key      key to set
 *      @param val      value to set
 */
bool ov_vocs_db_update_entity_key(ov_vocs_db *self, ov_vocs_db_entity entity,
                                  const char *id, const char *key,
                                  const ov_value *val);

/*----------------------------------------------------------------------------*/

/**
 *      Delete an entity key
 *
 *      Saved at once as ov_vocs_db_delete_entity.
 *
 *      @param self     instance pointer
 *      @param entity   entity type
 *      @param id       id to create
 *      @param key      key to set
 */
bool ov_vocs_db_delete_entity_key(ov_vocs_db *self, ov_vocs_db_entity entity,
                                  const char *id, const char *key);

/*----------------------------------------------------------------------------*/

/**
 *      Verify an entity item to be set.
 *
 *      This function may be used to verify some import before trying to import
 *      the data. Projects of a domain whose ids differ only in ASCII case are
 *      refused, as by the update (but ones the DB has already).
 *
 *      @param self     instance pointer
 *      @param entity   entity type
 *      @param id       id to update
 *      @param val      value to set
 *      @param errors   pointer to JSON object for error return
 */
bool ov_vocs_db_verify_entity_item(ov_vocs_db *self, ov_vocs_db_entity entity,
                                   const char *id, const ov_value *val,
                                   ov_value **errors);

/*----------------------------------------------------------------------------*/

/**
 *      Update an the whole entity item. Verifies first.
 *
 *      A change which gives a loop the multicast group (host and port) of
 *      another one is refused, as with ov_vocs_db_update_entity_key. (Loops
 *      which share one since before stay as they are.)
 *
 *      This function will only add/override existing keys and not delete
 *      any key set within the db, but not in val.
 *
 *      Use ov_vocs_db_delete_entity_key to delete some keys in objects.
 *
 *      Saved at once as ov_vocs_db_delete_entity.
 *
 *      @param self     instance pointer
 *      @param entity   entity type
 *      @param id       id to update
 *      @param val      value to set
 *      @param errors   optional pointer to receive validation errors
 */
bool ov_vocs_db_update_entity_item(ov_vocs_db *self, ov_vocs_db_entity entity,
                                   const char *id, const ov_value *val,
                                   ov_value **errors);

/*
 *      ------------------------------------------------------------------------
 *
 *      INJECT / EJECT the database
 *
 *      ------------------------------------------------------------------------
 */

/**
 *      Inject a new data set.
 *
 *      Data of type OV_VOCS_DB_TYPE_AUTH is checked as a whole (unique and
 *      valid IDs, objects where objects belong).
 *
 *      @param self     instance pointer
 *      @param type     type of data
 *      @param data     dataset to inject, taken on success only - on
 *                      failure the caller keeps it, the DB is unchanged
 */
bool ov_vocs_db_inject(ov_vocs_db *self, ov_vocs_db_type type,
                       ov_value *data);

/*----------------------------------------------------------------------------*/

/**
 *      Eject a copy of the data set.
 *
 *      @param self     instance pointer
 *      @param type     type of data
 *      @returns NULL with errno 0 if there is nothing within, and with ENOMEM if
 *               there is no memory for the copy
 */
ov_value *ov_vocs_db_eject(ov_vocs_db *self, ov_vocs_db_type type);

/*
 *      ------------------------------------------------------------------------
 *
 *      AUTHENTICATION FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 *      Update some user password. An empty password is refused.
 *
 *      @param self    instance pointer
 *      @param user    user id
 *      @param pass    clear text password
 */
bool ov_vocs_db_set_password(ov_vocs_db *self, const char *user,
                             const char *pass);

/*----------------------------------------------------------------------------*/

/**
 *      Authenticate some user with password.
 *
 *      A refusal takes the time of a hash created today (config.password),
 *      also for unknown users, users without password (the ones of LDAP too)
 *      and hashes which are weaker or cannot be used, see
 *      ov_password_is_valid_padded: only a hash stronger than the ones of
 *      today, or one of the other function (PBKDF2, scrypt), takes longer.
 *      A valid password takes the time of its hash, plus the one of a new
 *      hash if it is replaced (below).
 *
 *      A hash of the user which is weaker than the ones created today is
 *      replaced by a new one of this password, and saved, unless
 *      config.password.no_upgrade: records of former versions have no more
 *      than 1024 iterations, and the password is known here only. Whoever
 *      compares the DB (ov_vocs_db_changes_users) sees another password.
 *
 *      @param self    instance pointer
 *      @param user    user id
 *      @param pass    clear text password
 */
bool ov_vocs_db_authenticate(ov_vocs_db *self, const char *user,
                             const char *pass);

/*----------------------------------------------------------------------------*/

/** Why a new password is refused, see ov_vocs_db_check_password */
typedef enum ov_vocs_db_password_check {

    OV_VOCS_DB_PASSWORD_OK = 0,
    OV_VOCS_DB_PASSWORD_TOO_SHORT, /**< Less than config.password.min_length. */
    OV_VOCS_DB_PASSWORD_IS_USER    /**< The id of the user, in any case. */

} ov_vocs_db_password_check;

/**
 *      Check a password a user is about to get against the rules for new
 *      passwords: config.password.min_length characters (of UTF-8) at least,
 *      and not the id of the user.
 *
 *      These are the rules of "db_update_password". They are not applied to
 *      passwords which are checked (ov_vocs_db_authenticate), and not by
 *      ov_vocs_db_set_password: whatever was set before is still valid.
 *
 *      @param self    instance pointer
 *      @param user    user id
 *      @param pass    clear text password
 */
ov_vocs_db_password_check ov_vocs_db_check_password(ov_vocs_db *self,
                                                    const char *user,
                                                    const char *pass);

/*----------------------------------------------------------------------------*/

/**
 *      Get a copy of the password hash of some user, to be checked with
 *      ov_password_is_valid_padded (with config.password, else a hash weaker
 *      than the ones of today is refused sooner than others). This takes
 *      long, and does not need the db.
 *
 *      @param self    instance pointer
 *      @param user    user id
 *      @param known   set to false if the user is unknown or has no password:
 *                      the hash returned matches no password, it is to be
 *                      checked to take as long as for others
 */
ov_value *ov_vocs_db_get_password_hash(ov_vocs_db *self, const char *user,
                                            bool *known);

/*----------------------------------------------------------------------------*/

/**
 *      Authorize some role for user.
 *
 *      For role "admin": true if user is admin of some domain or project.
 *
 *      @param self    instance pointer
 *      @param user    user id
 *      @param role    role id
 */
bool ov_vocs_db_authorize(ov_vocs_db *self, const char *user, const char *role);

/*----------------------------------------------------------------------------*/

/**
 *      Get permission level of some role in loop: SEND if the loop lists
 *      the role with true, RECV with false, else NONE. NONE for "admin".
 *
 *      @param self    instance pointer
 *      @param role    role id
 *      @param loop    loop id
 */
ov_vocs_permission ov_vocs_db_get_permission(ov_vocs_db *self, const char *role,
                                             const char *loop);

/*
 *      ------------------------------------------------------------------------
 *
 *      ADMIN FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Add user admin_id to the admin role of domain. */
bool ov_vocs_db_add_domain_admin(ov_vocs_db *self, const char *domain,
                                 const char *admin_id);

/*----------------------------------------------------------------------------*/

/** Add user admin_id to the admin role of project. */
bool ov_vocs_db_add_project_admin(ov_vocs_db *self, const char *project,
                                  const char *admin_id);

/*----------------------------------------------------------------------------*/

/**
 *      Authorize some project admin.
 *
 *      @returns true if the user is some domain admin for the project,
 *      or the user is some actual project admin
 *
 *      @param self     instance pointer
 *      @param user     user id to check
 *      @param project  project id to check
 */
bool ov_vocs_db_authorize_project_admin(ov_vocs_db *self, const char *user,
                                        const char *project);

/*----------------------------------------------------------------------------*/

/**
 *      Authorize some domain admin.
 *
 *      @returns true if the user is some domain admin for the domain.
 *
 *      @param self     instance pointer
 *      @param user     user id to check
 *      @param domain   domain id to check
 */
bool ov_vocs_db_authorize_domain_admin(ov_vocs_db *self, const char *user,
                                       const char *domain);

/*----------------------------------------------------------------------------*/

/**
 *      Get some JSON array of domains, where the user is admin.
 *
 *      @param self     instance pointer
 *      @param user     user id to check
 */
ov_value *ov_vocs_db_get_admin_domains(ov_vocs_db *self, const char *user);

/*----------------------------------------------------------------------------*/

/**
 *      Get some JSON object of projects, where the user is admin.
 *
 *      @param self     instance pointer
 *      @param user     user id to check
 */
ov_value *ov_vocs_db_get_admin_projects(ov_vocs_db *self,
                                             const char *user);

/*
 *      ------------------------------------------------------------------------
 *
 *      CHECK IF ID EXISTS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Check if some id exists within all indexed items.

    An id which differs from the one of a domain or project only in ASCII case
    exists too, as with ov_vocs_db_check_entity_id_exists.
*/
bool ov_vocs_db_check_id_exists(ov_vocs_db *self, const char *id);

/*----------------------------------------------------------------------------*/

/**
    Check if some id exists within specific indexed items e.g. user.
    Defaults to true on error (safe for create-collision checks).

    For a domain, or a project, an id which differs from another one only in
    ASCII case exists too: ov_vocs_db_create_entity refuses such a domain, and
    such a project within the same domain. (Of a project of another domain it
    is told as well, though it might be created.) Use ov_vocs_db_entity_exists
    to look for exactly this id.
*/
bool ov_vocs_db_check_entity_id_exists(ov_vocs_db *self,
                                       ov_vocs_db_entity entity,
                                       const char *id);

/*----------------------------------------------------------------------------*/

/**
    Why the last change of domains, projects, users, roles or loops was
    refused, e.g. an id which differs from another one only in case, a
    multicast group in use, or a value nested too deep.

    To be called with the DB locked since before the change (ov_vocs_db_lock),
    else it may be the reason of the change of another thread.

    @param self     instance
    @returns        text (static), NULL if the last change was done, or was
                    refused for another reason
*/
const char *ov_vocs_db_refused(ov_vocs_db *self);

/*----------------------------------------------------------------------------*/

/**
 *      Fail-closed entity existence check for authentication and session
 *      validation: returns true only when the entity is positively found
 *      in the index, and false on any invalid argument or error.
 *
 *      @param self    instance pointer
 *      @param entity  entity type to check
 *      @param id      entity identifier
 *      @returns       true if the entity exists, false otherwise
 */
bool ov_vocs_db_entity_exists(ov_vocs_db *self, ov_vocs_db_entity entity,
                              const char *id);

/*
 *      ------------------------------------------------------------------------
 *
 *      DATA FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 *      Get a copy of the user's roles
 *
 *      @param self    instance pointer
 *      @param user    user id
 */
ov_value *ov_vocs_db_get_user_roles(ov_vocs_db *self, const char *user);

/*----------------------------------------------------------------------------*/

/**
 *      Get a copy of the role's loops
 *
 *      @param self    instance pointer
 *      @param role    role id
 */
ov_value *ov_vocs_db_get_role_loops(ov_vocs_db *self, const char *role);

/*----------------------------------------------------------------------------*/

/**
 *      Get a copy of the role's loops including some users state.
 *
 *      @param self    instance pointer
 *      @param user    user id, whose state is included
 *      @param role    role id
 */
ov_value *ov_vocs_db_get_user_role_loops(ov_vocs_db *self,
                                              const char *user,
                                              const char *role);

/*----------------------------------------------------------------------------*/

/**
 *      Get a copy of the role's layout.
 *
 *      @param self    instance pointer
 *      @param role    role id
 */
ov_value *ov_vocs_db_get_layout(ov_vocs_db *self, const char *role);

/*----------------------------------------------------------------------------*/

/**
 *      Set the role's layout.
 *
 *      @param self    instance pointer
 *      @param role    role id
 *      @param layout  layout of the role in form { "loopid" : pos }
 */
bool ov_vocs_db_set_layout(ov_vocs_db *self, const char *role,
                           const ov_value *layout);

/*----------------------------------------------------------------------------*/

/** Set a named keyset layout in domain. */
bool ov_vocs_db_set_keyset_layout(ov_vocs_db *self, const char *domain,
                                  const char *name,
                                  const ov_value *layout);

/*----------------------------------------------------------------------------*/

/** Get a copy of a named keyset layout from domain. */
ov_value *ov_vocs_db_get_keyset_layout(ov_vocs_db *self,
                                            const char *domain,
                                            const char *name);

/*----------------------------------------------------------------------------*/

/** Get a copy of the per-user state data stored for user. */
ov_value *ov_vocs_db_get_user_data(ov_vocs_db *self, const char *user);

/*----------------------------------------------------------------------------*/

/** Replace the per-user state data stored for user. */
bool ov_vocs_db_set_user_data(ov_vocs_db *self, const char *user,
                              const ov_value *data);

/*----------------------------------------------------------------------------*/

/** The name of a user whose state data has a value at a JSON pointer, as
 * "/auth/<credential id>": to be freed, NULL if there is none. */
char *ov_vocs_db_find_user_data(ov_vocs_db *self, const char *pointer);

/** Like ov_vocs_db_find_user_data, but reports allocation/input errors via
 * `*error` so callers can distinguish "not found" from an error (fail closed). */
char *ov_vocs_db_find_user_data_ex(ov_vocs_db *self, const char *pointer,
                                   bool *error);

/*
 *      ------------------------------------------------------------------------
 *
 *      STATE FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Set the runtime loop state (permission) for user in role on loop. */
bool ov_vocs_db_set_state(ov_vocs_db *self, const char *user, const char *role,
                          const char *loop, ov_vocs_permission state);

/*----------------------------------------------------------------------------*/

/** Get the runtime loop state (permission) for user in role on loop. */
ov_vocs_permission ov_vocs_db_get_state(ov_vocs_db *self, const char *user,
                                        const char *role, const char *loop);

/*----------------------------------------------------------------------------*/

/** Get the multicast socket configuration assigned to loop. */
ov_socket_configuration ov_vocs_db_get_multicast_group(ov_vocs_db *self,
                                                       const char *loop);

/*----------------------------------------------------------------------------*/

/** Set the loop volume (0 to 100) for user in role on loop. */
bool ov_vocs_db_set_volume(ov_vocs_db *self, const char *user, const char *role,
                           const char *loop, uint8_t volume);

/*----------------------------------------------------------------------------*/

/**
 *      @returns the volume of the loop set for user and role, 0 to 100,
 *      OV_VOCS_DB_DEFAULT_VOLUME if none is set, 0 on error
 */
uint8_t ov_vocs_db_get_volume(ov_vocs_db *self, const char *user,
                              const char *role, const char *loop);

/*----------------------------------------------------------------------------*/

/** Get a copy of all loops marked for recording. */
ov_value *ov_vocs_db_get_recorded_loops(ov_vocs_db *self);

/*----------------------------------------------------------------------------*/

/** Enable or disable recording on loop. */
bool ov_vocs_db_set_recorded(ov_vocs_db *self, const char *loop, bool on);

/*----------------------------------------------------------------------------*/

/** Get a copy of SIP configuration data for loops. */
ov_value *ov_vocs_db_get_sip(ov_vocs_db *self);

/*----------------------------------------------------------------------------*/

/**
 *      A role may call out from a loop, and end calls of it, if it has a
 *      permission for the loop (ov_vocs_db_get_permission) and - if the
 *      loop lists roles at "sip"/"roles" - is listed there with true.
 */
bool ov_vocs_db_sip_allow_callout(ov_vocs_db *self, const char *loop,
                                  const char *role);

/*----------------------------------------------------------------------------*/

/** Return true if role is allowed to end SIP calls on loop. */
bool ov_vocs_db_sip_allow_callend(ov_vocs_db *self, const char *loop,
                                  const char *role);

/*----------------------------------------------------------------------------*/

/** Get a copy of all loops with their full definitions. */
ov_value *ov_vocs_db_get_all_loops(ov_vocs_db *self);

/*----------------------------------------------------------------------------*/

/**
 *      Get a copy of all loops, without their roles and users.
 */
ov_value *ov_vocs_db_get_loops(ov_vocs_db *self);

/*----------------------------------------------------------------------------*/

/** Remove a SIP permission entry from the database. */
bool ov_vocs_db_remove_permission(ov_vocs_db *self,
                                  ov_sip_permission permission);

/*----------------------------------------------------------------------------*/

/** Add a SIP permission entry to the database. The ones of the loop which ended
 * more than 7 days ago are removed. */
bool ov_vocs_db_add_permission(ov_vocs_db *self, ov_sip_permission permission);

/*----------------------------------------------------------------------------*/

/** Get a copy of all loops including their owning domain information. */
ov_value *ov_vocs_db_get_all_loops_incl_domain(ov_vocs_db *self);

/*----------------------------------------------------------------------------*/


/** Return the highest multicast port number configured across all loops. */
uint32_t ov_vocs_db_get_highest_port(ov_vocs_db *self);

/*
 *      ------------------------------------------------------------------------
 *
 *      LDAP FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 *      Imports the users and - if config.roles - the roles of the LDAP
 *      server of config into the domain config.domain.
 *
 *      The connection is protected as config.tls says. The users of
 *      LDAP are added to the domain, the ones imported before, which are gone,
 *      are dropped. Local users are kept. Users of LDAP, whose IDs are in use
 *      by other domains, are ignored. Roles of LDAP are updated
 *      or added to the domain, roles imported before, which are gone, are
 *      dropped. Other domains are not changed.
 *
 *      Blocks up to the timeouts of config and the DB.
 *
 *      @returns true if imported - nothing is changed otherwise
 */
bool ov_vocs_db_ldap_import(ov_vocs_db *self, ov_ldap_config config);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_db_h */
