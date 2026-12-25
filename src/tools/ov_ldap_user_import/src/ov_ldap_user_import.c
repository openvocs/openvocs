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
        @file           ov_ldap_user_import.c
        @author         Markus Töpfer

        @date           2022-03-10

        CLI wrapper delegating LDAP user import to ov_ldap_import.

        Names of users the import never writes as users of LDAP: the ones
        of "control" (admins, daemon_users, vocs_users, with the defaults of
        ov_core) and "reserved_users" of its config, and, with "cc_config"
        (path of the config of ov_cc, e.g. /etc/openvocs/ov_cc/config.json),
        the ones of "control" of that config. Without "cc_config" the lists
        of this config are to be the ones of ov_cc: a uid of the directory
        with the name of a user of ov_cc's config was written as a user of
        LDAP otherwise (ov_cc drops it when it loads the domain file, see
        ov_vocs_db_set_ldap_reserved_users).

        ------------------------------------------------------------------------
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_string.h>
#include <ov_ldap/ov_ldap_import.h>
#include <ov_net/ov_config.h>
#include <ov_value/ov_value.h>

#define CONFIG_PATH                                                            \
    OPENVOCS_ROOT                                                              \
    "/src/tools/ov_ldap_user_import/config/default_config.json"

/*----------------------------------------------------------------------------*/

static bool build_ldap_config(const ov_value *config, const char *host,
                              const char *base, const char *user,
                              const char *pass, const char *domain,
                              ov_ldap_config *out) {

    if (!host || !base || !user || !pass || !domain || !out)
        return false;

    *out = ov_ldap_config_from_value(config);

    if (0 == strncmp(host, "ldaps://", 8)) {
        out->tls.mode = OV_LDAP_TLS_LDAPS;
        host += 8;
    } else if (0 == strncmp(host, "ldap://", 7)) {
        host += 7;
    }

    if ((strlen(host) >= sizeof(out->host)) ||
        (strlen(base) >= sizeof(out->user_dn_tree)) ||
        (strlen(user) >= sizeof(out->user)) ||
        (strlen(pass) >= sizeof(out->pass)) ||
        (strlen(domain) >= sizeof(out->domain)))
        return false;

    ov_string_copy(out->host, host, sizeof(out->host));
    ov_string_copy(out->user_dn_tree, base, sizeof(out->user_dn_tree));
    ov_string_copy(out->user, user, sizeof(out->user));
    ov_string_copy(out->pass, pass, sizeof(out->pass));
    ov_string_copy(out->domain, domain, sizeof(out->domain));
    out->roles = false;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool push_names(ov_value *out, const ov_value *names,
                       const char *fallback) {

    if (!names) {

        if (!fallback)
            return true;

        ov_value *name = ov_value_string(fallback);
        if (!name || !ov_value_array_push(out, name)) {
            ov_value_free(name);
            return false;
        }
        return true;
    }

    if (!ov_value_is_array(names))
        return false;

    for (size_t i = 0; i < ov_value_array_count(names); i++) {

        const char *str = ov_value_get_string(ov_value_array_get(names, i));
        if (!str)
            return false;

        ov_value *name = ov_value_string(str);
        if (!name || !ov_value_array_push(out, name)) {
            ov_value_free(name);
            return false;
        }
    }

    return true;
}

/* The names the import never takes: the users of the config of ov_cc
 * (control/admins, daemon_users and vocs_users, with the defaults of ov_core,
 * "ov_services" and "ov_vocs", if not set), as ov_core reserves them for its
 * import (reserve_config_users), and those of "reserved_users". Else a uid of
 * the directory with the name of one of them was written to the domain file
 * as a user of LDAP, and its owner logged in with LDAP and the rights of the
 * user of the config. NULL if one of the lists is no array of strings. */
static bool push_control_users(ov_value *out, const ov_value *config) {

    const ov_value *control = ov_value_object_get(config, OV_KEY_CONTROL);

    return push_names(out, ov_value_object_get(control, "admins"), NULL) &&
           push_names(out, ov_value_object_get(control, "daemon_users"),
                      "ov_services") &&
           push_names(out, ov_value_object_get(control, "vocs_users"),
                      "ov_vocs");
}

/* With "cc_config": the users of control of that config (of ov_cc) too. null
 * is not set (the default config shows the key that way: there may be no ov_cc
 * at the host). A path set which cannot be loaded (or is no string) fails the import: the
 * names it is to reserve are not known. */
#define KEY_CC_CONFIG "cc_config"

static ov_value *reserved_users_of(const ov_value *config) {

    ov_value *out = ov_value_array();
    ov_value *cc = NULL;

    if (!out || !push_control_users(out, config) ||
        !push_names(out, ov_value_object_get(config, "reserved_users"),
                    NULL))
        goto error;

    const ov_value *cc_path = ov_value_object_get(config, KEY_CC_CONFIG);

    if (cc_path && !ov_value_is_null(cc_path)) {

        const char *path = ov_value_get_string(cc_path);

        if (!path || (0 == path[0])) {
            fprintf(stderr, KEY_CC_CONFIG " is to be the path of the config "
                            "of ov_cc\n");
            goto error;
        }

        cc = ov_config_load(path);

        if (!cc) {
            fprintf(stderr, "failed to load the config of ov_cc %s\n", path);
            goto error;
        }

        if (!push_control_users(out, cc)) {
            fprintf(stderr, "config of ov_cc %s: control/admins, "
                            "daemon_users and vocs_users are to be arrays "
                            "of names\n",
                    path);
            goto error;
        }
    }

    ov_value_free(cc);
    return out;

error:
    ov_value_free(cc);
    return ov_value_free(out);
}

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    ov_value *config = NULL;
    ov_value *users = NULL;
    ov_value *reserved = NULL;
    char *pass_read = NULL;
    ov_ldap_config ldap_cfg = {0};

    const char *config_path = ov_config_path_from_command_line(argc, argv);

    if (config_path == VERSION_REQUEST_ONLY)
        return EXIT_SUCCESS;

    if (config_path == OV_CONFIG_ARGS_INVALID)
        goto error;

    if (!config_path)
        config_path = CONFIG_PATH;

    config = ov_config_load(config_path);
    if (!config) {
        fprintf(stderr, "failed to load config %s\n", config_path);
        goto error;
    }

    const char *host = ov_value_get_string(
        ov_value_pointer_get(config, "/" OV_KEY_LDAP "/" OV_KEY_HOST));
    const char *base = ov_value_get_string(
        ov_value_pointer_get(config, "/" OV_KEY_LDAP "/" OV_KEY_BASE));
    const char *user = ov_value_get_string(
        ov_value_pointer_get(config, "/" OV_KEY_LDAP "/" OV_KEY_USER));
    const char *pass = ov_value_get_string(
        ov_value_pointer_get(config, "/" OV_KEY_LDAP "/" OV_KEY_PASSWORD));
    const char *domain =
        ov_value_get_string(ov_value_pointer_get(config, "/" OV_KEY_DOMAIN));
    const char *target_path =
        ov_value_get_string(ov_value_pointer_get(config, "/" OV_KEY_PATH));

    uint64_t timeout = ov_config_u64_or_default(
        ov_value_pointer_get(config, "/" OV_KEY_LDAP), OV_KEY_TIMEOUT_USEC,
        5000000);
    if (0 == timeout)
        timeout = 5000000;

    if (!host || !base || !user || !domain || !target_path) {
        fprintf(stderr,
                "config %s: ldap host, base and user, domain and path are "
                "required\n",
                config_path);
        goto error;
    }

    if (!pass || (0 == pass[0])) {
        pass_read = ov_ldap_import_read_secret(stdin);
        pass = pass_read;

        if (!pass || (0 == pass[0])) {
            fprintf(stderr, "no ldap password in config, none read from "
                            "stdin\n");
            goto error;
        }
    }

    reserved = reserved_users_of(config);
    if (!reserved) {
        fprintf(stderr,
                "config %s: control/admins, daemon_users, vocs_users and "
                "reserved_users are to be arrays of names (and those of "
                "control of " KEY_CC_CONFIG ", if set)\n",
                config_path);
        goto error;
    }

    if (!build_ldap_config(config, host, base, user, pass, domain, &ldap_cfg)) {
        fprintf(stderr, "invalid ldap configuration\n");
        goto error;
    }

    fprintf(stdout, "using host %s user %s path %s\n", ldap_cfg.host,
            ldap_cfg.user, target_path);

    /* The ids the DB takes: with any other one ov_cc does not start */
    users = ov_ldap_import_fetch_users(&ldap_cfg, timeout,
                                       ov_ldap_import_valid_id);
    if (!users) {
        fprintf(stderr, "failed to generate users object\n");
        goto error;
    }

    if (!ov_ldap_import_write_domain_file_reserved(target_path, domain, users,
                                                   NULL, reserved)) {
        fprintf(stderr, "failed to write the users to %s\n", target_path);
        goto error;
    }

    ov_arch_explicit_bzero(ldap_cfg.pass, sizeof(ldap_cfg.pass));
    ov_value_free(reserved);
    ov_value_free(users);
    ov_value_free(config);
    ov_ldap_import_free_secret(pass_read);
    return EXIT_SUCCESS;

error:
    ov_arch_explicit_bzero(ldap_cfg.pass, sizeof(ldap_cfg.pass));
    ov_value_free(reserved);
    ov_value_free(users);
    ov_value_free(config);
    ov_ldap_import_free_secret(pass_read);
    return EXIT_FAILURE;
}
