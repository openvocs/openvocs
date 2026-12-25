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
#include <fcntl.h>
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

/* The users of the config of ov_cc are never written as users of LDAP:
 * one there before is dropped, a local one kept */
int check_reserved_users(void) {

    // defaults of ov_core without control
    ov_value *config = json("{}");
    ov_value *reserved = reserved_users_of(config);
    testrun(reserved);
    testrun(2 == ov_value_array_count(reserved));
    testrun(0 == strcmp("ov_services",
                        ov_value_get_string(ov_value_array_get(reserved, 0))));
    testrun(0 == strcmp("ov_vocs",
                        ov_value_get_string(ov_value_array_get(reserved, 1))));
    reserved = ov_value_free(reserved);
    config = ov_value_free(config);

    config = json("{\"control\":{\"admins\":[\"boss\"],\"daemon_users\":[],"
                  "\"vocs_users\":[\"v1\"]},\"reserved_users\":[\"x\"]}");
    reserved = reserved_users_of(config);
    testrun(reserved);
    testrun(3 == ov_value_array_count(reserved));
    config = ov_value_free(config);

    // no array of strings: refused
    config = json("{\"control\":{\"admins\":\"boss\"}}");
    testrun(!reserved_users_of(config));
    config = ov_value_free(config);
    config = json("{\"reserved_users\":[1]}");
    testrun(!reserved_users_of(config));
    config = ov_value_free(config);

    /* The users of the config of ov_cc (cc_config): read from there, in
     * addition to the ones of this config */
    char cc_path[] = "/tmp/ov_ldap_user_import_cc_XXXXXX";
    int cc_fd = mkstemp(cc_path);
    testrun(-1 != cc_fd);
    const char *cc_json = "{\"control\":{\"admins\":[\"cc_admin\"],"
                          "\"vocs_users\":[\"cc_vocs\"]}}";
    testrun((ssize_t)strlen(cc_json) == write(cc_fd, cc_json, strlen(cc_json)));
    close(cc_fd);

    char buf[300] = {0};
    snprintf(buf, sizeof(buf),
             "{\"control\":{\"admins\":[\"boss\"]},\"cc_config\":\"%s\"}",
             cc_path);
    config = json(buf);
    ov_value *with_cc = reserved_users_of(config);
    testrun(with_cc);
    // boss, ov_services, ov_vocs (of this one), cc_admin, ov_services, cc_vocs
    testrun(6 == ov_value_array_count(with_cc));
    testrun(0 == strcmp("cc_admin", ov_value_get_string(
                                        ov_value_array_get(with_cc, 3))));
    testrun(0 == strcmp("cc_vocs", ov_value_get_string(
                                       ov_value_array_get(with_cc, 5))));
    with_cc = ov_value_free(with_cc);
    config = ov_value_free(config);

    // one which is not there, or no path: refused
    unlink(cc_path);
    config = json(buf);
    testrun(!reserved_users_of(config));
    config = ov_value_free(config);
    // shown in the default config, not set
    config = json("{\"control\":{\"admins\":[\"boss\"]},\"cc_config\":null}");
    ov_value *without = reserved_users_of(config);
    testrun(3 == ov_value_array_count(without));
    without = ov_value_free(without);
    config = ov_value_free(config);

    // (not with ov_config_load: it refuses a file of a checkout with umask 0)
    config = ov_value_json_read_file(CONFIG_PATH, ov_value_config_default(),
                                     NULL);
    testrun(config);
    testrun(ov_value_object_has(config, KEY_CC_CONFIG));
    without = reserved_users_of(config);
    testrun(without);
    without = ov_value_free(without);
    config = ov_value_free(config);

    config = json("{\"cc_config\":1}");
    testrun(!reserved_users_of(config));
    config = ov_value_free(config);
    config = json("{\"cc_config\":\"\"}");
    testrun(!reserved_users_of(config));
    config = ov_value_free(config);

    // an invalid list there: refused
    cc_fd = open(cc_path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    testrun(-1 != cc_fd);
    cc_json = "{\"control\":{\"admins\":\"cc_admin\"}}";
    testrun((ssize_t)strlen(cc_json) == write(cc_fd, cc_json, strlen(cc_json)));
    close(cc_fd);
    config = json(buf);
    testrun(!reserved_users_of(config));
    config = ov_value_free(config);
    unlink(cc_path);

    char path[] = "/tmp/ov_ldap_user_import_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(-1 != fd);
    close(fd);
    unlink(path);

    // Boss (any case) and v1 of the directory are not written
    ov_value *users = json("{\"a\":{\"id\":\"a\"},\"Boss\":{\"id\":\"Boss\"},"
                           "\"v1\":{\"id\":\"v1\"}}");
    testrun(ov_ldap_import_write_domain_file_reserved(path, "domain", users,
                                                      NULL, reserved));
    ov_value *written =
        ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(ov_value_pointer_get(written, "/users/a"));
    testrun(!ov_value_pointer_get(written, "/users/Boss"));
    testrun(!ov_value_pointer_get(written, "/users/v1"));

    // one of LDAP there before is dropped, a local one is kept
    ov_value *file_users = (ov_value *)ov_value_pointer_get(written, "/users");
    testrun(ov_value_object_set(file_users, "x",
                                json("{\"id\":\"x\",\"ldap\":true}")));
    testrun(ov_value_object_set(file_users, "boss",
                                json("{\"id\":\"boss\",\"password\":\"h\"}")));
    testrun(ov_value_json_write_file(path, written, false));
    written = ov_value_free(written);

    ov_value *update = json("{\"a\":{\"id\":\"a\"},\"x\":{\"id\":\"x\"}}");
    testrun(ov_ldap_import_write_domain_file_reserved(path, "domain", update,
                                                      NULL, reserved));
    written = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(ov_value_pointer_get(written, "/users/a"));
    testrun(!ov_value_pointer_get(written, "/users/x"));
    testrun(ov_value_pointer_get(written, "/users/boss/password"));
    written = ov_value_free(written);

    // an invalid list: nothing written
    ov_value *invalid = json("[1]");
    testrun(!ov_ldap_import_write_domain_file_reserved(path, "domain", update,
                                                       NULL, invalid));
    invalid = ov_value_free(invalid);

    unlink(path);
    users = ov_value_free(users);
    update = ov_value_free(update);
    reserved = ov_value_free(reserved);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(check_build_ldap_config);
    testrun_test(check_write_users_object);
    testrun_test(check_reserved_users);
    return testrun_counter;
}

testrun_run(all_tests);
