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
        @file           ov_vocs_db_changes.c
        @author         Markus Töpfer
        @date           2026-12-14

        ------------------------------------------------------------------------
*/
#include "../include/ov_vocs_db_changes.h"

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_utils.h>

#include <stdlib.h>
#include <string.h>

#define KEY_PATH "path"
#define KEY_VALUE "value"

/*----------------------------------------------------------------------------*/

/* Takes item in any case */
static bool push(ov_value *array, ov_value *item) {

    if (item && ov_value_array_push(array, item)) return true;

    ov_value_free(item);
    return false;
}

static bool set(ov_value *object, const char *key, ov_value *value) {

    if (value && ov_value_object_set(object, key, value)) return true;

    ov_value_free(value);
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CREATE
 *
 *      ------------------------------------------------------------------------
 */

/* Is the object at this level of a path a container, i.e. without data of its
 * own? [ domain, "projects", project, "roles", role, "users", user ]: each
 * second level is one. */
static bool is_container(size_t level, const char *key) {

    const char *keys[] = {OV_KEY_USERS, OV_KEY_ROLES, OV_KEY_LOOPS,
                          OV_KEY_PROJECTS};

    for (size_t i = 0; (1 == level % 2) && (i < sizeof(keys) / sizeof(keys[0]));
         i++)
        if (0 == strcmp(key, keys[i])) return true;

    return false;
}

/*----------------------------------------------------------------------------*/

struct compare {

    const ov_value *other;
    const ov_value *empty; // object
    ov_value *path;        // of the object compared
    ov_value *out;
};

static bool compare(const ov_value *old, const ov_value *now,
                    const struct compare *parent);

/* value NULL: removed */
static bool add_change(struct compare *self, const ov_value *value) {

    ov_value *item = ov_value_object();

    if (set(item, KEY_PATH, ov_value_clone(self->path)) &&
        (!value || set(item, KEY_VALUE, ov_value_clone(value))))
        return push(self->out, item);

    ov_value_free(item);
    return false;
}

/* A container which is new, or gone, is the same as an empty one: as a whole it
 * replaced, or removed, what somebody else added to it meanwhile */
static bool is_container_of(const struct compare *self, const char *key,
                            const ov_value *value) {

    return ov_value_is_object(value) &&
           is_container(ov_value_array_count(self->path), key);
}

static bool search_removed(const char *key, ov_value *value, void *data) {

    struct compare *self = data;
    if (ov_value_object_has(self->other, key)) return true;

    const bool container = is_container_of(self, key, value);

    if (!push(self->path, ov_value_string(key))) return false;

    bool ok = container ? compare(value, self->empty, self)
                        : add_change(self, NULL);

    ov_value_free(ov_value_array_pop(self->path));
    return ok;
}

static bool search_changed(const char *key, ov_value *now, void *data) {

    struct compare *self = data;
    const ov_value *old = ov_value_object_get(self->other, key);

    if (!old && is_container_of(self, key, now)) old = self->empty;

    if (!push(self->path, ov_value_string(key))) return false;

    bool ok = true;

    if (ov_value_is_object(old) && ov_value_is_object(now))
        ok = compare(old, now, self);
    else if (!old || !ov_value_equals(old, now))
        ok = add_change(self, now);

    ov_value_free(ov_value_array_pop(self->path));
    return ok;
}

static bool compare(const ov_value *old, const ov_value *now,
                    const struct compare *parent) {

    struct compare removed = *parent;
    struct compare changed = *parent;
    removed.other = now;
    changed.other = old;

    return ov_value_object_for_each(old, &removed, search_removed) &&
           ov_value_object_for_each(now, &changed, search_changed);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_changes_create(const ov_value *old, const ov_value *now) {

    if (!ov_value_is_object(old) || !ov_value_is_object(now)) return NULL;

    ov_value *empty = ov_value_object();
    ov_value *path = ov_value_array();
    ov_value *out = ov_value_array();

    struct compare self = {.empty = empty, .path = path, .out = out};

    if (!empty || !path || !out || !compare(old, now, &self))
        out = ov_value_free(out);

    ov_value_free(empty);
    ov_value_free(path);
    return out;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      APPLY
 *
 *      ------------------------------------------------------------------------
 */

static bool is_path(const ov_value *path) {

    const size_t count = ov_value_array_count(path);

    for (size_t i = 0; i < count; i++)
        if (!ov_value_get_string(ov_value_array_get(path, i))) return false;

    return 0 < count;
}

static const char *key_at(const ov_value *path, size_t level) {

    return ov_value_get_string(ov_value_array_get(path, level));
}

/*----------------------------------------------------------------------------*/

/* Apply a change with a valid path to data, which is the object at level */
static bool apply_change(ov_value *data, size_t level, const ov_value *change) {

    const ov_value *path = ov_value_object_get(change, KEY_PATH);
    const ov_value *value = ov_value_object_get(change, KEY_VALUE);

    const size_t last = ov_value_array_count(path) - 1;
    ov_value *object = data;

    for (; ov_value_is_object(object) && (level < last); level++) {

        const char *key = key_at(path, level);
        ov_value *next = ov_value_object_get(object, key);

        // the first one within: containers do not have to be there
        if (!next && value && is_container(level, key)) {
            next = ov_value_object();
            if (!set(object, key, next)) return false;
        }

        object = next;
    }

    // gone meanwhile
    if (!ov_value_is_object(object)) return true;

    if (value) return set(object, key_at(path, last), ov_value_clone(value));

    ov_value_object_del(object, key_at(path, last));
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_changes_apply(ov_value *data, const ov_value *changes) {

    if (!ov_value_is_object(data) || !ov_value_is_array(changes)) return false;

    for (size_t i = 0; i < ov_value_array_count(changes); i++) {

        const ov_value *change = ov_value_array_get(changes, i);

        if (!is_path(ov_value_object_get(change, KEY_PATH)) ||
            !apply_change(data, 0, change))
            return false;
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ADD
 *
 *      The former changes are found by a tree of their paths, not by comparing
 *      each one with each other: the thread of the event loop does this.
 *
 *      ------------------------------------------------------------------------
 */

#define NODE_ITEM "item" // index of the change, if there is one of this path
#define NODE_NEXT "next" // nodes by the next key

static ov_value *node_next(const ov_value *node, const char *key) {

    return ov_value_object_get(ov_value_object_get(node, NODE_NEXT), key);
}

static bool node_add(ov_value *root, const ov_value *path, size_t item) {

    ov_value *node = root;

    for (size_t i = 0; i < ov_value_array_count(path); i++) {

        ov_value *all = ov_value_object_get(node, NODE_NEXT);

        if (!all) {
            all = ov_value_object();
            if (!set(node, NODE_NEXT, all)) return false;
        }

        node = ov_value_object_get(all, key_at(path, i));

        if (!node) {
            node = ov_value_object();
            if (!set(all, key_at(path, i), node)) return false;
        }
    }

    return set(node, NODE_ITEM, ov_value_number((double)item));
}

/*----------------------------------------------------------------------------*/

struct items {

    ov_value **array;
    size_t count;
};

static ov_value **node_item(const ov_value *node, const struct items *items) {

    const ov_value *item = ov_value_object_get(node, NODE_ITEM);
    return item ? items->array + (size_t)ov_value_get_number(item) : NULL;
}

/* Free the changes of a node, and of all below */
static bool drop_node(const char *key, ov_value *node, void *data) {

    UNUSED(key);

    ov_value **item = node_item(node, data);
    if (item) *item = ov_value_free(*item);

    const ov_value *next = ov_value_object_get(node, NODE_NEXT);
    return (0 == ov_value_object_count(next)) ||
           ov_value_object_for_each(next, data, drop_node);
}

/*----------------------------------------------------------------------------*/

static bool add_item(const ov_value *root, struct items *items,
                     const ov_value *change) {

    const ov_value *path = ov_value_object_get(change, KEY_PATH);
    if (!is_path(path)) return false;

    const size_t last = ov_value_array_count(path) - 1;
    const ov_value *node = root;

    for (size_t i = 0; node && (i < last); i++) {

        node = node_next(node, key_at(path, i));

        ov_value **item = node_item(node, items);
        ov_value *value = item ? ov_value_object_get(*item, KEY_VALUE) : NULL;

        /* Within something which was not sent as a whole yet, e.g. a new
         * domain: the change becomes a part of it. As one of its own it was
         * refused, nobody is admin of a domain which is not there. */
        if (ov_value_is_object(value)) return apply_change(value, i + 1, change);
    }

    // replaces the ones for the same path, or below it
    ov_value *all = ov_value_object_get(node, NODE_NEXT);
    const char *key = key_at(path, last);

    ov_value *former = ov_value_object_get(all, key);
    if (former) {
        drop_node(key, former, items);
        ov_value_object_del(all, key);
    }

    ov_value *copy = ov_value_clone(change);
    if (copy) items->array[items->count++] = copy;
    return NULL != copy;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_changes_add(ov_value *list, ov_value *next) {

    struct items items = {0};
    ov_value *root = NULL;
    bool ok = false;

    if (!ov_value_is_array(list) || !ov_value_is_array(next)) goto done;

    const size_t former = ov_value_array_count(list);
    const size_t count = ov_value_array_count(next);

    root = ov_value_object();
    items.array = calloc(former + count + 1, sizeof(ov_value *));
    if (!root || !items.array) goto done;

    items.count = former;
    ok = true;

    for (size_t i = former; i > 0; i--)
        items.array[i - 1] = ov_value_array_pop(list);

    for (size_t i = 0; ok && (i < former); i++)
        ok = node_add(root, ov_value_object_get(items.array[i], KEY_PATH), i);

    // the ones of next are of different paths: compared with the former only
    for (size_t i = 0; ok && (i < count); i++)
        ok = add_item(root, &items, ov_value_array_get(next, i));

    for (size_t i = 0; i < items.count; i++)
        if (items.array[i]) ok = push(list, items.array[i]) && ok;

done:
    free(items.array);
    ov_value_free(root);
    ov_value_free(next);
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      USERS
 *
 *      ------------------------------------------------------------------------
 */

struct users {

    const ov_value *now; // the same object of the new ones
    ov_value *out;
};

static bool search_user(const char *key, ov_value *value, void *data) {

    struct users *self = data;
    const ov_value *user = ov_value_object_get(self->now, key);

    // users of LDAP have no password
    if (user && ov_value_equals(ov_value_object_get(value, OV_KEY_PASSWORD),
                                ov_value_object_get(user, OV_KEY_PASSWORD)))
        return true;

    return push(self->out, ov_value_string(key));
}

/* A domain or project, and the projects of a domain */
static bool search_scope(const char *key, ov_value *value, void *data) {

    struct users *scopes = data;
    const ov_value *scope = ov_value_object_get(scopes->now, key);

    ov_value *users = ov_value_object_get(value, OV_KEY_USERS);
    ov_value *projects = ov_value_object_get(value, OV_KEY_PROJECTS);

    struct users self = {.now = ov_value_object_get(scope, OV_KEY_USERS),
                         .out = scopes->out};

    if ((0 < ov_value_object_count(users)) &&
        !ov_value_object_for_each(users, &self, search_user))
        return false;

    self.now = ov_value_object_get(scope, OV_KEY_PROJECTS);

    return (0 == ov_value_object_count(projects)) ||
           ov_value_object_for_each(projects, &self, search_scope);
}

ov_value *ov_vocs_db_changes_users(const ov_value *old, const ov_value *now) {

    struct users self = {.now = now, .out = ov_value_array()};

    if ((0 < ov_value_object_count(old)) &&
        !ov_value_object_for_each(old, &self, search_scope))
        return ov_value_free(self.out);

    return self.out;
}
