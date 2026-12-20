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
        @file           fuzz_ldap_dn.c

        Comprehensive fuzzer for ov_ldap & ov_ldap_import: RFC 4514 DN escaping
        and parsing, RFC 4515 filter escaping & role filter builder, JSON config
        parsing & validation, and stateful RBAC user/role merge invariants.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"
#include <ov_ldap/ov_ldap.h>
#include <ov_ldap/ov_ldap_import.h>
#include <ov_value/ov_value.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();
    if (size < 2 || size > 4096)
        return 0;

    size_t split = data[0] % (size - 1);
    char *part1 = fuzz_copy_string(data + 1, split);
    char *part2 = fuzz_copy_string(data + 1 + split, size - 1 - split);
    if (!part1 || !part2) {
        free(part1);
        free(part2);
        return 0;
    }

    /* 1. RFC 4514 user DN construction + buffer boundary sizes */
    char dn[1024] = {0};
    if (ov_ldap_user_dn(dn, sizeof(dn), part1, part2)) {
        FUZZ_CHECK(dn[sizeof(dn) - 1] == '\0');
        FUZZ_CHECK(strncmp(dn, "uid=", 4) == 0);
        /* Round-trip: extracting member UID from a valid user DN must succeed */
        char *uid = ov_ldap_import_member_uid(dn, strlen(dn));
        if (uid) {
            FUZZ_CHECK(uid[0] != '\0');
            free(uid);
        }
    }
    /* Tiny buffer boundary */
    char tiny[8] = {0};
    (void)ov_ldap_user_dn(tiny, sizeof(tiny), part1, part2);
    FUZZ_CHECK(tiny[sizeof(tiny) - 1] == '\0');

    /* 2. RFC 4515 filter value escaping */
    char escaped[1024] = {0};
    if (ov_ldap_import_filter_escape(part1, escaped, sizeof(escaped))) {
        FUZZ_CHECK(escaped[sizeof(escaped) - 1] == '\0');
        /* No unescaped wildcard or parentheses may remain */
        for (size_t i = 0; escaped[i] != '\0'; i++) {
            FUZZ_CHECK(escaped[i] != '*' && escaped[i] != '(' &&
                       escaped[i] != ')');
        }
    }
    (void)ov_ldap_import_filter_escape(part1, tiny, sizeof(tiny));
    FUZZ_CHECK(tiny[sizeof(tiny) - 1] == '\0');

    /* 3. Safe LDAP role filter builder */
    char role_filter[1024] = {0};
    if (ov_ldap_import_build_role_filter(part1, role_filter,
                                         sizeof(role_filter))) {
        size_t flen = strlen(role_filter);
        FUZZ_CHECK(flen >= 2);
        FUZZ_CHECK(role_filter[0] == '(' && role_filter[flen - 1] == ')');
    }

    /* 4. RFC 4514 member DN parsing on raw bytes (including embedded NULs) */
    char *raw_uid =
        ov_ldap_import_member_uid((const char *)(data + 1), size - 1);
    if (raw_uid) {
        FUZZ_CHECK(raw_uid[0] != '\0');
        free(raw_uid);
    }

    /* 5. JSON config parsing + validation + RBAC merge invariants */
    ov_value *json = ov_value_json_parse((const char *)data, size,
                                         ov_value_config_default(), NULL);
    if (json) {
        ov_ldap_config cfg = ov_ldap_config_from_value(json);
        FUZZ_CHECK(cfg.host[sizeof(cfg.host) - 1] == '\0');
        FUZZ_CHECK(cfg.user_dn_tree[sizeof(cfg.user_dn_tree) - 1] == '\0');
        FUZZ_CHECK(cfg.role_dn_tree[sizeof(cfg.role_dn_tree) - 1] == '\0');
        (void)ov_ldap_import_config_is_valid(&cfg, (data[0] & 1) != 0,
                                             30 * 1000 * 1000);

        /* Stateful RBAC merge: reserved admin user and admin/data roles MUST survive */
        ov_value *domain = ov_value_object();
        ov_value *users = ov_value_object();
        ov_value *roles = ov_value_object();
        ov_value *admin_user = ov_value_object();
        ov_value *admin_role = ov_value_object();
        ov_value *data_role = ov_value_object();
        if (domain && users && roles && admin_user && admin_role && data_role) {
            (void)ov_value_object_set(admin_user, "id", ov_value_string("admin"));
            (void)ov_value_object_set(users, "admin", admin_user);
            (void)ov_value_object_set(admin_role, "id", ov_value_string("admin"));
            (void)ov_value_object_set(roles, "admin", admin_role);
            (void)ov_value_object_set(data_role, "id", ov_value_string("data"));
            (void)ov_value_object_set(roles, "data", data_role);
            (void)ov_value_object_set(domain, "users", users);
            (void)ov_value_object_set(domain, "roles", roles);

            bool drop = (data[0] & 2) != 0;
            (void)ov_ldap_import_merge_users(domain, json, drop);
            (void)ov_ldap_import_merge_roles(domain, json, drop);

            /* Security invariant: "admin" user and "admin"/"data" roles must never be deleted */
            const ov_value *u_after = ov_value_object_get(domain, "users");
            const ov_value *r_after = ov_value_object_get(domain, "roles");
            FUZZ_CHECK(u_after && ov_value_object_get(u_after, "admin"));
            FUZZ_CHECK(r_after && ov_value_object_get(r_after, "admin"));
            FUZZ_CHECK(r_after && ov_value_object_get(r_after, "data"));
        } else {
            ov_value_free(admin_user);
            ov_value_free(admin_role);
            ov_value_free(data_role);
            ov_value_free(users);
            ov_value_free(roles);
        }
        domain = ov_value_free(domain);
        json = ov_value_free(json);
    }

    free(part1);
    free(part2);
    return 0;
}
