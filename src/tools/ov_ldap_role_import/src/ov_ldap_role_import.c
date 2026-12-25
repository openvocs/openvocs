/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ldap_role_import.c
        @author         Töpfer, Markus

        @date           2026-05-21

        CLI wrapper delegating LDAP role import to ov_ldap_import.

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
    "/src/tools/ov_ldap_role_import/config/default_config.json"

/*----------------------------------------------------------------------------*/

static bool build_ldap_config(const ov_value *config, const char *host,
                              const char *base, const char *filter,
                              const char *user, const char *pass,
                              const char *domain, ov_ldap_config *out) {

    if (!host || !base || !filter || !user || !pass || !domain || !out)
        return false;

    *out = ov_ldap_config_from_value(config);

    if (0 == strncmp(host, "ldaps://", 8)) {
        out->tls.mode = OV_LDAP_TLS_LDAPS;
        host += 8;
    } else if (0 == strncmp(host, "ldap://", 7)) {
        host += 7;
    }

    if ((strlen(host) >= sizeof(out->host)) ||
        (strlen(base) >= sizeof(out->role_dn_tree)) ||
        (strlen(filter) >= sizeof(out->filter)) ||
        (strlen(user) >= sizeof(out->user)) ||
        (strlen(pass) >= sizeof(out->pass)) ||
        (strlen(domain) >= sizeof(out->domain)))
        return false;

    ov_string_copy(out->host, host, sizeof(out->host));
    ov_string_copy(out->role_dn_tree, base, sizeof(out->role_dn_tree));
    ov_string_copy(out->filter, filter, sizeof(out->filter));
    ov_string_copy(out->user, user, sizeof(out->user));
    ov_string_copy(out->pass, pass, sizeof(out->pass));
    ov_string_copy(out->domain, domain, sizeof(out->domain));
    out->roles = true;

    return true;
}

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    ov_value *config = NULL;
    ov_value *roles = NULL;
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
    const char *filter = ov_value_get_string(
        ov_value_pointer_get(config, "/" OV_KEY_LDAP "/filter"));
    const char *target_path =
        ov_value_get_string(ov_value_pointer_get(config, "/" OV_KEY_PATH));

    uint64_t timeout = ov_config_u64_or_default(
        ov_value_pointer_get(config, "/" OV_KEY_LDAP), OV_KEY_TIMEOUT_USEC,
        5000000);
    if (0 == timeout)
        timeout = 5000000;

    if (!host || !base || !user || !filter || !domain || !target_path) {
        fprintf(stderr,
                "config %s: ldap host, base, user and filter, domain and "
                "path are required\n",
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

    if (!build_ldap_config(config, host, base, filter, user, pass, domain,
                           &ldap_cfg)) {
        fprintf(stderr, "invalid ldap configuration\n");
        goto error;
    }

    fprintf(stdout, "using host %s user %s path %s\n", ldap_cfg.host,
            ldap_cfg.user, target_path);

    /* The ids the DB takes: with any other one ov_cc does not start */
    roles = ov_ldap_import_fetch_roles(&ldap_cfg, timeout,
                                       ov_ldap_import_valid_id);
    if (!roles) {
        fprintf(stderr, "failed to generate roles object\n");
        goto error;
    }

    if (!ov_ldap_import_write_domain_file(target_path, domain, NULL, roles)) {
        fprintf(stderr, "failed to write the roles to %s\n", target_path);
        goto error;
    }

    ov_arch_explicit_bzero(ldap_cfg.pass, sizeof(ldap_cfg.pass));
    ov_value_free(roles);
    ov_value_free(config);
    ov_ldap_import_free_secret(pass_read);
    return EXIT_SUCCESS;

error:
    ov_arch_explicit_bzero(ldap_cfg.pass, sizeof(ldap_cfg.pass));
    ov_value_free(roles);
    ov_value_free(config);
    ov_ldap_import_free_secret(pass_read);
    return EXIT_FAILURE;
}
