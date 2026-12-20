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
        @file           ov_ldap_role_import_test.c

        Tests of ov_ldap_role_import CLI glue and ov_ldap_import integration.

        ------------------------------------------------------------------------
*/

#define main ov_ldap_role_import_main
#include "ov_ldap_role_import.c"
#undef main

#include <ov_test/testrun.h>
#include <unistd.h>

static ov_value *json(const char *str) {
    return ov_value_json_parse(str, strlen(str), ov_value_config_default(),
                               NULL);
}

/*----------------------------------------------------------------------------*/

int check_build_ldap_config(void) {

    ov_ldap_config cfg = {0};

    testrun(build_ldap_config(NULL, "ldap.example.org", "ou=groups,dc=x",
                              "VoCSRoleExtension", "cn=admin", "secret", "dom",
                              &cfg));
    testrun(OV_LDAP_TLS_START == cfg.tls.mode);
    testrun(0 == strcmp(cfg.role_dn_tree, "ou=groups,dc=x"));
    testrun(0 == strcmp(cfg.filter, "VoCSRoleExtension"));
    testrun(cfg.roles);

    testrun(!build_ldap_config(NULL, "ldap.example.org", "ou=groups,dc=x", NULL,
                               "cn=admin", "secret", "dom", &cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_write_roles_object(void) {

    char path[] = "/tmp/ov_ldap_role_import_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(-1 != fd);
    close(fd);
    unlink(path);

    ov_value *roles = json("{\"r1\":{\"id\":\"r1\",\"users\":{\"a\":null}},"
                           "\"r2\":{\"id\":\"r2\",\"users\":{}}}");
    testrun(roles);

    testrun(!ov_ldap_import_write_domain_file(path, "domain", NULL, NULL));
    testrun(!ov_ldap_import_write_domain_file(path, NULL, NULL, roles));
    testrun(ov_ldap_import_write_domain_file(path, "domain", NULL, roles));

    ov_value *written =
        ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(written);
    testrun(0 == strcmp("domain", ov_value_get_string(
                                      ov_value_pointer_get(written, "/id"))));
    testrun(ov_value_pointer_get(written, "/roles/r1/users/a"));
    testrun(ov_value_pointer_get(written, "/roles/r2"));
    written = ov_value_free(written);

    testrun(!ov_ldap_import_write_domain_file(path, "other", NULL, roles));

    ov_value *update = json("{\"r1\":{\"id\":\"r1\",\"users\":{}},"
                            "\"r3\":{\"id\":\"r3\",\"users\":{}}}");
    testrun(update);

    written = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(ov_value_object_set(
        (ov_value *)ov_value_pointer_get(written, "/roles"), "admin",
        ov_value_object()));
    testrun(ov_value_json_write_file(path, written, false));
    written = ov_value_free(written);

    testrun(ov_ldap_import_write_domain_file(path, "domain", NULL, update));

    written = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(written);
    testrun(ov_value_pointer_get(written, "/roles/r1"));
    testrun(!ov_value_pointer_get(written, "/roles/r2"));
    testrun(ov_value_pointer_get(written, "/roles/r3"));
    testrun(ov_value_is_true(ov_value_pointer_get(written, "/roles/r3/ldap")));
    testrun(ov_value_pointer_get(written, "/roles/admin"));
    written = ov_value_free(written);

    FILE *f = fopen(path, "w");
    testrun(f);
    fprintf(f, "{ broken");
    fclose(f);
    testrun(!ov_ldap_import_write_domain_file(path, "domain", NULL, roles));

    unlink(path);
    roles = ov_value_free(roles);
    update = ov_value_free(update);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(check_build_ldap_config);
    testrun_test(check_write_roles_object);
    return testrun_counter;
}

testrun_run(all_tests);
