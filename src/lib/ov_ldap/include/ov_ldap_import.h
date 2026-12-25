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
        @file           ov_ldap_import.h
        @author         Markus Töpfer

        @ingroup        ov_ldap

        @brief          Unified LDAP user & role importer shared across
                        ov_vocs_db, ov_vocs_db_persistance, and LDAP CLI tools.

        ------------------------------------------------------------------------
*/
#ifndef ov_ldap_import_h
#define ov_ldap_import_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <ov_value/ov_value.h>

#include "ov_ldap.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*----------------------------------------------------------------------------*/

/**
        Key of a local role (one without "ldap": true) listing the members an
        import of LDAP added to its "users" (an object of user ids, values
        null). See ov_ldap_import_merge_roles.
*/
#define OV_LDAP_IMPORT_KEY_LDAP_USERS "ldap_users"

/*----------------------------------------------------------------------------*/

/** Longest id of the DB (a file name), see ov_ldap_import_valid_id */
#define OV_LDAP_IMPORT_ID_MAX 255

/**
        May id be the id of a user, a role or a domain in the DB? It is the
        check ov_vocs_db_valid_id does, for those who do not link the DB: not
        empty, up to OV_LDAP_IMPORT_ID_MAX bytes, not starting with '.', not
        "config.json" (any case), without '/', '\\' and control characters.
*/
bool ov_ldap_import_valid_id(const char *id);

/**
        Optional ID validation predicate (ov_ldap_import_valid_id,
        ov_vocs_db_valid_id). When NULL, any non-empty NUL-free string is
        accepted.
*/
typedef bool (*ov_ldap_import_id_filter)(const char *id);

/*----------------------------------------------------------------------------*/

/**
        RFC 4515 filter value escaping (*, (, ), \, NUL).
*/
bool ov_ldap_import_filter_escape(const char *in, char *out, size_t size);

/**
        Build a safe LDAP role filter from filter_spec:
          - NULL / "" / "*" -> "(objectClass=*)"
          - starts with '(' -> validated full LDAP filter
          - otherwise       -> "(objectClass=<RFC4515-escaped>)"
*/
bool ov_ldap_import_build_role_filter(const char *filter_spec, char *out,
                                      size_t size);

/**
        Extract the uid from an LDAP member DN using RFC 4514 parsing
        (ldap_bv2dn): the value of its first RDN if that is "uid=" (without
        case). Any other DN ("cn=..." e.g.) yields NULL: users are keyed by
        their uid, the cn is no id. Rejects embedded NUL bytes and empty
        values. Caller must free the returned string.
*/
char *ov_ldap_import_member_uid(const char *dn, size_t len);

/**
        Validate that all fixed-size string fields of config are NUL-terminated,
        domain is non-empty (when require_domain is true), and network timeout
        is within max_timeout_usec (when max_timeout_usec > 0).
*/
bool ov_ldap_import_config_is_valid(const ov_ldap_config *config,
                                    bool require_domain,
                                    uint64_t max_timeout_usec);

/*----------------------------------------------------------------------------*/

/**
        Connect with TLS as configured (ov_ldap_connect) and perform a
        non-anonymous simple bind using config->user / config->pass.
        Returns an opaque LDAP * handle, or NULL on error.
*/
void *ov_ldap_import_bind(const ov_ldap_config *config);

/**
        Unbind and close an LDAP handle returned by ov_ldap_import_bind().
*/
void ov_ldap_import_unbind(void *ldap_handle);

/*----------------------------------------------------------------------------*/

/**
        Fetch users under config->user_dn_tree:
            { "<uid>" : { "id" : "<uid>", "name" : "<cn>" }, ... }

        Returns NULL on error or when 0 usable user entries are found.
*/
ov_value *ov_ldap_import_fetch_users(const ov_ldap_config *config,
                                     uint64_t timeout_usec,
                                     ov_ldap_import_id_filter valid_id);

/**
        Fetch roles (groups) under config->role_dn_tree matching config->filter:
            { "<cn>" : { "id" : "<cn>", "users" : { "<uid>" : null } }, ... }

        If config->user_dn_tree is set, only members whose DN lies below it
        become users of a role. Without it the members cannot be checked.
        Only members whose DN starts with "uid=" are taken, see
        ov_ldap_import_member_uid. Whether such a user exists is NOT checked
        here (the users are not read), see ov_ldap_import_map_members.

        Returns NULL on error or when 0 usable role entries are found.
*/
ov_value *ov_ldap_import_fetch_roles(const ov_ldap_config *config,
                                     uint64_t timeout_usec,
                                     ov_ldap_import_id_filter valid_id);

/**
        Take the members of roles (as of ov_ldap_import_fetch_roles) as the
        users (as of ov_ldap_import_fetch_users) are spelled: LDAP compares
        an uid without regard to case, a role keeps its users by key. A
        member which is none of users, or which differs in case only from
        more than one of them, is left out. As ov_ldap_import_fetch does,
        for users and roles which were fetched on their own.

        @returns false on error, roles are incomplete then
*/
bool ov_ldap_import_map_members(ov_value *roles, const ov_value *users);

/**
        Fetch users and (if config->roles && roles_out) roles over a single
        bound TLS/LDAP connection. On failure neither output is populated.
        The entries of each search are counted as they are read, up to
        100000 (one more abandons the search: refused, not cut off); what
        was read is held in memory until the search is complete: see the
        fetch functions in ov_ldap_import.c for what that costs.
        The roles only have users which are in *users_out: a member which
        was not read as a user (no entry with that uid, or one refused by
        valid_id) is left out.
*/
bool ov_ldap_import_fetch(const ov_ldap_config *config, uint64_t timeout_usec,
                          ov_ldap_import_id_filter valid_id,
                          ov_value **users_out, ov_value **roles_out);

/*----------------------------------------------------------------------------*/

/**
        Merge LDAP users into domain["users"].
          - New users are added with "ldap": true.
          - Existing users are kept (preserving passwords and local fields).
          - Outdated users not in ldap_users are removed (never "admin").
            When drop_unflagged is false, only entries with "ldap": true are
            removed; when true, all non-admin entries absent from ldap_users
            are removed.
*/
bool ov_ldap_import_merge_users(ov_value *domain, const ov_value *ldap_users,
                                bool drop_unflagged);

/**
        ov_ldap_import_merge_users with names LDAP never takes (besides
        "admin"): the users a service gives rights of their own by name, e.g.
        control/admins, daemon_users and vocs_users of ov_cc. In any ASCII
        case: one LDAP lists is not added, one LDAP imported before
        ("ldap": true) is dropped whether LDAP lists it or not, a local one
        is kept (also with drop_unflagged).

        @param domain         domain to merge into, see
                              ov_ldap_import_merge_users
        @param ldap_users     users of LDAP, see ov_ldap_import_merge_users
        @param drop_unflagged see ov_ldap_import_merge_users
        @param reserved       array of strings, NULL: none
        @returns false for an invalid reserved (nothing changed)
*/
bool ov_ldap_import_merge_users_reserved(ov_value *domain,
                                         const ov_value *ldap_users,
                                         bool drop_unflagged,
                                         const ov_value *reserved);

/**
        Merge LDAP roles into domain["roles"].
          - Reserved roles ("admin", "data") are never created, modified, or
            removed.
          - Existing LDAP-owned roles have their "users" replaced.
          - Existing local roles keep their local members and receive LDAP
            members. The members LDAP added are listed in the role's
            "ldap_users" (OV_LDAP_IMPORT_KEY_LDAP_USERS); one of them LDAP
            no longer has in the role (or at all, or the role itself is no
            longer in LDAP) is removed from "users". A member the role had
            before LDAP gave it is not listed and stays.
          - New roles are added with "ldap": true.
          - Outdated roles absent from ldap_roles are removed (respecting
            drop_unflagged).
*/
bool ov_ldap_import_merge_roles(ov_value *domain, const ov_value *ldap_roles,
                                bool drop_unflagged);

/**
        Create or update a domain JSON file at path with ldap_users and/or
        ldap_roles for domain_id. Refuses to overwrite an existing unreadable
        or non-JSON file, and refuses to modify a file belonging to a different
        domain.

        The file can be read by its owner only. This is the owner of the file
        replaced, or of the directory if root creates a new one. false if it
        belongs to somebody else and the caller is not root.

        The DB loads all of its files or, with one id it refuses, none (ov_cc
        does not start). So these are left out, with an error in the log:
          - ids of users and roles which are none (ov_ldap_import_valid_id),
          - if path is the file of a domain in a DB
            (DIR/auth/DOMAIN/config.json): ids of users and roles used
            in another domain or in a project, and members of roles which are
            users there only.
        One of these which LDAP imported to the file before is removed.
        Nothing is written, and false returned, if no id is left (or
        ldap_users or ldap_roles is empty: all of the file would be removed),
        if another file of that DB cannot be read or has the same domain, or if an id
        used elsewhere is one of a user or role of the file which is not of
        LDAP.

        For any other path the ids of other domains are NOT known: whoever
        copies the file to a DB has to see to it that they differ.
*/
bool ov_ldap_import_write_domain_file(const char *path, const char *domain_id,
                                      const ov_value *ldap_users,
                                      const ov_value *ldap_roles);

/**
        ov_ldap_import_write_domain_file with the users reserved, see
        ov_ldap_import_merge_users_reserved.

        @param path       domain file, see ov_ldap_import_write_domain_file
        @param domain_id  id of the domain
        @param ldap_users users of LDAP (may be NULL)
        @param ldap_roles roles of LDAP (may be NULL)
        @param reserved   array of strings, NULL: none
*/
bool ov_ldap_import_write_domain_file_reserved(const char *path,
                                               const char *domain_id,
                                               const ov_value *ldap_users,
                                               const ov_value *ldap_roles,
                                               const ov_value *reserved);

/*----------------------------------------------------------------------------*/

/**
        Read a single secret line from stream (disabling terminal echo if tty).
        Rejects empty lines and embedded NUL bytes. Free with
        ov_ldap_import_free_secret().
*/
char *ov_ldap_import_read_secret(FILE *in);

/**
        Securely erase and free a secret string.
*/
void ov_ldap_import_free_secret(char *secret);

#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ldap_import_h */
