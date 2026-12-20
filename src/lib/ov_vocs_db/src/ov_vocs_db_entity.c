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
        @file           ov_vocs_db_entity.c
        @author         Markus Töpfer

        @ingroup        ov_vocs_db

        @brief          VOCS DB entity CRUD, verification, and update notifications.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      #Generic FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static void strip_passwords(ov_value *val);

static bool strip_member(const char *key, ov_value *val, void *data) {

    UNUSED(data);

    if (key)
        strip_passwords(val);

    return true;
}

static bool strip_item(size_t index, ov_value *val, void *data) {

    UNUSED(index);
    UNUSED(data);
    strip_passwords(val);
    return true;
}

/* Deletes every "password" in val, at any depth: passwords were deleted at
 * some places, so a domain's "users" or "projects" read with
 * ov_vocs_db_get_entity_key carried the password hashes of all its users */
static void strip_passwords(ov_value *val) {

    if (ov_value_is_object(val)) {

        ov_value_object_del(val, OV_KEY_PASSWORD);
        ov_value_object_for_each(val, NULL, strip_member);

    } else if (ov_value_is_array(val)) {

        ov_value_array_for_each(val, NULL, strip_item);
    }
}

/*----------------------------------------------------------------------------*/

static ov_value *lock_db_get(ov_vocs_db *self, const char *id,
                                  ov_dict *index) {

    ov_value *cpy = NULL;

    if (!self || !id || !index)
        goto error;

    ov_value *src = ov_dict_get(index, id);
    if (!src)
        goto done;

    ov_value_copy((void **)&cpy, src);

done:

    strip_passwords(cpy);
    return cpy;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Deletes an entity, references to it are dropped by ov_vocs_db_txn_end */
static bool db_delete(ov_vocs_db *self, const char *id,
                      ov_vocs_db_entity entity) {

    ov_value *src = ov_dict_get(ov_vocs_db_get_index_dict(self, entity), id);
    if (!src)
        return true;

    ov_value *parent = ov_vocs_db_index_get_parent(&self->index, src);
    if (!parent)
        return false;

    ov_value_object_del(parent, id);
    return true;
}

/*----------------------------------------------------------------------------*/

ov_vocs_db_parent ov_vocs_db_get_parent(ov_vocs_db *self,
                                        ov_vocs_db_entity entity,
                                        const char *id) {

    DB_LOCK(self);

    ov_vocs_db_parent result = {0};

    if (!self || !id)
        goto error;

    ov_dict *index = ov_vocs_db_get_index_dict(self, entity);
    if (!index)
        goto done;
    /*
        {
            "users": {},
            "roles": {},
            "loops": {},
            "projects" : {
                "id" : {
                    "users": {},
                    "roles": {},
                    "loops": {}
                }
            }
        }
    */
    ov_value *item = ov_dict_get(index, id);
    if (!item)
        goto done;

    if (entity == OV_VOCS_DB_DOMAIN) {
        result.scope = OV_VOCS_DB_SCOPE_DOMAIN;
        result.id = strdup(id);
        goto done;
    }

    ov_value *first_up =
        ov_vocs_db_index_get_parent(&self->index, item); // users, roles, loops, projects
    ov_value *second_up = first_up ? ov_vocs_db_index_get_parent(&self->index, first_up)
                                   : NULL;
    if (!second_up)
        goto done;

    /* A domain is a member of the domains. It was taken for one if it had
     * projects: the entities of a domain without were taken for those of a
     * project with the id of the domain - an admin of the project "B" of
     * domain A was taken for the admin of everything of domain B. */

    if (ov_vocs_db_index_get_parent(&self->index, second_up) == self->data.domains) {
        result.scope = OV_VOCS_DB_SCOPE_DOMAIN;
    } else {
        result.scope = OV_VOCS_DB_SCOPE_PROJECT;
    }

    const char *parent_id =
        ov_value_get_string(ov_value_pointer_get(second_up, "/" OV_KEY_ID));
    if (parent_id)
        result.id = strdup(parent_id);
done:

    return result;
error:
    return (ov_vocs_db_parent){0};
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_parent_clear(ov_vocs_db_parent *parent) {

    if (!parent)
        goto error;

    parent->id = ov_data_pointer_free(parent->id);
    parent->scope = 0;
    return true;

error:
    return false;
}
/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_entity(ov_vocs_db *self, ov_vocs_db_entity entity,
                                     const char *id) {

    DB_LOCK(self);

    if (!self || !id)
        goto error;
    ov_dict *index = ov_vocs_db_get_index_dict(self, entity);

    return lock_db_get(self, id, index);
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_user_is_of_domain(ov_vocs_db *self, const char *user,
                                  const char *domain) {

    DB_LOCK(self);

    if (!self || !user)
        return false;

    if (!domain && (1 != ov_value_object_count(self->data.domains)))
        return false;

    ov_value *entity = ov_dict_get(self->index.users, user);
    if (!entity)
        return false;

    // users -> domain -> domains
    ov_value *users = ov_vocs_db_index_get_parent(&self->index, entity);
    ov_value *owner =
        users ? ov_vocs_db_index_get_parent(&self->index, users) : NULL;

    if (!owner ||
        (ov_vocs_db_index_get_parent(&self->index, owner) != self->data.domains))
        return false;

    if (!domain)
        return true;

    const char *id = ov_value_get_string(ov_value_object_get(owner, OV_KEY_ID));

    return id && (0 == strcmp(id, domain));
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_user_is_ldap(ov_vocs_db *self, const char *user) {

    DB_LOCK(self);

    if (!self || !user)
        return false;

    ov_value *entity = ov_dict_get(self->index.users, user);

    return ov_value_is_true(ov_value_object_get(entity, OV_KEY_LDAP));
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_entity_domain(ov_vocs_db *self,
                                            ov_vocs_db_entity entity,
                                            const char *id) {

    DB_LOCK(self);

    ov_value *out = NULL;

    if (!self || !id)
        goto error;

    const char *domain_id = NULL;
    const char *project_id = NULL;

    ov_dict *index = ov_vocs_db_get_index_dict(self, entity);

    ov_value *src = ov_dict_get(index, id);
    if (!src)
        goto done;

    if (OV_VOCS_DB_DOMAIN == entity) {

        domain_id = ov_value_get_string(ov_value_object_get(src, OV_KEY_ID));

    } else {

        ov_value *parent = ov_vocs_db_index_get_parent(&self->index, src);
        if (!parent)
            goto done;

        ov_value *project_or_domain = ov_vocs_db_index_get_parent(&self->index, parent);
        if (!project_or_domain)
            goto done;

        ov_value *projects_or_root =
            ov_vocs_db_index_get_parent(&self->index, project_or_domain);
        if (!projects_or_root)
            goto done;

        ov_value *root = ov_vocs_db_index_get_parent(&self->index, projects_or_root);

        if (projects_or_root == self->data.domains) {

            domain_id = ov_value_get_string(
                ov_value_object_get(project_or_domain, OV_KEY_ID));

        } else {

            project_id = ov_value_get_string(
                ov_value_object_get(project_or_domain, OV_KEY_ID));

            domain_id = ov_value_get_string(ov_value_object_get(root, OV_KEY_ID));
        }
    }

    out = ov_value_object();
    if (!out)
        goto done;

    ov_value *val = ov_value_string(domain_id);
    if (!val || !ov_value_object_set(out, OV_KEY_DOMAIN, val)) {
        ov_value_free(val);
        goto error;
    }

    if (project_id) {
        val = ov_value_string(project_id);
        if (!val || !ov_value_object_set(out, OV_KEY_PROJECT, val)) {
            ov_value_free(val);
            goto error;
        }
    }

done:
    return out;
error:
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_entity_key(ov_vocs_db *self,
                                         ov_vocs_db_entity entity,
                                         const char *id, const char *key) {

    DB_LOCK(self);

    ov_value *result = ov_value_null();

    // key was not checked
    if (!self || !id || !key)
        goto error;

    // Never return password hash/salt objects directly
    if (0 == strcmp(key, OV_KEY_PASSWORD))
        goto done;

    ov_dict *index = ov_vocs_db_get_index_dict(self, entity);

    ov_value *item = ov_dict_get(index, id);
    if (!item)
        goto done;
    ov_value *data = ov_value_object_get(item, key);
    if (data) {
        result = ov_value_free(result);
        ov_value_copy((void **)&result, data);
    }

    // never a password, at whatever depth
    strip_passwords(result);

done:

    return result;
error:
    ov_value_free(result);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_delete_entity(ov_vocs_db *self, ov_vocs_db_entity entity,
                                const char *id) {

    DB_LOCK(self);

    txn t = {0};

    if (!self || !id || !ov_vocs_db_get_index_dict(self, entity))
        goto error;

    /* The id was deleted from the roles of every domain and project for a
     * role - the admin roles of all of them for "admin" -, a user from the
     * indexed roles only, so it stayed admin. The references to the entity
     * are dropped by ov_vocs_db_txn_end now. */

    if (!ov_vocs_db_txn_begin(self, &t))
        goto error;

    if (!ov_vocs_db_txn_end(self, &t, db_delete(self, id, entity)))
        goto error;

    /* The state of a deleted user, its credentials of WebAuthn too, went to
     * a new user of its id */
    if (OV_VOCS_DB_USER == entity)
        ov_value_object_del(self->data.state, id);

    return true;
error:
    return false;
}

bool ov_vocs_db_delete_entity(ov_vocs_db *self, ov_vocs_db_entity entity,
                              const char *id) {

    if (!ov_vocs_db_i_delete_entity(self, entity, id))
        return false;

    /* What is deleted is gone on disk now, not with the next snapshot:
     * after a crash in between a user was back, or a domain, project or
     * role with its admins and members. The deletion is made in memory
     * whether the save succeeds or not (true): a save which fails marks
     * the change, the next snapshot saves it (logged), as for
     * ov_vocs_db_set_password and the admins. */
    ov_vocs_db_i_save_auth(self);

    return true;
}

/*----------------------------------------------------------------------------*/

static ov_value *get_create_parent(ov_value *data, const char *key) {

    OV_ASSERT(data);
    OV_ASSERT(key);

    ov_value *parent = ov_value_object_get(data, key);

    if (!parent) {

        parent = ov_value_object();

        if (!ov_value_object_set(data, key, parent)) {
            parent = ov_value_free(parent);
            goto error;
        }
    }
    return parent;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *get_parent(ov_vocs_db *self, ov_vocs_db_entity entity,
                                 ov_vocs_db_scope scope, const char *scope_id) {

    OV_ASSERT(self);

    ov_value *data = NULL;
    ov_value *parent = NULL;

    switch (entity) {

    case OV_VOCS_DB_DOMAIN:

        if (scope != OV_VOCS_DB_SCOPE_DOMAIN)
            goto error;

        if (NULL == self->data.domains)
            self->data.domains = ov_value_object();

        parent = self->data.domains;

        goto done;
        break;

    default:
        break;
    }

    switch (scope) {

    case OV_VOCS_DB_SCOPE_PROJECT:

        data = ov_dict_get(self->index.projects, scope_id);
        if (!data)
            goto error;
        break;

    case OV_VOCS_DB_SCOPE_DOMAIN:

        data = ov_value_object_get(self->data.domains, scope_id);
        if (!data)
            goto error;
        break;
    }

    if (!data)
        goto error;

    switch (entity) {

    case OV_VOCS_DB_DOMAIN:

        if (scope != OV_VOCS_DB_SCOPE_DOMAIN)
            goto error;
        parent = self->data.domains;
        break;

    case OV_VOCS_DB_PROJECT:

        if (scope != OV_VOCS_DB_SCOPE_DOMAIN)
            goto error;
        OV_ASSERT(data);
        parent = get_create_parent(data, OV_KEY_PROJECTS);
        break;

    case OV_VOCS_DB_USER:

        OV_ASSERT(data);
        parent = get_create_parent(data, OV_KEY_USERS);
        break;

    case OV_VOCS_DB_LOOP:

        OV_ASSERT(data);
        parent = get_create_parent(data, OV_KEY_LOOPS);
        break;

    case OV_VOCS_DB_ROLE:

        parent = get_create_parent(data, OV_KEY_ROLES);
        break;

    default:
        break;
    }

done:
    return parent;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_create_entity(ov_vocs_db *self, ov_vocs_db_entity entity,
                              const char *id, ov_vocs_db_scope scope,
                              const char *scope_id) {

    DB_LOCK(self);

    txn t = {0};
    ov_value *out = NULL;

    if (!self || !id || !ov_vocs_db_get_index_dict(self, entity) || !ov_vocs_db_valid_id(id))
        goto error;

    // ids in use are refused by ov_vocs_db_txn_end

    if (!ov_vocs_db_txn_begin(self, &t))
        goto error;

    bool ok = false;

    ov_value *parent = get_parent(self, entity, scope, scope_id);

    /* A role "admin" replaced the existing one, which removed all admins of
     * the domain or project */
    if (!parent || ov_value_object_get(parent, id))
        goto done;

    out = ov_value_object();
    if (!out)
        goto done;

    ov_value *id_val = ov_value_string(id);
    if (!id_val || !ov_value_object_set(out, OV_KEY_ID, id_val)) {
        ov_value_free(id_val);
        goto done;
    }

    if (!ov_value_object_set(parent, id, out))
        goto done;

    out = NULL;
    ok = true;

done:
    out = ov_value_free(out);
    return ov_vocs_db_txn_end(self, &t, ok);

error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      UPDATES
 *
 *      Called within a transaction (ov_vocs_db_txn_begin/ov_vocs_db_txn_end), which checks the ids
 *      and drops references to entities, which do not exist anymore.
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_vocs_db_get_create_object(ov_value *parent,
                                        const char *key) {

    ov_value *obj = ov_value_object_get(parent, key);

    if (obj)
        return ov_value_is_object(obj) ? obj : NULL;

    obj = ov_value_object();

    if (!ov_value_object_set(parent, key, obj)) {
        obj = ov_value_free(obj);
        return NULL;
    }

    return obj;
}

/*----------------------------------------------------------------------------*/

struct container_users {

    ov_value *users;
    ov_list *list;
};

/*----------------------------------------------------------------------------*/

static bool add_user_to_drop(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;
    UNUSED(val);
    struct container_users *container = (struct container_users *)data;

    if (0 == ov_string_compare(key, "admin"))
        return true;

    if (ov_value_object_get(container->users, key))
        return true;

    return ov_list_push(container->list, (void *)key);
}

/*----------------------------------------------------------------------------*/

static bool drop_user(void *val, void *data) {

    ov_value *users = ov_value_cast(data);
    ov_value_object_del(users, val);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool update_user_key(const char *key, ov_value *val, void *data) {

    // the password is set with ov_vocs_db_set_password, LDAP by the import
    if (!key || (0 == strcmp(key, OV_KEY_PASSWORD)) ||
        (0 == strcmp(key, OV_KEY_LDAP)) || (0 == strcmp(key, OV_KEY_ID)))
        return true;

    return ov_vocs_db_replace_copy(data, key, val);
}

/*----------------------------------------------------------------------------*/

static bool add_new_user(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    ov_value *users = ov_value_cast(data);
    ov_value *user = ov_value_object_get(users, key);

    if (user)
        return !ov_value_is_object(val) || !ov_value_is_object(user) ||
               ov_value_object_for_each(val, user, update_user_key);

    ov_value *copy = NULL;

    if (!ov_value_copy((void **)&copy, val))
        goto error;

    /* A password given with a new user was stored: one of a user of
     * another domain, whose id was taken, was its password then.
     * Passwords are set with ov_vocs_db_set_password only, the LDAP flag
     * by the import (a client would turn a local user into one which logs
     * in with the directory). */
    if (ov_value_is_object(copy)) {
        ov_value_object_del(copy, OV_KEY_PASSWORD);
        ov_value_object_del(copy, OV_KEY_LDAP);
    }

    if (!ov_value_object_set(users, key, copy))
        goto error;

    return true;
error:
    copy = ov_value_free(copy);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Keeps the users of parent, which are in users (and their passwords), sets
 * the keys given for them (others are kept), drops the other users and adds
 * the new ones.
 *
 * An id in use by another domain or project was not refused: the user was
 * added a second time and replaced the other in the index. */
bool ov_vocs_db_update_users(ov_value *parent, const ov_value *users) {

    bool result = false;
    ov_list *list = NULL;

    if (!ov_value_is_object(users))
        goto error;

    ov_value *data = ov_vocs_db_get_create_object(parent, OV_KEY_USERS);
    if (!data)
        goto error;

    list = ov_linked_list_create((ov_list_config){0});
    if (!list)
        goto error;

    struct container_users container =
        (struct container_users){.users = (ov_value *)users, .list = list};

    if (!ov_value_object_for_each(data, &container, add_user_to_drop))
        goto error;

    if (!ov_list_for_each(list, data, drop_user))
        goto error;

    result = ov_value_object_for_each(users, data, add_new_user);

error:
    ov_list_free(list);
    return result;
}

/*----------------------------------------------------------------------------*/

/* Replaces the object at key of parent with a copy of val */
bool ov_vocs_db_replace_copy(ov_value *parent, const char *key,
                         const ov_value *val) {

    ov_value *copy = NULL;

    if (!ov_value_copy((void **)&copy, val))
        return false;

    if (ov_value_object_set(parent, key, copy))
        return true;

    copy = ov_value_free(copy);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool update_roles(ov_value *parent, const ov_value *roles) {

    if (!ov_value_is_object(roles))
        return false;

    return ov_vocs_db_replace_copy(parent, OV_KEY_ROLES, roles);
}

/*----------------------------------------------------------------------------*/

static bool update_loops(ov_value *parent, const ov_value *loops) {

    if (!ov_value_is_object(loops))
        return false;

    return ov_vocs_db_replace_copy(parent, OV_KEY_LOOPS, loops);
}

/*----------------------------------------------------------------------------*/

struct preserve_pw_ctx {
    const ov_value *old_users;
};

static bool preserve_user_password(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct preserve_pw_ctx *ctx = data;
    ov_value *new_user = ov_value_cast(val);
    if (!ov_value_is_object(new_user))
        return true;

    // Never accept externally supplied password hashes or LDAP flags via project updates
    ov_value_object_del(new_user, OV_KEY_PASSWORD);
    ov_value_object_del(new_user, OV_KEY_LDAP);

    const ov_value *old_user = ov_value_object_get(ctx->old_users, key);
    const ov_value *old_pw = ov_value_object_get(old_user, OV_KEY_PASSWORD);
    if (old_pw) {
        if (!ov_vocs_db_replace_copy(new_user, OV_KEY_PASSWORD, old_pw))
            return false;
    }

    const ov_value *old_ldap = ov_value_object_get(old_user, OV_KEY_LDAP);
    if (old_ldap) {
        if (!ov_vocs_db_replace_copy(new_user, OV_KEY_LDAP, old_ldap))
            return false;
    }

    return true;
}

static bool preserve_project_passwords(const char *key, ov_value *val,
                                       void *data) {

    if (!key)
        return true;

    const ov_value *old_projects = data;
    ov_value *new_project = ov_value_cast(val);
    if (!ov_value_is_object(new_project))
        return true;

    // Projects cannot have nested projects
    ov_value_object_del(new_project, OV_KEY_PROJECTS);

    ov_value *new_users = ov_value_object_get(new_project, OV_KEY_USERS);
    if (!ov_value_is_object(new_users))
        return true;

    const ov_value *old_project = ov_value_object_get(old_projects, key);
    struct preserve_pw_ctx ctx = {
        .old_users = ov_value_object_get(old_project, OV_KEY_USERS),
    };

    return ov_value_object_for_each(new_users, &ctx, preserve_user_password);
}

static bool update_domain_projects(ov_value *domain,
                                   const ov_value *projects) {

    if (!ov_value_is_object(projects))
        return false;

    const ov_value *old_projects =
        ov_value_object_get(domain, OV_KEY_PROJECTS);

    ov_value *copy = NULL;
    if (!ov_value_copy((void **)&copy, projects))
        return false;

    // Strip any incoming passwords at any depth, then restore existing user passwords
    strip_passwords(copy);

    if (!ov_value_object_for_each(copy, (void *)old_projects,
                                  preserve_project_passwords)) {
        copy = ov_value_free(copy);
        return false;
    }

    if (ov_value_object_set(domain, OV_KEY_PROJECTS, copy))
        return true;

    copy = ov_value_free(copy);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool update_scope(ov_vocs_db *self, ov_value *src, const char *id,
                         const char *key, const ov_value *val,
                         bool domain) {

    UNUSED(self);
    UNUSED(id);

    if (0 == strcmp(key, OV_KEY_PROJECTS)) {
        if (!domain)
            return false;
        return update_domain_projects(src, val);
    }

    if (0 == strcmp(key, OV_KEY_USERS))
        return ov_vocs_db_update_users(src, val);

    if (0 == strcmp(key, OV_KEY_ROLES))
        return update_roles(src, val);

    if (0 == strcmp(key, OV_KEY_LOOPS))
        return update_loops(src, val);

    if (0 == strcmp(key, OV_KEY_ID))
        return true;

    return ov_vocs_db_replace_copy(src, key, val);
}

static bool update_domain(ov_vocs_db *self, ov_value *src, const char *id,
                          const char *key, const ov_value *val) {

    return update_scope(self, src, id, key, val, true);
}

static bool update_project(ov_vocs_db *self, ov_value *src, const char *id,
                           const char *key, const ov_value *val) {

    return update_scope(self, src, id, key, val, false);
}

/*----------------------------------------------------------------------------*/

static bool update_entity(ov_vocs_db *self, ov_value *data, const char *id,
                          const char *key, const ov_value *val) {

    UNUSED(self);
    UNUSED(id);

    // The id of an entity is the key of its parent
    if (0 == strcmp(key, OV_KEY_ID))
        return true;

    /* The LDAP flag is set by the import only: who sets it on a local user
     * has it deleted by the next import, whatever his rights to delete it.
     * Kept as is, as an item read before is sent back with it. */
    if (0 == strcmp(key, OV_KEY_LDAP))
        return true;

    // Passwords are set with ov_vocs_db_set_password only
    if (0 == strcmp(key, OV_KEY_PASSWORD))
        return false;

    return ov_vocs_db_replace_copy(data, key, val);
}

static bool update_loop(ov_vocs_db *self, ov_value *data, const char *id,
                        const char *key, const ov_value *val) {

    UNUSED(self);
    UNUSED(id);

    if (0 == strcmp(key, OV_KEY_ID))
        return true;

    if (0 == strcmp(key, OV_KEY_PASSWORD))
        return false;

    return ov_vocs_db_replace_copy(data, key, val);
}

/*----------------------------------------------------------------------------*/

typedef bool (*update_func)(ov_vocs_db *db, ov_value *data, const char *id,
                            const char *key, const ov_value *val);

static update_func update_func_of(ov_vocs_db_entity entity) {

    switch (entity) {

    case OV_VOCS_DB_DOMAIN:
        return update_domain;

    case OV_VOCS_DB_PROJECT:
        return update_project;

    case OV_VOCS_DB_LOOP:
        return update_loop;

    case OV_VOCS_DB_USER:
    case OV_VOCS_DB_ROLE:
        return update_entity;

    default:
        return NULL;
    }
}

/*----------------------------------------------------------------------------*/

/* The id is the key of the parent, a password is set with
 * ov_vocs_db_set_password only, and a user's LDAP flag by the import only:
 * none of them is updated nor deleted as a key */
static bool key_changeable(ov_vocs_db_entity entity, const char *key) {

    if (!key || !update_func_of(entity))
        return false;

    if ((OV_VOCS_DB_USER == entity) && (0 == strcmp(key, OV_KEY_LDAP)))
        return false;

    return (0 != strcmp(key, OV_KEY_ID)) && (0 != strcmp(key, OV_KEY_PASSWORD));
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_update_entity_key(ov_vocs_db *self, ov_vocs_db_entity entity,
                                    const char *id, const char *key,
                                    const ov_value *val) {

    DB_LOCK(self);

    txn t = {0};

    if (!self || !id || !key || !val)
        goto error;

    if (!key_changeable(entity, key))
        goto error;

    update_func func = update_func_of(entity);

    if (!ov_dict_get(ov_vocs_db_get_index_dict(self, entity), id))
        goto error;

    if (!ov_vocs_db_txn_begin(self, &t))
        goto error;

    ov_value *data = ov_dict_get(ov_vocs_db_get_index_dict(self, entity), id);

    bool ok = data && func(self, data, id, key, val);

    /* Without verification: an id of another domain was taken, its user
     * replaced in the index. ov_vocs_db_txn_end refuses ids in use now. */

    if (!ov_vocs_db_txn_end(self, &t, ok))
        goto error;

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_update_entity_key(ov_vocs_db *self, ov_vocs_db_entity entity,
                                  const char *id, const char *key,
                                  const ov_value *val) {

    if (!ov_vocs_db_i_update_entity_key(self, entity, id, key, val))
        return false;

    // saved at once (unlocked) as a deletion: an update removes members too
    ov_vocs_db_i_save_auth(self);
    return true;
}

bool ov_vocs_db_i_delete_entity_key(ov_vocs_db *self, ov_vocs_db_entity entity,
                                    const char *id, const char *key) {

    DB_LOCK(self);

    txn t = {0};

    if (!self || !id || !key || !ov_vocs_db_get_index_dict(self, entity))
        goto error;

    /* A password was deleted here, which update refused */
    if (!key_changeable(entity, key))
        goto error;

    if (!ov_dict_get(ov_vocs_db_get_index_dict(self, entity), id))
        goto error;

    if (!ov_vocs_db_txn_begin(self, &t))
        goto error;

    ov_value *data = ov_dict_get(ov_vocs_db_get_index_dict(self, entity), id);

    // a key which is not set is deleted
    bool ok = data && (!ov_value_object_get(data, key) ||
                       ov_value_object_del(data, key));

    if (!ov_vocs_db_txn_end(self, &t, ok))
        goto error;

    return true;

error:
    return false;
}

bool ov_vocs_db_delete_entity_key(ov_vocs_db *self, ov_vocs_db_entity entity,
                                  const char *id, const char *key) {

    if (!ov_vocs_db_i_delete_entity_key(self, entity, id, key))
        return false;

    /* Saved now as ov_vocs_db_delete_entity does: the members of a role
     * (its key "users"), the roles or admins of a domain or project, were
     * back after a crash before the next snapshot. Not saved, the change
     * is marked and left to the next snapshot (logged).
     *
     * Each deletion encodes and hashes all of auth, and writes it if it
     * changed (a key which was not there writes nothing, see the digest
     * of ov_vocs_db_persistance_i_save_auth). Not batched on purpose: the
     * keys are deleted by administrators, one request at a time; batched,
     * a deletion acknowledged was lost with a crash before the batch. */
    ov_vocs_db_i_save_auth(self);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool id_error(ov_value **errors, const char *key,
                     const char *message) {

    if (!errors)
        return false;

    if (!*errors)
        *errors = ov_value_object();

    ov_value *val = ov_value_string(message);
    if (!ov_value_object_set(*errors, key, val))
        val = ov_value_free(val);

    return false;
}

/*----------------------------------------------------------------------------*/

/* The id of value, if any, must be id. A number as id crashed strcmp. */
static bool verify_entity_id(const char *id, const ov_value *value,
                             ov_value **errors) {

    const ov_value *val = ov_value_object_get(value, OV_KEY_ID);
    if (!val)
        return true;

    const char *id_set = ov_value_get_string(val);

    if (!id_set || (0 != strcmp(id_set, id)))
        return id_error(errors, OV_KEY_ID, "id does not match");

    return true;
}

/*----------------------------------------------------------------------------*/

static bool verify_user(ov_vocs_db *self, const char *id,
                        const ov_value *value, ov_value **errors) {

    UNUSED(self);

    if (!verify_entity_id(id, value, errors))
        return false;

    if (ov_value_pointer_get(value, "/" OV_KEY_PASSWORD))
        return id_error(errors, OV_KEY_PASSWORD, "user password contained.");

    return true;
}

/*----------------------------------------------------------------------------*/

static bool verify_role(ov_vocs_db *self, const char *id,
                        const ov_value *value, ov_value **errors) {

    UNUSED(self);
    return verify_entity_id(id, value, errors);
}

/*----------------------------------------------------------------------------*/

struct container_verify {

    ov_vocs_db *db;
    ov_value const *data;
    ov_value *err;
};

/*----------------------------------------------------------------------------*/

static bool verify_id(struct container_verify *container, const char *key,
                      ov_dict *index, const char *error_msg) {

    /* 1 check if id is some self owned id */
    if (ov_value_object_get(container->data, key))
        return true;

    /* 2 check if id is in use somewhere else */
    if (ov_dict_is_set(index, key) || !ov_vocs_db_valid_id(key))
        return id_error(&container->err, key, error_msg);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool verify_user_id(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct container_verify *container = (struct container_verify *)data;

    if (!ov_value_is_object(val))
        return id_error(&container->err, key, "no object");

    return verify_id(container, key, container->db->index.users,
                     "user id already in use.");
}

/*----------------------------------------------------------------------------*/

static bool verify_role_id(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct container_verify *container = (struct container_verify *)data;

    if (!ov_value_is_object(val))
        return id_error(&container->err, key, "no object");

    if (0 == strcmp(key, OV_KEY_DATA))
        return id_error(&container->err, key, "reserved role id.");

    // every scope has an admin role of its own
    if (0 == strcmp(key, OV_KEY_ADMIN))
        return true;

    return verify_id(container, key, container->db->index.roles,
                     "role id already in use.");
}

/*----------------------------------------------------------------------------*/

static bool verify_loop_id(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct container_verify *container = (struct container_verify *)data;

    if (!ov_value_is_object(val))
        return id_error(&container->err, key, "no object");

    return verify_id(container, key, container->db->index.loops,
                     "loop id already in use.");
}

/*----------------------------------------------------------------------------*/

static bool verify_section(struct container_verify *container,
                           const ov_value *value,
                           const ov_value *current, const char *key,
                           bool (*func)(const char *, ov_value *, void *)) {

    const ov_value *data = ov_value_object_get(value, key);

    if (!data)
        return true;

    if (!ov_value_is_object(data))
        return id_error(&container->err, key, "no object");

    container->data = ov_value_object_get(current, key);
    return ov_value_object_for_each(data, container, func);
}

/*----------------------------------------------------------------------------*/

/* users, roles and loops of value MUST be contained in scope already, or
 * not be in use */
static bool verify_scope(struct container_verify *container,
                         const ov_value *current,
                         const ov_value *value) {

    return verify_section(container, value, current, OV_KEY_USERS,
                          verify_user_id) &&
           verify_section(container, value, current, OV_KEY_ROLES,
                          verify_role_id) &&
           verify_section(container, value, current, OV_KEY_LOOPS,
                          verify_loop_id);
}

/*----------------------------------------------------------------------------*/

static bool verify_project(ov_vocs_db *self, const char *id,
                           const ov_value *value, ov_value **errors) {

    struct container_verify container =
        (struct container_verify){.db = self, .err = NULL, .data = NULL};

    bool result =
        verify_entity_id(id, value, &container.err) &&
        verify_scope(&container, ov_dict_get(self->index.projects, id), value);

    if (errors) {
        ov_value_free(*errors);
        *errors = container.err;
    } else {
        container.err = ov_value_free(container.err);
    }

    return result;
}

/*----------------------------------------------------------------------------*/

static bool verify_project_id(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct container_verify *container = (struct container_verify *)data;
    const ov_value *projects = container->data;

    if (!ov_value_is_object(val))
        return id_error(&container->err, (const char *)key, "no object");

    /* Check project ownership BEFORE inspecting its contents */
    if (!verify_id(container, (const char *)key, container->db->index.projects,
                   "project id already in use."))
        return false;

    ov_value *err = NULL;
    bool ok = verify_project(container->db, (const char *)key, val, &err);

    if (err) {
        container->err = ov_value_free(container->err);
        container->err = err;
    }

    container->data = projects;
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool verify_domain(ov_vocs_db *self, const char *id,
                          const ov_value *value, ov_value **errors) {

    struct container_verify container =
        (struct container_verify){.db = self, .err = NULL, .data = NULL};

    ov_value *domain = ov_dict_get(self->index.domains, id);

    bool result = verify_entity_id(id, value, &container.err) &&
                  verify_scope(&container, domain, value) &&
                  verify_section(&container, value, domain, OV_KEY_PROJECTS,
                                 verify_project_id);

    if (errors) {
        ov_value_free(*errors);
        *errors = container.err;
    } else {
        container.err = ov_value_free(container.err);
    }

    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_verify_entity_item(ov_vocs_db *self, ov_vocs_db_entity entity,
                                   const char *id, const ov_value *val,
                                   ov_value **errors) {

    DB_LOCK(self);

    if (!self || !id || !val)
        goto error;

    if (!ov_value_is_object(val))
        return id_error(errors, id, "no object");

    switch (entity) {

    case OV_VOCS_DB_DOMAIN:
        return verify_domain(self, id, val, errors);

    case OV_VOCS_DB_PROJECT:
        return verify_project(self, id, val, errors);

    case OV_VOCS_DB_USER:
        return verify_user(self, id, val, errors);

    case OV_VOCS_DB_LOOP:
    case OV_VOCS_DB_ROLE:
        return verify_role(self, id, val, errors);

    default:
        break;
    }

error:
    return false;
}

/*----------------------------------------------------------------------------*/

struct container_db {

    ov_vocs_db *db;
    const char *id;
    ov_value *data;
    update_func func;
};

/*----------------------------------------------------------------------------*/

static bool update_key_val(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct container_db *c = (struct container_db *)data;
    if (!c || !val)
        return false;

    return c->func(c->db, c->data, c->id, (const char *)key,
                   ov_value_cast(val));
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_update_entity_item(ov_vocs_db *self, ov_vocs_db_entity entity,
                                     const char *id, const ov_value *val,
                                     ov_value **errors) {

    DB_LOCK(self);

    txn t = {0};
    struct container_db c = {0};

    if (!ov_vocs_db_verify_entity_item(self, entity, id, val, errors))
        goto error;

    update_func func = update_func_of(entity);
    if (!func)
        goto error;

    if (!ov_dict_get(ov_vocs_db_get_index_dict(self, entity), id)) {
        id_error(errors, id, "ID not found.");
        goto error;
    }

    if (!ov_vocs_db_txn_begin(self, &t))
        goto error;

    c = (struct container_db){.db = self,
                              .id = id,
                              .data =
                                  ov_dict_get(ov_vocs_db_get_index_dict(self, entity), id),
                              .func = func};

    bool ok = ov_value_object_for_each(val, &c, update_key_val);

    /* A failed update was applied as far as it got, and reported */
    if (!ov_vocs_db_txn_end(self, &t, ok)) {
        id_error(errors, id, t.refused ? t.refused : "update failed.");
        goto error;
    }

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_update_entity_item(ov_vocs_db *self, ov_vocs_db_entity entity,
                                   const char *id, const ov_value *val,
                                   ov_value **errors) {

    if (!ov_vocs_db_i_update_entity_item(self, entity, id, val, errors))
        return false;

    // saved at once (unlocked) as ov_vocs_db_update_entity_key
    ov_vocs_db_i_save_auth(self);
    return true;
}
