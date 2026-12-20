/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_vocs_json.c
        @author         Markus Töpfer

        @date           2022-07-27


        ------------------------------------------------------------------------
*/
#include "../include/ov_vocs_json.h"

#include <ov_base/ov_config_keys.h>

const char *ov_vocs_json_get_id(const ov_value *val) {

    ov_value *itm = ov_value_object_get(val, OV_KEY_ID);
    return ov_value_get_string(itm);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_json_set_id(ov_value *val, const char *id) {

    ov_value *out = NULL;
    if (!val || !id)
        goto error;

    out = ov_value_string(id);
    if (!ov_value_object_set(val, OV_KEY_ID, out))
        goto error;

    return true;
error:
    ov_value_free(out);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_json_set_session_id(ov_value *val, const char *id) {

    ov_value *out = NULL;
    if (!val || !id)
        goto error;

    out = ov_value_string(id);
    if (!ov_value_object_set(val, OV_KEY_SESSION, out))
        goto error;

    return true;
error:
    ov_value_free(out);
    return false;
}

/*----------------------------------------------------------------------------*/

const char *ov_vocs_json_get_name(const ov_value *val) {

    ov_value *itm = ov_value_object_get(val, OV_KEY_NAME);
    return ov_value_get_string(itm);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_json_is_admin_user(const ov_value *val, const char *user) {

    if (!val || !user)
        goto error;

    ov_value *roles = ov_value_object_get(val, OV_KEY_ROLES);
    ov_value *role = ov_value_object_get(roles, OV_KEY_ADMIN);
    ov_value *users = ov_value_object_get(role, OV_KEY_USERS);

    if (ov_value_object_get(users, user))
        return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

struct find_project_ctx {
    const ov_value *target;
    const char *domain_id;
};

static bool find_project_in_projects(const char *key, ov_value *val,
                                     void *userdata) {
    (void)key;
    struct find_project_ctx *ctx = userdata;
    if (val == ctx->target) {
        return false; /* found -> stop */
    }
    return true;
}

static bool find_project_in_domains(const char *key, ov_value *domain,
                                    void *userdata) {
    struct find_project_ctx *ctx = userdata;
    const ov_value *projects = ov_value_object_get(domain, OV_KEY_PROJECTS);
    if (!ov_value_is_object(projects))
        return true;

    if (!ov_value_object_for_each(projects, ctx, find_project_in_projects)) {
        const char *id = ov_vocs_json_get_id(domain);
        ctx->domain_id = id ? id : key;
        return false;
    }
    return true;
}

const char *ov_vocs_json_get_domain_id(const ov_value *domains,
                                       const ov_value *project) {

    if (!domains || !project)
        return NULL;

    struct find_project_ctx ctx = {.target = project, .domain_id = NULL};
    ov_value_object_for_each(domains, &ctx, find_project_in_domains);
    return ctx.domain_id;
}