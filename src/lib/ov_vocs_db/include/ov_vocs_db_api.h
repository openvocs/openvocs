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
        @file           ov_vocs_db_api.h
        @author         Markus Töpfer
        @date           2026-12-13

        Events of users logged in which read or change the DB, for whoever has
        the connections. Each function checks what the user may do: nothing
        here knows of connections, sessions or other users.

        The DB is changed at ov_cc only (see ov_core.h), which distributes
        it. At a vocs (see ov_vocs_api.h) it is read, and users change the
        data of their own:

                                            ov_core      ov_vocs_api
            OV_VOCS_DB_API_READ                 x               x
            OV_VOCS_DB_API_CHANGE               x
            OV_VOCS_DB_API_OWN                                  x

        All functions may be called by any thread. Nothing is to be called
        with a lock held: an import from LDAP takes its time.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_db_api_h
#define ov_vocs_db_api_h

#include <ov_ldap/ov_ldap.h>
#include <ov_value/ov_value.h>
#include "ov_vocs_db.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** One event of a user logged in. */
typedef struct ov_vocs_db_api_call {

    ov_vocs_db *db;             /**< DB to read or change. */
    const ov_ldap_config *ldap; /**< NULL: users are not the ones of LDAP. */

    const char *user;      /**< User logged in. */
    const ov_value *input; /**< Parameter of the event, or NULL. */

    /** Response, an object to be filled. It may be replaced by some other
     * value, and is sent with an error as well. A change which is done, but
     * could not be written to the disk, is no error: "errors" has "db" then. */
    ov_value *out;

    /** Optional check of whoever has the connections, in addition to the
     * rights within the DB: false refuses each event which changes, creates
     * or deletes the user other (its password and authenticators included).
     * The own password stays the one of each user. NULL: no such check.
     * ov_core keeps the users of its config to its own admins this way. */
    bool (*may_change_user)(const struct ov_vocs_db_api_call *call,
                            const char *other);

    void *userdata; /**< Of may_change_user and may_create_domain. */

    /** Optional check of who creates a domain (db_create of a domain, or
     * db_update / db_update_key of a domain which does not exist), in
     * addition to being the admin of some domain: false refuses it. A domain
     * is a tenant of its own, its admin is the one who created it. NULL: any
     * admin of a domain. ov_core leaves it to its own admins this way. */
    bool (*may_create_domain)(const struct ov_vocs_db_api_call *call);

    /** true: an event which changes the DB sets users, e.g. for whoever has
     * the sessions of them. Only events which may drop users take a copy of
     * the auth data for it, with the DB locked and once the user is
     * authorized: db_delete, db_update, db_update_key and db_delete_key of a
     * domain, project or user, and db_ldap_import. */
    bool want_users;

    /** Set if want_users: array of the ids of the users who are to be logged
     * out (gone, part of another domain or project, another password, see
     * ov_vocs_db_changes_users), NULL if there are none. Set by a change
     * which is done, also if it returns an error then (an LDAP import which
     * is not saved). Freed by the caller. */
    ov_value *users;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_vocs_db_api_call;

/** Who offers an event, see above. */
typedef enum ov_vocs_db_api_kind {

    OV_VOCS_DB_API_READ,   /**< Nothing is changed. */
    OV_VOCS_DB_API_CHANGE, /**< Users, roles, loops, ... are changed. */
    OV_VOCS_DB_API_OWN     /**< Data of the user itself, kept at each vocs. */

} ov_vocs_db_api_kind;

/** Event and its function, which returns 0 or an error code.
 * The layout is frozen: ov_vocs_db_api_events returns an array of them. */
typedef struct ov_vocs_db_api_event {

    const char *name;         /**< Name of the event. */
    ov_vocs_db_api_kind kind; /**< Who offers it. */

    /** Process the event. */
    uint64_t (*run)(ov_vocs_db_api_call *call);

} ov_vocs_db_api_event;

/** All events of the DB. */
const ov_vocs_db_api_event *ov_vocs_db_api_events(size_t *count);

/** Event by its name, NULL if there is none. */
const ov_vocs_db_api_event *ov_vocs_db_api_find(const char *name);

/** Whether the user is the admin of some domain. */
bool ov_vocs_db_api_is_domain_admin(ov_vocs_db *db, const char *user);

/**
    Whether the user may change how other logs in (password, authenticators):
    its own, or as admin of whatever other is part of, and is admin of.
*/
bool ov_vocs_db_api_may_change_login(ov_vocs_db *db, const char *user,
                                     const char *other);

/**
    Check the password of the user logged in (call->user), e.g. before it
    changes how it logs in itself: a connection left open, or a session taken
    over, is not enough for that. Failures count as the ones of a login, as
    with "db_update_password". The password of a user of LDAP (call->ldap set)
    is none of the DB: OV_ERROR_CODE_AUTH_LDAP_USED.

    @returns 0 or an error code, what is wrong is set to call->out then
*/
uint64_t ov_vocs_db_api_check_password(ov_vocs_db_api_call *call,
                                       const char *password);

/**
    Apply the changes of a vocs (see ov_vocs_db_changes.h), all of them or none.

    Unless trusted the user has to be the admin of each domain, or project, something is
    changed within. As with "db_update_password" nobody logs out, or gets the
    rights of, a user who is admin of something else. The result is checked as
    a whole, see ov_vocs_db_inject. The caller saves it.

    @param db       DB to change
    @param trusted  true: whoever sent the changes may change anything, e.g. a
                    service with a certificate. user is not used. A trusted
                    vocs may set password hashes and the LDAP flags of users
                    too, which clients never may (db_update drops them).
    @param user     user logged in, the one of the vocs
    @param changes  what to change
    @param users    set to the ids of the users to be logged out, optional
    @returns 0 or an error code, nothing was changed then.
             OV_ERROR_CODE_PROCESSING_ERROR: not possible now (the DB is in use
             for too long, no memory), the same changes may be sent again.
             See ov_vocs_db_refused for the reason of a change refused.
*/
uint64_t ov_vocs_db_api_apply_changes(ov_vocs_db *db, bool trusted,
                                      const char *user,
                                      const ov_value *changes,
                                      ov_value **users);

/** Description of the error codes used by the API. */
const char *ov_vocs_db_api_error_desc(uint64_t code);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_db_api_h */
