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
        @file           ov_vocs_db_auth.c
        @author         Markus Töpfer

        @ingroup        ov_vocs_db

        @brief          VOCS DB authentication, passwords, RBAC, and admin authorization.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      AUTHENTICATION FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_vocs_db_i_hash_password(ov_vocs_db *self, const char *pass) {

    if (!self || !pass || (0 == pass[0]))
        return NULL;

    return ov_password_hash(pass, self->config.password.params,
                            self->config.password.length);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_set_password_hash(ov_vocs_db *self, const char *user,
                                    ov_value *hash) {

    DB_LOCK(self);

    if (!self || !user || !hash)
        return false;

    ov_value *data = ov_dict_get(self->index.users, user);
    return data && ov_value_object_set(data, OV_KEY_PASSWORD, hash);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_set_password(ov_vocs_db *self, const char *user,
                             const char *pass) {

    bool result = false;

    // An empty password was stored, and logged in
    if (!self || !user || !pass || (0 == pass[0]))
        goto error;

    // not locked while the key is derived, which takes long
    if (!ov_vocs_db_entity_exists(self, OV_VOCS_DB_USER, user))
        goto done;

    ov_value *val = ov_vocs_db_i_hash_password(self, pass);

    if (!val)
        goto done;

    if (!ov_vocs_db_lock(self)) {
        val = ov_value_free(val);
        goto done;
    }

    // may be deleted meanwhile
    result = ov_vocs_db_i_set_password_hash(self, user, val);

    ov_vocs_db_unlock(self);

    if (!result)
        val = ov_value_free(val);

    /* Saved now, not with the next snapshot: after a crash in between the
     * old password was the valid one again. */
    if (result)
        ov_vocs_db_i_save_auth(self);

done:

    return result;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* With the DB locked: the hash of user, NULL if there is none */
static const ov_value *password_hash_of(const ov_vocs_db *self,
                                        const char *user) {

    const ov_value *hash = ov_value_object_get(
        ov_dict_get(self->index.users, user), OV_KEY_PASSWORD);

    if (hash && ov_value_is_object(hash) &&
        ov_value_is_string(ov_value_object_get(hash, OV_AUTH_KEY_HASH)) &&
        ov_value_is_string(ov_value_object_get(hash, OV_AUTH_KEY_SALT)))
        return hash;

    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *copy_password_hash(ov_vocs_db *self, const char *user) {

    DB_LOCK(self);

    ov_value *out = NULL;
    const ov_value *hash = password_hash_of(self, user);

    if (hash)
        ov_value_copy((void **)&out, hash);

    return out;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_password_hash(ov_vocs_db *self, const char *user,
                                            bool *known) {

    ov_value *out = NULL;

    if (!self || !user || !known)
        return NULL;

    if (!ov_vocs_db_lock(self))
        return NULL;

    const ov_value *hash = password_hash_of(self, user);

    if (hash) {
        *known = true;
        ov_value_copy((void **)&out, hash);
        ov_vocs_db_unlock(self);
        return out;
    }

    *known = false;

    if (self->dummy_password) {
        ov_value_copy((void **)&out, self->dummy_password);
        ov_vocs_db_unlock(self);
        return out;
    }

    /* Unknown users, and users without password, were refused at once,
     * known ones after the key derivation of their hash: the time told
     * which users exist. A hash, which matches no password, is computed
     * outside DB_LOCK so slow key derivation does not stall other DB callers. */

    ov_password_hash_parameter params = self->config.password.params;
    size_t length = self->config.password.length;

    ov_vocs_db_unlock(self);

    char random[33] = {0};
    for (size_t i = 0; i < 32; ++i) {
        random[i] = 'a' + (char)ov_random_range(0, 25);
    }

    ov_value *dummy = ov_password_hash(random, params, length);
    ov_arch_explicit_bzero(random, sizeof(random));

    if (!ov_vocs_db_lock(self)) {
        dummy = ov_value_free(dummy);
        return NULL;
    }

    if (!self->dummy_password) {
        self->dummy_password = dummy;
    } else {
        dummy = ov_value_free(dummy);
    }

    if (self->dummy_password)
        ov_value_copy((void **)&out, self->dummy_password);

    ov_vocs_db_unlock(self);
    return out;
}

/*----------------------------------------------------------------------------*/

ov_vocs_db_password_check ov_vocs_db_check_password(ov_vocs_db *self,
                                                    const char *user,
                                                    const char *pass) {

    if (!self || !user || !pass)
        return OV_VOCS_DB_PASSWORD_TOO_SHORT;

    // characters, not bytes: each one starts with a byte which is not 10xxxxxx
    size_t chars = 0;

    for (const char *c = pass; *c; c++)
        if (0x80 != (0xC0 & (unsigned char)*c))
            chars++;

    if (chars < self->config.password.min_length)
        return OV_VOCS_DB_PASSWORD_TOO_SHORT;

    if (0 == strcasecmp(user, pass))
        return OV_VOCS_DB_PASSWORD_IS_USER;

    return OV_VOCS_DB_PASSWORD_OK;
}

/*----------------------------------------------------------------------------*/

/* Replace the hash checked of user by one of the parameters of today. pass
 * is the password of it. */
static void upgrade_password_hash(ov_vocs_db *self, const char *user,
                                  const char *pass, const ov_value *checked) {

    // not locked: this takes long
    ov_value *hash = ov_vocs_db_i_hash_password(self, pass);

    if (!hash || !ov_vocs_db_lock(self)) {
        hash = ov_value_free(hash);
        return;
    }

    // the password may be another one meanwhile, or the user gone
    const ov_value *now = ov_value_object_get(
        ov_dict_get(self->index.users, user), OV_KEY_PASSWORD);

    bool set = now && ov_value_equals(now, checked) &&
               ov_vocs_db_i_set_password_hash(self, user, hash);

    ov_vocs_db_unlock(self);

    if (!set) {
        hash = ov_value_free(hash);
        return;
    }

    ov_log_info("password hash of user %s replaced by one of the current "
                "parameters",
                user);

    // the control distributes it, see ov_vocs_db_rehashed
    atomic_fetch_add(&self->rehashed, 1);

    // as with ov_vocs_db_set_password
    ov_vocs_db_i_save_auth(self);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_authenticate(ov_vocs_db *self, const char *user,
                               const char *pass, bool upgrade) {

    if (!self || !user || !pass)
        return false;

    /* An empty password is none, it is checked like the one of an unknown
     * user. Whoever has no hash, or a weak one, takes as long as the others
     * (see ov_password_is_valid_padded). */
    ov_value *hash = (0 == pass[0]) ? NULL : copy_password_hash(self, user);

    // not locked: this takes long
    bool valid = ov_password_is_valid_padded(
        pass, hash, self->config.password.params, self->config.password.length);

    if (valid && upgrade && !self->config.password.no_upgrade &&
        ov_password_needs_rehash(hash, self->config.password.params,
                                 self->config.password.length))
        upgrade_password_hash(self, user, pass, hash);

    /* (after the derivation, whoever logs in is told the same as for a wrong
     * password) */
    if (hash && !ov_password_algorithm_known(hash))
        ov_log_error("DB: the password of user %s is stored with the algorithm "
                     "%s, which this version does not know: it is of a later "
                     "version. Use that version, or set a new password.",
                     ov_string_sanitize(user),
                     ov_string_sanitize(ov_value_get_string(
                         ov_value_object_get(hash, OV_AUTH_KEY_ALGORITHM))));

    hash = ov_value_free(hash);

    return valid;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_authenticate(ov_vocs_db *self, const char *user,
                             const char *pass) {

    return ov_vocs_db_i_authenticate(self, user, pass, true);
}

/*----------------------------------------------------------------------------*/

struct container_admin {

    const char *user;
    bool admin;
};

static bool is_admin_of_scope(ov_value *scope, void *data) {

    struct container_admin *c = data;

    if (ov_vocs_json_is_admin_user(scope, c->user))
        c->admin = true;

    // stop at the first
    return !c->admin;
}

/* user is admin of some domain or project. Takes the lock of the DB itself
 * (recursive: callers which hold it already, as ov_vocs_db_authorize, may
 * call it as well) instead of relying on the caller to hold it */
bool ov_vocs_db_is_admin(ov_vocs_db *self, const char *user) {

    DB_LOCK(self);

    if (!self || !user) return false;

    struct container_admin c = {.user = user, .admin = false};

    ov_vocs_db_for_each_scope(self->data.domains, is_admin_of_scope, &c);
    return c.admin;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_authorize(ov_vocs_db *self, const char *user,
                          const char *role) {

    DB_LOCK(self);

    bool result = false;

    if (!self || !user || !role)
        goto error;

    ov_value *user_data = ov_dict_get(self->index.users, user);
    if (!user_data)
        goto done;

    /* "admin" was the admin role of the scope indexed last: an admin of
     * one domain was authorized as admin for the loops granted to "admin"
     * in all scopes, an admin of others was not. Now any admin is
     * authorized as "admin", which grants no loop. */
    if (0 == strcmp(role, OV_KEY_ADMIN))
        return ov_vocs_db_is_admin(self, user);

    ov_value *role_data = ov_dict_get(self->index.roles, role);
    if (!role_data)
        goto done;

    ov_value const *users = ov_value_pointer_get(role_data, "/" OV_KEY_USERS);
    if (ov_value_object_get(users, user))
        result = true;

done:
    return result;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* Permission of the member role of the roles of a loop: true send, false
 * receive. Other values were receive for the loops exported, none for the
 * check of a permission. */
ov_vocs_permission ov_vocs_db_permission_of(const ov_value *roles,
                                        const char *role) {

    // "admin" is no role of loops
    if (0 == strcmp(role, OV_KEY_ADMIN))
        return OV_VOCS_NONE;

    ov_value *data = ov_value_object_get(roles, role);

    if (ov_value_is_true(data))
        return OV_VOCS_SEND;

    if (ov_value_is_false(data))
        return OV_VOCS_RECV;

    return OV_VOCS_NONE;
}

/*----------------------------------------------------------------------------*/

ov_vocs_permission ov_vocs_db_get_permission(ov_vocs_db *self, const char *role,
                                             const char *loop) {

    DB_LOCK(self);

    if (!self || !role || !loop)
        return OV_VOCS_NONE;

    ov_value *loop_data = ov_dict_get(self->index.loops, loop);

    return ov_vocs_db_permission_of(ov_value_object_get(loop_data, OV_KEY_ROLES), role);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ADMIN FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static bool authorize_domain_admin(ov_vocs_db *self, const char *user,
                                   const char *id) {

    OV_ASSERT(self);
    OV_ASSERT(user);

    if (!ov_dict_get(self->index.users, user))
        return false;

    ov_value *domain = ov_dict_get(self->index.domains, id);
    return ov_vocs_json_is_admin_user(domain, user);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_authorize_domain_admin(ov_vocs_db *self, const char *user,
                                       const char *id) {

    DB_LOCK(self);

    bool result = false;

    if (!self || !user || !id)
        goto error;

    result = authorize_domain_admin(self, user, id);

    return result;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool authorize_project_admin(ov_vocs_db *self, const char *user,
                                    const char *id) {

    bool result = false;

    if (!ov_dict_get(self->index.users, user))
        goto done;

    ov_value *project = ov_dict_get(self->index.projects, id);
    if (!project)
        goto done;

    result = ov_vocs_json_is_admin_user(project, user);
    if (result)
        goto done;

    ov_value *projects = ov_vocs_db_index_get_parent(&self->index, project);
    if (!projects)
        goto done;

    ov_value *domain = ov_vocs_db_index_get_parent(&self->index, projects);
    if (!domain)
        goto done;

    result = authorize_domain_admin(self, user, ov_vocs_json_get_id(domain));

done:
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_authorize_project_admin(ov_vocs_db *self, const char *user,
                                        const char *id) {

    DB_LOCK(self);

    bool result = false;

    if (!self || !user || !id)
        goto error;

    result = authorize_project_admin(self, user, id);

    return result;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* Adds user id to the admin role of scope. The admin role was not checked
 * to be an object (leaked then), nor the user to exist. */
static bool add_admin(ov_vocs_db *self, ov_value *scope, const char *id) {

    if (!scope || !ov_dict_get(self->index.users, id))
        return false;

    ov_value *roles = ov_vocs_db_get_create_object(scope, OV_KEY_ROLES);
    ov_value *admin = ov_vocs_db_get_create_object(roles, OV_KEY_ADMIN);

    if (admin && !ov_value_object_get(admin, OV_KEY_ID)) {
        ov_value *id_str = ov_value_string(OV_KEY_ADMIN);
        if (!id_str || !ov_value_object_set(admin, OV_KEY_ID, id_str)) {
            ov_value_free(id_str);
            return false;
        }
    }

    ov_value *users = ov_vocs_db_get_create_object(admin, OV_KEY_USERS);
    if (!users)
        return false;

    ov_value *val = ov_value_null();

    if (ov_value_object_set(users, id, val))
        return true;

    val = ov_value_free(val);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool add_scope_admin(ov_vocs_db *self, bool project, const char *scope,
                            const char *id) {

    DB_LOCK(self);

    if (!self || !scope || !id)
        return false;

    return add_admin(self,
                     ov_dict_get(project ? self->index.projects
                                         : self->index.domains,
                                 scope),
                     id);
}

/*----------------------------------------------------------------------------*/

/* The domain or project the users container of a user belongs to */
static ov_value *scope_of(const db_index *index, const ov_value *entity) {

    return ov_vocs_db_index_get_parent(
        index, ov_vocs_db_index_get_parent(index, entity));
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_user_in_scope(ov_vocs_db *self, bool project,
                                const char *scope, const char *id) {

    DB_LOCK(self);

    if (!self || !scope || !id) return false;

    ov_value *target = ov_dict_get(
        project ? self->index.projects : self->index.domains, scope);
    ov_value *user = ov_dict_get(self->index.users, id);
    if (!target || !user) return false;

    ov_value *home = scope_of(&self->index, user);
    if (!home) return false;
    if (home == target) return true;

    /* users of a domain belong to its projects, and the users of a project
     * to its domain */
    if (project) return home == scope_of(&self->index, target);
    return target == scope_of(&self->index, home);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_add_project_admin(ov_vocs_db *self, const char *project,
                                    const char *id) {

    return add_scope_admin(self, true, project, id);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_add_project_admin(ov_vocs_db *self, const char *project,
                                  const char *id) {

    if (!ov_vocs_db_i_add_project_admin(self, project, id))
        return false;

    // who is admin is saved now (unlocked), not with the next snapshot
    ov_vocs_db_i_save_auth(self);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_add_domain_admin(ov_vocs_db *self, const char *domain,
                                   const char *id) {

    return add_scope_admin(self, false, domain, id);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_add_domain_admin(ov_vocs_db *self, const char *domain,
                                 const char *id) {

    if (!ov_vocs_db_i_add_domain_admin(self, domain, id))
        return false;

    // who is admin is saved now (unlocked), not with the next snapshot
    ov_vocs_db_i_save_auth(self);
    return true;
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static bool get_admin_domains(const void *key, void *val, void *data) {

    if (!key)
        return true;

    const char *id = (const char *)key;
    UNUSED(val);

    struct container_id *c = (struct container_id *)data;

    OV_ASSERT(c->db);
    OV_ASSERT(c->id);
    OV_ASSERT(c->out);

    if (authorize_domain_admin(c->db, c->id, id)) {

        ov_value *str = ov_value_string(id);
        if (!str || !ov_value_array_push(c->out, str)) {
            ov_value_free(str);
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_admin_domains(ov_vocs_db *self,
                                            const char *user) {

    DB_LOCK(self);

    if (!self || !user)
        goto error;

    ov_value *out = ov_value_array();
    if (!out)
        goto error;

    struct container_id c =
        (struct container_id){.id = user, .db = self, .out = out};

    if (!ov_dict_for_each(self->index.domains, &c, get_admin_domains)) {
        out = ov_value_free(out);
        goto error;
    }

    return out;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool get_admin_projects(const void *key, void *value, void *data) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!key)
        return true;

    const char *id = (const char *)key;

    struct container_id *c = (struct container_id *)data;

    OV_ASSERT(c->db);
    OV_ASSERT(c->id);
    OV_ASSERT(c->out);

    if (authorize_project_admin(c->db, c->id, id)) {

        ov_value *project = ov_value_cast(value);

        const char *domain_id =
            ov_vocs_json_get_domain_id(c->db->data.domains, project);
        const char *project_id = ov_vocs_json_get_id(project);
        const char *project_name = ov_vocs_json_get_name(project);

        out = ov_value_object();

        if (project_id) {
            val = ov_value_string(project_id);
        } else {
            val = ov_value_null();
        }
        if (!ov_value_object_set(out, OV_KEY_ID, val))
            goto error;

        if (domain_id) {
            val = ov_value_string(domain_id);
        } else {
            val = ov_value_null();
        }
        if (!ov_value_object_set(out, OV_KEY_DOMAIN, val))
            goto error;

        if (project_name) {
            val = ov_value_string(project_name);
        } else {
            val = ov_value_null();
        }
        if (!ov_value_object_set(out, OV_KEY_NAME, val))
            goto error;
        val = NULL;

        if (!ov_value_object_set(c->out, id, out))
            goto error;
    }

    return true;
error:
    ov_value_free(val);
    ov_value_free(out);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_admin_projects(ov_vocs_db *self,
                                             const char *user) {

    DB_LOCK(self);

    if (!self || !user)
        goto error;

    ov_value *out = ov_value_object();
    if (!out)
        goto error;

    struct container_id c =
        (struct container_id){.id = user, .db = self, .out = out};

    if (!ov_dict_for_each(self->index.projects, &c, get_admin_projects)) {
        out = ov_value_free(out);
        goto error;
    }

    return out;

error:
    return NULL;
}
