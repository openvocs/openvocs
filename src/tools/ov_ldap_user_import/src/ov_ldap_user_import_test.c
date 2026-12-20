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
        @file           ov_ldap_user_import_test.c

        Tests of ov_ldap_user_import CLI glue and ov_ldap_import integration.

        ------------------------------------------------------------------------
*/

#define main ov_ldap_user_import_main
#include "ov_ldap_user_import.c"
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

    testrun(build_ldap_config(NULL, "ldap.example.org", "ou=people,dc=x",
                              "cn=admin", "secret", "dom", &cfg));
    testrun(OV_LDAP_TLS_START == cfg.tls.mode);
    testrun(0 == strcmp(cfg.host, "ldap.example.org"));
    testrun(0 == strcmp(cfg.user_dn_tree, "ou=people,dc=x"));

    testrun(build_ldap_config(NULL, "ldaps://ldap.example.org:636",
                              "ou=people,dc=x", "cn=admin", "secret", "dom",
                              &cfg));
    testrun(OV_LDAP_TLS_LDAPS == cfg.tls.mode);
    testrun(0 == strcmp(cfg.host, "ldap.example.org:636"));

    testrun(!build_ldap_config(NULL, NULL, "ou=people", "cn=admin", "secret",
                               "dom", &cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_write_users_object(void) {

    char path[] = "/tmp/ov_ldap_user_import_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(-1 != fd);
    close(fd);
    unlink(path);

    ov_value *users =
        json("{\"a\":{\"id\":\"a\"},\"b\":{\"id\":\"b\",\"name\":\"B\"}}");
    testrun(users);

    testrun(!ov_ldap_import_write_domain_file(path, NULL, users, NULL));
    testrun(ov_ldap_import_write_domain_file(path, "domain", users, NULL));

    ov_value *written =
        ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(written);
    testrun(ov_value_pointer_get(written, "/users/a"));
    testrun(ov_value_pointer_get(written, "/users/b"));
    written = ov_value_free(written);

    testrun(!ov_ldap_import_write_domain_file(path, "other", users, NULL));

    // admin is kept, b dropped, c added, a kept as it is
    written = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(ov_value_object_set(
        (ov_value *)ov_value_pointer_get(written, "/users"), "admin",
        json("{\"id\":\"admin\"}")));
    testrun(ov_value_object_set(
        (ov_value *)ov_value_pointer_get(written, "/users/a"), "password",
        json("\"x\"")));
    testrun(ov_value_json_write_file(path, written, false));
    written = ov_value_free(written);

    ov_value *update = json("{\"a\":{\"id\":\"a\"},\"c\":{\"id\":\"c\"}}");
    testrun(ov_ldap_import_write_domain_file(path, "domain", update, NULL));

    written = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(ov_value_pointer_get(written, "/users/admin"));
    testrun(ov_value_pointer_get(written, "/users/a/password"));
    testrun(!ov_value_pointer_get(written, "/users/b"));
    testrun(ov_value_pointer_get(written, "/users/c"));
    written = ov_value_free(written);

    // broken JSON is not overwritten
    FILE *f = fopen(path, "w");
    testrun(f);
    fprintf(f, "not json");
    fclose(f);
    testrun(!ov_ldap_import_write_domain_file(path, "domain", users, NULL));

    unlink(path);
    users = ov_value_free(users);
    update = ov_value_free(update);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(check_build_ldap_config);
    testrun_test(check_write_users_object);
    return testrun_counter;
}

testrun_run(all_tests);
