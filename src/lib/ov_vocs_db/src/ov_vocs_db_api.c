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
        @file           ov_vocs_db_api.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "../include/ov_vocs_db_api.h"
#include "../include/ov_vocs_db_changes.h"

#include "ov_vocs_db_internal.h"

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <ov_value/ov_value_api.h>

#include <ov_base/ov_time.h>

#include <pthread.h>
#include <string.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      HELPER
 *
 *      ------------------------------------------------------------------------
 */

const char *ov_vocs_db_api_error_desc(uint64_t code) {

    switch (code) {

        case OV_ERROR_CODE_PARAMETER_ERROR:
            return OV_ERROR_DESC_PARAMETER_ERROR;
        case OV_ERROR_CODE_AUTH:
            return OV_ERROR_DESC_AUTH;
        case OV_ERROR_CODE_AUTH_PERMISSION:
            return OV_ERROR_DESC_AUTH_PERMISSION;
        case OV_ERROR_CODE_AUTH_LDAP_USED:
            return OV_ERROR_DESC_AUTH_LDAP_USED;
        case OV_ERROR_CODE_AUTH_BUSY:
            return OV_ERROR_DESC_AUTH_BUSY;
        case OV_ERROR_CODE_AUTH_RATE:
            return OV_ERROR_DESC_AUTH_RATE;
        case OV_ERROR_CODE_SESSION_UNKNOWN:
            return OV_ERROR_DESC_SESSION_UNKNOWN;
        case OV_ERROR_CODE_ALREADY_SET:
            return OV_ERROR_DESC_ALREADY_SET;
        case OV_ERROR_CODE_NOT_ENABLED_ERROR:
            return OV_ERROR_DESC_NOT_ENABLED_ERROR;
        case OV_ERROR_CODE_NOT_IMPLEMENTED:
            return OV_ERROR_DESC_NOT_IMPLEMENTED;
        default:
            return OV_ERROR_DESC_PROCESSING_ERROR;
    }
}

/*----------------------------------------------------------------------------*/

/* value is taken in any case */
static bool set(ov_value *object, const char *key, ov_value *value) {

    if (value && ov_value_object_set(object, key, value)) return true;

    ov_value_free(value);
    return false;
}

/*----------------------------------------------------------------------------*/

static const ov_value *get(const ov_vocs_db_api_call *call, const char *key) {

    return ov_value_object_get(call->input, key);
}

static const char *get_string(const ov_vocs_db_api_call *call,
                              const char *key) {

    return ov_value_get_string(get(call, key));
}

/*----------------------------------------------------------------------------*/

/* Set key of the response, value is taken */
static uint64_t respond(ov_vocs_db_api_call *call, const char *key,
                        ov_value *value) {

    return set(call->out, key, value) ? 0 : OV_ERROR_CODE_PROCESSING_ERROR;
}

/*----------------------------------------------------------------------------*/

static uint64_t changed(bool ok) {

    return ok ? 0 : OV_ERROR_CODE_PROCESSING_ERROR;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      AUTHORIZATION
 *
 *      ------------------------------------------------------------------------
 */

bool ov_vocs_db_api_is_domain_admin(ov_vocs_db *db, const char *user) {

    ov_value *domains = ov_vocs_db_get_admin_domains(db, user);
    bool ok = (0 < ov_value_array_count(domains));
    ov_value_free(domains);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* The user is an admin of anything, a domain or a project */
static bool is_any_admin(const ov_vocs_db_api_call *call) {

    if (ov_vocs_db_api_is_domain_admin(call->db, call->user)) return true;

    ov_value *projects = ov_vocs_db_get_admin_projects(call->db, call->user);
    bool ok = (0 < ov_value_object_count(projects));
    ov_value_free(projects);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* The user is an admin of whatever the entity is part of: of the domain for a
 * project */
static bool is_admin_for(const ov_vocs_db_api_call *call,
                         ov_vocs_db_entity entity, const char *id) {

    ov_vocs_db_parent parent = ov_vocs_db_get_parent(call->db, entity, id);
    bool ok = false;

    if (!parent.id) return false;

    switch (parent.scope) {

        case OV_VOCS_DB_SCOPE_DOMAIN:
            ok = ov_vocs_db_authorize_domain_admin(call->db, call->user,
                                                   parent.id);
            break;

        case OV_VOCS_DB_SCOPE_PROJECT:
            ok = ov_vocs_db_authorize_project_admin(call->db, call->user,
                                                    parent.id);
            break;
    }

    ov_vocs_db_parent_clear(&parent);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* As above, but the content of a project may be changed by its own admin */
static bool is_admin_of(const ov_vocs_db_api_call *call,
                        ov_vocs_db_entity entity, const char *id) {

    if (OV_VOCS_DB_PROJECT == entity)
        return ov_vocs_db_authorize_project_admin(call->db, call->user, id);

    return is_admin_for(call, entity, id);
}

/*----------------------------------------------------------------------------*/

struct loop_of_role {

    ov_vocs_db *db;
    const char *loop;
    bool found;
};

static bool search_loop_of_role(const char *role, ov_value *value, void *data) {

    UNUSED(value);

    struct loop_of_role *search = data;

    if (OV_VOCS_NONE !=
        ov_vocs_db_get_permission(search->db, role, search->loop))
        search->found = true;

    return true;
}

/*----------------------------------------------------------------------------*/

/* What a user may read: itself, its roles and their loops, and the project it
 * is part of. Admins read all of theirs. */
static bool may_read(const ov_vocs_db_api_call *call, ov_vocs_db_entity entity,
                     const char *id) {

    if (is_admin_of(call, entity, id)) return true;

    bool ok = false;

    switch (entity) {

        case OV_VOCS_DB_USER:
            return 0 == strcmp(id, call->user);

        case OV_VOCS_DB_ROLE:
            return ov_vocs_db_authorize(call->db, call->user, id);

        case OV_VOCS_DB_LOOP: {

            struct loop_of_role search = {.db = call->db, .loop = id};
            ov_value *roles = ov_vocs_db_get_user_roles(call->db, call->user);
            ov_value_object_for_each(roles, &search, search_loop_of_role);
            ov_value_free(roles);
            return search.found;
        }

        case OV_VOCS_DB_PROJECT: {

            ov_vocs_db_parent parent =
                ov_vocs_db_get_parent(call->db, OV_VOCS_DB_USER, call->user);
            ok = (OV_VOCS_DB_SCOPE_PROJECT == parent.scope) && parent.id &&
                 (0 == strcmp(parent.id, id));
            ov_vocs_db_parent_clear(&parent);
            return ok;
        }

        default:
            return false;
    }
}

/*----------------------------------------------------------------------------*/

static bool is_in_domain(const ov_vocs_db_api_call *call,
                         ov_vocs_db_entity entity, const char *id,
                         const char *domain) {

    ov_value *of = ov_vocs_db_get_entity_domain(call->db, entity, id);
    const char *string =
        ov_value_get_string(ov_value_object_get(of, OV_KEY_DOMAIN));
    bool ok = string && (0 == strcmp(string, domain));
    ov_value_free(of);
    return ok;
}

struct role_in_domain {

    const ov_vocs_db_api_call *call;
    const char *domain;
    bool found;
};

static bool search_role_in_domain(const char *role, ov_value *value,
                                  void *data) {

    UNUSED(value);

    struct role_in_domain *search = data;

    if (is_in_domain(search->call, OV_VOCS_DB_ROLE, role, search->domain))
        search->found = true;

    return true;
}

/* What is common to all users of a domain: they are of it, or have a role
 * there */
static bool may_read_domain(const ov_vocs_db_api_call *call,
                            const char *domain) {

    if (ov_vocs_db_authorize_domain_admin(call->db, call->user, domain) ||
        is_in_domain(call, OV_VOCS_DB_USER, call->user, domain))
        return true;

    struct role_in_domain search = {.call = call, .domain = domain};
    ov_value *roles = ov_vocs_db_get_user_roles(call->db, call->user);
    ov_value_object_for_each(roles, &search, search_role_in_domain);
    ov_value_free(roles);
    return search.found;
}

/*----------------------------------------------------------------------------*/

/* Entity of the parameters "type" and "id" */
typedef struct Entity {

    ov_vocs_db_entity type;
    const char *name;
    const char *id;

} Entity;

static bool get_entity(const ov_vocs_db_api_call *call, Entity *entity) {

    *entity = (Entity){.type = OV_VOCS_DB_ENTITY_ERROR,
                       .name = get_string(call, OV_KEY_TYPE),
                       .id = get_string(call, OV_KEY_ID)};

    if (!entity->name || !entity->id) return false;

    entity->type = ov_vocs_db_entity_from_string(entity->name);
    return OV_VOCS_DB_ENTITY_ERROR != entity->type;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS TO READ
 *
 *      ------------------------------------------------------------------------
 */

static uint64_t run_get(ov_vocs_db_api_call *call) {

    Entity entity = {0};

    if (!get_entity(call, &entity)) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!may_read(call, entity.type, entity.id)) return OV_ERROR_CODE_AUTH;

    ov_value *data = ov_vocs_db_get_entity(call->db, entity.type, entity.id);

    if (data && (OV_VOCS_DB_USER == entity.type))
        set(data, OV_KEY_ORIGIN,
            ov_vocs_db_get_entity_domain(call->db, entity.type, entity.id));

    uint64_t code =
        respond(call, OV_KEY_DATA, data ? data : ov_value_null());

    return code ? code
                : respond(call, OV_KEY_TYPE, ov_value_string(entity.name));
}

/*----------------------------------------------------------------------------*/

static uint64_t run_get_key(ov_vocs_db_api_call *call) {

    Entity entity = {0};
    const char *key = get_string(call, OV_KEY_KEY);

    if (!get_entity(call, &entity) || !key)
        return OV_ERROR_CODE_PARAMETER_ERROR;

    if ((0 == strcmp(key, OV_KEY_PASSWORD)) ||
        !may_read(call, entity.type, entity.id))
        return OV_ERROR_CODE_AUTH;

    ov_value *data =
        ov_vocs_db_get_entity_key(call->db, entity.type, entity.id, key);

    uint64_t code =
        respond(call, OV_KEY_RESULT, data ? data : ov_value_null());

    if (!code) code = respond(call, OV_KEY_TYPE, ov_value_string(entity.name));
    if (!code) code = respond(call, OV_KEY_ID, ov_value_string(entity.id));
    if (!code) code = respond(call, OV_KEY_KEY, ov_value_string(key));
    return code;
}

/*----------------------------------------------------------------------------*/

static uint64_t run_user_roles(ov_vocs_db_api_call *call) {

    return respond(call, OV_KEY_ROLES,
                   ov_vocs_db_get_user_roles(call->db, call->user));
}

/*----------------------------------------------------------------------------*/

/* Whatever a user is admin of, asked for by itself or by its admin */
static uint64_t admin_of(ov_vocs_db_api_call *call, const char *key,
                         ov_value *(*list)(ov_vocs_db *, const char *)) {

    const char *user = get_string(call, OV_KEY_USER);
    if (!user) user = call->user;

    if ((0 != strcmp(user, call->user)) &&
        !is_admin_for(call, OV_VOCS_DB_USER, user))
        return OV_ERROR_CODE_AUTH;

    return respond(call, key, list(call->db, user));
}

static uint64_t run_admin_domains(ov_vocs_db_api_call *call) {

    return admin_of(call, OV_KEY_DOMAINS, ov_vocs_db_get_admin_domains);
}

static uint64_t run_admin_projects(ov_vocs_db_api_call *call) {

    return admin_of(call, OV_KEY_PROJECTS, ov_vocs_db_get_admin_projects);
}

/*----------------------------------------------------------------------------*/

/* IDs are unique within all domains: whether one is free tells whether some
 * other domain has it. An admin needs it for a few names, not for a list of
 * all of them: a token bucket per user (slots of its name), ID_EXISTS_BURST at
 * once, one per ID_EXISTS_REFILL_USEC. */
#define ID_EXISTS_SLOTS 256
#define ID_EXISTS_BURST 30U
#define ID_EXISTS_REFILL_USEC 500000ULL

static struct {

    pthread_mutex_t lock;

    struct {
        uint64_t refill_usec;
        uint32_t tokens;
    } slot[ID_EXISTS_SLOTS];

} g_id_exists = {.lock = PTHREAD_MUTEX_INITIALIZER};

static bool id_exists_allowed(const char *user) {

    uint64_t hash = 0xcbf29ce484222325ULL;
    for (const unsigned char *c = (const unsigned char *)user; *c; c++) {
        hash ^= *c;
        hash *= 0x100000001b3ULL;
    }

    size_t i = (size_t)(hash % ID_EXISTS_SLOTS);
    uint64_t now = ov_time_get_current_time_usecs();
    bool ok = false;

    pthread_mutex_lock(&g_id_exists.lock);

    if (0 == g_id_exists.slot[i].refill_usec) {
        g_id_exists.slot[i].refill_usec = now;
        g_id_exists.slot[i].tokens = ID_EXISTS_BURST;
    } else if (now > g_id_exists.slot[i].refill_usec) {
        uint64_t add = (now - g_id_exists.slot[i].refill_usec) /
                       ID_EXISTS_REFILL_USEC;
        if (add > 0) {
            if (add > ID_EXISTS_BURST) add = ID_EXISTS_BURST;
            g_id_exists.slot[i].tokens += (uint32_t)add;
            if (g_id_exists.slot[i].tokens > ID_EXISTS_BURST)
                g_id_exists.slot[i].tokens = ID_EXISTS_BURST;
            g_id_exists.slot[i].refill_usec = now;
        }
    }

    if (g_id_exists.slot[i].tokens > 0) {
        g_id_exists.slot[i].tokens--;
        ok = true;
    }

    pthread_mutex_unlock(&g_id_exists.lock);
    return ok;
}

/* The response itself is true or false. IDs are unique within all domains: an
 * admin has to know whether one is free, nobody else (see id_exists_allowed). */
static uint64_t run_id_exists(ov_vocs_db_api_call *call) {

    const char *id = get_string(call, OV_KEY_ID);
    const char *scope = get_string(call, OV_KEY_SCOPE);
    if (!id) return OV_ERROR_CODE_PARAMETER_ERROR;

    ov_vocs_db_entity entity = OV_VOCS_DB_ENTITY_ERROR;

    if (scope) {
        entity = ov_vocs_db_entity_from_string(scope);
        if (OV_VOCS_DB_ENTITY_ERROR == entity)
            return OV_ERROR_CODE_PARAMETER_ERROR;
    }

    if (!is_any_admin(call)) return OV_ERROR_CODE_AUTH;
    if (!id_exists_allowed(call->user)) return OV_ERROR_CODE_AUTH_RATE;

    bool exists = false;

    if (scope)
        exists = ov_vocs_db_check_entity_id_exists(call->db, entity, id);
    else
        exists = ov_vocs_db_check_id_exists(call->db, id);

    ov_value *out = ov_value_bool(exists);
    if (!out) return OV_ERROR_CODE_PROCESSING_ERROR;

    ov_value_free(call->out);
    call->out = out;
    return 0;
}

/*----------------------------------------------------------------------------*/

static uint64_t run_get_layout(ov_vocs_db_api_call *call) {

    const char *role = get_string(call, OV_KEY_ROLE);
    if (!role) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!may_read(call, OV_VOCS_DB_ROLE, role)) return OV_ERROR_CODE_AUTH;

    return respond(call, OV_KEY_LAYOUT, ov_vocs_db_get_layout(call->db, role));
}

static uint64_t run_get_keyset_layout(ov_vocs_db_api_call *call) {

    const char *domain = get_string(call, OV_KEY_DOMAIN);
    const char *layout = get_string(call, OV_KEY_LAYOUT);
    if (!domain || !layout) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!may_read_domain(call, domain)) return OV_ERROR_CODE_AUTH;

    return respond(call, OV_KEY_LAYOUT,
                   ov_vocs_db_get_keyset_layout(call->db, domain, layout));
}

/*----------------------------------------------------------------------------*/

/* Keys within the user data which are not the ones of the client: ov_webauthn
 * keeps the credentials of the second factor there. Who could write them added
 * a credential, or dropped all of them, without the second factor. */
static const char *const keys_protected[] = {"auth", "webauthn_user_id"};

/* Limits of the user data (settings of the client, e.g. its layouts) */
#define USER_DATA_MAX_BYTES (256 * 1024)
#define USER_DATA_MAX_DEPTH 32

#define KEYS_PROTECTED (sizeof(keys_protected) / sizeof(keys_protected[0]))

static uint64_t run_get_user_data(ov_vocs_db_api_call *call) {

    ov_value *data = ov_vocs_db_get_user_data(call->db, call->user);

    for (size_t i = 0; i < KEYS_PROTECTED; i++)
        ov_value_object_del(data, keys_protected[i]);

    return respond(call, OV_KEY_DATA, data);
}

/*----------------------------------------------------------------------------*/

/* Of all domains: multicast groups and ports are shared by them, and an admin
 * looks for the next one which is free */
static uint64_t run_highest_port(ov_vocs_db_api_call *call) {

    if (!is_any_admin(call)) return OV_ERROR_CODE_AUTH;

    return respond(call, OV_KEY_PORT,
                   ov_value_number(ov_vocs_db_get_highest_port(call->db)));
}

/*----------------------------------------------------------------------------*/

struct loops_of_admin {

    const ov_vocs_db_api_call *call;
    ov_value *out;
};

static bool add_loop_of_admin(const char *id, ov_value *loop, void *data) {

    struct loops_of_admin *loops = data;

    const char *domain = ov_value_get_string(
        ov_value_pointer_get(loop, "/" OV_KEY_DOMAIN "/" OV_KEY_ID));

    if (!domain || !ov_vocs_db_authorize_domain_admin(
                       loops->call->db, loops->call->user, domain))
        return true;

    return set(loops->out, id, ov_value_clone(loop));
}

/* All loops of the domains the user is admin of */
static uint64_t run_all_loops(ov_vocs_db_api_call *call) {

    if (!ov_vocs_db_api_is_domain_admin(call->db, call->user))
        return OV_ERROR_CODE_AUTH;

    struct loops_of_admin loops = {.call = call, .out = ov_value_object()};
    ov_value *all = ov_vocs_db_get_all_loops_incl_domain(call->db);
    bool ok = ov_value_object_for_each(all, &loops, add_loop_of_admin);
    ov_value_free(all);

    if (ok) return respond(call, OV_KEY_LOOPS, loops.out);

    ov_value_free(loops.out);
    return OV_ERROR_CODE_PROCESSING_ERROR;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS TO CHANGE
 *
 *      ------------------------------------------------------------------------
 */

/* The check of whoever has the connections, see ov_vocs_db_api_call */
static bool may_change_user(const ov_vocs_db_api_call *call,
                            const char *user) {

    return !call->may_change_user || call->may_change_user(call, user);
}

static bool may_create_domain(const ov_vocs_db_api_call *call) {

    return !call->may_create_domain || call->may_create_domain(call);
}

/* Whether a change of the entity may drop users, see ov_vocs_db_changes_users:
 * roles and loops have none */
static bool may_drop_users(const Entity *entity) {

    return (OV_VOCS_DB_DOMAIN == entity->type) ||
           (OV_VOCS_DB_PROJECT == entity->type) ||
           (OV_VOCS_DB_USER == entity->type);
}

/* The auth data before a change which may drop users, with the DB locked and
 * the user authorized: nobody gets a copy of the whole DB with an event which
 * is refused. NULL unless call->want_users. */
static ov_value *users_before(const ov_vocs_db_api_call *call,
                              const Entity *entity) {

    if (!call->want_users || (entity && !may_drop_users(entity))) return NULL;
    return ov_vocs_db_eject(call->db, OV_VOCS_DB_TYPE_AUTH);
}

/* Set call->users to the users of before who are dropped by the change, with
 * the DB locked still. Frees before. */
static void users_after(ov_vocs_db_api_call *call, ov_value *before,
                        bool ok) {

    ov_value *now = (ok && before)
                        ? ov_vocs_db_eject(call->db, OV_VOCS_DB_TYPE_AUTH)
                        : NULL;
    ov_value *users = now ? ov_vocs_db_changes_users(before, now) : NULL;

    if (0 < ov_value_array_count(users)) {
        ov_value_free(call->users);
        call->users = users;
    } else {
        ov_value_free(users);
    }

    ov_value_free(now);
    ov_value_free(before);
}

/* Set call->users to the one user, if call->want_users */
static void report_user(ov_vocs_db_api_call *call, const char *user) {

    if (!call->want_users) return;

    ov_value *item = ov_value_string(user);
    ov_value_free(call->users);
    call->users = ov_value_array();

    if (!ov_value_array_push(call->users, item)) {
        ov_value_free(item);
        call->users = ov_value_free(call->users);
    }
}

static uint64_t run_create(ov_vocs_db_api_call *call) {

    Entity entity = {0};
    const ov_value *scope = get(call, OV_KEY_SCOPE);
    const char *id = ov_value_get_string(ov_value_object_get(scope, OV_KEY_ID));
    const char *type =
        ov_value_get_string(ov_value_object_get(scope, OV_KEY_TYPE));

    if (!get_entity(call, &entity) || !id || !type)
        return OV_ERROR_CODE_PARAMETER_ERROR;

    ov_vocs_db_scope db_scope = OV_VOCS_DB_SCOPE_DOMAIN;
    bool is_domain_scope = false;

    if (0 == strcmp(type, OV_KEY_DOMAIN)) {
        is_domain_scope = true;
    } else if (0 == strcmp(type, OV_KEY_PROJECT)) {
        db_scope = OV_VOCS_DB_SCOPE_PROJECT;
    } else {
        return OV_ERROR_CODE_PARAMETER_ERROR;
    }

    if ((OV_VOCS_DB_USER == entity.type) && !may_change_user(call, entity.id))
        return OV_ERROR_CODE_AUTH;

    if ((OV_VOCS_DB_DOMAIN == entity.type) && !may_create_domain(call))
        return OV_ERROR_CODE_AUTH;

    if (!ov_vocs_db_lock(call->db)) return OV_ERROR_CODE_PROCESSING_ERROR;

    bool ok = is_domain_scope
                  ? ov_vocs_db_authorize_domain_admin(call->db, call->user, id)
                  : ov_vocs_db_authorize_project_admin(call->db, call->user, id);

    if (!ok) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_AUTH;
    }

    if (!ov_vocs_db_create_entity(call->db, entity.type, entity.id, db_scope,
                                  id)) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_PROCESSING_ERROR;
    }

    // a domain needs an admin, else nobody would be able to change it
    bool added = (OV_VOCS_DB_DOMAIN != entity.type) ||
                 ov_vocs_db_i_add_domain_admin(call->db, entity.id, call->user);
    if (!added)
        ov_vocs_db_i_delete_entity(call->db, entity.type, entity.id);

    ov_vocs_db_unlock(call->db);

    // saved at once as with each other change, not with the next snapshot
    if (added) ov_vocs_db_i_save_auth(call->db);
    return changed(added);
}

/*----------------------------------------------------------------------------*/

static bool is_admin_of_user_scopes(const ov_vocs_db_api_call *call,
                                    const char *user);

struct drop {

    const ov_vocs_db_api_call *call;
    const ov_value *now; // the same object of the new ones
    bool keeps_admin;    // the user "admin" stays, see ov_vocs_db_update_users
};

static bool may_drop_user(const char *key, ov_value *value, void *data) {

    UNUSED(value);

    const struct drop *self = data;

    if (ov_value_object_get(self->now, key) ||
        (self->keeps_admin && (0 == strcmp(key, "admin"))))
        return true;

    return is_admin_of_user_scopes(self->call, key);
}

static bool may_drop_users_of_project(const char *key, ov_value *value,
                                      void *data) {

    const struct drop *projects = data;
    struct drop self = {
        .call = projects->call,
        .now = ov_value_object_get(ov_value_object_get(projects->now, key),
                                   OV_KEY_USERS)};

    ov_value *users = ov_value_object_get(value, OV_KEY_USERS);

    return (0 == ov_value_object_count(users)) ||
           ov_value_object_for_each(users, &self, may_drop_user);
}

static bool same_optional_value(const ov_value *a, const ov_value *b) {

    if (!a && !b) return true;
    if (!a || !b) return false;
    return ov_value_equals(a, b);
}

static bool is_preserved_user_key(const char *key) {

    return (0 == strcmp(key, OV_KEY_PASSWORD)) ||
           (0 == strcmp(key, OV_KEY_LDAP));
}

struct compare_user {

    const ov_value *other;
};

static bool compare_user_key(const char *key, ov_value *val, void *data) {

    if (!key || is_preserved_user_key(key)) return true;

    const struct compare_user *cmp = data;
    const ov_value *other = ov_value_object_get(cmp->other, key);
    return other && ov_value_equals(val, other);
}

/* Structural equality of two user objects on all mutable fields (ignoring
 * password and ldap, which the DB strips/preserves on update). */
static bool same_user(const ov_value *old, const ov_value *now) {

    if (!ov_value_is_object(old) || !ov_value_is_object(now))
        return same_optional_value(old, now);

    struct compare_user in_now = {.other = now};
    struct compare_user in_old = {.other = old};

    return ((0 == ov_value_object_count(old)) ||
            ov_value_object_for_each(old, &in_now, compare_user_key)) &&
           ((0 == ov_value_object_count(now)) ||
            ov_value_object_for_each(now, &in_old, compare_user_key));
}

static bool compare_set_key(const char *key, ov_value *val, void *data) {

    if (!key || (0 == strcmp(key, OV_KEY_ID))) return true;
    return compare_user_key(key, val, data);
}

/* Whether setting value for the stored user old changes nothing: the keys of
 * value are set (but the id, password and ldap), the others are kept, a value
 * which is no object is ignored, see ov_vocs_db_update_users */
static bool user_kept_by_update(const ov_value *old, const ov_value *value) {

    if (!ov_value_is_object(old) || !ov_value_is_object(value)) return true;

    struct compare_user in_old = {.other = old};

    return (0 == ov_value_object_count(value)) ||
           ov_value_object_for_each(value, &in_old, compare_set_key);
}

struct add {

    const ov_vocs_db_api_call *call;
    const ov_value *old; // the same object of the former ones
    bool merged;         // users of a scope, else of the projects of a domain
};

/* The users of a scope are merged with the ones stored, the projects of a
 * domain replace the ones stored, users included */
static bool may_add_user(const char *key, ov_value *value, void *data) {

    const struct add *self = data;
    const ov_value *old = ov_value_object_get(self->old, key);

    if (may_change_user(self->call, key)) return true;
    if (!old) return false;

    return self->merged ? user_kept_by_update(old, value)
                        : same_user(old, value);
}

static bool may_add_users_of_project(const char *key, ov_value *value,
                                     void *data) {

    const struct add *projects = data;
    struct add self = {
        .call = projects->call,
        .old = ov_value_object_get(ov_value_object_get(projects->old, key),
                                   OV_KEY_USERS)};

    ov_value *users = ov_value_object_get(value, OV_KEY_USERS);

    return (0 == ov_value_object_count(users)) ||
           ov_value_object_for_each(users, &self, may_add_user);
}

/* The users of a domain or project which are gone once its key is set to value
 * (NULL: deleted) are deleted: that needs the same rights as "db_delete" of
 * each of them. The ones which are new are created, and existing ones which
 * are changed are mutated: may_change_user may refuse both. */
static bool may_replace_users(const ov_vocs_db_api_call *call,
                              const Entity *entity, const char *key,
                              const ov_value *value) {

    const bool users = (0 == strcmp(key, OV_KEY_USERS));

    if (((OV_VOCS_DB_DOMAIN != entity->type) &&
         (OV_VOCS_DB_PROJECT != entity->type)) ||
        (!users && (0 != strcmp(key, OV_KEY_PROJECTS))))
        return true;

    ov_value *old = ov_vocs_db_get_entity(call->db, entity->type, entity->id);
    if (!old) return false;

    struct drop self = {
        .call = call, .now = value, .keeps_admin = users && value};
    ov_value *items = ov_value_object_get(old, key);

    bool ok = (0 == ov_value_object_count(items)) ||
              ov_value_object_for_each(
                  items, &self,
                  users ? may_drop_user : may_drop_users_of_project);

    struct add added = {.call = call, .old = items, .merged = users};

    ok = ok && ((0 == ov_value_object_count(value)) ||
                ov_value_object_for_each(
                    value, &added,
                    users ? may_add_user : may_add_users_of_project));

    ov_value_free(old);
    return ok;
}

/*----------------------------------------------------------------------------*/

struct admins {

    const ov_vocs_db_api_call *call;
    const ov_value *old; // users of the admin role stored
    bool project;
    const char *scope;
};

static bool admin_in_scope(const char *key, ov_value *value, void *data) {

    (void)value;
    const struct admins *self = data;
    if (!key) return true;

    // one stored before stays (the rule is newer than some DBs)
    if (ov_value_object_get(self->old, key)) return true;

    return ov_vocs_db_i_user_in_scope(self->call->db, self->project,
                                      self->scope, key);
}

/* Whether the admin role of roles (the value of "roles" of a scope) has users
 * of the scope only, or ones of the admin role of old_roles: as with
 * "add_domain_admin" and "add_project_admin", a user of another domain is
 * made admin by none of its admins (whose rights over it it would take). */
static bool admins_of_scope(const ov_vocs_db_api_call *call, bool project,
                            const char *scope, const ov_value *roles,
                            const ov_value *old_roles) {

    const ov_value *users = ov_value_object_get(
        ov_value_object_get(roles, OV_KEY_ADMIN), OV_KEY_USERS);

    struct admins self = {
        .call = call,
        .old = ov_value_object_get(ov_value_object_get(old_roles, OV_KEY_ADMIN),
                                   OV_KEY_USERS),
        .project = project,
        .scope = scope};

    return (0 == ov_value_object_count(users)) ||
           ov_value_object_for_each((ov_value *)users, &self, admin_in_scope);
}

struct project_admins {

    const ov_vocs_db_api_call *call;
    const char *domain;
    const ov_value *old; // projects stored
};

static bool project_admins_in_scope(const char *key, ov_value *value,
                                    void *data) {

    const struct project_admins *self = data;
    if (!key) return true;

    const ov_value *old_roles = ov_value_object_get(
        ov_value_object_get(self->old, key), OV_KEY_ROLES);
    const ov_value *roles = ov_value_object_get(value, OV_KEY_ROLES);

    // a project which is no one yet: users of its domain
    if (ov_vocs_db_entity_exists(self->call->db, OV_VOCS_DB_PROJECT, key))
        return admins_of_scope(self->call, true, key, roles, old_roles);

    return admins_of_scope(self->call, false, self->domain, roles, old_roles);
}

/* Whether setting key of a domain or project to value makes no user of
 * another domain admin: "roles" of the scope, or of the projects of a
 * domain with "projects" */
static bool may_set_admins(const ov_vocs_db_api_call *call,
                           const Entity *entity, const char *key,
                           const ov_value *value) {

    const bool project = (OV_VOCS_DB_PROJECT == entity->type);

    if ((!project && (OV_VOCS_DB_DOMAIN != entity->type)) || !value) return true;

    const bool roles = (0 == strcmp(key, OV_KEY_ROLES));
    if (!roles && (project || (0 != strcmp(key, OV_KEY_PROJECTS)))) return true;

    ov_value *old = ov_vocs_db_get_entity(call->db, entity->type, entity->id);
    if (!old) return false;

    bool ok = false;

    if (roles) {

        ok = admins_of_scope(call, project, entity->id, value,
                             ov_value_object_get(old, OV_KEY_ROLES));

    } else {

        struct project_admins self = {
            .call = call,
            .domain = entity->id,
            .old = ov_value_object_get(old, OV_KEY_PROJECTS)};

        ok = (0 == ov_value_object_count(value)) ||
             ov_value_object_for_each((ov_value *)value, &self,
                                      project_admins_in_scope);
    }

    ov_value_free(old);
    return ok;
}

/*----------------------------------------------------------------------------*/

static uint64_t run_delete(ov_vocs_db_api_call *call) {

    Entity entity = {0};

    if (!get_entity(call, &entity)) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_vocs_db_lock(call->db)) return OV_ERROR_CODE_PROCESSING_ERROR;

    bool ok = (OV_VOCS_DB_USER == entity.type)
                  ? is_admin_of_user_scopes(call, entity.id)
                  : is_admin_for(call, entity.type, entity.id) &&
                        may_replace_users(call, &entity, OV_KEY_USERS, NULL) &&
                        may_replace_users(call, &entity, OV_KEY_PROJECTS, NULL);

    if (!ok) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_AUTH;
    }

    ov_value *before = users_before(call, &entity);
    bool deleted =
        ov_vocs_db_i_delete_entity(call->db, entity.type, entity.id);
    users_after(call, before, deleted);
    ov_vocs_db_unlock(call->db);

    // a user deleted is logged out without a copy of the DB as well
    if (deleted && !call->users && (OV_VOCS_DB_USER == entity.type))
        report_user(call, entity.id);

    if (deleted) ov_vocs_db_i_save_auth(call->db);
    return changed(deleted);
}

/*----------------------------------------------------------------------------*/

/* The allowance of the first authenticator of a user with its password alone
 * (OV_VOCS_DB_KEY_MFA_ENROL) is a login as much as its password: set by
 * whoever may set that, not by the admin of a scope the user is part of only */
static bool may_allow_enrolment(const ov_vocs_db_api_call *call,
                                const Entity *entity, const char *key,
                                const ov_value *data) {

    if (OV_VOCS_DB_USER != entity->type) return true;

    bool enrol = key ? (0 == strcmp(key, OV_VOCS_DB_KEY_MFA_ENROL))
                     : (NULL != ov_value_object_get(data,
                                                    OV_VOCS_DB_KEY_MFA_ENROL));

    return !enrol || is_admin_of_user_scopes(call, entity->id);
}

static uint64_t run_update_key(ov_vocs_db_api_call *call) {

    Entity entity = {0};
    const char *key = get_string(call, OV_KEY_KEY);
    const ov_value *data = get(call, OV_KEY_DATA);

    if (!get_entity(call, &entity) || !key || !data)
        return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_vocs_db_lock(call->db)) return OV_ERROR_CODE_PROCESSING_ERROR;

    if (!is_admin_for(call, entity.type, entity.id) ||
        ((OV_VOCS_DB_USER == entity.type) &&
         !may_change_user(call, entity.id)) ||
        !may_allow_enrolment(call, &entity, key, data) ||
        !may_replace_users(call, &entity, key, data) ||
        !may_set_admins(call, &entity, key, data)) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_AUTH;
    }

    ov_value *before = users_before(call, &entity);
    bool updated = ov_vocs_db_i_update_entity_key(call->db, entity.type,
                                                  entity.id, key, data);
    users_after(call, before, updated);
    ov_vocs_db_unlock(call->db);

    if (updated) ov_vocs_db_i_save_auth(call->db);
    return changed(updated);
}

static uint64_t run_delete_key(ov_vocs_db_api_call *call) {

    Entity entity = {0};
    const char *key = get_string(call, OV_KEY_KEY);

    if (!get_entity(call, &entity) || !key)
        return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_vocs_db_lock(call->db)) return OV_ERROR_CODE_PROCESSING_ERROR;

    if (!is_admin_for(call, entity.type, entity.id) ||
        ((OV_VOCS_DB_USER == entity.type) &&
         !may_change_user(call, entity.id)) ||
        !may_replace_users(call, &entity, key, NULL)) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_AUTH;
    }

    ov_value *before = users_before(call, &entity);
    bool deleted =
        ov_vocs_db_i_delete_entity_key(call->db, entity.type, entity.id, key);
    users_after(call, before, deleted);
    ov_vocs_db_unlock(call->db);

    if (deleted) ov_vocs_db_i_save_auth(call->db);
    return changed(deleted);
}

/*----------------------------------------------------------------------------*/

/* Verify or update a whole entity. What is wrong is part of the response. */
static uint64_t change_item(ov_vocs_db_api_call *call,
                            bool (*change)(ov_vocs_db *, ov_vocs_db_entity,
                                           const char *, const ov_value *,
                                           ov_value **),
                            bool save_auth) {

    Entity entity = {0};
    const ov_value *data = get(call, OV_KEY_DATA);

    if (!get_entity(call, &entity) || !data)
        return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_vocs_db_lock(call->db)) return OV_ERROR_CODE_PROCESSING_ERROR;

    if (!is_admin_of(call, entity.type, entity.id) ||
        ((OV_VOCS_DB_USER == entity.type) &&
         !may_change_user(call, entity.id)) ||
        !may_allow_enrolment(call, &entity, NULL, data)) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_AUTH;
    }

    // what is not part of the data stays as it is
    const char *keys[] = {OV_KEY_USERS, OV_KEY_PROJECTS};

    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const ov_value *value = ov_value_object_get(data, keys[i]);
        if (value && !may_replace_users(call, &entity, keys[i], value)) {
            ov_vocs_db_unlock(call->db);
            return OV_ERROR_CODE_AUTH;
        }
    }

    const char *scope_keys[] = {OV_KEY_ROLES, OV_KEY_PROJECTS};

    for (size_t i = 0; i < sizeof(scope_keys) / sizeof(scope_keys[0]); i++) {
        if (!may_set_admins(call, &entity, scope_keys[i],
                            ov_value_object_get(data, scope_keys[i]))) {
            ov_vocs_db_unlock(call->db);
            return OV_ERROR_CODE_AUTH;
        }
    }

    // a verification changes nothing
    ov_value *before = save_auth ? users_before(call, &entity) : NULL;
    ov_value *errors = NULL;
    bool ok = change(call->db, entity.type, entity.id, data, &errors);
    users_after(call, before, ok);
    ov_vocs_db_unlock(call->db);

    if (ok && save_auth) ov_vocs_db_i_save_auth(call->db);
    if (errors) set(call->out, OV_KEY_ERRORS, errors);
    return changed(ok);
}

static uint64_t run_verify(ov_vocs_db_api_call *call) {

    return change_item(call, ov_vocs_db_verify_entity_item, false);
}

static uint64_t run_update(ov_vocs_db_api_call *call) {

    return change_item(call, ov_vocs_db_i_update_entity_item, true);
}

/*----------------------------------------------------------------------------*/

static uint64_t run_set_layout(ov_vocs_db_api_call *call) {

    const char *role = get_string(call, OV_KEY_ROLE);
    const ov_value *layout = get(call, OV_KEY_LAYOUT);
    if (!role || !layout) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_vocs_db_lock(call->db)) return OV_ERROR_CODE_PROCESSING_ERROR;

    if (!is_admin_for(call, OV_VOCS_DB_ROLE, role)) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_AUTH;
    }

    bool ok = ov_vocs_db_set_layout(call->db, role, layout);
    ov_vocs_db_unlock(call->db);
    return changed(ok);
}

static uint64_t run_set_keyset_layout(ov_vocs_db_api_call *call) {

    const char *domain = get_string(call, OV_KEY_DOMAIN);
    const char *name = get_string(call, OV_KEY_NAME);
    const ov_value *layout = get(call, OV_KEY_LAYOUT);
    if (!domain || !name || !layout) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_vocs_db_lock(call->db)) return OV_ERROR_CODE_PROCESSING_ERROR;

    if (!ov_vocs_db_authorize_domain_admin(call->db, call->user, domain)) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_AUTH;
    }

    bool ok = ov_vocs_db_set_keyset_layout(call->db, domain, name, layout);
    ov_vocs_db_unlock(call->db);
    return changed(ok);
}

/*----------------------------------------------------------------------------*/

/* The data is kept in memory, saved, and sent with each login: nobody should
 * be able to fill the DB with it */
static bool user_data_fits(const ov_value *data) {

    char *json = ov_value_json_encode(data);
    if (!json) return false;

    size_t size = strlen(json);

    ov_value_config config = ov_value_config_default();
    config.limits.max_depth = USER_DATA_MAX_DEPTH;

    ov_value *copy = (USER_DATA_MAX_BYTES < size)
                         ? NULL
                         : ov_value_json_parse(json, size, config, NULL);
    bool ok = (NULL != copy);

    ov_value_free(copy);
    free(json);
    return ok;
}

/* Replace the data of the user, but what is protected */
static bool set_user_data(const ov_vocs_db_api_call *call, ov_value *data) {

    ov_value *old = ov_vocs_db_get_user_data(call->db, call->user);
    if (!old) return false;

    bool ok = true;

    for (size_t i = 0; i < KEYS_PROTECTED; i++) {

        ov_value *value = ov_value_object_remove(old, keys_protected[i]);
        ok = (!value || set(data, keys_protected[i], value)) && ok;
    }

    ov_value_free(old);
    return ok && ov_vocs_db_set_user_data(call->db, call->user, data);
}

static uint64_t run_set_user_data(ov_vocs_db_api_call *call) {

    if (!ov_value_is_object(call->input)) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!user_data_fits(call->input)) {
        ov_log_error("data of user %s refused: too large", call->user);
        return OV_ERROR_CODE_PARAMETER_ERROR;
    }

    ov_value *data = ov_value_clone(call->input);

    for (size_t i = 0; i < KEYS_PROTECTED; i++)
        ov_value_object_del(data, keys_protected[i]);

    ov_value *copy = ov_value_clone(data);
    uint64_t code = respond(call, OV_KEY_DATA, copy);

    // a login may change the credentials meanwhile
    if (!code && ov_vocs_db_lock(call->db)) {
        code = changed(set_user_data(call, data));
        ov_vocs_db_unlock(call->db);
    } else {
        code = OV_ERROR_CODE_PROCESSING_ERROR;
    }

    ov_value_free(data);
    return code;
}

/*----------------------------------------------------------------------------*/

static uint64_t run_add_domain_admin(ov_vocs_db_api_call *call) {

    const char *domain = get_string(call, OV_KEY_DOMAIN);
    const char *admin = get_string(call, OV_KEY_USER);
    if (!domain || !admin) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_vocs_db_lock(call->db)) return OV_ERROR_CODE_PROCESSING_ERROR;

    if (!ov_vocs_db_authorize_domain_admin(call->db, call->user, domain)) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_AUTH;
    }

    // no admin rights for users of other domains
    if (!ov_vocs_db_i_user_in_scope(call->db, false, domain, admin)) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_AUTH;
    }

    bool added = ov_vocs_db_i_add_domain_admin(call->db, domain, admin);
    ov_vocs_db_unlock(call->db);

    if (added) ov_vocs_db_i_save_auth(call->db);
    return changed(added);
}

static uint64_t run_add_project_admin(ov_vocs_db_api_call *call) {

    const char *project = get_string(call, OV_KEY_PROJECT);
    const char *admin = get_string(call, OV_KEY_USER);
    if (!project || !admin) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_vocs_db_lock(call->db)) return OV_ERROR_CODE_PROCESSING_ERROR;

    if (!ov_vocs_db_authorize_project_admin(call->db, call->user, project)) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_AUTH;
    }

    // no admin rights for users of other domains
    if (!ov_vocs_db_i_user_in_scope(call->db, true, project, admin)) {
        ov_vocs_db_unlock(call->db);
        return OV_ERROR_CODE_AUTH;
    }

    bool added = ov_vocs_db_i_add_project_admin(call->db, project, admin);
    ov_vocs_db_unlock(call->db);

    if (added) ov_vocs_db_i_save_auth(call->db);
    return changed(added);
}

/*----------------------------------------------------------------------------*/

struct admin_of_all {

    ov_vocs_db *db;
    const char *user;
};

static bool is_project_admin(const char *key, ov_value *val, void *data) {

    UNUSED(val);

    const struct admin_of_all *self = data;
    return ov_vocs_db_authorize_project_admin(self->db, self->user, key);
}

/* A domain admin may be a user of some project, and the admin of one project a
 * user of another one: whoever sets its password or deletes it affects its
 * rights. So this needs to be admin of whatever the user is admin of. */
static bool is_admin_of_user_scopes(const ov_vocs_db_api_call *call,
                                    const char *user) {

    if (!may_change_user(call, user) ||
        !is_admin_for(call, OV_VOCS_DB_USER, user))
        return false;

    ov_value *domains = ov_vocs_db_get_admin_domains(call->db, user);
    bool ok = (NULL != domains);

    for (size_t i = 0; ok && (i < ov_value_array_count(domains)); i++)
        ok = ov_vocs_db_authorize_domain_admin(
            call->db, call->user,
            ov_value_get_string(ov_value_array_get(domains, i)));

    ov_value_free(domains);

    struct admin_of_all self = {.db = call->db, .user = call->user};
    ov_value *projects = ov_vocs_db_get_admin_projects(call->db, user);
    ok = ok && projects &&
         ((0 == ov_value_object_count(projects)) ||
          ov_value_object_for_each(projects, &self, is_project_admin));
    ov_value_free(projects);
    return ok;
}

static bool may_set_password(const ov_vocs_db_api_call *call,
                             const char *user) {

    if (0 == strcmp(user, call->user)) return true;

    return is_admin_of_user_scopes(call, user);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_api_may_change_login(ov_vocs_db *db, const char *user,
                                     const char *other) {

    if (!db || !user || !other) return false;

    const ov_vocs_db_api_call call = {.db = db, .user = user};
    return may_set_password(&call, other);
}

/*----------------------------------------------------------------------------*/

/* The path of a change: [ domain, "projects", project, ... ] is up to the admin
 * of the project, as with "db_update". Anything else, the project as a whole
 * too, is up to the one of the domain. */
static bool may_change(const ov_vocs_db_api_call *call, const ov_value *path) {

    const size_t count = ov_value_array_count(path);
    const char *key[3] = {0};

    for (size_t i = 0; i < 3; i++)
        key[i] = ov_value_get_string(ov_value_array_get(path, i));

    if (!key[0]) return false;

    if (ov_vocs_db_authorize_domain_admin(call->db, call->user, key[0]))
        return true;

    // a new domain, as with "db_create"
    if ((1 == count) && !ov_vocs_db_check_id_exists(call->db, key[0]))
        return ov_vocs_db_api_is_domain_admin(call->db, call->user) &&
               may_create_domain(call);

    return (3 < count) && key[1] && key[2] &&
           (0 == strcmp(key[1], OV_KEY_PROJECTS)) &&
           ov_vocs_db_authorize_project_admin(call->db, call->user, key[2]);
}

struct ldap_check {
    const ov_value *old;
};

static bool check_user_ldap_unchanged(const char *key, ov_value *val,
                                      void *data) {

    const struct ldap_check *chk = data;
    const ov_value *old_user = ov_value_object_get(chk->old, key);
    const ov_value *now_ldap = ov_value_object_get(val, OV_KEY_LDAP);

    if (!old_user) return NULL == now_ldap;

    return same_optional_value(ov_value_object_get(old_user, OV_KEY_LDAP),
                               now_ldap);
}

static bool check_scope_ldap_unchanged(const char *key, ov_value *val,
                                       void *data) {

    const struct ldap_check *scopes = data;
    const ov_value *old_scope = ov_value_object_get(scopes->old, key);

    ov_value *users = ov_value_object_get(val, OV_KEY_USERS);
    ov_value *projects = ov_value_object_get(val, OV_KEY_PROJECTS);

    struct ldap_check user_chk = {
        .old = ov_value_object_get(old_scope, OV_KEY_USERS)};

    if ((0 < ov_value_object_count(users)) &&
        !ov_value_object_for_each(users, &user_chk, check_user_ldap_unchanged))
        return false;

    struct ldap_check proj_chk = {
        .old = ov_value_object_get(old_scope, OV_KEY_PROJECTS)};

    return (0 == ov_value_object_count(projects)) ||
           ov_value_object_for_each(projects, &proj_chk,
                                    check_scope_ldap_unchanged);
}

static bool ldap_flags_unchanged(const ov_value *old, const ov_value *now) {

    struct ldap_check chk = {.old = old};
    return (0 == ov_value_object_count(now)) ||
           ov_value_object_for_each(now, &chk, check_scope_ldap_unchanged);
}

/* With the DB locked. Trusted (a vocs with a certificate) may set password
 * hashes and LDAP flags, others may not change the LDAP flags. */
static uint64_t apply_changes(const ov_vocs_db_api_call *call, bool trusted,
                              const ov_value *changes, ov_value **users) {

    for (size_t i = 0; !trusted && (i < ov_value_array_count(changes)); i++)
        if (!may_change(call, ov_value_object_get(
                                  ov_value_array_get(changes, i), "path")))
            return OV_ERROR_CODE_AUTH;

    uint64_t code = OV_ERROR_CODE_PROCESSING_ERROR;

    ov_value *old = ov_vocs_db_eject(call->db, OV_VOCS_DB_TYPE_AUTH);
    ov_value *now = ov_value_clone(old);

    if (!old || !now) goto done;

    if (!ov_vocs_db_changes_apply(now, changes)) {
        code = OV_ERROR_CODE_PARAMETER_ERROR;
        goto done;
    }

    if (!trusted && !ldap_flags_unchanged(old, now)) {
        code = OV_ERROR_CODE_AUTH;
        goto done;
    }

    *users = ov_vocs_db_changes_users(old, now);
    if (!*users) goto done;

    for (size_t i = 0; !trusted && (i < ov_value_array_count(*users)); i++) {

        if (may_set_password(call, ov_value_get_string(
                                       ov_value_array_get(*users, i))))
            continue;

        code = OV_ERROR_CODE_AUTH;
        goto done;
    }

    // (the DB is locked: it does not take what is within)
    if (!ov_vocs_db_i_replace_auth(call->db, now)) {
        code = OV_ERROR_CODE_PARAMETER_ERROR;
        goto done;
    }

    now = NULL; // of the DB
    code = 0;
done:
    ov_value_free(old);
    ov_value_free(now);
    return code;
}

uint64_t ov_vocs_db_api_apply_changes(ov_vocs_db *db, bool trusted,
                                      const char *user,
                                      const ov_value *changes,
                                      ov_value **users) {

    if (users) *users = NULL;

    if (!ov_value_is_array(changes)) return OV_ERROR_CODE_PARAMETER_ERROR;
    if (!db || (!user && !trusted)) return OV_ERROR_CODE_AUTH;

    // nobody changes the DB between the checks and the change
    if (!ov_vocs_db_lock(db)) return OV_ERROR_CODE_PROCESSING_ERROR;

    ov_value *list = NULL;
    const ov_vocs_db_api_call call = {.db = db, .user = user};
    uint64_t code = apply_changes(&call, trusted, changes, &list);

    ov_vocs_db_unlock(db);

    if (users && !code)
        *users = list;
    else
        ov_value_free(list);

    return code;
}

/*----------------------------------------------------------------------------*/

/* Tell what is wrong with a password of the event: { key : text } */
static uint64_t refuse_password(ov_vocs_db_api_call *call, uint64_t code,
                                const char *key, const char *text) {

    ov_value *errors = ov_value_object();
    set(errors, key, ov_value_string(text));
    set(call->out, OV_KEY_ERRORS, errors);
    return code;
}

/* Whoever changes the password of its own has to know the one it has: a
 * connection left open, or a session taken over, is not enough to keep the
 * account. Failures are counted as the ones of a login. */
static uint64_t check_current_password(ov_vocs_db_api_call *call,
                                       const char *password) {

    ov_auth_throttle *throttle = call->db->throttle;

    switch (ov_auth_throttle_request(throttle, -1, NULL, call->user)) {

        case OV_AUTH_THROTTLE_BEGUN:
            break;

        case OV_AUTH_THROTTLE_BUSY:
            return OV_ERROR_CODE_AUTH_BUSY;

        default:
            return refuse_password(call, OV_ERROR_CODE_AUTH,
                                   OV_AUTH_KEY_CURRENT_PASSWORD,
                                   "too many wrong passwords, try again "
                                   "later");
    }

    // (the hash is about to be replaced: nothing to upgrade)
    bool valid =
        ov_vocs_db_i_authenticate(call->db, call->user, password, false);

    ov_auth_throttle_end(throttle, NULL, call->user);

    if (valid) {
        ov_auth_throttle_record_success(throttle, -1, NULL, call->user, true);
        return 0;
    }

    ov_auth_throttle_record_failure(throttle, -1, NULL, call->user);

    return refuse_password(call, OV_ERROR_CODE_AUTH,
                           OV_AUTH_KEY_CURRENT_PASSWORD, "wrong password");
}

uint64_t ov_vocs_db_api_check_password(ov_vocs_db_api_call *call,
                                       const char *password) {

    if (!call || !call->db || !call->user) return OV_ERROR_CODE_AUTH;

    if (call->ldap) return OV_ERROR_CODE_AUTH_LDAP_USED;

    if (!password)
        return refuse_password(call, OV_ERROR_CODE_PARAMETER_ERROR,
                               OV_AUTH_KEY_CURRENT_PASSWORD, "required");

    return check_current_password(call, password);
}

/*----------------------------------------------------------------------------*/

static uint64_t run_update_password(ov_vocs_db_api_call *call) {

    const char *user = get_string(call, OV_KEY_USER);
    const char *password = get_string(call, OV_KEY_PASSWORD);
    const char *current = get_string(call, OV_AUTH_KEY_CURRENT_PASSWORD);
    if (!user || !password) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (call->ldap) return OV_ERROR_CODE_AUTH_LDAP_USED;

    if (!ov_vocs_db_lock(call->db)) return OV_ERROR_CODE_PROCESSING_ERROR;

    bool allowed = may_set_password(call, user);
    bool exists =
        allowed && ov_vocs_db_entity_exists(call->db, OV_VOCS_DB_USER, user);
    ov_vocs_db_unlock(call->db);

    if (!allowed) return OV_ERROR_CODE_AUTH;
    if (!exists || (0 == password[0])) return OV_ERROR_CODE_PROCESSING_ERROR;

    switch (ov_vocs_db_check_password(call->db, user, password)) {

        case OV_VOCS_DB_PASSWORD_OK:
            break;

        case OV_VOCS_DB_PASSWORD_TOO_SHORT:
            return refuse_password(call, OV_ERROR_CODE_PARAMETER_ERROR,
                                   OV_KEY_PASSWORD, "too short");

        case OV_VOCS_DB_PASSWORD_IS_USER:
            return refuse_password(call, OV_ERROR_CODE_PARAMETER_ERROR,
                                   OV_KEY_PASSWORD,
                                   "must not be the id of the user");
    }

    /* An admin sets the password of somebody else without the one it has:
     * that is what it is asked for when a user forgot it. */
    if (0 == strcmp(user, call->user)) {

        if (!current)
            return refuse_password(call, OV_ERROR_CODE_PARAMETER_ERROR,
                                   OV_AUTH_KEY_CURRENT_PASSWORD,
                                   "required to change the own password");

        uint64_t code = check_current_password(call, current);
        if (code) return code;
    }

    ov_value *hash = ov_vocs_db_i_hash_password(call->db, password);
    if (!hash) return OV_ERROR_CODE_PROCESSING_ERROR;

    if (!ov_vocs_db_lock(call->db)) {
        ov_value_free(hash);
        return OV_ERROR_CODE_PROCESSING_ERROR;
    }

    if (!may_set_password(call, user)) {
        ov_vocs_db_unlock(call->db);
        ov_value_free(hash);
        return OV_ERROR_CODE_AUTH;
    }

    bool updated = ov_vocs_db_i_set_password_hash(call->db, user, hash);
    ov_vocs_db_unlock(call->db);

    if (!updated) {
        ov_value_free(hash);
        return OV_ERROR_CODE_PROCESSING_ERROR;
    }

    // whoever is logged in with the former password, no copy needed for it
    report_user(call, user);

    ov_vocs_db_i_save_auth(call->db);
    return 0;
}

/*----------------------------------------------------------------------------*/

struct ldap_auth_ctx {
    const ov_vocs_db_api_call *call;
    const char *domain;
    ov_value *before; // auth data when it was authorized last
};

/* Called with the DB locked, the last time right before the import */
static bool authorize_ldap_import(ov_vocs_db *db, void *userdata) {

    struct ldap_auth_ctx *ctx = userdata;
    if (!ov_vocs_db_authorize_domain_admin(db, ctx->call->user, ctx->domain))
        return false;

    ov_value_free(ctx->before);
    ctx->before = users_before(ctx->call, NULL);
    return true;
}

static uint64_t run_ldap_import(ov_vocs_db_api_call *call) {

    const char *domain = get_string(call, OV_KEY_DOMAIN);
    if (!domain) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!call->ldap) {
        if (!ov_vocs_db_lock(call->db)) return OV_ERROR_CODE_PROCESSING_ERROR;
        bool allowed =
            ov_vocs_db_authorize_domain_admin(call->db, call->user, domain);
        ov_vocs_db_unlock(call->db);
        if (!allowed) return OV_ERROR_CODE_AUTH;
        return OV_ERROR_CODE_NOT_ENABLED_ERROR;
    }

    /* The import changes the domain of the config: an admin of some other
     * domain must not start it */
    if (0 != strcmp(domain, call->ldap->domain)) {
        ov_log_error("LDAP import to domain %s refused: the one of the config "
                     "is %s",
                     domain, call->ldap->domain);
        return OV_ERROR_CODE_AUTH;
    }

    struct ldap_auth_ctx ctx = {.call = call, .domain = domain};
    bool authorized = false;
    bool ok = ov_vocs_db_i_ldap_import(call->db, *call->ldap,
                                       authorize_ldap_import, &ctx,
                                       &authorized);

    /* Also if it is not saved: the import is done nevertheless. (It unlocks
     * the DB before it saves it: what is taken now may have other changes as
     * well, whose users are logged out too.) */
    if (ov_vocs_db_lock(call->db)) {
        users_after(call, ctx.before, authorized);
        ov_vocs_db_unlock(call->db);
    } else {
        ov_value_free(ctx.before);
    }

    if (!authorized) return OV_ERROR_CODE_AUTH;
    return changed(ok);
}

/*----------------------------------------------------------------------------*/

static const ov_vocs_db_api_event events[] = {

    {OV_VOCS_DB_GET, OV_VOCS_DB_API_READ, run_get},
    {OV_VOCS_DB_GET_KEY, OV_VOCS_DB_API_READ, run_get_key},
    {OV_VALUE_API_USER_ROLES, OV_VOCS_DB_API_READ, run_user_roles},
    {OV_VOCS_DB_ADMIN_DOMAINS, OV_VOCS_DB_API_READ, run_admin_domains},
    {OV_VOCS_DB_ADMIN_PROJECTS, OV_VOCS_DB_API_READ, run_admin_projects},
    {OV_VOCS_DB_ID_EXISTS, OV_VOCS_DB_API_READ, run_id_exists},
    {OV_VOCS_DB_GET_LAYOUT, OV_VOCS_DB_API_READ, run_get_layout},
    {OV_VOCS_DB_GET_KEYSET_LAYOUT, OV_VOCS_DB_API_READ, run_get_keyset_layout},
    {OV_VOCS_DB_GET_USER_DATA, OV_VOCS_DB_API_OWN, run_get_user_data},
    {"db_get_highest_port", OV_VOCS_DB_API_READ, run_highest_port},
    {"db_get_all_loops", OV_VOCS_DB_API_READ, run_all_loops},

    {OV_VOCS_DB_CREATE, OV_VOCS_DB_API_CHANGE, run_create},
    {OV_VOCS_DB_DELETE, OV_VOCS_DB_API_CHANGE, run_delete},
    {OV_VOCS_DB_UPDATE, OV_VOCS_DB_API_CHANGE, run_update},
    {OV_VOCS_DB_UPDATE_KEY, OV_VOCS_DB_API_CHANGE, run_update_key},
    {OV_VOCS_DB_DELETE_KEY, OV_VOCS_DB_API_CHANGE, run_delete_key},
    {OV_VOCS_DB_VERIFY, OV_VOCS_DB_API_READ, run_verify},
    {OV_VOCS_DB_SET_LAYOUT, OV_VOCS_DB_API_CHANGE, run_set_layout},
    {OV_VOCS_DB_SET_KEYSET_LAYOUT, OV_VOCS_DB_API_CHANGE,
     run_set_keyset_layout},
    {OV_VOCS_DB_SET_USER_DATA, OV_VOCS_DB_API_OWN, run_set_user_data},
    {OV_VOCS_DB_ADD_DOMAIN_ADMIN, OV_VOCS_DB_API_CHANGE, run_add_domain_admin},
    {OV_VOCS_DB_ADD_PROJECT_ADMIN, OV_VOCS_DB_API_CHANGE,
     run_add_project_admin},
    {OV_VOCS_DB_UPDATE_PASSWORD, OV_VOCS_DB_API_CHANGE, run_update_password},
    {OV_VOCS_DB_LDAP_IMPORT, OV_VOCS_DB_API_CHANGE, run_ldap_import}};

const ov_vocs_db_api_event *ov_vocs_db_api_events(size_t *count) {

    if (!count) return NULL;

    *count = sizeof(events) / sizeof(events[0]);
    return events;
}

/*----------------------------------------------------------------------------*/

const ov_vocs_db_api_event *ov_vocs_db_api_find(const char *name) {

    for (size_t i = 0; name && (i < sizeof(events) / sizeof(events[0])); i++)
        if (0 == strcmp(events[i].name, name)) return events + i;

    return NULL;
}
