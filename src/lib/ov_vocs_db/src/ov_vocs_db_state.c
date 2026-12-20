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
        @file           ov_vocs_db_state.c
        @author         Markus Töpfer

        @ingroup        ov_vocs_db

        @brief          VOCS DB runtime state, layouts, recording, and SIP permissions.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_internal.h"

/* Objects a layout is within at most: all domains, the domain, "projects", the
 * project, "roles", the role */
#define LAYOUT_LEVEL 6

/*
 *      ------------------------------------------------------------------------
 *
 *      DATA FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static bool copy_member(const char *key, ov_value *value, void *data) {

    if ((0 == strcmp(key, OV_KEY_USERS)) || (0 == strcmp(key, OV_KEY_ROLES)))
        return true;

    ov_value *copy = NULL;

    if (ov_value_copy((void **)&copy, value) &&
        ov_value_object_set(data, key, copy))
        return true;

    ov_value_free(copy);
    return false;
}

/* Copy of a loop, without its users and roles: with a lot of them these are
 * most of it, and were copied to be deleted again */
static ov_value *copy_without_members(const ov_value *loop) {

    ov_value *out = ov_value_object();

    if (out && !ov_value_object_for_each((ov_value *)loop, out, copy_member))
        out = ov_value_free(out);

    return out;
}

/*----------------------------------------------------------------------------*/

static bool add_role_for_export(const void *key, void *value, void *data) {

    if (!key)
        return true;

    ov_value *role_data = ov_value_cast(value);
    struct container_id *c = (struct container_id *)data;

    ov_value const *users = ov_value_pointer_get(role_data, "/" OV_KEY_USERS);
    if (!users)
        goto done;

    if (!ov_value_object_get(users, c->id))
        goto done;

    ov_value *copy = NULL;
    if (!ov_value_copy((void **)&copy, role_data))
        goto error;

    ov_value_object_del(copy, OV_KEY_USERS);

    if (!ov_value_object_set(c->out, key, copy)) {
        copy = ov_value_free(copy);
        goto error;
    }

    ov_value *roles = ov_vocs_db_index_get_parent(&c->db->index, role_data);
    OV_ASSERT(roles);
    if (!roles)
        goto done;

    ov_value *project = ov_vocs_db_index_get_parent(&c->db->index, roles);
    OV_ASSERT(project);
    if (!project)
        goto done;

    ov_value *v = ov_value_string(ov_vocs_json_get_id(project));
    if (!ov_value_object_set(copy, OV_KEY_PROJECT, v)) {
        v = ov_value_free(v);
        goto error;
    }

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *get_user_roles(ov_vocs_db *self, const char *user) {

    OV_ASSERT(self);
    OV_ASSERT(user);

    ov_value *out = ov_value_object();
    if (!out)
        return NULL;

    struct container_id c =
        (struct container_id){.id = user, .db = self, .out = out};

    if (!ov_dict_for_each(self->index.roles, &c, add_role_for_export)) {
        return ov_value_free(out);
    }

    /* The admin roles are not indexed - an admin is "admin" */
    if (ov_dict_get(self->index.users, user) && ov_vocs_db_is_admin(self, user)) {

        ov_value *admin = ov_value_object();
        ov_value *id_str = ov_value_string(OV_KEY_ADMIN);

        if (!admin || !id_str ||
            !ov_value_object_set(admin, OV_KEY_ID, id_str)) {
            ov_value_free(id_str);
            ov_value_free(admin);
        } else if (!ov_value_object_set(out, OV_KEY_ADMIN, admin)) {
            ov_value_free(admin);
        }
    }

    return out;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_user_roles(ov_vocs_db *self, const char *user) {

    DB_LOCK(self);

    if (!self || !user)
        goto error;

    ov_value *out = get_user_roles(self, user);

    return out;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool add_loop_for_export(const void *key, void *value, void *data) {

    if (!key)
        return true;

    ov_value *copy = NULL;
    ov_value *itm = NULL;

    ov_value *loop_data = ov_value_cast(value);
    struct container_id *c = (struct container_id *)data;

    ov_vocs_permission permission =
        ov_vocs_db_permission_of(ov_value_object_get(loop_data, OV_KEY_ROLES), c->id);

    if (OV_VOCS_NONE == permission)
        goto done;

    copy = copy_without_members(loop_data);
    if (!copy)
        goto error;

    itm = ov_value_string(ov_vocs_permission_to_string(permission));

    if (!ov_value_object_set(copy, OV_KEY_PERMISSION, itm)) {
        itm = ov_value_free(itm);
        goto error;
    }

    if (!ov_value_object_get(copy, OV_KEY_TYPE)) {

        itm = ov_value_string(OV_KEY_AUDIO);
        if (!ov_value_object_set(copy, OV_KEY_TYPE, itm)) {
            itm = ov_value_free(itm);
            goto error;
        }
    }

    if (!ov_value_object_get(copy, OV_KEY_NAME)) {

        itm = ov_value_string(key);
        if (!ov_value_object_set(copy, OV_KEY_NAME, itm)) {
            itm = ov_value_free(itm);
            goto error;
        }
    }

    if (!ov_value_object_set(c->out, key, copy))
        goto error;

done:
    return true;
error:
    copy = ov_value_free(copy);
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *get_role_loops(ov_vocs_db *self, const char *role) {

    OV_ASSERT(self);
    OV_ASSERT(role);

    ov_value *out = ov_value_object();
    if (!out)
        return NULL;

    struct container_id c =
        (struct container_id){.id = role, .db = self, .out = out};

    if (!ov_dict_for_each(self->index.loops, &c, add_loop_for_export))
        return ov_value_free(out);

    return out;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_role_loops(ov_vocs_db *self, const char *role) {

    DB_LOCK(self);

    if (!self || !role)
        goto error;

    ov_value *out = get_role_loops(self, role);

    return out;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool add_loop_for_loop_export(const void *key, void *value, void *data) {

    if (!key)
        return true;

    ov_value *copy = NULL;

    ov_value *loop_data = ov_value_cast(value);
    ov_value *base = ov_value_cast(data);

    copy = copy_without_members(loop_data);
    if (!copy)
        goto error;

    if (!ov_value_object_set(base, key, copy))
        goto error;

    return true;
error:
    copy = ov_value_free(copy);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_loops(ov_vocs_db *self) {

    DB_LOCK(self);

    if (!self)
        goto error;

    ov_value *out = ov_value_object();
    if (!out)
        goto error;

    if (!ov_dict_for_each(self->index.loops, out, add_loop_for_loop_export)) {
        out = ov_value_free(out);
        goto error;
    }

    return out;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *get_loop_settings(ov_vocs_db *self, const char *user,
                                        const char *role, const char *loop) {

    if (!self || !user || !role || !loop)
        goto error;

    ov_value *u = ov_value_object_get(self->data.state, user);
    ov_value *r = ov_value_object_get(u, role);
    ov_value *l = ov_value_object_get(r, loop);

    return l;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool add_user_loop_for_export(const void *key, void *value, void *data) {

    if (!key)
        return true;

    ov_value *copy = NULL;
    ov_value *itm = NULL;

    ov_value *loop_data = ov_value_cast(value);
    struct container_id *c = (struct container_id *)data;

    ov_value *role_data = ov_dict_get(c->db->index.roles, c->id);
    ov_value *layout = ov_value_object_get(role_data, OV_KEY_LAYOUT);

    ov_vocs_permission permission =
        ov_vocs_db_permission_of(ov_value_object_get(loop_data, OV_KEY_ROLES), c->id);

    if (OV_VOCS_NONE == permission)
        goto done;

    copy = copy_without_members(loop_data);
    if (!copy)
        goto error;

    itm = ov_value_string(ov_vocs_permission_to_string(permission));

    if (!ov_value_object_set(copy, OV_KEY_PERMISSION, itm)) {
        itm = ov_value_free(itm);
        goto error;
    }

    if (!ov_value_object_get(copy, OV_KEY_TYPE)) {

        itm = ov_value_string(OV_KEY_AUDIO);
        if (!ov_value_object_set(copy, OV_KEY_TYPE, itm)) {
            itm = ov_value_free(itm);
            goto error;
        }
    }

    if (!ov_value_object_get(copy, OV_KEY_NAME)) {

        itm = ov_value_string(key);
        if (!ov_value_object_set(copy, OV_KEY_NAME, itm)) {
            itm = ov_value_free(itm);
            goto error;
        }
    }

    ov_value *loop_settings =
        get_loop_settings(c->db, c->user, c->id, key);

    ov_value *state = ov_value_object_get(loop_settings, OV_KEY_STATE);
    ov_value *volume = ov_value_object_get(loop_settings, OV_KEY_VOLUME);

    ov_value *v = NULL;

    if (state) {

        if (!ov_value_copy((void **)&v, state))
            goto error;

    } else {

        v = ov_value_string(ov_vocs_permission_to_string(OV_VOCS_NONE));
    }

    if (!ov_value_object_set(copy, OV_KEY_STATE, v)) {
        v = ov_value_free(v);
        goto error;
    }

    v = NULL;

    if (volume) {

        if (!ov_value_copy((void **)&v, volume))
            goto error;

    } else {

        v = ov_value_number(50);
    }

    if (!ov_value_object_set(copy, OV_KEY_VOLUME, v)) {
        v = ov_value_free(v);
        goto error;
    }

    v = NULL;

    if (layout) {

        ov_value *position = ov_value_object_get(layout, key);
        if (position) {

            v = NULL;
            ov_value_copy((void **)&v, position);

            if (!ov_value_object_set(copy, OV_KEY_LAYOUT_POSITION, v)) {
                v = ov_value_free(v);
                goto error;
            }
        }
    }

    if (!ov_value_object_set(c->out, key, copy))
        goto error;

done:
    return true;
error:
    copy = ov_value_free(copy);
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *get_user_role_loops(ov_vocs_db *self, const char *user,
                                          const char *role) {

    OV_ASSERT(self);
    OV_ASSERT(role);
    OV_ASSERT(user);

    ov_value *out = ov_value_object();
    if (!out)
        return NULL;

    struct container_id c =
        (struct container_id){.id = role, .db = self, .out = out, .user = user};

    if (!ov_dict_for_each(self->index.loops, &c, add_user_loop_for_export))
        return ov_value_free(out);

    return out;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_user_role_loops(ov_vocs_db *self,
                                              const char *user,
                                              const char *role) {

    DB_LOCK(self);

    if (!self || !role || !user)
        goto error;

    ov_value *out = get_user_role_loops(self, user, role);

    return out;

error:
    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STATE FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static ov_value *get_set_loop(ov_vocs_db *self, const char *user,
                                   const char *role, const char *loop) {

    if (!self || !user || !role || !loop)
        goto error;

    if (!self->data.state)
        self->data.state = ov_value_object();

    if (!self->data.state)
        goto error;

    ov_value *u = ov_value_object_get(self->data.state, user);

    if (!u) {

        u = ov_value_object();

        if (!ov_value_object_set(self->data.state, user, u)) {
            u = ov_value_free(u);
            goto error;
        }
    }

    ov_value *r = ov_value_object_get(u, role);

    if (!r) {

        r = ov_value_object();

        if (!ov_value_object_set(u, role, r)) {
            r = ov_value_free(r);
            goto error;
        }
    }

    ov_value *l = ov_value_object_get(r, loop);

    if (!l) {

        l = ov_value_object();

        if (!ov_value_object_set(r, loop, l)) {
            l = ov_value_free(l);
            goto error;
        }
    }

    return l;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Entries of the state were created for any strings given as user, role
 * and loop. Whether the user may use role and loop is checked by the
 * caller. */
static bool state_allowed(ov_vocs_db *self, const char *user, const char *role,
                          const char *loop) {

    return ov_dict_get(self->index.users, user) &&
           ov_dict_get(self->index.roles, role) &&
           ov_dict_get(self->index.loops, loop);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_set_state(ov_vocs_db *self, const char *user, const char *role,
                          const char *loop, ov_vocs_permission state) {

    DB_LOCK(self);

    bool result = false;

    if (!self || !user || !role || !loop)
        goto error;

    if (!state_allowed(self, user, role, loop))
        goto error;

    ov_value *obj = get_set_loop(self, user, role, loop);
    if (!obj)
        goto done;

    ov_value *val = ov_value_string(ov_vocs_permission_to_string(state));
    result = ov_value_object_set(obj, OV_KEY_STATE, val);

    if (!result)
        val = ov_value_free(val);

done:

    return result;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_vocs_permission ov_vocs_db_get_state(ov_vocs_db *self, const char *user,
                                        const char *role, const char *loop) {

    DB_LOCK(self);

    ov_vocs_permission result = OV_VOCS_NONE;

    if (!self || !user || !role || !loop)
        goto error;

    ov_value *obj = get_loop_settings(self, user, role, loop);
    if (!obj)
        goto done;

    ov_value *state = ov_value_object_get(obj, OV_KEY_STATE);
    result = ov_vocs_permission_from_value(state);

done:

    return result;

error:
    return OV_VOCS_NONE;
}

/*----------------------------------------------------------------------------*/

ov_socket_configuration ov_vocs_db_get_multicast_group(ov_vocs_db *self,
                                                       const char *loop) {

    DB_LOCK(self);

    if (!self || !loop)
        goto error;

    ov_value *l = ov_dict_get(self->index.loops, loop);
    const ov_value *mc = ov_value_pointer_get(l, "/" OV_KEY_MULTICAST);

    ov_socket_configuration config =
        ov_socket_configuration_from_value(mc, (ov_socket_configuration){0});

    config.type = UDP;

    return config;

error:
    return (ov_socket_configuration){0};
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_set_volume(ov_vocs_db *self, const char *user, const char *role,
                           const char *loop, uint8_t volume) {

    DB_LOCK(self);
    bool result = false;

    if (volume > 100)
        goto error;
    if (!self || !user || !role || !loop)
        goto error;

    if (!state_allowed(self, user, role, loop))
        goto error;

    ov_value *obj = get_set_loop(self, user, role, loop);
    if (!obj)
        goto done;

    ov_value *val = ov_value_number(volume);
    result = ov_value_object_set(obj, OV_KEY_VOLUME, val);

    if (!result)
        val = ov_value_free(val);

done:

    return result;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

uint8_t ov_vocs_db_get_volume(ov_vocs_db *self, const char *user,
                              const char *role, const char *loop) {

    DB_LOCK(self);

    /* Without a volume set, 0 was returned - muted. The mixer took 0 for
     * 50, a loop muted by the user was joined with 50 again. */
    uint8_t result = OV_VOCS_DB_DEFAULT_VOLUME;

    if (!self || !user || !role || !loop)
        goto error;

    ov_value *obj = get_loop_settings(self, user, role, loop);
    if (!obj)
        goto done;

    const ov_value *value = ov_value_object_get(obj, OV_KEY_VOLUME);
    double vol = ov_value_get_number(value);

    if (ov_value_is_number(value) && (vol >= 0) && (vol <= 100))
        result = (uint8_t)vol;

done:

    return result;

error:
    return 0;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_layout(ov_vocs_db *self, const char *role) {

    DB_LOCK(self);

    ov_value *out = NULL;

    if (!self || !role)
        goto error;

    ov_value *role_data = ov_dict_get(self->index.roles, role);
    if (!role_data)
        goto done;

    ov_value *layout = ov_value_object_get(role_data, OV_KEY_LAYOUT);

    if (!layout) {
        out = ov_value_object();
    } else {
        ov_value_copy((void **)&out, layout);
    }

done:

    return out;
error:
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_set_layout(ov_vocs_db *self, const char *role,
                           const ov_value *layout) {

    DB_LOCK(self);

    bool result = false;

    ov_value *val = NULL;
    if (!self || !role || !layout)
        goto error;

    if (!ov_vocs_db_depth_valid(layout, LAYOUT_LEVEL))
        goto error;

    if (!ov_value_copy((void **)&val, layout))
        goto error;

    ov_value *role_data = ov_dict_get(self->index.roles, role);
    if (!role_data) {
        val = ov_value_free(val);
        goto done;
    }

    result = ov_value_object_set(role_data, OV_KEY_LAYOUT, val);
    if (!result)
        val = ov_value_free(val);

done:

    return result;
error:
    return false;
}


/*----------------------------------------------------------------------------*/

static ov_value *get_set_layout(ov_value *domain) {

    if (!domain)
        goto error;

    ov_value *layout = ov_value_object_get(domain, OV_KEY_LAYOUT);
    if (!layout) {

        layout = ov_value_object();
        if (!ov_value_object_set(domain, OV_KEY_LAYOUT, layout)) {
            layout = ov_value_free(layout);
            goto error;
        }
    }

    return layout;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_set_keyset_layout(ov_vocs_db *self, const char *domain,
                                  const char *name,
                                  const ov_value *layout) {

    DB_LOCK(self);

    bool result = false;

    if (!self || !domain || !name || !layout)
        goto error;

    if (!ov_vocs_db_depth_valid(layout, LAYOUT_LEVEL))
        goto error;

    ov_value *root = ov_dict_get(self->index.domains, domain);
    if (!root)
        goto done;

    ov_value *layout_container = get_set_layout(root);
    if (!layout_container)
        goto done;

    ov_value *copy = NULL;
    if (!ov_value_copy((void **)&copy, layout))
        goto done;

    if (!ov_value_object_set(layout_container, name, copy)) {
        copy = ov_value_free(copy);
        goto done;
    }

    result = true;

done:

    return result;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *create_default_layout(void) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    out = ov_value_object();
    if (!out)
        goto error;

    val = ov_value_number(1.0);
    if (!ov_value_object_set(out, "site_scaling", val))
        goto error;

    val = ov_value_number(1.5);
    if (!ov_value_object_set(out, "name_scaling", val))
        goto error;

    val = ov_value_number(1.0);
    if (!ov_value_object_set(out, "font_scaling", val))
        goto error;

    val = ov_value_string("auto_grid");
    if (!ov_value_object_set(out, "layout", val))
        goto error;

    val = ov_value_string("15.625rem");
    if (!ov_value_object_set(out, "loop_size", val))
        goto error;

    return out;

error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_keyset_layout(ov_vocs_db *self,
                                            const char *domain,
                                            const char *name) {

    DB_LOCK(self);

    ov_value *out = NULL;

    if (!self || !domain || !name)
        goto error;

    ov_value *root = ov_dict_get(self->index.domains, domain);
    if (!root)
        goto done;

    // A read created the layouts of the domain
    ov_value *layout_container = ov_value_object_get(root, OV_KEY_LAYOUT);

    ov_value *layout = ov_value_object_get(layout_container, name);
    if (!layout) {

        out = create_default_layout();

    } else {

        if (!ov_value_copy((void **)&out, layout))
            goto done;
    }

done:
    return out;

error:
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *get_set_user(ov_vocs_db *self, const char *user) {

    if (!self || !user)
        goto error;

    if (!self->data.state)
        self->data.state = ov_value_object();

    if (!self->data.state)
        goto error;

    ov_value *u = ov_value_object_get(self->data.state, user);

    if (!u) {

        u = ov_value_object();

        if (!ov_value_object_set(self->data.state, user, u)) {
            u = ov_value_free(u);
            goto error;
        }
    }

    return u;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_user_data(ov_vocs_db *self, const char *user) {

    DB_LOCK(self);

    ov_value *out = NULL;

    if (!self || !user)
        goto error;

    if (!ov_dict_get(self->index.users, user))
        goto error;

    ov_value *root = ov_value_object_get(self->data.state, user);
    ov_value *data = ov_value_object_get(root, OV_KEY_DATA);
    if (!data) {
        out = ov_value_object();
    } else {
        ov_value_copy((void **)&out, data);
    }

error:
    return out;
}

/*----------------------------------------------------------------------------*/

struct find_user_data {

    ov_vocs_db *db;
    const char *pointer;
    char *user;
    bool oom;
};

static bool find_user_data_cb(const char *key, ov_value *val, void *data) {

    struct find_user_data *f = data;

    // state of users deleted is not removed at once
    if (!key || f->user || f->oom || !ov_dict_get(f->db->index.users, key))
        return true;

    if (ov_value_pointer_get(ov_value_object_get(val, OV_KEY_DATA),
                             f->pointer)) {
        f->user = strdup(key);
        if (!f->user) {
            f->oom = true;
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

char *ov_vocs_db_find_user_data_ex(ov_vocs_db *self, const char *pointer,
                                   bool *error) {

    DB_LOCK(self);

    if (error)
        *error = false;

    struct find_user_data f = {.db = self, .pointer = pointer};

    if (!self || !pointer || ('/' != pointer[0])) {
        if (error)
            *error = true;
        goto error;
    }

    ov_value_object_for_each(self->data.state, &f, find_user_data_cb);

    if (f.oom && error)
        *error = true;

error:
    return f.user;
}

/*----------------------------------------------------------------------------*/

char *ov_vocs_db_find_user_data(ov_vocs_db *self, const char *pointer) {

    return ov_vocs_db_find_user_data_ex(self, pointer, NULL);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_set_user_data(ov_vocs_db *self, const char *user,
                              const ov_value *data) {

    DB_LOCK(self);

    bool result = false;

    if (!self || !user || !data)
        goto error;

    if (!ov_dict_get(self->index.users, user))
        goto error;

    ov_value *root = get_set_user(self, user);
    if (!root)
        goto done;

    ov_value *copy = NULL;
    if (!ov_value_copy((void **)&copy, data))
        goto done;

    if (!ov_value_object_set(root, OV_KEY_DATA, copy)) {
        copy = ov_value_free(copy);
        goto done;
    }

    result = true;

done:
error:
    return result;
}

/*----------------------------------------------------------------------------*/

static bool add_recorded_loop(const void *key, void *val, void *data) {

    if (!key)
        return true;
    ov_value *value = ov_value_cast(val);
    ov_value *array = ov_value_cast(data);

    ov_value *rec = ov_value_object_get(value, OV_KEY_RECORDED);
    ov_value *mc = ov_value_object_get(value, OV_KEY_MULTICAST);

    if (!rec || !mc)
        return true;

    if (ov_value_is_true(rec)) {

        ov_value *out = ov_value_object();
        ov_value *v = NULL;
        ov_value_copy((void **)&v, mc);

        if (!ov_value_object_set(out, OV_KEY_MULTICAST, v)) {
            out = ov_value_free(out);
            v = ov_value_free(v);
            goto error;
        }

        v = NULL;
        v = ov_value_string((char *)key);
        if (!ov_value_object_set(out, OV_KEY_LOOP, v)) {
            v = ov_value_free(v);
            out = ov_value_free(out);
            goto error;
        }

        if (!ov_value_array_push(array, out)) {
            out = ov_value_free(out);
            goto error;
        }
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_recorded_loops(ov_vocs_db *self) {

    DB_LOCK(self);

    ov_value *out = NULL;

    if (!self)
        goto error;

    out = ov_value_array();
    if (!out)
        goto done;

    if (!ov_dict_for_each(self->index.loops, out, add_recorded_loop)) {

        out = ov_value_free(out);
    }

done:

error:
    return out;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_set_recorded(ov_vocs_db *self, const char *loop, bool on) {

    DB_LOCK(self);

    bool result = false;

    if (!self || !loop)
        goto error;

    ov_value *data = ov_dict_get(self->index.loops, loop);
    if (!data)
        goto done;

    ov_value *val = NULL;
    if (on) {
        val = ov_value_true();
    } else {
        val = ov_value_false();
    }

    result = ov_value_object_set(data, OV_KEY_RECORDED, val);
    if (!result)
        val = ov_value_free(val);

done:

error:
    return result;
}

/*----------------------------------------------------------------------------*/

static bool get_sip_information(const void *key, void *value, void *data) {

    if (!key)
        return true;

    ov_value *arr = ov_value_cast(data);
    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *sip = ov_value_object_get(value, OV_KEY_SIP);
    if (!ov_value_is_object(sip))
        return true;

    val = ov_value_string(key);

    if (!val || !ov_value_copy((void **)&out, sip) ||
        !ov_value_object_set(out, OV_KEY_LOOP, val)) {
        val = ov_value_free(val);
        out = ov_value_free(out);
        return false;
    }

    if (!ov_value_array_push(arr, out)) {
        out = ov_value_free(out);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_sip(ov_vocs_db *self) {

    DB_LOCK(self);

    ov_value *array = NULL;

    if (!self)
        goto error;

    array = ov_value_array();
    if (!array)
        goto error;

    if (!ov_dict_for_each(self->index.loops, array, get_sip_information)) {
        array = ov_value_free(array);
        goto error;
    }

    return array;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* A role may call out and end calls of a loop, if it has a permission for
 * the loop, and - if the loop lists roles for SIP - it is listed with true.
 *
 * Any role was allowed for a loop without a list - roles without any access
 * to the loop, of other domains too; to end calls of unknown loops, and of
 * loops listing it with false. */
static bool sip_allowed(ov_vocs_db *self, const char *loop, const char *role) {

    if (!self || !loop || !role)
        return false;

    ov_value *data = ov_dict_get(self->index.loops, loop);
    if (!data)
        return false;

    if (OV_VOCS_NONE ==
        ov_vocs_db_permission_of(ov_value_object_get(data, OV_KEY_ROLES), role))
        return false;

    ov_value *roles =
        (ov_value *)ov_value_pointer_get(data, "/" OV_KEY_SIP "/" OV_KEY_ROLES);

    if (!roles)
        return true;

    return ov_value_is_true(ov_value_object_get(roles, role));
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_sip_allow_callout(ov_vocs_db *self, const char *loop,
                                  const char *role) {

    DB_LOCK(self);

    return sip_allowed(self, loop, role);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_sip_allow_callend(ov_vocs_db *self, const char *loop,
                                  const char *role) {

    DB_LOCK(self);

    return sip_allowed(self, loop, role);
}

/*----------------------------------------------------------------------------*/

static bool add_loop_to_result(const void *key, void *val, void *data) {

    if (!key)
        return true;

    ov_value *value = NULL;

    if (!ov_value_copy((void **)&value, val))
        return false;

    ov_value_object_del(value, OV_KEY_ROLES);
    ov_value_object_del(value, OV_KEY_USERS);
    ov_value_object_del(value, OV_KEY_SIP);

    ov_value *out = ov_value_cast(data);

    if (ov_value_object_set(out, key, value))
        return true;

    value = ov_value_free(value);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_all_loops(ov_vocs_db *self) {

    DB_LOCK(self);

    ov_value *result = NULL;
    if (!self)
        goto error;

    result = ov_value_object();

    if (!ov_dict_for_each(self->index.loops, result, add_loop_to_result))
        result = ov_value_free(result);

error:
    return result;
}

/*----------------------------------------------------------------------------*/

struct container_loops {

    ov_value *out;
    ov_value *domains;
    const db_index *index;
};

static bool add_loop_and_domain_to_result(const void *key, void *val,
                                          void *data) {

    if (!key)
        return true;

    ov_value *copy = NULL;
    const ov_value *project = NULL;
    const ov_value *domain = NULL;

    if (!ov_value_copy((void **)&copy, val))
        goto error;

    ov_value_object_del(copy, OV_KEY_ROLES);
    ov_value_object_del(copy, OV_KEY_USERS);
    ov_value_object_del(copy, OV_KEY_SIP);

    struct container_loops *c = data;

    if (!ov_value_object_set(c->out, key, copy)) {
        copy = ov_value_free(copy);
        goto error;
    }

    ov_value *loop = ov_value_cast(val);

    ov_value *loops = ov_vocs_db_index_get_parent(c->index, loop);
    if (!loops)
        goto done;

    ov_value *project_or_domain = ov_vocs_db_index_get_parent(c->index, loops);
    if (!project_or_domain)
        goto done;

    /* A domain has a parent too, the domains: every loop was taken for
     * one of a project, its domain for the project */

    if (ov_vocs_db_index_get_parent(c->index, project_or_domain) != c->domains) {

        project = project_or_domain;

        ov_value *domain_projects = ov_vocs_db_index_get_parent(c->index, project);
        if (!domain_projects)
            goto error;

        domain = ov_vocs_db_index_get_parent(c->index, domain_projects);

    } else {

        project = NULL;
        domain = project_or_domain;
    }

    if (domain) {

        ov_value *dom = NULL;
        if (!ov_value_copy((void **)&dom, domain) || !dom)
            goto error;

        ov_value_object_del(dom, OV_KEY_PROJECTS);
        ov_value_object_del(dom, OV_KEY_LOOPS);
        ov_value_object_del(dom, OV_KEY_ROLES);
        ov_value_object_del(dom, OV_KEY_USERS);

        if (!ov_value_object_set(copy, OV_KEY_DOMAIN, dom)) {
            ov_value_free(dom);
            goto error;
        }
    }

    if (project) {

        ov_value *pro = NULL;
        if (!ov_value_copy((void **)&pro, project) || !pro)
            goto error;

        ov_value_object_del(pro, OV_KEY_PROJECTS);
        ov_value_object_del(pro, OV_KEY_LOOPS);
        ov_value_object_del(pro, OV_KEY_ROLES);
        ov_value_object_del(pro, OV_KEY_USERS);

        if (!ov_value_object_set(copy, OV_KEY_PROJECT, pro)) {
            ov_value_free(pro);
            goto error;
        }
    }

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_db_get_all_loops_incl_domain(ov_vocs_db *self) {

    DB_LOCK(self);

    ov_value *result = NULL;
    if (!self)
        goto error;

    result = ov_value_object();

    struct container_loops c = {
        .out = result, .domains = self->data.domains, .index = &self->index};

    if (!ov_dict_for_each(self->index.loops, &c, add_loop_and_domain_to_result))
        result = ov_value_free(result);

error:
    return result;
}

/*----------------------------------------------------------------------------*/

static ov_sip_permission parse_whitelist_entry(const ov_value *obj,
                                               const char *loop_id, bool *ok) {

    bool parsed = false;
    ov_sip_permission perm = ov_sip_permission_from_value(obj, &parsed);
    if (parsed) {
        if (ok)
            *ok = true;
        return perm;
    }

    /* Whitelist entries stored under loops.<loop>.sip.whitelist often omit
     * the redundant "loop" field; parse on a shallow copy with "loop" set. */
    if (!ov_value_is_object(obj) || !loop_id ||
        ov_value_object_get(obj, OV_KEY_LOOP)) {
        if (ok)
            *ok = false;
        return (ov_sip_permission){0};
    }

    ov_value *tmp = NULL;
    if (!ov_value_copy((void **)&tmp, obj)) {
        if (ok)
            *ok = false;
        return (ov_sip_permission){0};
    }

    ov_value *loop_val = ov_value_string(loop_id);
    if (!loop_val || !ov_value_object_set(tmp, OV_KEY_LOOP, loop_val)) {
        ov_value_free(loop_val);
        ov_value_free(tmp);
        if (ok)
            *ok = false;
        return (ov_sip_permission){0};
    }

    perm = ov_sip_permission_from_value(tmp, &parsed);
    /* Caller/callee/loop strings point into tmp; re-bind them into obj/loop_id */
    if (parsed) {
        perm.caller = ov_value_get_string(ov_value_object_get(obj, OV_KEY_CALLER));
        perm.callee = ov_value_get_string(ov_value_object_get(obj, OV_KEY_CALLEE));
        perm.loop = loop_id;
    }
    ov_value_free(tmp);

    if (ok)
        *ok = parsed;
    return perm;
}

bool ov_vocs_db_remove_permission(ov_vocs_db *self,
                                  ov_sip_permission permission) {

    DB_LOCK(self);

    bool result = false;
    if (!self || !permission.loop)
        goto error;

    ov_value *loop = ov_dict_get(self->index.loops, permission.loop);
    if (!loop)
        goto done;

    ov_value *sip = ov_value_object_get(loop, OV_KEY_SIP);
    if (!ov_value_is_object(sip))
        goto done;

    ov_value *whitelist = ov_value_object_get(sip, OV_KEY_WHITELIST);
    if (!ov_value_is_array(whitelist))
        goto done;

    size_t count = ov_value_array_count(whitelist);

    for (size_t i = count; i > 0; i--) {

        ov_value *obj = ov_value_array_get(whitelist, i - 1);

        bool ok = false;
        ov_sip_permission perm =
            parse_whitelist_entry(obj, permission.loop, &ok);

        // an entry which is no permission is none to remove
        if (!ok)
            continue;

        /* A request without dates removes the entry whatever its dates
         * are, a request with dates only the entry with these. */

        if (0 == permission.from_epoch)
            perm.from_epoch = 0;
        if (0 == permission.until_epoch)
            perm.until_epoch = 0;

        if (ov_sip_permission_equals(perm, permission)) {
            if (ov_value_array_del(whitelist, i - 1))
                result = true;
        }
    }

done:

error:
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_add_permission(ov_vocs_db *self, ov_sip_permission permission) {

    /* The whitelist was changed without the lock: concurrently with
     * readers and with ov_vocs_db_remove_permission */
    DB_LOCK(self);

    if (!self || !permission.loop)
        goto error;

    ov_value *loop = ov_dict_get(self->index.loops, permission.loop);
    if (!loop)
        goto error;

    ov_value *sip = ov_value_object_get(loop, OV_KEY_SIP);
    if (!sip) {

        sip = ov_value_object();
        if (!sip || !ov_value_object_set(loop, OV_KEY_SIP, sip)) {
            ov_value_free(sip);
            goto error;
        }
    } else if (!ov_value_is_object(sip)) {
        goto error;
    }

    ov_value *whitelist = ov_value_object_get(sip, OV_KEY_WHITELIST);
    if (!whitelist) {

        whitelist = ov_value_array();
        if (!whitelist || !ov_value_object_set(sip, OV_KEY_WHITELIST, whitelist)) {
            ov_value_free(whitelist);
            goto error;
        }
    } else if (!ov_value_is_array(whitelist)) {
        goto error;
    }

    size_t count = ov_value_array_count(whitelist);
    bool found = false;

    for (size_t i = 0; i < count; i++) {

        ov_value *obj = ov_value_array_get(whitelist, i);

        bool ok = false;
        ov_sip_permission perm =
            parse_whitelist_entry(obj, permission.loop, &ok);

        // an entry which is no permission is not the one to be added
        if (!ok)
            continue;

        if (ov_sip_permission_equals(permission, perm)) {
            found = true;
            break;
        }
    }

    if (!found) {

        ov_value *perm = ov_sip_permission_to_value(permission);
        if (!perm || !ov_value_array_push(whitelist, perm)) {
            ov_value_free(perm);
            goto error;
        }
    }

    return true;
error:
    return false;
}



static bool get_highest_port(const void *key, void *val, void *data) {

    if (!key)
        return true;

    ov_value *loop = ov_value_cast(val);
    uint32_t *high = (uint32_t *)data;

    const ov_value *mc = ov_value_pointer_get(loop, "/" OV_KEY_MULTICAST);
    double port = ov_value_get_number(ov_value_pointer_get(mc, "/" OV_KEY_PORT));

    /* Reject NaN, negative, and out-of-range ports safely */
    if (!(port >= 0.0) || !(port <= (double)UINT16_MAX))
        return true;

    if ((uint32_t)port > *high)
        *high = (uint32_t)port;

    return true;
}

/*----------------------------------------------------------------------------*/

uint32_t ov_vocs_db_get_highest_port(ov_vocs_db *self) {

    DB_LOCK(self);

    if (!self)
        goto error;

    uint32_t result = 0;

    ov_dict_for_each(self->index.loops, &result, get_highest_port);

    return (uint32_t)result;

error:
    return 0;
}
