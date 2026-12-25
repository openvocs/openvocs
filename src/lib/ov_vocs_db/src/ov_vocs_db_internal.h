/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_vocs_db_internal.h
        @author         Markus Töpfer

        @ingroup        ov_vocs_db

        @brief          Private internal structures and cross-module helpers
                        shared across ov_vocs_db implementation units.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_db_internal_h
#define ov_vocs_db_internal_h

#include "../include/ov_vocs_db.h"
#include "../include/ov_vocs_db_persistance.h"

#include <ctype.h>
#include <stdatomic.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <strings.h>

#include <ov_arch/ov_arch_memory.h>
#include <ov_auth/ov_auth_throttle.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_list.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_string.h>
#include <ov_value/ov_value_api.h>
#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

#define OV_VOCS_DB_MAGIC_BYTE 0xdb42
#define IMPL_DEFAULT_PASSWORD_LENGTH 32
#define IMPL_DEFAULT_PASSWORD_MIN_LENGTH 12

/* Longest id accepted. Ids of domains and projects are names of directories
 * of the persistance. */
#define IMPL_ID_MAX 255

/*----------------------------------------------------------------------------*/

typedef struct db_index {

    ov_dict *domains;
    ov_dict *projects;
    ov_dict *users;
    ov_dict *roles;
    ov_dict *loops;
    ov_dict *parents;

    /* Ids found twice while the index was built */
    size_t duplicates;

    /* Domains ("<id>"), and projects of one domain ("<domain>/<id>"), whose
     * ids differ from another one only in ASCII case, each of them: names of
     * directories of the persistance, which a file system without case
     * (APFS, NTFS) takes for one. NULL if there are none. */
    ov_dict *case_collisions;

} db_index;

/*----------------------------------------------------------------------------*/

struct ov_vocs_db {

    uint16_t magic_byte;
    ov_vocs_db_config config;

    /* Held by each public function while it uses anything below. NOT held
     * while something is called which takes long (key derivation, LDAP) or
     * which may wait for another lock (persistance). */
    pthread_mutex_t lock;

    ov_vocs_db_persistance *persistance;

    db_index index;

    struct {

        ov_value *domains;
        ov_value *state;

    } data;

    /* A hash checked for users without one, so they take as long as the
     * others - created with the first */
    ov_value *dummy_password;

    /* Failed checks of the current password of users who change their own
     * one ("db_update_password"), counted for the user: they are logged in,
     * so the throttle of the logins does not see them. */
    ov_auth_throttle *throttle;

    /* Hashes replaced at a login, see ov_vocs_db_rehashed */
    atomic_uint_fast64_t rehashed;

    /* Why the last change was refused, NULL: not known. See
     * ov_vocs_db_refused. */
    const char *refused;

    /* Ids of other scopes found in use by changes and verifications, counted
     * under the lock: whether an id is free tells whether another domain has
     * it, ov_vocs_db_api charges them as db_check_id_exists. */
    size_t id_collisions;

    /* Names an LDAP import never takes (array of strings, NULL: none), see
     * ov_vocs_db_set_ldap_reserved_users */
    ov_value *ldap_reserved;
};

/*----------------------------------------------------------------------------*/

typedef struct {

    ov_value *domains;
    db_index index;

    /* Why ov_vocs_db_txn_end refused the change, NULL if there is no more to
     * tell than that it failed */
    const char *refused;

} txn;

struct container_id {

    ov_vocs_db *db;
    const char *id;
    ov_value *out;

    const char *user;
};

/*----------------------------------------------------------------------------*/

static inline ov_vocs_db *db_lock(ov_vocs_db *self) {

    if (self)
        pthread_mutex_lock(&self->lock);

    return self;
}

static inline void db_unlock(ov_vocs_db **self) {

    if (*self)
        pthread_mutex_unlock(&(*self)->lock);
}

/* Lock the DB until the function returns. To be the first statement of a
 * function: no goto may skip it. self may be NULL (db_lock locks nothing
 * then, db_unlock unlocks nothing): the check of the arguments follows the
 * macro on purpose, it is no use of self before its check. The lock is
 * recursive (ov_vocs_db_create): a function with it may call another one. */
#define DB_LOCK(self)                                                          \
    ov_vocs_db *locked_db __attribute__((cleanup(db_unlock), unused)) =        \
        db_lock(self)

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNAL HELPERS (ov_vocs_db_core.c)
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_vocs_db_index_get_parent(const db_index *index,
                                      const ov_value *child);

bool ov_vocs_db_valid_id(const char *id);

bool ov_vocs_db_for_each_scope(ov_value *domains,
                               bool (*func)(ov_value *scope, void *data),
                               void *data);

bool ov_vocs_db_txn_begin(ov_vocs_db *self, txn *t);

bool ov_vocs_db_txn_end(ov_vocs_db *self, txn *t, bool ok);

bool ov_vocs_db_depth_valid(const ov_value *val, size_t level);

bool ov_vocs_db_i_replace_auth(ov_vocs_db *self, ov_value *data);

#define OV_VOCS_DB_REFUSED_CASE "id differs from another one only in case."
#define OV_VOCS_DB_REFUSED_ID "id not valid."
#define OV_VOCS_DB_REFUSED_EXISTS "id already in use."

/* Whether id is in use by an entity of any type (exactly this one) */
bool ov_vocs_db_i_id_in_use(ov_vocs_db *self, const char *id);

/* Whether a domain has an id which differs from id only in ASCII case */
bool ov_vocs_db_i_domain_differs_in_case(ov_vocs_db *self, const char *id);

/* Whether domain with the projects given would be refused by
 * ov_vocs_db_txn_end: the id of one of them differs from the one of another
 * only in ASCII case, and they are not in the DB that way already.
 * id: set to one of these, "" if there is none. */
bool ov_vocs_db_i_projects_differ_in_case(ov_vocs_db *self, const char *domain,
                                          const ov_value *projects, char *id,
                                          size_t size);

ov_dict *ov_vocs_db_get_index_dict(ov_vocs_db *self, ov_vocs_db_entity entity);

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNAL HELPERS (ov_vocs_db_entity.c)
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_vocs_db_get_create_object(ov_value *parent, const char *key);

bool ov_vocs_db_replace_copy(ov_value *parent, const char *key,
                             const ov_value *val);

bool ov_vocs_db_update_users(ov_value *parent, const ov_value *users);

bool ov_vocs_db_i_delete_entity(ov_vocs_db *self, ov_vocs_db_entity entity,
                                const char *id);

bool ov_vocs_db_i_update_entity_key(ov_vocs_db *self, ov_vocs_db_entity entity,
                                    const char *id, const char *key,
                                    const ov_value *val);

bool ov_vocs_db_i_delete_entity_key(ov_vocs_db *self, ov_vocs_db_entity entity,
                                    const char *id, const char *key);

bool ov_vocs_db_i_update_entity_item(ov_vocs_db *self, ov_vocs_db_entity entity,
                                     const char *id, const ov_value *val,
                                     ov_value **errors);

/* Copy of the entity without the members keys (NULL terminated) and without
 * any password, NULL if there is no such entity */
ov_value *ov_vocs_db_i_get_entity_without(ov_vocs_db *self,
                                          ov_vocs_db_entity entity,
                                          const char *id,
                                          const char *const *keys);

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNAL HELPERS (ov_vocs_db_state.c)
 *
 *      ------------------------------------------------------------------------
 */

/* Copy of the object src without the members keys (NULL terminated) */
ov_value *ov_vocs_db_copy_without(const ov_value *src,
                                  const char *const *keys);

/* ov_vocs_db_get_all_loops_incl_domain of the domains want returns true for.
 * want is called once for each domain with loops, with the DB locked. */
ov_value *ov_vocs_db_i_get_loops_of_domains(
    ov_vocs_db *self, bool (*want)(const char *domain, void *data),
    void *data);

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNAL HELPERS (ov_vocs_db_auth.c)
 *
 *      ------------------------------------------------------------------------
 */

/* user is admin of some domain or project (takes the lock itself) */
bool ov_vocs_db_is_admin(ov_vocs_db *self, const char *user);

ov_vocs_permission ov_vocs_db_permission_of(const ov_value *roles,
                                            const char *role);

bool ov_vocs_db_i_add_project_admin(ov_vocs_db *self, const char *project,
                                    const char *id);

bool ov_vocs_db_i_add_domain_admin(ov_vocs_db *self, const char *domain,
                                   const char *id);

/* True if user id is part of the domain (or project) scope: a user of the
 * domain or of one of its projects, of the project or of its domain */
bool ov_vocs_db_i_user_in_scope(ov_vocs_db *self, bool project,
                                const char *scope, const char *id);

ov_value *ov_vocs_db_i_hash_password(ov_vocs_db *self, const char *pass);

bool ov_vocs_db_i_set_password_hash(ov_vocs_db *self, const char *user,
                                    ov_value *hash);

/* ov_vocs_db_authenticate, upgrade false: the hash stays as it is, whatever
 * the config tells */
bool ov_vocs_db_i_authenticate(ov_vocs_db *self, const char *user,
                               const char *pass, bool upgrade);

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNAL HELPERS (ov_vocs_db_ldap.c)
 *
 *      ------------------------------------------------------------------------
 */

/* One of the names of ov_vocs_db_set_ldap_reserved_users (any ASCII case),
 * with the DB locked */
bool ov_vocs_db_i_is_ldap_reserved(const ov_vocs_db *self, const char *id);

bool ov_vocs_db_i_ldap_filter_users(ov_vocs_db *self, const char *domain_id,
                                    ov_value *users);

bool ov_vocs_db_i_ldap_filter_roles(ov_vocs_db *self, const char *domain_id,
                                    const ov_value *target_domain,
                                    ov_value *roles);

bool ov_vocs_db_i_ldap_import(ov_vocs_db *self, ov_ldap_config config,
                              bool (*authorize)(ov_vocs_db *, void *),
                              void *userdata, bool *authorized);

/* Mutual lifecycle detach between ov_vocs_db and ov_vocs_db_persistance */
void ov_vocs_db_i_detach_persistance(ov_vocs_db *self,
                                     ov_vocs_db_persistance *persistance);
void ov_vocs_db_persistance_i_detach_db(ov_vocs_db_persistance *self);
bool ov_vocs_db_persistance_i_enter(ov_vocs_db_persistance *self);
/* Write the auth data now (with the lock of the persistance) */
bool ov_vocs_db_persistance_i_save_auth(ov_vocs_db_persistance *self);
/* Save the auth data with the persistance of the DB, if it has one, now:
 * for changes which must not wait for the next snapshot (passwords, users
 * deleted, admins). Not to be called with the DB locked. @returns false if
 * there is a persistance which did not save. */
bool ov_vocs_db_i_save_auth(ov_vocs_db *self);
void ov_vocs_db_persistance_i_leave(ov_vocs_db_persistance *self);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_db_internal_h */
