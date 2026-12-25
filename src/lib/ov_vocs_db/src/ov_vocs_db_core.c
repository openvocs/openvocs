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
        @file           ov_vocs_db_core.c
        @author         Markus Töpfer

        @ingroup        ov_vocs_db

        @brief          VOCS DB lifecycle, indexing, transactions, and inject/eject.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_internal.h"
#include <ov_base/ov_utils.h>
#include <ov_ldap/ov_ldap_import.h>

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>


static void index_free(db_index *index) {

    index->domains = ov_dict_free(index->domains);
    index->projects = ov_dict_free(index->projects);
    index->users = ov_dict_free(index->users);
    index->roles = ov_dict_free(index->roles);
    index->loops = ov_dict_free(index->loops);
    index->parents = ov_dict_free(index->parents);
    index->case_collisions = ov_dict_free(index->case_collisions);
}

/*----------------------------------------------------------------------------*/

static bool index_set_parent(ov_dict *parents, ov_value *child,
                             ov_value *parent) {

    if (!parents || !child || !parent)
        return true;

    return ov_dict_set(parents, child, parent, NULL);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_index_get_parent(const db_index *index,
                                  const ov_value *child) {

    if (!index || !index->parents || !child)
        return NULL;

    return ov_dict_get(index->parents, (void *)child);
}

/*----------------------------------------------------------------------------*/

static bool index_create(db_index *index) {

    ov_dict_config config = ov_dict_string_key_config(255);
    ov_dict_config ptr_config = ov_dict_intptr_key_config(255);

    *index = (db_index){
        .domains = ov_dict_create(config),
        .projects = ov_dict_create(config),
        .users = ov_dict_create(config),
        .roles = ov_dict_create(config),
        .loops = ov_dict_create(config),
        .parents = ov_dict_create(ptr_config),
    };

    /* domains was not checked */
    if (index->domains && index->projects && index->users && index->roles &&
        index->loops && index->parents)
        return true;

    index_free(index);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Ids are path names of the persistance and keys of JSON objects. The check
 * is the one of ov_ldap: the tools which write a file of the DB do not link
 * the DB. */
_Static_assert(IMPL_ID_MAX == OV_LDAP_IMPORT_ID_MAX, "one length of ids");

bool ov_vocs_db_valid_id(const char *id) { return ov_ldap_import_valid_id(id); }

/*----------------------------------------------------------------------------*/

/* Tells the scope container (users, roles, loops or projects of it) belongs
 * to, for the log: the file it is loaded from is named after the ids */
static const char *scope_name(const db_index *index, const ov_value *container,
                              char *out, size_t size) {

    const ov_value *scope = ov_vocs_db_index_get_parent(index, container);
    const char *id = ov_value_get_string(ov_value_object_get(scope, OV_KEY_ID));

    if (!id) {
        snprintf(out, size, "the DB");
        return out;
    }

    // of a project: the projects of a domain
    const ov_value *domain = ov_vocs_db_index_get_parent(
        index, ov_vocs_db_index_get_parent(index, scope));
    const char *domain_id =
        ov_value_get_string(ov_value_object_get(domain, OV_KEY_ID));

    // (both ids are valid ones: no control characters)
    if (domain_id)
        snprintf(out, size, "project %s of domain %s", id, domain_id);
    else
        snprintf(out, size, "domain %s", id);

    return out;
}

#define SCOPE_NAME_MAX (2 * IMPL_ID_MAX + 32)

/*----------------------------------------------------------------------------*/

/* Adds an entity to dict (0 for none). Its "id" is set to its key: the
 * scope of an entity is told by the "id" of its domain or project - a
 * project with the id of another was authorized as that one. */
static bool index_add(db_index *index, ov_dict *dict, const char *id,
                      ov_value *val, const char *type) {

    if (!ov_vocs_db_valid_id(id)) {
        ov_log_error("DB: invalid %s id %s in %s", type,
                     ov_string_sanitize(id),
                     scope_name(index, ov_vocs_db_index_get_parent(index, val),
                                (char[SCOPE_NAME_MAX]){0}, SCOPE_NAME_MAX));
        return false;
    }

    if (!ov_value_is_object(val)) {
        ov_log_error("DB: %s %s in %s is no object", type, id,
                     scope_name(index, ov_vocs_db_index_get_parent(index, val),
                                (char[SCOPE_NAME_MAX]){0}, SCOPE_NAME_MAX));
        return false;
    }

    ov_value *idval = ov_value_object_get(val, OV_KEY_ID);

    if (!idval || (0 != ov_string_compare(ov_value_get_string(idval), id))) {

        ov_value *str = ov_value_string(id);
        if (!str || !ov_value_object_set(val, OV_KEY_ID, str)) {
            ov_value_free(str);
            return false;
        }
    }

    if (!dict)
        return true;

    if (ov_dict_is_set(dict, id)) {
        const ov_value *other = ov_dict_get(dict, id);
        ov_log_error("DB: %s id %s used twice, in %s and in %s", type, id,
                     scope_name(index, ov_vocs_db_index_get_parent(index, other),
                                (char[SCOPE_NAME_MAX]){0}, SCOPE_NAME_MAX),
                     scope_name(index, ov_vocs_db_index_get_parent(index, val),
                                (char[SCOPE_NAME_MAX]){0}, SCOPE_NAME_MAX));
        if (index) index->duplicates++;
        return false;
    }

    char *key = strdup(id);
    if (!key)
        return false;

    // the key leaked when set failed
    if (!ov_dict_set(dict, key, val, NULL)) {
        free(key);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

struct index_section {

    db_index *index;
    ov_dict *dict;
    ov_dict *parents;
    ov_value *container;
    const char *type;
    bool roles;
};

static bool index_entity(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct index_section *section = data;
    ov_dict *dict = section->dict;

    if (section->roles) {

        /* Each domain and project has an admin role of its own: indexed,
         * "admin" was the one of whatever scope was indexed last, and gave
         * its users the loops of the admin roles of all scopes. */
        if (0 == strcmp(key, OV_KEY_ADMIN))
            dict = NULL;

        /* The state of a user keeps its data under "data", next to the
         * states of its roles */
        if (0 == strcmp(key, OV_KEY_DATA)) {
            ov_log_error("DB: role id %s is reserved", OV_KEY_DATA);
            return false;
        }
    }

    if (!index_set_parent(section->parents, val, section->container))
        return false;

    return index_add(section->index, dict, key, val, section->type);
}

/*----------------------------------------------------------------------------*/

static bool index_section(db_index *index, ov_value *scope, const char *key,
                          ov_dict *dict, const char *type) {

    ov_dict *parents = index->parents;

    ov_value *entities = ov_value_object_get(scope, key);
    if (!entities)
        return true;

    // e.g. "roles":[] was stored and failed half indexed
    if (!ov_value_is_object(entities)) {
        ov_log_error("DB: %s of %s are no object", key,
                     ov_value_get_string(ov_value_pointer_get(scope, "/" OV_KEY_ID)));
        return false;
    }

    if (!index_set_parent(parents, entities, scope))
        return false;

    struct index_section section = {.index = index,
                                    .dict = dict,
                                    .parents = parents,
                                    .container = entities,
                                    .type = type,
                                    .roles = (0 == strcmp(key, OV_KEY_ROLES))};

    return ov_value_object_for_each(entities, &section, index_entity);
}

/*----------------------------------------------------------------------------*/

static bool index_scope(db_index *index, ov_value *scope) {

    return index_section(index, scope, OV_KEY_USERS, index->users,
                         OV_KEY_USER) &&
           index_section(index, scope, OV_KEY_ROLES, index->roles,
                         OV_KEY_ROLE) &&
           index_section(index, scope, OV_KEY_LOOPS, index->loops,
                         OV_KEY_LOOP);
}

/*----------------------------------------------------------------------------*/

struct index_projects_ctx {
    db_index *index;
    ov_value *projects;
};

static bool index_project(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct index_projects_ctx *ctx = data;
    db_index *index = ctx->index;

    if (!index_set_parent(index->parents, val, ctx->projects))
        return false;

    return index_add(index, index->projects, key, val, OV_KEY_PROJECT) &&
           index_scope(index, val);
}

/*----------------------------------------------------------------------------*/

static bool same_but_case(const char *a, const char *b) {

    if (0 == strcmp(a, b))
        return false;

    for (; *a && *b; ++a, ++b) {

        const char x = (('A' <= *a) && ('Z' >= *a)) ? (char)(*a - 'A' + 'a') : *a;
        const char y = (('A' <= *b) && ('Z' >= *b)) ? (char)(*b - 'A' + 'a') : *b;

        if (x != y)
            return false;
    }

    return *a == *b;
}

/*----------------------------------------------------------------------------*/

/* Ids of entities (the keys of object) which differ from another one only
 * in ASCII case, all of them, set to collisions. Only ASCII is folded:
 * the persistance writes an entity whose name the file system takes for
 * another one (by case or normalization of Unicode) to another directory,
 * this is to refuse new ones of the common case. */
struct case_fold {

    ov_dict **collisions; // created with the first
    ov_dict *folded;
    const char *domain; // of the projects, NULL: the domains
    const char *type;
};

/* Names of case_collisions: ids contain no '/' */
static bool collision_add(const struct case_fold *fold, const char *id) {

    if (!*fold->collisions)
        *fold->collisions = ov_dict_create(ov_dict_string_key_config(255));

    if (!*fold->collisions)
        return false;

    const size_t size =
        (fold->domain ? strlen(fold->domain) + 1 : 0) + strlen(id) + 1;

    char *name = calloc(1, size);
    if (!name)
        return false;

    snprintf(name, size, "%s%s%s", fold->domain ? fold->domain : "",
             fold->domain ? "/" : "", id);

    if (ov_dict_is_set(*fold->collisions, name)) {
        free(name);
        return true;
    }

    // (no value: the name is what counts)
    if (!ov_dict_set(*fold->collisions, name, (void *)(intptr_t)1, NULL)) {
        free(name);
        return false;
    }

    return true;
}

static bool fold_key(const char *key, ov_value *val, void *data) {

    UNUSED(val);

    if (!key)
        return true;

    struct case_fold *fold = data;

    char *lower = strdup(key);
    if (!lower)
        return false;

    for (char *c = lower; *c; ++c) {
        if (('A' <= *c) && ('Z' >= *c))
            *c = (char)(*c - 'A' + 'a');
    }

    const char *other = ov_dict_get(fold->folded, lower);

    if (other) {

        // with each index built: told once at the inject
        ov_log_debug("DB: %s %s differs from %s only in case", fold->type,
                     key, other);
        free(lower);
        return collision_add(fold, other) && collision_add(fold, key);
    }

    // the key of the object, which outlives the dict
    if (!ov_dict_set(fold->folded, lower, (void *)key, NULL)) {
        free(lower);
        return false;
    }

    return true;
}

static bool find_case_collisions(ov_dict **collisions, const ov_value *object,
                                 const char *domain, const char *type) {

    if (!ov_value_is_object(object) || (2 > ov_value_object_count(object)))
        return true;

    struct case_fold fold = {
        .collisions = collisions,
        .folded = ov_dict_create(ov_dict_string_key_config(255)),
        .domain = domain,
        .type = type,
    };

    bool ok = fold.folded &&
              ov_value_object_for_each(object, &fold, fold_key);

    fold.folded = ov_dict_free(fold.folded);
    return ok;
}

/*----------------------------------------------------------------------------*/

struct new_collision {

    ov_dict *former;
    const char *found; // name of case_collisions
};

static bool collision_is_new(const void *key, void *val, void *data) {

    UNUSED(val);
    struct new_collision *self = data;

    if (!key || (self->former && ov_dict_is_set(self->former, key)))
        return true;

    self->found = key;
    return false;
}

/* An id of now which collides and did not in former, NULL if there is none.
 * The ids, not their number: a change which removed one collision and added
 * another was taken. (Two which collided before did so with each other, if
 * their ids collide now.) */
static const char *new_case_collision(ov_dict *former, ov_dict *now) {

    struct new_collision self = {.former = former};

    if (now)
        ov_dict_for_each(now, &self, collision_is_new);

    return self.found;
}

/*----------------------------------------------------------------------------*/

struct index_domains_ctx {
    db_index *index;
    ov_value *domains;
};

static bool index_domain(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct index_domains_ctx *ctx = data;
    db_index *index = ctx->index;

    if (!index_set_parent(index->parents, val, ctx->domains))
        return false;

    if (!index_add(index, index->domains, key, val, OV_KEY_DOMAIN) ||
        !index_scope(index, val))
        return false;

    ov_value *projects = ov_value_object_get(val, OV_KEY_PROJECTS);
    if (!projects)
        return true;

    if (!ov_value_is_object(projects)) {
        ov_log_error("DB: projects of %s are no object", key);
        return false;
    }

    if (!index_set_parent(index->parents, projects, val))
        return false;

    struct index_projects_ctx pctx = {.index = index, .projects = projects};
    return ov_value_object_for_each(projects, &pctx, index_project) &&
           find_case_collisions(&index->case_collisions, projects, key,
                                OV_KEY_PROJECT);
}

/*----------------------------------------------------------------------------*/

/* Builds the index of domains into a new index, checks every id */
static bool index_build(db_index *index, ov_value *domains) {

    if (!index_create(index))
        return false;

    if (!domains)
        return true;

    struct index_domains_ctx dctx = {.index = index, .domains = domains};

    if (ov_value_is_object(domains) &&
        ov_value_object_for_each(domains, &dctx, index_domain) &&
        find_case_collisions(&index->case_collisions, domains, NULL,
                             OV_KEY_DOMAIN))
        return true;

    index_free(index);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Calls func for every domain and project */
struct scope_walk {

    bool (*func)(ov_value *scope, void *data);
    void *data;
};

static bool walk_project(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct scope_walk *walk = data;
    return walk->func(val, walk->data);
}

static bool walk_domain(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    struct scope_walk *walk = data;

    if (!walk->func(val, walk->data))
        return false;

    ov_value *projects = ov_value_object_get(val, OV_KEY_PROJECTS);
    if (!projects)
        return true;

    return ov_value_object_for_each(projects, walk, walk_project);
}

bool ov_vocs_db_for_each_scope(ov_value *domains,
                           bool (*func)(ov_value *scope, void *data),
                           void *data) {

    if (!domains)
        return true;

    struct scope_walk walk = {.func = func, .data = data};
    return ov_value_object_for_each(domains, &walk, walk_domain);
}

/*----------------------------------------------------------------------------*/

struct prune {

    ov_dict *dict;    // ids which exist
    const char *keep; // a key which is no id, NULL: none
    ov_value *out;    // ids to drop
};

static bool collect_missing(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    UNUSED(val);
    struct prune *prune = data;

    if (ov_dict_is_set(prune->dict, key) ||
        (prune->keep && (0 == strcmp(key, prune->keep))))
        return true;

    ov_value *str = ov_value_string(key);
    if (!str || !ov_value_array_push(prune->out, str)) {
        ov_value_free(str);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Drops the members of members, whose ids are not in dict
 * @param keep  a key which is no id, and stays */
static bool prune_members_but(ov_value *members, ov_dict *dict,
                              const char *keep) {

    if (!ov_value_is_object(members))
        return true;

    struct prune prune = {
        .dict = dict, .keep = keep, .out = ov_value_array()};
    if (!prune.out)
        return false;

    bool result = ov_value_object_for_each(members, &prune, collect_missing);

    for (size_t i = 0; result && (i < ov_value_array_count(prune.out)); ++i) {

        const char *id = ov_value_get_string(ov_value_array_get(prune.out, i));
        ov_log_info("DB: dropped reference to %s, which does not exist", id);
        ov_value_object_del(members, id);
    }

    prune.out = ov_value_free(prune.out);
    return result;
}

static bool prune_members(ov_value *members, ov_dict *dict) {

    return prune_members_but(members, dict, NULL);
}

/*----------------------------------------------------------------------------*/

/* State of a user: /<role>/<loop>, and /data (ov_vocs_db_set_user_data) */
static bool prune_state_role(const char *key, ov_value *val, void *data) {

    const db_index *index = data;

    return (0 == strcmp(key, OV_KEY_DATA)) || prune_members(val, index->loops);
}

static bool prune_state_user(const char *key, ov_value *val, void *data) {

    UNUSED(key);
    const db_index *index = data;

    return !ov_value_is_object(val) ||
           (prune_members_but(val, index->roles, OV_KEY_DATA) &&
            ov_value_object_for_each(val, data, prune_state_role));
}

/* The state of users, roles and loops which do not exist: one of their id,
 * created later (by somebody else, in another domain), got it */
static void prune_state(ov_vocs_db *self) {

    if (!self->data.state)
        return;

    if (!prune_members(self->data.state, self->index.users) ||
        !ov_value_object_for_each(self->data.state, &self->index,
                                  prune_state_user))
        ov_log_error("DB: the state of what was deleted is not removed");
}

/*----------------------------------------------------------------------------*/

static bool id_is_set(const void *key, void *val, void *data) {

    UNUSED(val);
    return !key || ov_dict_is_set(data, key);
}

/* Whether a role or loop is gone: the whole state is searched then only (it
 * has users x roles x loops entries) */
static bool role_or_loop_gone(const db_index *former, const db_index *now) {

    return !ov_dict_for_each(former->roles, now->roles, id_is_set) ||
           !ov_dict_for_each(former->loops, now->loops, id_is_set);
}

/*----------------------------------------------------------------------------*/

static bool prune_role(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    db_index *index = data;
    return prune_members(ov_value_object_get(val, OV_KEY_USERS), index->users);
}

static bool prune_loop(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    db_index *index = data;
    return prune_members(ov_value_object_get(val, OV_KEY_ROLES), index->roles);
}

static bool prune_scope(ov_value *scope, void *data) {

    ov_value *roles = ov_value_object_get(scope, OV_KEY_ROLES);
    ov_value *loops = ov_value_object_get(scope, OV_KEY_LOOPS);

    return (!roles || ov_value_object_for_each(roles, data, prune_role)) &&
           (!loops || ov_value_object_for_each(loops, data, prune_loop));
}

/*----------------------------------------------------------------------------*/

/* References to users of roles and to roles of loops, which do not exist:
 * a user deleted stayed member of its roles - of the admin role too - and a
 * role deleted kept the permissions of its loops; an entity created with
 * the id again, in whatever domain, got them. */
static bool prune_references(ov_value *domains, db_index *index) {

    return ov_vocs_db_for_each_scope(domains, prune_scope, index);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_txn_begin(ov_vocs_db *self, txn *t) {

    ov_value *copy = NULL;
    db_index index = {0};

    *t = (txn){.domains = self->data.domains, .index = self->index};

    if (self->data.domains) {

        if (!ov_value_copy((void **)&copy, self->data.domains))
            goto error;

    } else {

        copy = ov_value_object();
        if (!copy)
            goto error;
    }

    if (!index_build(&index, copy))
        goto error;

    self->data.domains = copy;
    self->index = index;
    return true;

error:
    copy = ov_value_free(copy);
    return false;
}

/*----------------------------------------------------------------------------*/

/* One spelling of an address: "FF15::1", "ff15:0::1" and "::ffff:239.1.1.1"
 * are the groups ff15::1 and 239.1.1.1 on the wire, so they are compared as
 * such. Names are compared as written, without case. */
static void group_host_canonical(const char *host, char *out, size_t size) {

    struct in_addr v4 = {0};
    struct in6_addr v6 = {0};

    if (1 == inet_pton(AF_INET, host, &v4)) {

        if (inet_ntop(AF_INET, &v4, out, size))
            return;

    } else if (1 == inet_pton(AF_INET6, host, &v6)) {

        if (IN6_IS_ADDR_V4MAPPED(&v6)) {
            memcpy(&v4, v6.s6_addr + 12, sizeof(v4));
            if (inet_ntop(AF_INET, &v4, out, size))
                return;
        } else if (inet_ntop(AF_INET6, &v6, out, size)) {
            return;
        }
    }

    size_t i = 0;
    for (; (i + 1 < size) && host[i]; i++) {
        out[i] = (char)tolower((unsigned char)host[i]);
    }
    out[i] = 0;
}

/* "host:port" of the multicast group of a loop, false if it has none */
static bool group_of_loop(ov_value *loop, char *out, size_t size) {

    ov_socket_configuration group = ov_socket_configuration_from_value(
        ov_value_object_get(loop, OV_KEY_MULTICAST),
        (ov_socket_configuration){0});

    if ((0 == group.host[0]) || (0 == group.port))
        return false;

    char host[OV_HOST_NAME_MAX] = {0};
    group_host_canonical(group.host, host, sizeof(host));

    int len = snprintf(out, size, "%s:%" PRIu16, host, group.port);
    return (0 < len) && ((size_t)len < size);
}

struct groups {

    ov_dict *former; // loops before the change
    ov_dict *used;   // "host:port" to the id of a loop
};

#define GROUP_MAX (OV_HOST_NAME_MAX + 10)

static bool group_collect(const void *key, void *val, void *data) {

    if (!key)
        return true;

    struct groups *groups = data;
    char group[GROUP_MAX] = {0};

    if (!group_of_loop(val, group, sizeof(group)) ||
        ov_dict_get(groups->used, group))
        return true;

    char *name = ov_string_dup(group);
    if (name && ov_dict_set(groups->used, name, (void *)key, NULL))
        return true;

    free(name);
    return false;
}

static bool group_check(const void *key, void *val, void *data) {

    if (!key)
        return true;

    struct groups *groups = data;
    char group[GROUP_MAX] = {0};
    char former[GROUP_MAX] = {0};

    if (!group_of_loop(val, group, sizeof(group)))
        return true;

    const char *other = ov_dict_get(groups->used, group);
    if (!other || (0 == strcmp(other, key)))
        return true;

    /* One of the two has to be a new one: a DB which has such loops already
     * is changed as before */

    ov_value *loops[] = {ov_dict_get(groups->former, key),
                         ov_dict_get(groups->former, other)};

    for (size_t i = 0; i < 2; i++) {

        if (group_of_loop(loops[i], former, sizeof(former)) &&
            (0 == strcmp(group, former)))
            continue;

        ov_log_error("DB: multicast group %s of loop %s is the one of loop %s "
                     "already",
                     group, (const char *)key, other);
        return false;
    }

    return true;
}

/* Two loops of the same group are one: everybody heard both, whatever the
 * permissions are. */
static bool groups_valid(ov_dict *former, ov_dict *loops, bool *in_use) {

    struct groups groups = {.former = former, .used = ov_dict_create(
                                                  ov_dict_string_key_config(255))};

    bool ok = groups.used && ov_dict_for_each(loops, &groups, group_collect);

    if (ok && !ov_dict_for_each(loops, &groups, group_check)) {
        *in_use = true;
        ok = false;
    }

    groups.used = ov_dict_free(groups.used);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* Levels of objects and arrays of all the data. With more of them the messages
 * with it are refused by whoever gets them (OV_VALUE_DEFAULT_MAX_DEPTH): no
 * vocs got its users any more, and no admin could delete the value. */
#define DB_MAX_DEPTH 64

/* Not looked deeper: this is far more than a message or a file may have, and
 * each level takes some of the stack */
#define DB_MAX_DEPTH_SEEN 256

struct depth {

    size_t level;
    size_t max;
};

static bool depth_of_entry(const char *key, ov_value *val, void *data);
static bool depth_of_item(size_t index, ov_value *val, void *data);

static void depth_of(const ov_value *val, struct depth *depth) {

    const bool object = ov_value_is_object(val);

    if (!object && !ov_value_is_array(val))
        return;

    depth->level++;

    if (depth->level > depth->max)
        depth->max = depth->level;

    const bool go_on = (depth->level < DB_MAX_DEPTH_SEEN);

    if (go_on && object)
        ov_value_object_for_each(val, depth, depth_of_entry);

    if (go_on && !object)
        ov_value_array_for_each(val, depth, depth_of_item);

    depth->level--;
}

static bool depth_of_entry(const char *key, ov_value *val, void *data) {

    UNUSED(key);
    depth_of(val, data);
    return true;
}

static bool depth_of_item(size_t index, ov_value *val, void *data) {

    UNUSED(index);
    depth_of(val, data);
    return true;
}

/* A DB which has such a value already is changed as before */
static bool depth_valid(const ov_value *former, const ov_value *domains) {

    struct depth now = {0};
    depth_of(domains, &now);

    if (now.max <= DB_MAX_DEPTH)
        return true;

    struct depth before = {0};
    depth_of(former, &before);

    if ((now.max < DB_MAX_DEPTH_SEEN) && (now.max <= before.max))
        return true;

    ov_log_error("DB: change refused, more than %i levels of values",
                 DB_MAX_DEPTH);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Is val, within the data at level, not too deep? */
bool ov_vocs_db_depth_valid(const ov_value *val, size_t level) {

    struct depth depth = {.level = level, .max = level};
    depth_of(val, &depth);

    if (depth.max <= DB_MAX_DEPTH)
        return true;

    ov_log_error("DB: value refused, more than %i levels", DB_MAX_DEPTH);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_txn_end(ov_vocs_db *self, txn *t, bool ok) {

    db_index index = {0};
    bool in_use = false;
    bool too_deep = false;
    bool case_collision = false;

    if (ok && !depth_valid(t->domains, self->data.domains)) {

        too_deep = true;
        ok = false;
    }

    if (ok)
        ok = index_build(&index, self->data.domains) &&
             prune_references(self->data.domains, &index) &&
             groups_valid(t->index.loops, index.loops, &in_use);

    /* A new domain or project whose id differs from one of its siblings
     * only in case (ones there before, loaded, are kept) */
    const char *collision =
        ok ? new_case_collision(t->index.case_collisions,
                                index.case_collisions)
           : NULL;

    if (collision) {

        ov_log_error("DB: change refused, id %s differs from another one "
                     "only in case",
                     collision);
        case_collision = true;

        // (a domain may be the one of somebody else)
        if (!strchr(collision, '/'))
            self->id_collisions++;

        ok = false;
    }

    // (an id of another scope taken by the change)
    self->id_collisions += index.duplicates;
    index_free(&self->index);

    if (ok) {

        const bool gone = role_or_loop_gone(&t->index, &index);

        self->index = index;
        t->domains = ov_value_free(t->domains);
        index_free(&t->index);

        if (gone)
            prune_state(self);
        else if (self->data.state)
            prune_members(self->data.state, self->index.users);

    } else {

        index_free(&index);
        self->data.domains = ov_value_free(self->data.domains);
        self->data.domains = t->domains;
        self->index = t->index;
    }

    *t = (txn){.refused = in_use     ? "multicast group already in use."
                          : too_deep ? "value nested too deep."
                          : case_collision
                              ? OV_VOCS_DB_REFUSED_CASE
                              : NULL};
    self->refused = t->refused;
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_vocs_db *ov_vocs_db_cast(const void *self) {

    if (!self)
        goto error;

    if (ov_magic_u16(self) == OV_VOCS_DB_MAGIC_BYTE)
        return (ov_vocs_db *)self;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_vocs_db *ov_vocs_db_create(ov_vocs_db_config config) {

    ov_vocs_db *self = NULL;

    if (0 == config.timeout.ldap_request_usec)
        config.timeout.ldap_request_usec = 5000000;

    if (0 == config.password.length)
        config.password.length = IMPL_DEFAULT_PASSWORD_LENGTH;

    if (0 == config.password.min_length)
        config.password.min_length = IMPL_DEFAULT_PASSWORD_MIN_LENGTH;

    /* New hashes are not weaker than the ones of former versions. Not
     * refused: the hashes stored are valid whatever the config tells, and a
     * service which does not start locks everybody out. */
    if ((0 != config.password.params.workfactor) &&
        (config.password.params.workfactor < OV_PASSWORD_WORKFACTOR_LEGACY)) {

        ov_log_warning("DB config: password workfactor %" PRIu32 " is too "
                       "low, %i used",
                       config.password.params.workfactor,
                       OV_PASSWORD_WORKFACTOR_LEGACY);

        config.password.params.workfactor = OV_PASSWORD_WORKFACTOR_LEGACY;
    }

    /* No password could be set with them, and none replaced by a stronger
     * hash */
    if (!ov_password_params_usable(config.password.params,
                                   config.password.length)) {

        ov_log_error("DB config: no password can be hashed with workfactor "
                     "%" PRIu32 ", blocksize %u, parallel %u and length %zu, "
                     "the defaults are used",
                     config.password.params.workfactor,
                     (unsigned)config.password.params.blocksize,
                     (unsigned)config.password.params.parallel,
                     config.password.length);

        config.password.params = (ov_password_hash_parameter){0};
        config.password.length = IMPL_DEFAULT_PASSWORD_LENGTH;
    }

    self = calloc(1, sizeof(ov_vocs_db));
    if (!self)
        goto error;

    // recursive: public functions are used within ov_vocs_db_lock
    pthread_mutexattr_t attr;

    if (0 != pthread_mutexattr_init(&attr)) {
        self = ov_data_pointer_free(self);
        goto error;
    }

    bool locking =
        (0 == pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE)) &&
        (0 == pthread_mutex_init(&self->lock, &attr));

    pthread_mutexattr_destroy(&attr);

    if (!locking) {
        self = ov_data_pointer_free(self);
        goto error;
    }

    self->magic_byte = OV_VOCS_DB_MAGIC_BYTE;
    self->config = config;

    if (!index_create(&self->index))
        goto error;

    self->throttle = ov_auth_throttle_create(ov_auth_throttle_config_default());
    if (!self->throttle)
        goto error;

    return self;
error:
    ov_vocs_db_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_vocs_db_rehashed(ov_vocs_db *self) {

    if (!ov_vocs_db_cast(self))
        return 0;

    return atomic_load(&self->rehashed);
}

/*----------------------------------------------------------------------------*/

ov_vocs_db *ov_vocs_db_free(ov_vocs_db *self) {

    if (!self || !ov_vocs_db_cast(self))
        return self;

    ov_vocs_db_persistance *persistance = NULL;
    if (ov_vocs_db_lock(self)) {
        persistance = self->persistance;
        self->persistance = NULL;
        ov_vocs_db_unlock(self);
    }

    if (persistance) {
        ov_vocs_db_persistance_i_detach_db(persistance);
    }

    self->magic_byte = 0;

    index_free(&self->index);
    self->dummy_password = ov_value_free(self->dummy_password);
    self->throttle = ov_auth_throttle_free(self->throttle);
    self->data.domains = ov_value_free(self->data.domains);
    self->data.state = ov_value_free(self->data.state);
    self->ldap_reserved = ov_value_free(self->ldap_reserved);
    pthread_mutex_destroy(&self->lock);

    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_lock(ov_vocs_db *self) {

    return self && (0 == pthread_mutex_lock(&self->lock));
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_unlock(ov_vocs_db *self) {

    return self && (0 == pthread_mutex_unlock(&self->lock));
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_dump(FILE *stream, ov_vocs_db *self) {

    DB_LOCK(self);

    if (!stream || !self)
        goto error;

    char *str = ov_value_json_encode(self->data.domains);
    fprintf(stream, "DOMAINS ----->\n%s\n", str ? str : "(null)");
    if (str)
        ov_arch_explicit_bzero(str, strlen(str));
    str = ov_data_pointer_free(str);

    str = ov_value_json_encode(self->data.state);
    fprintf(stream, "STATE ----->\n%s\n", str ? str : "(null)");
    if (str)
        ov_arch_explicit_bzero(str, strlen(str));
    str = ov_data_pointer_free(str);

    fprintf(stream, "\nINDEX domains ----->\n");
    ov_dict_dump(stream, self->index.domains);

    fprintf(stream, "\nINDEX projects ----->\n");
    ov_dict_dump(stream, self->index.projects);

    fprintf(stream, "\nINDEX users ----->\n");
    ov_dict_dump(stream, self->index.users);

    fprintf(stream, "\nINDEX roles ----->\n");
    ov_dict_dump(stream, self->index.roles);

    fprintf(stream, "\nINDEX loops ----->\n");
    ov_dict_dump(stream, self->index.loops);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static uint64_t json_number_to_uint64(const ov_value *v, uint64_t max) {

    uint64_t out = 0;
    return ov_value_get_uint64(v, max, &out) ? out : 0;
}

ov_vocs_db_config ov_vocs_db_config_from_value(const ov_value *value) {

    ov_vocs_db_config config = {0};

    const ov_value *conf = ov_value_object_get(value, OV_KEY_DB);
    if (!conf)
        conf = value;

    config.timeout.ldap_request_usec = json_number_to_uint64(
        ov_value_pointer_get(conf, "/" OV_KEY_TIMEOUT "/ldap_request_usec"),
        UINT64_MAX);

    config.password.length = (size_t)json_number_to_uint64(
        ov_value_pointer_get(conf, "/" OV_KEY_PASSWORD "/" OV_KEY_LENGTH),
        1024);

    config.password.params.workfactor = (uint32_t)json_number_to_uint64(
        ov_value_pointer_get(conf, "/" OV_KEY_PASSWORD "/" OV_KEY_WORKFACTOR),
        UINT32_MAX);

    config.password.params.blocksize = (uint16_t)json_number_to_uint64(
        ov_value_pointer_get(conf, "/" OV_KEY_PASSWORD "/" OV_KEY_BLOCKSIZE),
        UINT16_MAX);

    config.password.params.parallel = (uint16_t)json_number_to_uint64(
        ov_value_pointer_get(conf, "/" OV_KEY_PASSWORD "/" OV_KEY_PARALLEL),
        UINT16_MAX);

    config.password.min_length = (size_t)json_number_to_uint64(
        ov_value_pointer_get(conf, "/" OV_KEY_PASSWORD "/min_length"), 1024);

    config.password.no_upgrade = ov_value_is_false(
        ov_value_pointer_get(conf, "/" OV_KEY_PASSWORD "/upgrade"));

    return config;
}

/*----------------------------------------------------------------------------*/

ov_vocs_db_entity ov_vocs_db_entity_from_string(const char *string) {

    if (!string)
        goto error;

    if (0 == strcmp(string, OV_KEY_USER)) {

        return OV_VOCS_DB_USER;

    } else if (0 == strcmp(string, OV_KEY_ROLE)) {

        return OV_VOCS_DB_ROLE;

    } else if (0 == strcmp(string, OV_KEY_LOOP)) {

        return OV_VOCS_DB_LOOP;

    } else if (0 == strcmp(string, OV_KEY_PROJECT)) {

        return OV_VOCS_DB_PROJECT;

    } else if (0 == strcmp(string, OV_KEY_DOMAIN)) {

        return OV_VOCS_DB_DOMAIN;
    }

error:
    return OV_VOCS_DB_ENTITY_ERROR;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #INDEX FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_dict *ov_vocs_db_get_index_dict(ov_vocs_db *self, ov_vocs_db_entity entity) {

    OV_ASSERT(self);

    ov_dict *dict = NULL;

    switch (entity) {

    case OV_VOCS_DB_DOMAIN:
        dict = self->index.domains;
        break;

    case OV_VOCS_DB_PROJECT:
        dict = self->index.projects;
        break;

    case OV_VOCS_DB_LOOP:
        dict = self->index.loops;
        break;

    case OV_VOCS_DB_ROLE:
        dict = self->index.roles;
        break;

    case OV_VOCS_DB_USER:
        dict = self->index.users;
        break;

    default:
        dict = NULL;
    }

    return dict;
}

/*----------------------------------------------------------------------------*/

/* Users of LDAP with a name of ov_vocs_db_set_ldap_reserved_users, as that
 * one drops them: a DB loaded, or injected by somebody, with one imported
 * before the name was reserved (or by another service, whose names are
 * others) kept it, and its owner in the directory logged in with LDAP. */
struct reserved_user {
    struct reserved_user *next;
    ov_value *users; // of a domain or project
    char *id;
    ov_value *user; // taken out of users
};

struct reserved_drop {
    const ov_vocs_db *self;
    ov_value *users;
    struct reserved_user *first;
};

static bool collect_reserved_user(const char *key, ov_value *val, void *data) {

    struct reserved_drop *drop = data;

    if (!key || !ov_value_is_true(ov_value_object_get(val, OV_KEY_LDAP)) ||
        !ov_vocs_db_i_is_ldap_reserved(drop->self, key))
        return true;

    struct reserved_user *entry = calloc(1, sizeof(struct reserved_user));
    char *id = strdup(key);

    if (!entry || !id) {
        free(entry);
        free(id);
        return false;
    }

    *entry = (struct reserved_user){
        .next = drop->first, .users = drop->users, .id = id};
    drop->first = entry;
    return true;
}

static bool collect_reserved_of_scope(ov_value *scope, void *data) {

    struct reserved_drop *drop = data;

    drop->users = ov_value_object_get(scope, OV_KEY_USERS);

    return !ov_value_is_object(drop->users) ||
           ov_value_object_for_each(drop->users, drop, collect_reserved_user);
}

/* Takes the users out of data, to be ended with reserved_done */
static bool drop_reserved_ldap_users(struct reserved_drop *drop,
                                     ov_value *data) {

    if (0 == ov_value_array_count(drop->self->ldap_reserved))
        return true;

    if (!ov_vocs_db_for_each_scope(data, collect_reserved_of_scope, drop))
        return false;

    for (struct reserved_user *u = drop->first; u; u = u->next)
        u->user = ov_value_object_remove(u->users, u->id);

    return true;
}

/* taken: the data is the one of the DB now. Else it is the one of the caller
 * still, who gets it back with its users. */
static bool reserved_done(struct reserved_drop *drop, bool taken) {

    while (drop->first) {

        struct reserved_user *u = drop->first;
        drop->first = u->next;

        if (taken)
            ov_log_error("LDAP: user %s of the auth data is reserved (a user "
                         "of the config of the service), dropped",
                         ov_string_sanitize(u->id));
        else if (u->user && ov_value_object_set(u->users, u->id, u->user))
            u->user = NULL;

        ov_value_free(u->user);
        free(u->id);
        free(u);
    }

    return taken;
}

/*----------------------------------------------------------------------------*/

/* The data was stored before its index was built: if that failed, the DB
 * kept the data and a half built index - and the caller freed the data it
 * still owned. Now the data is taken only if its index is built. */
static bool inject_auth(ov_vocs_db *self, ov_value *data, bool check) {

    db_index index = {0};
    bool in_use = false;

    self->refused = NULL;

    if (check && !depth_valid(self->data.domains, data)) {
        self->refused = "value nested too deep.";
        return false;
    }

    struct reserved_drop drop = {.self = self};

    if (ov_value_is_object(data) && !drop_reserved_ldap_users(&drop, data))
        return reserved_done(&drop, false);

    if (!index_build(&index, data)) {
        ov_log_error("DB inject of auth data refused");
        return reserved_done(&drop, false);
    }

    if (check && !groups_valid(self->index.loops, index.loops, &in_use)) {
        index_free(&index);
        if (in_use)
            self->refused = "multicast group already in use.";
        return reserved_done(&drop, false);
    }

    /* Loaded (check false): kept as they are, new ones are refused. A
     * change by somebody adds none, as ov_vocs_db_txn_end. */
    if (!check && index.case_collisions)
        ov_log_warning("DB: %" PRIi64 " domains or projects with an id which "
                       "differs from another one only in case - kept, new "
                       "ones are refused",
                       ov_dict_count(index.case_collisions));

    const char *collision =
        check ? new_case_collision(self->index.case_collisions,
                                   index.case_collisions)
              : NULL;

    if (collision) {
        ov_log_error("DB inject of auth data refused: id %s differs from "
                     "another one only in case",
                     collision);
        if (!strchr(collision, '/'))
            self->id_collisions++;
        self->refused = OV_VOCS_DB_REFUSED_CASE;
        index_free(&index);
        return reserved_done(&drop, false);
    }

    // last: it changes the data, which is the one of the caller if refused
    if (!prune_references(data, &index)) {
        index_free(&index);
        return reserved_done(&drop, false);
    }

    reserved_done(&drop, true);

    ov_log_info("DB inject new auth dataset");

    index_free(&self->index);
    self->data.domains = ov_value_free(self->data.domains);

    self->index = index;
    self->data.domains = data;

    prune_state(self);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool inject_state(ov_vocs_db *self, ov_value *data) {

    if (!ov_value_is_object(data))
        return false;

    ov_log_info("DB inject new state dataset");
    self->data.state = ov_value_free(self->data.state);
    self->data.state = data;

    /* The state of users, roles and loops the auth data does not hold is
     * dropped, as with each change of auth: a user is deleted in auth at once, in the state
     * on disk with its next snapshot. After a crash in between, a new user
     * of the same id got the state of the deleted one, its credentials of
     * WebAuthn too. (Without auth data nobody can be told to be missing.) */
    if (self->data.domains && self->index.users)
        prune_state(self);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_inject(ov_vocs_db *self, ov_vocs_db_type type,
                       ov_value *data) {

    DB_LOCK(self);

    if (!self || !data)
        goto error;

    switch (type) {

    case OV_VOCS_DB_TYPE_AUTH:
        return inject_auth(self, data, false);

    case OV_VOCS_DB_TYPE_STATE:
        return inject_state(self, data);
    }

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* ov_vocs_db_inject of users, roles and loops changed by somebody, refused as
 * ov_vocs_db_txn_end does */
bool ov_vocs_db_i_replace_auth(ov_vocs_db *self, ov_value *data) {

    DB_LOCK(self);

    return self && data && inject_auth(self, data, true);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_eject(ov_vocs_db *self, ov_vocs_db_type type) {

    DB_LOCK(self);

    ov_value *out = NULL;

    if (!self)
        return NULL;

    const ov_value *data = NULL;

    switch (type) {

    case OV_VOCS_DB_TYPE_AUTH:
        data = self->data.domains;
        break;

    case OV_VOCS_DB_TYPE_STATE:
        data = self->data.state;
        break;
    }

    // (told apart: nothing within is no failure)
    if (data && !ov_value_copy((void **)&out, data)) out = NULL;
    errno = (data && !out) ? ENOMEM : 0;

    return out;
}

struct search_case {

    const char *id;
    bool found;
};

static bool search_same_but_case(const void *key, void *val, void *data) {

    UNUSED(val);
    struct search_case *self = data;

    if (key && same_but_case(key, self->id))
        self->found = true;

    return !self->found;
}

/* An id of dict (domains or projects) differs from id only in case */
static bool differs_in_case(ov_dict *dict, const char *id) {

    struct search_case search = {.id = id};
    ov_dict_for_each(dict, &search, search_same_but_case);
    return search.found;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_domain_differs_in_case(ov_vocs_db *self, const char *id) {

    DB_LOCK(self);

    return self && id && differs_in_case(self->index.domains, id);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_projects_differ_in_case(ov_vocs_db *self, const char *domain,
                                          const ov_value *projects, char *id,
                                          size_t size) {

    DB_LOCK(self);

    if (!self || !domain || !id || (0 == size))
        return false;

    id[0] = 0;

    ov_dict *collisions = NULL;

    // (without memory: up to the change itself)
    find_case_collisions(&collisions, projects, domain, OV_KEY_PROJECT);

    const char *found =
        new_case_collision(self->index.case_collisions, collisions);

    if (found)
        snprintf(id, size, "%s", found + strlen(domain) + 1);

    ov_dict_free(collisions);
    return NULL != found;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_id_in_use(ov_vocs_db *self, const char *id) {

    DB_LOCK(self);

    // default to true on error
    if (!self || !id)
        return true;

    return ov_dict_get(self->index.domains, id) ||
           ov_dict_get(self->index.projects, id) ||
           ov_dict_get(self->index.users, id) ||
           ov_dict_get(self->index.roles, id) ||
           ov_dict_get(self->index.loops, id);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_check_id_exists(ov_vocs_db *self, const char *id) {

    DB_LOCK(self);

    /* One which differs only in case is refused as id of a domain, or of a
     * project of the same domain: it was told to be free */
    return ov_vocs_db_i_id_in_use(self, id) ||
           differs_in_case(self->index.domains, id) ||
           differs_in_case(self->index.projects, id);
}

/*----------------------------------------------------------------------------*/

const char *ov_vocs_db_refused(ov_vocs_db *self) {

    DB_LOCK(self);

    return ov_vocs_db_cast(self) ? self->refused : NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_check_entity_id_exists(ov_vocs_db *self,
                                       ov_vocs_db_entity entity,
                                       const char *id) {

    DB_LOCK(self);

    if (!self || !id)
        goto error;

    ov_dict *dict = NULL;

    switch (entity) {

    case OV_VOCS_DB_DOMAIN:
        dict = self->index.domains;
        break;
    case OV_VOCS_DB_PROJECT:
        dict = self->index.projects;
        break;
    case OV_VOCS_DB_LOOP:
        dict = self->index.loops;
        break;
    case OV_VOCS_DB_ROLE:
        dict = self->index.roles;
        break;
    case OV_VOCS_DB_USER:
        dict = self->index.users;
        break;
    default:
        break;
    }

    if (!dict)
        goto error;

    bool exists = false;

    if (ov_dict_get(dict, id)) {
        exists = true;
    }

    // as ov_vocs_db_check_id_exists
    if (!exists &&
        ((OV_VOCS_DB_DOMAIN == entity) || (OV_VOCS_DB_PROJECT == entity)))
        exists = differs_in_case(dict, id);

    return exists;
error:
    // default to true on error
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_entity_exists(ov_vocs_db *self, ov_vocs_db_entity entity,
                              const char *id) {

    if (!ov_vocs_db_cast(self) || !id)
        return false;

    if (!ov_vocs_db_lock(self))
        return false;

    ov_dict *dict = NULL;

    switch (entity) {
    case OV_VOCS_DB_DOMAIN:
        dict = self->index.domains;
        break;
    case OV_VOCS_DB_PROJECT:
        dict = self->index.projects;
        break;
    case OV_VOCS_DB_LOOP:
        dict = self->index.loops;
        break;
    case OV_VOCS_DB_ROLE:
        dict = self->index.roles;
        break;
    case OV_VOCS_DB_USER:
        dict = self->index.users;
        break;
    default:
        break;
    }

    bool exists = dict && (NULL != ov_dict_get(dict, id));
    ov_vocs_db_unlock(self);
    return exists;
}

bool ov_vocs_db_save_state(ov_vocs_db *self) {

    if (!self || !ov_vocs_db_lock(self))
        return false;

    ov_vocs_db_persistance *persistance = self->persistance;
    bool entered =
        persistance && ov_vocs_db_persistance_i_enter(persistance);
    ov_vocs_db_unlock(self);

    if (!persistance)
        return true;

    if (!entered)
        return false;

    bool saved = ov_vocs_db_persistance_save_state(persistance);
    ov_vocs_db_persistance_i_leave(persistance);
    return saved;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_i_save_auth(ov_vocs_db *self) {

    if (!self || !ov_vocs_db_lock(self))
        return false;

    ov_vocs_db_persistance *persistance = self->persistance;
    bool entered =
        persistance && ov_vocs_db_persistance_i_enter(persistance);
    ov_vocs_db_unlock(self);

    if (!persistance)
        return true;

    if (!entered)
        return false;

    bool saved = ov_vocs_db_persistance_i_save_auth(persistance);
    ov_vocs_db_persistance_i_leave(persistance);

    if (!saved)
        ov_log_error("DB change of auth data not saved yet, left to the "
                     "next snapshot");
    return saved;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_set_persistance(ov_vocs_db *self,
                                ov_vocs_db_persistance *persistance) {

    DB_LOCK(self);
    if (!self)
        return false;

    self->persistance = persistance;
    return true;
}

/*----------------------------------------------------------------------------*/

void ov_vocs_db_i_detach_persistance(ov_vocs_db *self,
                                     ov_vocs_db_persistance *persistance) {

    if (!ov_vocs_db_cast(self) || !persistance)
        return;

    if (!ov_vocs_db_lock(self))
        return;

    if (self->persistance == persistance)
        self->persistance = NULL;

    ov_vocs_db_unlock(self);
}
