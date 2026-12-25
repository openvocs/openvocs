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
        @file           ov_vocs_db_ldap.c
        @author         Markus Töpfer

        @ingroup        ov_vocs_db

        @brief          VOCS DB synchronous LDAP user and role import
                        (delegates directory fetch and merge to ov_ldap_import).

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_internal.h"

#include <strings.h>

#include <ov_ldap/ov_ldap_import.h>

/*---------------------------------------------------------------------------*/

struct container_ldap {

    ov_vocs_db *self;
    ov_value *scope_entities; // users or roles of the domain
    ov_value *drop;           // array of ids
};

/*---------------------------------------------------------------------------*/

struct reserved_check {
    const char *id;
    bool found;
};

static bool reserved_equal(size_t index, ov_value *item, void *data) {

    UNUSED(index);
    struct reserved_check *check = data;
    const char *name = ov_value_get_string(item);

    if (name && (0 == strcasecmp(name, check->id))) {
        check->found = true;
        return false; // found, stop
    }

    return true;
}

/* One of the names of ov_vocs_db_set_ldap_reserved_users. With the DB
 * locked. */
bool ov_vocs_db_i_is_ldap_reserved(const ov_vocs_db *self, const char *id) {

    struct reserved_check check = {.id = id};

    if (!self || !id || (0 == ov_value_array_count(self->ldap_reserved)))
        return false;

    ov_value_array_for_each(self->ldap_reserved, &check, reserved_equal);
    return check.found;
}

/* Collect user IDs that are invalid, reserved, or already owned by another
 * domain/project. */
static bool collect_foreign_users(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    UNUSED(val);
    struct container_ldap *c = data;

    bool invalid = !ov_vocs_db_valid_id(key) || ov_vocs_db_i_is_ldap_reserved(c->self, key);
    ov_value *entity = invalid ? NULL : ov_dict_get(c->self->index.users, key);

    if (invalid ||
        (entity && (ov_vocs_db_index_get_parent(&c->self->index, entity) !=
                    c->scope_entities))) {
        ov_value *str = ov_value_string(key);
        if (!str || !ov_value_array_push(c->drop, str)) {
            ov_value_free(str);
            return false;
        }
    }

    return true;
}

/*---------------------------------------------------------------------------*/

static bool collect_foreign_roles(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    UNUSED(val);
    struct container_ldap *c = data;

    if (!ov_vocs_db_valid_id(key)) {
        ov_value *str = ov_value_string(key);
        if (!str || !ov_value_array_push(c->drop, str)) {
            ov_value_free(str);
            return false;
        }
        return true;
    }

    if (c->scope_entities && ov_value_object_get(c->scope_entities, key))
        return true;

    if (ov_dict_get(c->self->index.roles, key)) {
        ov_value *str = ov_value_string(key);
        if (!str || !ov_value_array_push(c->drop, str)) {
            ov_value_free(str);
            return false;
        }
    }

    return true;
}

/*---------------------------------------------------------------------------*/

bool ov_vocs_db_i_ldap_filter_users(ov_vocs_db *self, const char *domain_id,
                                    ov_value *users) {

    if (!self || !domain_id || !users)
        return false;

    ov_value *live_domain = ov_value_object_get(self->data.domains, domain_id);
    if (!live_domain)
        return false;

    struct container_ldap c = {
        .self = self,
        .scope_entities = ov_value_object_get(live_domain, OV_KEY_USERS),
        .drop = ov_value_array(),
    };

    bool result =
        c.drop && ov_value_object_for_each(users, &c, collect_foreign_users);

    for (size_t i = 0; result && (i < ov_value_array_count(c.drop)); ++i) {

        const char *id = ov_value_get_string(ov_value_array_get(c.drop, i));
        ov_log_error("LDAP: user %s invalid, reserved (a user of the config "
                     "of the service) or in use by another domain, ignored",
                     ov_string_sanitize(id));
        ov_value_object_del(users, id);
    }

    c.drop = ov_value_free(c.drop);
    return result;
}

/*---------------------------------------------------------------------------*/

static bool ldap_update_users(ov_vocs_db *self, const char *domain_id,
                              ov_value *domain, ov_value *users) {

    /* The merge of the import of the thread (apply_ldap_result): a local
     * user (not flagged "ldap") is kept. This one dropped each user the
     * directory does not list, local users with their passwords too. */
    return ov_vocs_db_i_ldap_filter_users(self, domain_id, users) &&
           ov_ldap_import_merge_users(domain, users, false);
}

/*---------------------------------------------------------------------------*/

struct domain_user_check {
    const ov_value *domain_users;
    ov_value *drop;
};

static bool collect_non_domain_member(const char *key, ov_value *val,
                                      void *data) {

    if (!key)
        return true;
    UNUSED(val);
    struct domain_user_check *chk = data;

    if (ov_value_object_get(chk->domain_users, key))
        return true;

    ov_value *str = ov_value_string(key);
    if (!str || !ov_value_array_push(chk->drop, str)) {
        ov_value_free(str);
        return false;
    }
    return true;
}

static bool filter_role_members_to_domain(const char *key, ov_value *val,
                                          void *data) {

    if (!key)
        return true;

    const ov_value *domain_users = data;
    ov_value *members = ov_value_object_get(val, OV_KEY_USERS);
    if (!ov_value_is_object(members))
        return true;

    struct domain_user_check chk = {
        .domain_users = domain_users,
        .drop = ov_value_array(),
    };
    if (!chk.drop)
        return false;

    bool ok = ov_value_object_for_each(members, &chk, collect_non_domain_member);
    for (size_t i = 0; ok && (i < ov_value_array_count(chk.drop)); ++i) {
        const char *uid = ov_value_get_string(ov_value_array_get(chk.drop, i));
        ov_value_object_del(members, uid);
    }

    chk.drop = ov_value_free(chk.drop);
    return ok;
}

/*---------------------------------------------------------------------------*/

bool ov_vocs_db_i_ldap_filter_roles(ov_vocs_db *self, const char *domain_id,
                                    const ov_value *target_domain,
                                    ov_value *roles) {

    if (!self || !domain_id || !target_domain || !roles)
        return false;

    ov_value *live_domain = ov_value_object_get(self->data.domains, domain_id);
    if (!live_domain)
        return false;

    const ov_value *domain_users =
        ov_value_object_get(target_domain, OV_KEY_USERS);
    if (!ov_value_object_for_each(roles, (void *)domain_users,
                                  filter_role_members_to_domain))
        return false;

    struct container_ldap c = {
        .self = self,
        .scope_entities = ov_value_object_get(live_domain, OV_KEY_ROLES),
        .drop = ov_value_array(),
    };

    bool ok =
        c.drop && ov_value_object_for_each(roles, &c, collect_foreign_roles);

    for (size_t i = 0; ok && (i < ov_value_array_count(c.drop)); ++i) {
        const char *id = ov_value_get_string(ov_value_array_get(c.drop, i));
        ov_log_error("LDAP: role %s invalid or in use by another domain, ignored",
                     ov_string_sanitize(id));
        ov_value_object_del(roles, id);
    }

    c.drop = ov_value_free(c.drop);
    return ok;
}

/*---------------------------------------------------------------------------*/

static bool ldap_update_roles(ov_vocs_db *self, const char *domain_id,
                              ov_value *domain, ov_value *roles) {

    if (!ov_vocs_db_i_ldap_filter_roles(self, domain_id, domain, roles))
        return false;

    if (!ov_vocs_db_get_create_object(domain, OV_KEY_ROLES))
        return false;

    return ov_ldap_import_merge_roles(domain, roles, false);
}

/*---------------------------------------------------------------------------*/

bool ov_vocs_db_i_ldap_import(ov_vocs_db *self, ov_ldap_config config,
                              bool (*authorize)(ov_vocs_db *, void *),
                              void *userdata, bool *authorized) {

    bool result = false;
    txn t = {0};

    ov_value *users = NULL;
    ov_value *roles = NULL;

    if (authorized)
        *authorized = true;

    if (!self)
        goto done;

    if (authorize) {
        if (!ov_vocs_db_lock(self))
            goto done;
        bool allowed = authorize(self, userdata);
        bool exists =
            allowed && ov_vocs_db_entity_exists(self, OV_VOCS_DB_DOMAIN,
                                                config.domain);
        ov_vocs_db_unlock(self);
        if (!allowed) {
            if (authorized)
                *authorized = false;
            goto done;
        }
        if (!exists) {
            ov_log_error("LDAP import: unknown domain %s",
                         ov_string_sanitize(config.domain));
            goto done;
        }
    } else if (!ov_vocs_db_entity_exists(self, OV_VOCS_DB_DOMAIN,
                                         config.domain)) {
        ov_log_error("LDAP import: unknown domain %s",
                     ov_string_sanitize(config.domain));
        goto done;
    }

    if (!ov_ldap_import_fetch(&config, self->config.timeout.ldap_request_usec,
                              ov_vocs_db_valid_id, &users,
                              config.roles ? &roles : NULL)) {
        ov_log_error("failed to import LDAP directory - abort");
        goto done;
    }

    if (!ov_vocs_db_lock(self))
        goto done;

    if (authorize && !authorize(self, userdata)) {
        ov_vocs_db_unlock(self);
        if (authorized)
            *authorized = false;
        goto done;
    }

    if (ov_vocs_db_txn_begin(self, &t)) {

        ov_value *domain =
            ov_value_object_get(self->data.domains, config.domain);

        bool ok = domain &&
                  ldap_update_users(self, config.domain, domain, users) &&
                  (!roles ||
                   ldap_update_roles(self, config.domain, domain, roles));

        result = ov_vocs_db_txn_end(self, &t, ok);
    }

    ov_vocs_db_persistance *persistance = self->persistance;
    bool entered =
        result && persistance && ov_vocs_db_persistance_i_enter(persistance);

    ov_vocs_db_unlock(self);

    if (result && persistance) {
        if (!entered || !ov_vocs_db_persistance_save(persistance))
            result = false;
        if (entered)
            ov_vocs_db_persistance_i_leave(persistance);
    }

done:
    ov_arch_explicit_bzero(config.pass, sizeof(config.pass));
    users = ov_value_free(users);
    roles = ov_value_free(roles);
    return result;
}

/*---------------------------------------------------------------------------*/

bool ov_vocs_db_ldap_import(ov_vocs_db *self, ov_ldap_config config) {

    return ov_vocs_db_i_ldap_import(self, config, NULL, NULL, NULL);
}
