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
        @file           ov_ldap_import_test.c
        @author         Markus Töpfer

        @ingroup        ov_ldap

        @brief          Unit tests for unified LDAP importer (ov_ldap_import).

        ------------------------------------------------------------------------
*/
#include "ov_ldap_import.c"
#include <ov_test/testrun.h>
#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

static ov_value *parse_json(const char *s) {
    return ov_value_json_parse(s, strlen(s), ov_value_config_default(), NULL);
}

/*----------------------------------------------------------------------------*/

static int test_filter_escape_and_build(void) {

    char out[128] = {0};

    testrun(ov_ldap_import_filter_escape("VoCSRoleExtension", out, sizeof(out)));
    testrun(0 == strcmp(out, "VoCSRoleExtension"));

    testrun(ov_ldap_import_filter_escape("x)(uid=*", out, sizeof(out)));
    testrun(0 == strcmp(out, "x\\29\\28uid=\\2a"));

    testrun(ov_ldap_import_filter_escape("a\\b", out, sizeof(out)));
    testrun(0 == strcmp(out, "a\\5cb"));

    testrun(!ov_ldap_import_filter_escape("abcd", out, 4));
    testrun(!ov_ldap_import_filter_escape(NULL, out, sizeof(out)));

    /* Build role filter */
    testrun(ov_ldap_import_build_role_filter(NULL, out, sizeof(out)));
    testrun(0 == strcmp(out, "(objectClass=*)"));

    testrun(ov_ldap_import_build_role_filter("*", out, sizeof(out)));
    testrun(0 == strcmp(out, "(objectClass=*)"));

    testrun(ov_ldap_import_build_role_filter("VoCSRoleExtension", out,
                                             sizeof(out)));
    testrun(0 == strcmp(out, "(objectClass=VoCSRoleExtension)"));

    /* Injection attempt as objectClass name is escaped */
    testrun(ov_ldap_import_build_role_filter("x)(uid=*", out, sizeof(out)));
    testrun(0 == strcmp(out, "(objectClass=x\\29\\28uid=\\2a)"));

    /* Full valid LDAP filter preserved; unbalanced rejected */
    testrun(ov_ldap_import_build_role_filter("(objectClass=groupOfNames)", out,
                                             sizeof(out)));
    testrun(0 == strcmp(out, "(objectClass=groupOfNames)"));
    testrun(!ov_ldap_import_build_role_filter("(objectClass=x)(bad)", out,
                                              sizeof(out)));
    testrun(!ov_ldap_import_build_role_filter("(unclosed", out, sizeof(out)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_member_uid(void) {

    char *uid =
        ov_ldap_import_member_uid("uid=jdoe,ou=people,dc=example,dc=org", 36);
    testrun(uid && (0 == strcmp(uid, "jdoe")));
    free(uid);

    /* RFC 4514 escaped comma inside RDN value */
    const char *esc = "uid=Doe\\, John,ou=people,dc=example";
    uid = ov_ldap_import_member_uid(esc, strlen(esc));
    testrun(uid && (0 == strcmp(uid, "Doe, John")));
    free(uid);

    /* Users are known by their uid: the cn of a DN is the name of a person
     * (or of a group), it was taken for the id of a user */
    esc = "cn=jdoe,ou=people,dc=example";
    testrun(NULL == ov_ldap_import_member_uid(esc, strlen(esc)));

    uid = ov_ldap_import_member_uid("uid=single", 10);
    testrun(uid && (0 == strcmp(uid, "single")));
    free(uid);

    testrun(NULL == ov_ldap_import_member_uid("nodn", 4));
    testrun(NULL == ov_ldap_import_member_uid("", 0));
    testrun(NULL == ov_ldap_import_member_uid("=,", 2));
    testrun(NULL == ov_ldap_import_member_uid("uid=a\0bc,", 9));
    testrun(NULL == ov_ldap_import_member_uid(NULL, 5));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_bind_refuses_anonymous(void) {

    ov_ldap_config cfg = {0};
    testrun(NULL == ov_ldap_import_bind(&cfg));
    snprintf(cfg.user, sizeof(cfg.user), "cn=admin");
    testrun(NULL == ov_ldap_import_bind(&cfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Names reserved for the merge: never added, one of LDAP there before
 * dropped (whether LDAP lists it or not), a local one kept */
static int test_merge_users_reserved(void) {

    ov_value *domain = parse_json(
        "{\"id\":\"d1\","
        "\"users\":{\"boss\":{\"id\":\"boss\",\"ldap\":true},"
        "\"ov_vocs\":{\"id\":\"ov_vocs\",\"password\":\"h\"},"
        "\"bob\":{\"id\":\"bob\",\"ldap\":true}}}");
    testrun(domain);

    ov_value *reserved = parse_json("[\"Boss\",\"ov_vocs\",\"ov_services\"]");
    testrun(reserved);

    ov_value *ldap_users = parse_json(
        "{\"boss\":{\"id\":\"boss\"},\"bob\":{\"id\":\"bob\"},"
        "\"OV_SERVICES\":{\"id\":\"OV_SERVICES\"},"
        "\"ov_vocs\":{\"id\":\"ov_vocs\"},\"carol\":{\"id\":\"carol\"}}");
    testrun(ldap_users);

    // invalid lists change nothing
    ov_value *invalid = parse_json("[1]");
    testrun(!ov_ldap_import_merge_users_reserved(domain, ldap_users, false,
                                                 invalid));
    invalid = ov_value_free(invalid);
    invalid = parse_json("{}");
    testrun(!ov_ldap_import_merge_users_reserved(domain, ldap_users, false,
                                                 invalid));
    invalid = ov_value_free(invalid);
    testrun(ov_value_pointer_get(domain, "/users/boss"));
    testrun(!ov_value_pointer_get(domain, "/users/carol"));

    testrun(ov_ldap_import_merge_users_reserved(domain, ldap_users, false,
                                                reserved));

    // of LDAP before, listed by LDAP: dropped
    testrun(!ov_value_pointer_get(domain, "/users/boss"));
    // local: kept as it is
    testrun(ov_value_pointer_get(domain, "/users/ov_vocs/password"));
    testrun(!ov_value_pointer_get(domain, "/users/ov_vocs/ldap"));
    // new with a reserved name in another case: not added
    testrun(!ov_value_pointer_get(domain, "/users/OV_SERVICES"));
    testrun(ov_value_pointer_get(domain, "/users/bob"));
    testrun(ov_value_is_true(ov_value_pointer_get(domain, "/users/carol/ldap")));

    // with drop_unflagged a reserved local one is kept as well
    ov_value *empty = parse_json("{}");
    testrun(ov_ldap_import_merge_users_reserved(domain, empty, true,
                                                reserved));
    testrun(ov_value_pointer_get(domain, "/users/ov_vocs"));
    testrun(!ov_value_pointer_get(domain, "/users/bob"));
    testrun(!ov_value_pointer_get(domain, "/users/carol"));

    empty = ov_value_free(empty);
    ldap_users = ov_value_free(ldap_users);
    reserved = ov_value_free(reserved);
    domain = ov_value_free(domain);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_merge_users_and_roles(void) {

    ov_value *domain = parse_json(
        "{\"id\":\"d1\","
        "\"users\":{\"admin\":{\"id\":\"admin\"},\"local\":{\"id\":\"local\"},"
        "\"stale\":{\"id\":\"stale\",\"ldap\":true}},"
        "\"roles\":{\"admin\":{\"id\":\"admin\",\"users\":{\"admin\":null}},"
        "\"data\":{\"id\":\"data\",\"users\":{}},"
        "\"local_r\":{\"id\":\"local_r\",\"users\":{\"local\":null}},"
        "\"old_ldap\":{\"id\":\"old_ldap\",\"ldap\":true,\"users\":{}}}}");
    testrun(domain);

    ov_value *ldap_users =
        parse_json("{\"alice\":{\"id\":\"alice\",\"name\":\"Alice\"},"
                   "\"ADMIN\":{\"id\":\"ADMIN\"}}");
    testrun(ldap_users);

    testrun(ov_ldap_import_merge_users(domain, ldap_users, false));
    testrun(ov_value_pointer_get(domain, "/users/admin"));
    testrun(ov_value_pointer_get(domain, "/users/local"));
    testrun(ov_value_pointer_get(domain, "/users/alice"));
    testrun(ov_value_is_true(ov_value_pointer_get(domain, "/users/alice/ldap")));
    testrun(!ov_value_pointer_get(domain, "/users/stale"));
    // to LDAP the user "admin": reserved in any case
    testrun(!ov_value_pointer_get(domain, "/users/ADMIN"));

    ov_value *ldap_roles = parse_json(
        "{\"admin\":{\"id\":\"admin\",\"users\":{\"alice\":null}},"
        "\"data\":{\"id\":\"data\",\"users\":{\"alice\":null}},"
        "\"local_r\":{\"id\":\"local_r\",\"users\":{\"alice\":null}},"
        "\"ops\":{\"id\":\"ops\",\"users\":{\"alice\":null}},"
        "\"Admin\":{\"id\":\"Admin\",\"users\":{\"alice\":null}},"
        "\"DATA\":{\"id\":\"DATA\",\"users\":{\"alice\":null}}}");
    testrun(ldap_roles);

    testrun(ov_ldap_import_merge_roles(domain, ldap_roles, false));
    /* Reserved roles untouched */
    testrun(!ov_value_pointer_get(domain, "/roles/admin/users/alice"));
    testrun(!ov_value_pointer_get(domain, "/roles/data/users/alice"));
    testrun(!ov_value_pointer_get(domain, "/roles/Admin"));
    testrun(!ov_value_pointer_get(domain, "/roles/DATA"));
    /* Local role preserved and extended */
    testrun(ov_value_pointer_get(domain, "/roles/local_r/users/local"));
    testrun(ov_value_pointer_get(domain, "/roles/local_r/users/alice"));
    /* New LDAP role added, stale LDAP role dropped */
    testrun(ov_value_is_true(ov_value_pointer_get(domain, "/roles/ops/ldap")));
    testrun(!ov_value_pointer_get(domain, "/roles/old_ldap"));

    ov_value_free(ldap_roles);
    ov_value_free(ldap_users);
    ov_value_free(domain);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_read_secret_and_domain_file(void) {

    FILE *f = tmpfile();
    testrun(f);
    fwrite("s3cr3t\r\n", 1, 8, f);
    rewind(f);
    char *pw = ov_ldap_import_read_secret(f);
    fclose(f);
    testrun(pw && (0 == strcmp(pw, "s3cr3t")));
    ov_ldap_import_free_secret(pw);

    char path[] = "/tmp/ov_ldap_import_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(fd >= 0);
    close(fd);
    unlink(path);

    ov_value *users = parse_json("{\"u1\":{\"id\":\"u1\"}}");
    ov_value *roles =
        parse_json("{\"r1\":{\"id\":\"r1\",\"users\":{\"u1\":null}}}");

    testrun(ov_ldap_import_write_domain_file(path, "dom", users, roles));
    testrun(!ov_ldap_import_write_domain_file(path, "other", users, roles));

    ov_value *loaded =
        ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(loaded);
    testrun(ov_value_pointer_get(loaded, "/users/u1"));
    testrun(ov_value_pointer_get(loaded, "/roles/r1/users/u1"));
    ov_value_free(loaded);

    unlink(path);
    ov_value_free(users);
    ov_value_free(roles);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_filter_limits(void) {

    char out[64] = {0};

    /* valid_full_filter: one filter in brackets, balanced, without
     * control characters, and nothing behind it */

    testrun(valid_full_filter("(a=b)"));
    testrun(valid_full_filter("(&(a=b)(c=d))"));
    testrun(valid_full_filter("(|(a=b)(&(c=d)(!(e=f))))"));
    testrun(valid_full_filter("()"));

    testrun(!valid_full_filter(NULL));
    testrun(!valid_full_filter(""));
    testrun(!valid_full_filter("a=b"));
    testrun(!valid_full_filter("("));
    testrun(!valid_full_filter(")"));
    testrun(!valid_full_filter("(a=b"));
    testrun(!valid_full_filter("(a=b))"));
    testrun(!valid_full_filter("(a=b)(c=d)"));
    testrun(!valid_full_filter("(a=b) "));
    testrun(!valid_full_filter("(a=b)x"));
    testrun(!valid_full_filter("((a=b)"));
    testrun(!valid_full_filter("(a=\nb)"));
    testrun(!valid_full_filter("(a=\tb)"));
    testrun(!valid_full_filter("(a=\x7f" "b)"));

    /* escape: control characters, and the size of the output */

    testrun(ov_ldap_import_filter_escape("", out, sizeof(out)));
    testrun(0 == out[0]);

    testrun(ov_ldap_import_filter_escape("a\x01\x1f\x7f", out, sizeof(out)));
    testrun(0 == strcmp(out, "a\\01\\1f\\7f"));

    // UTF-8 is kept as it is
    testrun(ov_ldap_import_filter_escape("m\xc3\xbcller", out, sizeof(out)));
    testrun(0 == strcmp(out, "m\xc3\xbcller"));

    testrun(!ov_ldap_import_filter_escape("abc", NULL, sizeof(out)));
    testrun(!ov_ldap_import_filter_escape("abc", out, 0));

    // exactly fitting, the terminating zero included
    char four[4] = {'x', 'x', 'x', 'x'};
    testrun(ov_ldap_import_filter_escape("abc", four, sizeof(four)));
    testrun(0 == strcmp(four, "abc"));
    testrun(ov_ldap_import_filter_escape("*", four, sizeof(four)));
    testrun(0 == strcmp(four, "\\2a"));

    // one too much: refused, and nothing half written is left
    testrun(!ov_ldap_import_filter_escape("a*", four, sizeof(four)));
    testrun(0 == four[0]);
    testrun(!ov_ldap_import_filter_escape("*a", four, sizeof(four)));
    testrun(0 == four[0]);
    testrun(!ov_ldap_import_filter_escape("abc", four, 3));
    testrun(0 == four[0]);

    /* build: the output has to hold the default filter at least */

    testrun(!ov_ldap_import_build_role_filter("*", NULL, sizeof(out)));
    testrun(!ov_ldap_import_build_role_filter("*", out, 15));
    testrun(ov_ldap_import_build_role_filter("", out, 16));
    testrun(0 == strcmp(out, "(objectClass=*)"));

    // a filter or a class which does not fit
    testrun(!ov_ldap_import_build_role_filter("(objectClass=groupOfNames)", out,
                                              20));
    testrun(!ov_ldap_import_build_role_filter("groupOfUniqueNames", out, 20));

    // exactly fitting: "(objectClass=abc)" and the zero
    testrun(ov_ldap_import_build_role_filter("abc", out, 18));
    testrun(0 == strcmp(out, "(objectClass=abc)"));
    testrun(!ov_ldap_import_build_role_filter("abcd", out, 18));

    // a full filter with a line break in it
    testrun(!ov_ldap_import_build_role_filter("(a=b\n)", out, sizeof(out)));

    // a class longer than what is escaped at all
    char *big = calloc(1, 2048);
    testrun(big);
    memset(big, 'a', 2047);
    char *bigout = calloc(1, 4096);
    testrun(bigout);
    testrun(!ov_ldap_import_build_role_filter(big, bigout, 4096));
    free(big);
    free(bigout);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_berval_and_member_uid(void) {

    /* berval_dup: a copy which is terminated, nothing with a zero in it */

    char text[] = {'a', 'b', 'c', 'd'};

    struct berval bv = {.bv_len = 3, .bv_val = text};

    char *copy = berval_dup(&bv);
    testrun(copy);
    testrun(0 == strcmp("abc", copy));
    free(copy);

    testrun(NULL == berval_dup(NULL));

    bv.bv_len = 0;
    testrun(NULL == berval_dup(&bv));

    bv = (struct berval){.bv_len = 3, .bv_val = NULL};
    testrun(NULL == berval_dup(&bv));

    char zero[] = {'a', 0, 'c'};
    bv = (struct berval){.bv_len = 3, .bv_val = zero};
    testrun(NULL == berval_dup(&bv));

    /* member uid: the first RDN, if it is uid, without case */

    const char *dn = "UID=Jdoe,ou=people,dc=example,dc=org";
    char *uid = ov_ldap_import_member_uid(dn, strlen(dn));
    testrun(uid && (0 == strcmp(uid, "Jdoe")));
    free(uid);

    dn = "CN=ops,dc=example";
    testrun(NULL == ov_ldap_import_member_uid(dn, strlen(dn)));

    // the name of a later RDN is not the name of the entry
    dn = "ou=people,uid=jdoe,dc=example";
    testrun(NULL == ov_ldap_import_member_uid(dn, strlen(dn)));

    dn = "mail=jdoe@example.org,dc=example";
    testrun(NULL == ov_ldap_import_member_uid(dn, strlen(dn)));

    // "uidx" is no "uid", "c" is no "cn"
    dn = "uidx=jdoe,dc=example";
    testrun(NULL == ov_ldap_import_member_uid(dn, strlen(dn)));
    dn = "c=de,dc=example";
    testrun(NULL == ov_ldap_import_member_uid(dn, strlen(dn)));

    // only len octets are looked at: the buffer is not terminated
    char raw[] = {'u', 'i', 'd', '=', 'a', 'b', 'X', 'X'};
    uid = ov_ldap_import_member_uid(raw, 6);
    testrun(uid && (0 == strcmp(uid, "ab")));
    free(uid);

    // hex escapes of RFC 4514
    dn = "uid=a\\2Cb,dc=example";
    uid = ov_ldap_import_member_uid(dn, strlen(dn));
    testrun(uid && (0 == strcmp(uid, "a,b")));
    free(uid);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_config_is_valid(void) {

    ov_ldap_config cfg = {0};

    testrun(!ov_ldap_import_config_is_valid(NULL, false, 0));

    // an empty config is valid as long as no domain is required
    testrun(ov_ldap_import_config_is_valid(&cfg, false, 0));
    testrun(!ov_ldap_import_config_is_valid(&cfg, true, 0));

    snprintf(cfg.domain, sizeof(cfg.domain), "example");
    testrun(ov_ldap_import_config_is_valid(&cfg, true, 0));

    /* the timeout, if there is a limit for it */

    cfg.timeout.network_timeout_usec = 5000;
    testrun(ov_ldap_import_config_is_valid(&cfg, true, 0));
    testrun(ov_ldap_import_config_is_valid(&cfg, true, 5000));
    testrun(!ov_ldap_import_config_is_valid(&cfg, true, 4999));
    cfg.timeout.network_timeout_usec = 0;
    testrun(ov_ldap_import_config_is_valid(&cfg, true, 1));

    /* each string has to be terminated within its buffer */

#define CHECK_UNTERMINATED(field)                                              \
    do {                                                                       \
        ov_ldap_config broken = cfg;                                           \
        memset(broken.field, 'x', sizeof(broken.field));                       \
        testrun(!ov_ldap_import_config_is_valid(&broken, false, 0));           \
        broken.field[sizeof(broken.field) - 1] = 0;                            \
        testrun(ov_ldap_import_config_is_valid(&broken, false, 0));            \
    } while (0)

    CHECK_UNTERMINATED(domain);
    CHECK_UNTERMINATED(host);
    CHECK_UNTERMINATED(user);
    CHECK_UNTERMINATED(pass);
    CHECK_UNTERMINATED(user_dn_tree);
    CHECK_UNTERMINATED(role_dn_tree);
    CHECK_UNTERMINATED(filter);
    CHECK_UNTERMINATED(tls.ca.file);
    CHECK_UNTERMINATED(tls.ca.path);

#undef CHECK_UNTERMINATED

    /* nothing is fetched with a config which is not valid, or without
     * credentials */

    ov_ldap_config broken = cfg;
    memset(broken.host, 'x', sizeof(broken.host));

    ov_value *users = NULL;
    ov_value *roles = NULL;

    testrun(NULL == ov_ldap_import_bind(NULL));
    testrun(NULL == ov_ldap_import_bind(&broken));
    testrun(NULL == ov_ldap_import_fetch_users(NULL, 0, NULL));
    testrun(NULL == ov_ldap_import_fetch_users(&cfg, 0, NULL));
    testrun(NULL == ov_ldap_import_fetch_roles(NULL, 0, NULL));
    testrun(NULL == ov_ldap_import_fetch_roles(&cfg, 0, NULL));
    testrun(!ov_ldap_import_fetch(NULL, 0, NULL, &users, &roles));
    testrun(!ov_ldap_import_fetch(&cfg, 0, NULL, &users, &roles));
    testrun(NULL == users);
    testrun(NULL == roles);

    ov_ldap_import_unbind(NULL);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool only_short_ids(const char *id) {

    return id && (strlen(id) < 6);
}

/*----------------------------------------------------------------------------*/

static struct berval *bv_of(const char *string) {

    struct berval *bv = calloc(1, sizeof(struct berval));
    bv->bv_val = (char *)string;
    bv->bv_len = strlen(string);
    return bv;
}

/*----------------------------------------------------------------------------*/

static int test_add_entries(void) {

    ov_value *users = ov_value_object();
    testrun(users);

    testrun(!users_add_entry(NULL, "alice", "Alice"));
    testrun(!users_add_entry(users, NULL, "Alice"));
    testrun(!users_add_entry(users, "", "Alice"));
    testrun(0 == ov_value_object_count(users));

    testrun(users_add_entry(users, "alice", "Alice A."));
    testrun(users_add_entry(users, "bob", NULL));
    testrun(2 == ov_value_object_count(users));

    testrun(0 == strcmp("alice", ov_value_get_string(ov_value_pointer_get(
                                     users, "/alice/id"))));
    testrun(0 == strcmp("Alice A.", ov_value_get_string(ov_value_pointer_get(
                                        users, "/alice/name"))));
    testrun(0 == strcmp("bob", ov_value_get_string(
                                   ov_value_pointer_get(users, "/bob/id"))));
    testrun(!ov_value_pointer_get(users, "/bob/name"));

    // the same uid again: the newer entry
    testrun(users_add_entry(users, "alice", "Other"));
    testrun(2 == ov_value_object_count(users));
    testrun(0 == strcmp("Other", ov_value_get_string(ov_value_pointer_get(
                                     users, "/alice/name"))));

    // names which are no UTF-8 are readable afterwards, see name_to_utf8
    testrun(users_add_entry(users, "mueller", "M\xfcller"));
    testrun(users_add_entry(users, "meyer", "M\xc3\xbcller \xe2\x82"));
    testrun(0 == strcmp("M?ller", ov_value_get_string(ov_value_pointer_get(
                                      users, "/mueller/name"))));
    testrun(0 == strcmp("M\xc3\xbcller ??",
                        ov_value_get_string(
                            ov_value_pointer_get(users, "/meyer/name"))));

    testrun(id_is_utf8("m\xc3\xbcller"));
    testrun(!id_is_utf8("m\xfcller"));
    testrun(!id_is_utf8(NULL));

    users = ov_value_free(users);

    /* roles */

    ov_value *roles = ov_value_object();
    testrun(roles);

    testrun(!roles_add_entry(NULL, "ops", NULL, NULL, NULL, NULL));
    testrun(!roles_add_entry(roles, NULL, NULL, NULL, NULL, NULL));
    testrun(!roles_add_entry(roles, "", NULL, NULL, NULL, NULL));
    testrun(0 == ov_value_object_count(roles));

    // a role without member
    testrun(roles_add_entry(roles, "empty", NULL, NULL, NULL, NULL));
    testrun(ov_value_is_object(ov_value_pointer_get(roles, "/empty/users")));
    testrun(0 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/empty/users")));
    testrun(0 == strcmp("empty", ov_value_get_string(ov_value_pointer_get(
                                     roles, "/empty/id"))));

    struct berval *members[] = {
        bv_of("uid=alice,ou=people,dc=example"),
        bv_of("no dn at all"),
        bv_of("ou=people,dc=example"),
        bv_of("cn=bob,dc=example"),
        bv_of("uid=alice,ou=other,dc=example"),
        bv_of("uid=longername,dc=example"),
        NULL};

    testrun(roles_add_entry(roles, "ops", members, NULL, NULL, NULL));

    // "cn=bob" is no uid
    const ov_value *ops = ov_value_pointer_get(roles, "/ops/users");
    testrun(2 == ov_value_object_count(ops));
    testrun(ov_value_object_get(ops, "alice"));
    testrun(!ov_value_object_get(ops, "bob"));
    testrun(ov_value_object_get(ops, "longername"));

    // ids which are refused by the filter are left out
    testrun(roles_add_entry(roles, "filtered", members, NULL, only_short_ids,
                            NULL));

    const ov_value *filtered = ov_value_pointer_get(roles, "/filtered/users");
    testrun(1 == ov_value_object_count(filtered));
    testrun(ov_value_object_get(filtered, "alice"));
    testrun(!ov_value_object_get(filtered, "longername"));

    /* The users which were read are known: who is not one of them is no
     * member, whatever the DN says */
    ov_value *known = ov_value_object();
    testrun(users_add_entry(known, "longername", "Long"));
    testrun(users_add_entry(known, "bob", "Bob"));

    ov_value *index = known_users_index(known);
    testrun(index);

    testrun(roles_add_entry(roles, "known", members, NULL, NULL, index));

    const ov_value *of_known = ov_value_pointer_get(roles, "/known/users");
    testrun(1 == ov_value_object_count(of_known));
    testrun(ov_value_object_get(of_known, "longername"));
    testrun(!ov_value_object_get(of_known, "alice"));
    testrun(!ov_value_object_get(of_known, "bob"));
    known = ov_value_free(known);
    index = ov_value_free(index);

    /* LDAP does not tell "uid=Alice" from "uid=alice": the member is the
     * user, and is stored as the user is spelled. It was looked up with
     * its case, and lost the role. */
    struct berval *mixed[] = {bv_of("uid=ALICE,ou=people,dc=example"),
                              bv_of("UID=Bob,ou=people,dc=example"),
                              bv_of("uid=carol,ou=people,dc=example"),
                              bv_of("uid=alic,ou=people,dc=example"),
                              bv_of("uid=alicee,ou=people,dc=example"),
                              NULL};

    known = ov_value_object();
    testrun(users_add_entry(known, "alice", "Alice"));
    testrun(users_add_entry(known, "BOB", "Bob"));
    testrun(users_add_entry(known, "carol", "Carol"));

    index = known_users_index(known);
    testrun(index);

    testrun(roles_add_entry(roles, "mixed", mixed, NULL, NULL, index));

    const ov_value *of_mixed = ov_value_pointer_get(roles, "/mixed/users");
    testrun(3 == ov_value_object_count(of_mixed));
    testrun(ov_value_object_get(of_mixed, "alice"));
    testrun(!ov_value_object_get(of_mixed, "ALICE"));
    testrun(ov_value_object_get(of_mixed, "BOB"));
    testrun(!ov_value_object_get(of_mixed, "Bob"));
    testrun(ov_value_object_get(of_mixed, "carol"));

    // the filter sees the id which is stored
    testrun(roles_add_entry(roles, "mixed_filtered", mixed, NULL,
                            only_short_ids, index));
    testrun(3 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/mixed_filtered/users")));

    // the users are not known: stored as the member is spelled
    testrun(roles_add_entry(roles, "mixed_unknown", mixed, NULL, NULL, NULL));
    testrun(ov_value_object_get(
        ov_value_pointer_get(roles, "/mixed_unknown/users"), "ALICE"));

    testrun(ascii_equal_nocase("", ""));
    testrun(ascii_equal_nocase("aZ09", "Az09"));
    testrun(!ascii_equal_nocase("a", ""));
    testrun(!ascii_equal_nocase("", "a"));
    testrun(!ascii_equal_nocase("ab", "a"));
    testrun(!ascii_equal_nocase("@", "`"));
    testrun(!ascii_equal_nocase("[", "{"));

    testrun(is_reserved_user("admin") && is_reserved_user("ADMIN"));
    testrun(is_reserved_user("aDmIn"));
    testrun(!is_reserved_user("admin1") && !is_reserved_user("data"));
    testrun(is_reserved_role("Admin") && is_reserved_role("DATA"));
    testrun(!is_reserved_role("dat") && !is_reserved_role("datas"));

    char *folded = ascii_fold_dup("aZ09@[`{");
    testrun(folded && 0 == strcmp("az09@[`{", folded));
    free(folded);

    known = ov_value_free(known);
    index = ov_value_free(index);

    /* Two users which differ in case only: the member which is spelled
     * as one of them is that one; one spelled as neither is none of them.
     * Which one was taken depended on the order of the users. */
    struct berval *twins[] = {bv_of("uid=Dave,ou=people,dc=example"),
                              bv_of("uid=dave,ou=people,dc=example"),
                              bv_of("uid=DAVE,ou=people,dc=example"),
                              bv_of("uid=eve,ou=people,dc=example"),
                              NULL};

    known = ov_value_object();
    testrun(users_add_entry(known, "dave", "Dave 1"));
    testrun(users_add_entry(known, "Dave", "Dave 2"));
    testrun(users_add_entry(known, "EVE", "Eve"));

    index = known_users_index(known);
    testrun(index);
    testrun(2 == ov_value_object_count(index));
    testrun(2 == ov_value_object_count(ov_value_object_get(index, "dave")));

    testrun(roles_add_entry(roles, "twins", twins, NULL, NULL, index));

    const ov_value *of_twins = ov_value_pointer_get(roles, "/twins/users");
    testrun(3 == ov_value_object_count(of_twins));
    testrun(ov_value_object_get(of_twins, "Dave"));
    testrun(ov_value_object_get(of_twins, "dave"));
    testrun(!ov_value_object_get(of_twins, "DAVE"));
    testrun(ov_value_object_get(of_twins, "EVE"));

    // spelled as neither: no member (it was one of them, by order)
    struct berval *neither[] = {bv_of("uid=DAVE,ou=people,dc=example"), NULL};
    testrun(roles_add_entry(roles, "neither", neither, NULL, NULL, index));
    testrun(0 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/neither/users")));
    free(neither[0]);

    // not a user at all, empty index
    testrun(0 == known_uid(index, "frank"));
    ov_value *empty = ov_value_object();
    ov_value *empty_index = known_users_index(empty);
    testrun(empty_index && 0 == ov_value_object_count(empty_index));
    testrun(0 == known_uid(empty_index, "dave"));
    empty = ov_value_free(empty);
    empty_index = ov_value_free(empty_index);

    known = ov_value_free(known);
    index = ov_value_free(index);

    for (size_t i = 0; twins[i]; i++)
        free(twins[i]);

    for (size_t i = 0; mixed[i]; i++)
        free(mixed[i]);

    testrun(9 == ov_value_object_count(roles));

    for (size_t i = 0; members[i]; i++)
        free(members[i]);

    roles = ov_value_free(roles);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_merge_details(void) {

    ov_value *empty = ov_value_object();
    ov_value *domain = ov_value_object();
    testrun(empty && domain);

    testrun(!ov_ldap_import_merge_users(NULL, empty, false));
    testrun(!ov_ldap_import_merge_users(domain, NULL, false));
    testrun(!ov_ldap_import_merge_roles(NULL, empty, false));
    testrun(!ov_ldap_import_merge_roles(domain, NULL, false));

    // users and roles are created if they are missing
    testrun(ov_ldap_import_merge_users(domain, empty, false));
    testrun(ov_ldap_import_merge_roles(domain, empty, false));
    testrun(ov_value_is_object(ov_value_object_get(domain, "users")));
    testrun(ov_value_is_object(ov_value_object_get(domain, "roles")));

    domain = ov_value_free(domain);

    // users or roles which are no object are not replaced
    domain = parse_json("{\"users\":5,\"roles\":[]}");
    testrun(domain);
    testrun(!ov_ldap_import_merge_users(domain, empty, false));
    testrun(!ov_ldap_import_merge_roles(domain, empty, false));
    testrun(5 == ov_value_get_number(ov_value_object_get(domain, "users")));
    domain = ov_value_free(domain);

    /* Users: the one of the domain is kept as it is, admin is neither
     * taken from LDAP nor dropped */

    domain = parse_json(
        "{\"users\":{\"admin\":{\"id\":\"admin\",\"ldap\":true},"
        "\"alice\":{\"id\":\"alice\",\"name\":\"local name\"},"
        "\"local\":{\"id\":\"local\"},"
        "\"gone\":{\"id\":\"gone\",\"ldap\":true}}}");
    testrun(domain);

    ov_value *ldap_users = parse_json(
        "{\"admin\":{\"id\":\"admin\",\"name\":\"from ldap\"},"
        "\"alice\":{\"id\":\"alice\",\"name\":\"ldap name\"},"
        "\"carol\":{\"id\":\"carol\"}}");
    testrun(ldap_users);

    testrun(ov_ldap_import_merge_users(domain, ldap_users, false));

    testrun(ov_value_pointer_get(domain, "/users/admin"));
    testrun(!ov_value_pointer_get(domain, "/users/admin/name"));
    testrun(0 == strcmp("local name",
                        ov_value_get_string(ov_value_pointer_get(
                            domain, "/users/alice/name"))));
    testrun(!ov_value_pointer_get(domain, "/users/alice/ldap"));
    testrun(ov_value_is_true(ov_value_pointer_get(domain, "/users/carol/ldap")));
    testrun(ov_value_pointer_get(domain, "/users/local"));
    testrun(!ov_value_pointer_get(domain, "/users/gone"));

    // what came from LDAP is a copy
    testrun(!ov_value_pointer_get(ldap_users, "/carol/ldap"));

    // the same again changes nothing
    testrun(ov_ldap_import_merge_users(domain, ldap_users, false));
    testrun(4 == ov_value_object_count(ov_value_object_get(domain, "users")));

    /* drop_unflagged: whatever LDAP does not know is dropped, admin is
     * not */

    testrun(ov_ldap_import_merge_users(domain, ldap_users, true));
    testrun(ov_value_pointer_get(domain, "/users/admin"));
    testrun(ov_value_pointer_get(domain, "/users/alice"));
    testrun(ov_value_pointer_get(domain, "/users/carol"));
    testrun(!ov_value_pointer_get(domain, "/users/local"));
    testrun(3 == ov_value_object_count(ov_value_object_get(domain, "users")));

    // an LDAP without users drops all but admin
    testrun(ov_ldap_import_merge_users(domain, empty, true));
    testrun(1 == ov_value_object_count(ov_value_object_get(domain, "users")));
    testrun(ov_value_pointer_get(domain, "/users/admin"));

    ldap_users = ov_value_free(ldap_users);
    domain = ov_value_free(domain);

    /* Roles: the members of a role which came from LDAP are the ones of
     * LDAP, a local role keeps its members and gets the ones of LDAP */

    domain = parse_json(
        "{\"roles\":{"
        "\"synced\":{\"id\":\"synced\",\"ldap\":true,"
        "\"users\":{\"old\":null,\"alice\":null}},"
        "\"cleared\":{\"id\":\"cleared\",\"ldap\":true,"
        "\"users\":{\"old\":null}},"
        "\"local\":{\"id\":\"local\",\"users\":{\"alice\":true}},"
        "\"nousers\":{\"id\":\"nousers\"},"
        "\"data\":{\"id\":\"data\",\"ldap\":true,\"users\":{\"x\":null}},"
        "\"admin\":{\"id\":\"admin\",\"ldap\":true,\"users\":{\"x\":null}},"
        "\"untouched\":{\"id\":\"untouched\",\"users\":{\"x\":null}}}}");
    testrun(domain);

    ov_value *ldap_roles = parse_json(
        "{\"synced\":{\"id\":\"synced\",\"users\":{\"alice\":null,"
        "\"bob\":null}},"
        "\"cleared\":{\"id\":\"cleared\"},"
        "\"local\":{\"id\":\"local\",\"users\":{\"alice\":null,\"bob\":null}},"
        "\"nousers\":{\"id\":\"nousers\",\"users\":{\"bob\":null}},"
        "\"new\":{\"id\":\"new\",\"users\":{\"bob\":null}}}");
    testrun(ldap_roles);

    testrun(ov_ldap_import_merge_roles(domain, ldap_roles, false));

    testrun(2 == ov_value_object_count(
                     ov_value_pointer_get(domain, "/roles/synced/users")));
    testrun(ov_value_pointer_get(domain, "/roles/synced/users/alice"));
    testrun(ov_value_pointer_get(domain, "/roles/synced/users/bob"));
    testrun(!ov_value_pointer_get(domain, "/roles/synced/users/old"));
    testrun(ov_value_is_true(
        ov_value_pointer_get(domain, "/roles/synced/ldap")));

    // no members in LDAP: none in the role
    testrun(ov_value_is_object(
        ov_value_pointer_get(domain, "/roles/cleared/users")));
    testrun(0 == ov_value_object_count(
                     ov_value_pointer_get(domain, "/roles/cleared/users")));

    // the member of the local role is kept with its value
    testrun(ov_value_is_true(
        ov_value_pointer_get(domain, "/roles/local/users/alice")));
    testrun(ov_value_pointer_get(domain, "/roles/local/users/bob"));
    testrun(!ov_value_pointer_get(domain, "/roles/local/ldap"));

    testrun(ov_value_pointer_get(domain, "/roles/nousers/users/bob"));

    testrun(ov_value_is_true(ov_value_pointer_get(domain, "/roles/new/ldap")));
    testrun(ov_value_pointer_get(domain, "/roles/new/users/bob"));
    testrun(!ov_value_pointer_get(ldap_roles, "/new/ldap"));

    // data and admin are kept, flagged or not, known to LDAP or not
    testrun(ov_value_pointer_get(domain, "/roles/data/users/x"));
    testrun(ov_value_pointer_get(domain, "/roles/admin/users/x"));
    testrun(ov_value_pointer_get(domain, "/roles/untouched/users/x"));

    /* drop_unflagged: the local role LDAP does not know is dropped, data
     * and admin are not */

    testrun(ov_ldap_import_merge_roles(domain, ldap_roles, true));
    testrun(!ov_value_pointer_get(domain, "/roles/untouched"));
    testrun(ov_value_pointer_get(domain, "/roles/data"));
    testrun(ov_value_pointer_get(domain, "/roles/admin"));
    testrun(ov_value_pointer_get(domain, "/roles/local"));
    testrun(ov_value_pointer_get(domain, "/roles/new"));
    testrun(7 == ov_value_object_count(ov_value_object_get(domain, "roles")));

    testrun(ov_ldap_import_merge_roles(domain, empty, true));
    testrun(2 == ov_value_object_count(ov_value_object_get(domain, "roles")));

    ldap_roles = ov_value_free(ldap_roles);
    domain = ov_value_free(domain);

    /* A local role: the members LDAP gave it go when LDAP has them no
     * more, its local members stay */

    domain = parse_json("{\"roles\":{\"ops\":{\"id\":\"ops\","
                        "\"users\":{\"carol\":true,\"alice\":null}}}}");
    testrun(domain);

    // sync 1: alice and bob (alice was a member before)
    ldap_roles = parse_json("{\"ops\":{\"id\":\"ops\",\"users\":{"
                            "\"alice\":null,\"bob\":null}}}");
    testrun(ov_ldap_import_merge_roles(domain, ldap_roles, false));
    testrun(3 == ov_value_object_count(
                     ov_value_pointer_get(domain, "/roles/ops/users")));
    testrun(ov_value_pointer_get(domain, "/roles/ops/ldap_users/bob"));
    testrun(!ov_value_pointer_get(domain, "/roles/ops/ldap_users/alice"));
    testrun(!ov_value_pointer_get(domain, "/roles/ops/ldap_users/carol"));
    testrun(!ov_value_pointer_get(domain, "/roles/ops/ldap"));
    ldap_roles = ov_value_free(ldap_roles);

    // sync 2: alice only - bob is gone, carol and alice stay
    ldap_roles =
        parse_json("{\"ops\":{\"id\":\"ops\",\"users\":{\"alice\":null}}}");
    testrun(ov_ldap_import_merge_roles(domain, ldap_roles, false));
    testrun(!ov_value_pointer_get(domain, "/roles/ops/users/bob"));
    testrun(ov_value_is_true(
        ov_value_pointer_get(domain, "/roles/ops/users/carol")));
    testrun(ov_value_pointer_get(domain, "/roles/ops/users/alice"));
    testrun(!ov_value_pointer_get(domain, "/roles/ops/ldap_users"));
    ldap_roles = ov_value_free(ldap_roles);

    // sync 3: bob again, then the group is gone from LDAP: bob goes
    ldap_roles =
        parse_json("{\"ops\":{\"id\":\"ops\",\"users\":{\"bob\":null}}}");
    testrun(ov_ldap_import_merge_roles(domain, ldap_roles, false));
    testrun(ov_value_pointer_get(domain, "/roles/ops/users/bob"));
    testrun(ov_value_pointer_get(domain, "/roles/ops/ldap_users/bob"));
    // alice is not in LDAP's role but was local: stays
    testrun(ov_value_pointer_get(domain, "/roles/ops/users/alice"));
    ldap_roles = ov_value_free(ldap_roles);

    testrun(ov_ldap_import_merge_roles(domain, empty, false));
    testrun(ov_value_pointer_get(domain, "/roles/ops"));
    testrun(!ov_value_pointer_get(domain, "/roles/ops/users/bob"));
    testrun(!ov_value_pointer_get(domain, "/roles/ops/ldap_users"));
    testrun(ov_value_pointer_get(domain, "/roles/ops/users/carol"));
    testrun(ov_value_pointer_get(domain, "/roles/ops/users/alice"));
    testrun(2 == ov_value_object_count(
                     ov_value_pointer_get(domain, "/roles/ops/users")));

    domain = ov_value_free(domain);
    empty = ov_value_free(empty);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char *secret_of(const char *bytes, size_t length) {

    FILE *f = tmpfile();
    if (!f)
        return NULL;

    if (length)
        fwrite(bytes, 1, length, f);
    rewind(f);

    char *secret = ov_ldap_import_read_secret(f);
    fclose(f);
    return secret;
}

/*----------------------------------------------------------------------------*/

/* Root imports: the file still belongs to whoever reads it */
static int test_file_keeps_owner(void) {

    char dir[] = "/tmp/ov_ldap_owner_XXXXXX";
    char path[PATH_MAX] = {0};
    struct stat st = {0};

    testrun(mkdtemp(dir));
    snprintf(path, sizeof(path), "%s/config.json", dir);

    ov_value *users = ov_value_object();
    testrun(users_add_entry(users, "alice", "Alice"));

    const bool root = (0 == geteuid());

    // a new one: the owner of the directory
    if (root)
        testrun(0 == chown(dir, 4711, 4712));

    testrun(ov_ldap_import_write_domain_file(path, "dom", users, NULL));
    testrun(0 == stat(path, &st));
    testrun((root ? 4711 : geteuid()) == st.st_uid);

    // replaced: the one of the former file
    if (root)
        testrun(0 == chown(path, 4713, 4714));

    testrun(ov_ldap_import_write_domain_file(path, "dom", users, NULL));
    testrun(0 == stat(path, &st));
    testrun((root ? 4713 : geteuid()) == st.st_uid);
    testrun((S_IRUSR | S_IWUSR) == (st.st_mode & 0777));

    if (root)
        testrun(4714 == st.st_gid);

    users = ov_value_free(users);
    testrun(0 == unlink(path));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_secret_and_file_details(void) {

    testrun(NULL == ov_ldap_import_read_secret(NULL));
    ov_ldap_import_free_secret(NULL);

    // nothing, or an empty line, is no secret
    testrun(NULL == secret_of("", 0));
    testrun(NULL == secret_of("\n", 1));
    testrun(NULL == secret_of("\r\n", 2));

    // a zero within the line: what follows it would be lost
    testrun(NULL == secret_of("ab\0cd\n", 6));

    // without line end, and the first line only
    char *pw = secret_of("secret", 6);
    testrun(pw && (0 == strcmp("secret", pw)));
    ov_ldap_import_free_secret(pw);

    pw = secret_of("first\nsecond\n", 13);
    testrun(pw && (0 == strcmp("first", pw)));
    ov_ldap_import_free_secret(pw);

    // blanks are part of the secret
    pw = secret_of(" a b \n", 6);
    testrun(pw && (0 == strcmp(" a b ", pw)));
    ov_ldap_import_free_secret(pw);

    // overlong secret (> IMPL_SECRET_MAX_BYTES) rejected
    char overlong[IMPL_SECRET_MAX_BYTES + 16];
    memset(overlong, 'x', sizeof(overlong) - 1);
    overlong[sizeof(overlong) - 1] = '\n';
    testrun(NULL == secret_of(overlong, sizeof(overlong)));

    /* the domain file */

    char path[] = "/tmp/ov_ldap_import_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(fd >= 0);

    ov_value *users = parse_json("{\"u1\":{\"id\":\"u1\"}}");
    ov_value *roles =
        parse_json("{\"r1\":{\"id\":\"r1\",\"users\":{\"u1\":null}}}");
    testrun(users && roles);

    testrun(!ov_ldap_import_write_domain_file(NULL, "dom", users, roles));
    testrun(!ov_ldap_import_write_domain_file("", "dom", users, roles));
    testrun(!ov_ldap_import_write_domain_file(path, NULL, users, roles));
    testrun(!ov_ldap_import_write_domain_file(path, "", users, roles));
    testrun(!ov_ldap_import_write_domain_file(path, "dom", NULL, NULL));

    /* a file which is there, but no JSON, is not overwritten */

    const char *garbage = "{ this is no json";
    testrun((ssize_t)strlen(garbage) == write(fd, garbage, strlen(garbage)));
    close(fd);

    testrun(!ov_ldap_import_write_domain_file(path, "dom", users, roles));

    char content[64] = {0};
    FILE *f = fopen(path, "r");
    testrun(f);
    testrun(strlen(garbage) == fread(content, 1, sizeof(content) - 1, f));
    fclose(f);
    testrun(0 == strcmp(garbage, content));

    /* a file without id belongs to no domain */

    f = fopen(path, "w");
    testrun(f);
    fputs("{\"users\":{\"keep\":{\"id\":\"keep\"}}}", f);
    fclose(f);

    testrun(!ov_ldap_import_write_domain_file(path, "dom", users, roles));

    /* The file of the domain: what LDAP does not know is dropped, admin
     * and what else is in the file is kept */

    f = fopen(path, "w");
    testrun(f);
    fputs("{\"id\":\"dom\",\"other\":42,"
          "\"users\":{\"admin\":{\"id\":\"admin\"},"
          "\"keep\":{\"id\":\"keep\"}},"
          "\"roles\":{\"data\":{\"id\":\"data\"},\"old\":{\"id\":\"old\"}}}",
          f);
    fclose(f);

    // users only: the roles are not touched
    testrun(ov_ldap_import_write_domain_file(path, "dom", users, NULL));

    ov_value *loaded =
        ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(loaded);
    testrun(42 == ov_value_get_number(ov_value_object_get(loaded, "other")));
    testrun(ov_value_pointer_get(loaded, "/users/admin"));
    testrun(ov_value_pointer_get(loaded, "/users/u1"));
    testrun(ov_value_is_true(ov_value_pointer_get(loaded, "/users/u1/ldap")));
    testrun(!ov_value_pointer_get(loaded, "/users/keep"));
    testrun(ov_value_pointer_get(loaded, "/roles/old"));
    testrun(!ov_value_pointer_get(loaded, "/roles/r1"));
    loaded = ov_value_free(loaded);

    // roles only
    testrun(ov_ldap_import_write_domain_file(path, "dom", NULL, roles));

    loaded = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(loaded);
    testrun(ov_value_pointer_get(loaded, "/users/u1"));
    testrun(ov_value_pointer_get(loaded, "/roles/data"));
    testrun(ov_value_pointer_get(loaded, "/roles/r1/users/u1"));
    testrun(!ov_value_pointer_get(loaded, "/roles/old"));
    testrun(0 == strcmp("dom", ov_value_get_string(
                                   ov_value_object_get(loaded, "id"))));
    loaded = ov_value_free(loaded);

    unlink(path);

    // a path which cannot be written
    testrun(!ov_ldap_import_write_domain_file(
        "/nonexistent_ov_ldap_dir/domain.json", "dom", users, roles));

    users = ov_value_free(users);
    roles = ov_value_free(roles);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      A fake LDAP server
 *
 *      Answers a bind with some result code and a search with the entries
 *      which were set for it: the ones for the users, if the search asks
 *      for posixAccount, the ones for the roles otherwise.
 *
 *      ------------------------------------------------------------------------
 */

#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>

struct fake_attr {

    const char *name;
    size_t count;
    const char *values[6];
    // 0: the length of the string
    size_t lengths[6];
};

struct fake_entry {

    const char *dn;
    // up to the first one without name
    struct fake_attr attrs[4];
};

struct fake_search {

    const struct fake_entry *entries;
    size_t count;
    int result;
    // no answer at all
    bool silent;
};

struct fake_ldap {

    pthread_t thread;
    pthread_mutex_t lock;

    int listener;
    int port;
    bool stop;

    int bind_result;
    struct fake_search users;
    struct fake_search roles;

    int connections;
    int binds;
    int searches;
    int unbinds;

    uint8_t bind_request[2048];
    size_t bind_request_length;
    uint8_t search_request[4096];
    size_t search_request_length;
};

struct fake_buffer {

    uint8_t data[4096];
    size_t length;
};

/*----------------------------------------------------------------------------*/

/* append tag, length and content */
static void fake_tlv(struct fake_buffer *out, uint8_t tag, const void *content,
                     size_t length) {

    if (out->length + length + 4 > sizeof(out->data))
        return;

    out->data[out->length++] = tag;

    if (length < 0x80) {
        out->data[out->length++] = (uint8_t)length;
    } else {
        out->data[out->length++] = 0x82;
        out->data[out->length++] = (uint8_t)(length >> 8);
        out->data[out->length++] = (uint8_t)(length & 0xff);
    }

    if (length)
        memcpy(out->data + out->length, content, length);
    out->length += length;
}

/*----------------------------------------------------------------------------*/

static void fake_send_message(int conn, uint8_t id, uint8_t tag,
                              const struct fake_buffer *content) {

    struct fake_buffer body = {0};
    struct fake_buffer message = {0};

    fake_tlv(&body, 0x02, &id, 1);
    fake_tlv(&body, tag, content->data, content->length);
    fake_tlv(&message, 0x30, body.data, body.length);

    send(conn, message.data, message.length, MSG_NOSIGNAL);
}

/*----------------------------------------------------------------------------*/

static void fake_send_result(int conn, uint8_t id, uint8_t tag, int result) {

    struct fake_buffer content = {0};
    uint8_t code = (uint8_t)result;

    fake_tlv(&content, 0x0a, &code, 1);
    fake_tlv(&content, 0x04, NULL, 0);
    fake_tlv(&content, 0x04, NULL, 0);

    fake_send_message(conn, id, tag, &content);
}

/*----------------------------------------------------------------------------*/

static void fake_send_entry(int conn, uint8_t id,
                            const struct fake_entry *entry) {

    struct fake_buffer content = {0};
    struct fake_buffer attributes = {0};

    for (size_t i = 0; (i < 4) && entry->attrs[i].name; i++) {

        const struct fake_attr *attr = &entry->attrs[i];

        struct fake_buffer values = {0};
        struct fake_buffer attribute = {0};

        for (size_t k = 0; k < attr->count; k++) {

            size_t length = attr->lengths[k];
            if (0 == length)
                length = strlen(attr->values[k]);

            fake_tlv(&values, 0x04, attr->values[k], length);
        }

        fake_tlv(&attribute, 0x04, attr->name, strlen(attr->name));
        fake_tlv(&attribute, 0x31, values.data, values.length);
        fake_tlv(&attributes, 0x30, attribute.data, attribute.length);
    }

    fake_tlv(&content, 0x04, entry->dn, strlen(entry->dn));
    fake_tlv(&content, 0x30, attributes.data, attributes.length);

    fake_send_message(conn, id, 0x64, &content);
}

/*----------------------------------------------------------------------------*/

static bool fake_stopped(struct fake_ldap *server) {

    pthread_mutex_lock(&server->lock);
    bool stop = server->stop;
    pthread_mutex_unlock(&server->lock);
    return stop;
}

/*----------------------------------------------------------------------------*/

/* exactly length bytes, false if the client is gone or the server stops */
static bool fake_read(struct fake_ldap *server, int conn, uint8_t *buffer,
                      size_t length) {

    size_t done = 0;

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (done < length) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {

        if (fake_stopped(server))
            return false;

        struct pollfd fds = {.fd = conn, .events = POLLIN};
        if (1 != poll(&fds, 1, 20))
            continue;

        ssize_t bytes = recv(conn, buffer + done, length - done, 0);
        if (bytes <= 0)
            return false;

        done += (size_t)bytes;
    }

    return (done == length);
}

/*----------------------------------------------------------------------------*/

static bool fake_contains(const uint8_t *data, size_t size,
                          const char *string) {

    size_t length = strlen(string);

    for (size_t i = 0; i + length <= size; i++) {

        if (0 == memcmp(data + i, string, length))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static void fake_serve(struct fake_ldap *server, int conn) {

    while (true) {

        uint8_t msg[4096] = {0};

        // SEQUENCE and its length
        if (!fake_read(server, conn, msg, 2) || (0x30 != msg[0]))
            return;

        size_t header = 2;
        size_t length = msg[1];

        if (msg[1] & 0x80) {

            size_t octets = msg[1] & 0x7f;
            if ((octets > 2) || !fake_read(server, conn, msg + 2, octets))
                return;

            length = 0;
            for (size_t i = 0; i < octets; i++)
                length = (length << 8) | msg[2 + i];

            header += octets;
        }

        if ((header + length > sizeof(msg)) || (length < 4) ||
            !fake_read(server, conn, msg + header, length))
            return;

        // INTEGER message id (of one byte), then the operation
        if ((0x02 != msg[header]) || (1 != msg[header + 1]))
            return;

        uint8_t id = msg[header + 2];
        uint8_t op = msg[header + 3];
        size_t size = header + length;

        pthread_mutex_lock(&server->lock);

        int bind_result = server->bind_result;
        struct fake_search search = {0};

        switch (op) {

            case 0x60:
                server->binds++;
                memcpy(server->bind_request, msg, size);
                server->bind_request_length = size;
                break;

            case 0x63:
                server->searches++;
                memcpy(server->search_request, msg, size);
                server->search_request_length = size;
                search = fake_contains(msg, size, "posixAccount")
                             ? server->users
                             : server->roles;
                break;

            case 0x42:
                server->unbinds++;
                break;

            default:
                break;
        }

        pthread_mutex_unlock(&server->lock);

        switch (op) {

            case 0x60:
                fake_send_result(conn, id, 0x61, bind_result);
                break;

            case 0x63:

                if (search.silent)
                    break;

                for (size_t i = 0; i < search.count; i++)
                    fake_send_entry(conn, id, &search.entries[i]);

                fake_send_result(conn, id, 0x65, search.result);
                break;

            case 0x42:
                return;

            default:
                break;
        }
    }
}

/*----------------------------------------------------------------------------*/

static void *fake_run(void *arg) {

    struct fake_ldap *server = arg;

    while (!fake_stopped(server)) {

        struct pollfd fds = {.fd = server->listener, .events = POLLIN};
        if (1 != poll(&fds, 1, 20))
            continue;

        int conn = accept(server->listener, NULL, NULL);
        if (-1 == conn)
            continue;

        pthread_mutex_lock(&server->lock);
        server->connections++;
        pthread_mutex_unlock(&server->lock);

        fake_serve(server, conn);
        close(conn);
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool fake_start(struct fake_ldap *server) {

    *server = (struct fake_ldap){.listener = -1};

    server->listener = socket(AF_INET, SOCK_STREAM, 0);
    if (-1 == server->listener)
        return false;

    struct sockaddr_in sa = {.sin_family = AF_INET,
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof(sa);

    if ((0 != bind(server->listener, (struct sockaddr *)&sa, sizeof(sa))) ||
        (0 != listen(server->listener, 16)) ||
        (0 != getsockname(server->listener, (struct sockaddr *)&sa, &len)))
        return false;

    server->port = ntohs(sa.sin_port);

    pthread_mutex_init(&server->lock, NULL);
    return (0 == pthread_create(&server->thread, NULL, fake_run, server));
}

/*----------------------------------------------------------------------------*/

static void fake_stop(struct fake_ldap *server) {

    pthread_mutex_lock(&server->lock);
    server->stop = true;
    pthread_mutex_unlock(&server->lock);

    pthread_join(server->thread, NULL);
    pthread_mutex_destroy(&server->lock);
    close(server->listener);
}

/*----------------------------------------------------------------------------*/

static void fake_set(struct fake_ldap *server, int bind_result,
                     struct fake_search users, struct fake_search roles) {

    pthread_mutex_lock(&server->lock);
    server->bind_result = bind_result;
    server->users = users;
    server->roles = roles;
    server->bind_request_length = 0;
    server->search_request_length = 0;
    memset(server->bind_request, 0, sizeof(server->bind_request));
    memset(server->search_request, 0, sizeof(server->search_request));
    pthread_mutex_unlock(&server->lock);
}

/*----------------------------------------------------------------------------*/

static int fake_count(struct fake_ldap *server, int *counter) {

    pthread_mutex_lock(&server->lock);
    int count = *counter;
    pthread_mutex_unlock(&server->lock);
    return count;
}

/*----------------------------------------------------------------------------*/

/* the unbind of the client is sent when the call returned, the server may
 * not have read it yet */
static bool fake_wait_unbinds(struct fake_ldap *server, int expected) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {

        if (expected == fake_count(server, &server->unbinds))
            return true;

        usleep(1000);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool fake_bind_contains(struct fake_ldap *server, const char *string) {

    pthread_mutex_lock(&server->lock);
    bool found = fake_contains(server->bind_request,
                               server->bind_request_length, string);
    pthread_mutex_unlock(&server->lock);
    return found;
}

/*----------------------------------------------------------------------------*/

static bool fake_search_contains(struct fake_ldap *server, const char *string) {

    pthread_mutex_lock(&server->lock);
    bool found = fake_contains(server->search_request,
                               server->search_request_length, string);
    pthread_mutex_unlock(&server->lock);
    return found;
}

/*----------------------------------------------------------------------------*/

static ov_ldap_config fake_config(const struct fake_ldap *server) {

    ov_ldap_config config = {.tls.mode = OV_LDAP_TLS_NONE,
                             .timeout.network_timeout_usec = 500 * 1000};

    snprintf(config.host, sizeof(config.host), "127.0.0.1:%i", server->port);
    snprintf(config.user, sizeof(config.user), "cn=importer,dc=test");
    snprintf(config.pass, sizeof(config.pass), "import-secret");
    snprintf(config.user_dn_tree, sizeof(config.user_dn_tree),
             "ou=people,dc=test");
    snprintf(config.role_dn_tree, sizeof(config.role_dn_tree),
             "ou=roles,dc=test");

    return config;
}

/*----------------------------------------------------------------------------*/

static const char *string_at(const ov_value *value, const char *pointer) {

    const char *string = ov_value_get_string(ov_value_pointer_get(value, pointer));
    return string ? string : "";
}

/*----------------------------------------------------------------------------*/

static const struct fake_entry fake_users[] = {

    {.dn = "uid=alice,ou=people,dc=test",
     .attrs = {{.name = "cn", .count = 2, .values = {"Alice A.", "Ally"}},
               {.name = "uid", .count = 1, .values = {"alice"}}}},

    // without cn
    {.dn = "uid=bob,ou=people,dc=test",
     .attrs = {{.name = "uid", .count = 1, .values = {"bob"}}}},

    // reserved
    {.dn = "uid=admin,ou=people,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"Administrator"}},
               {.name = "uid", .count = 1, .values = {"admin"}}}},

    // without uid
    {.dn = "cn=nobody,ou=people,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"Nobody"}}}},

    // an uid without value, and one with a zero in it
    {.dn = "uid=empty,ou=people,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"Empty"}},
               {.name = "uid", .count = 0}}},

    {.dn = "uid=zero,ou=people,dc=test",
     .attrs = {{.name = "uid", .count = 1, .values = "ze\0ro", .lengths = {5}}}},

    {.dn = "uid=longername,ou=people,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"Long"}},
               {.name = "uid", .count = 1, .values = {"longername"}}}},

    // a cn with a zero in it is no name
    {.dn = "uid=carol,ou=people,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = "Ca\0rol", .lengths = {6}},
               {.name = "uid", .count = 1, .values = {"carol"}}}},
};

static const struct fake_entry fake_unusable_users[] = {

    {.dn = "uid=admin,ou=people,dc=test",
     .attrs = {{.name = "uid", .count = 1, .values = {"admin"}}}},

    {.dn = "cn=nobody,ou=people,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"Nobody"}}}},
};

static const struct fake_entry fake_roles[] = {

    {.dn = "cn=ops,ou=roles,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"ops"}},
               {.name = "member",
                .count = 6,
                .values = {"uid=alice,ou=people,dc=test",
                           "uid=bob,ou=people,dc=test",
                           // the cn of a DN is no uid, even if a user
                           // has that uid
                           "cn=carol,ou=people,dc=test",
                           "ou=people,dc=test",
                           "not a dn",
                           "uid=longername,ou=people,dc=test"}}}},

    // without member
    {.dn = "cn=empty,ou=roles,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"empty"}}}},

    // reserved
    {.dn = "cn=admin,ou=roles,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"admin"}},
               {.name = "member",
                .count = 1,
                .values = {"uid=alice,ou=people,dc=test"}}}},

    {.dn = "cn=data,ou=roles,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"data"}},
               {.name = "member",
                .count = 1,
                .values = {"uid=alice,ou=people,dc=test"}}}},

    // without cn
    {.dn = "ou=roles,dc=test",
     .attrs = {{.name = "member",
                .count = 1,
                .values = {"uid=alice,ou=people,dc=test"}}}},

    {.dn = "cn=verylongrole,ou=roles,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"verylongrole"}},
               {.name = "member",
                .count = 1,
                .values = {"uid=bob,ou=people,dc=test"}}}},
};

static const struct fake_entry fake_unusable_roles[] = {

    {.dn = "cn=admin,ou=roles,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"admin"}}}},

    {.dn = "cn=data,ou=roles,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"data"}}}},

    {.dn = "ou=roles,dc=test",
     .attrs = {{.name = "member",
                .count = 1,
                .values = {"uid=alice,ou=people,dc=test"}}}},
};

#define FAKE_SEARCH(array)                                                     \
    ((struct fake_search){.entries = array,                                    \
                          .count = sizeof(array) / sizeof(array[0])})

/*----------------------------------------------------------------------------*/

static int test_bind_with_server(void) {

    struct fake_ldap server = {0};
    testrun(fake_start(&server));

    struct fake_search none = {0};
    fake_set(&server, 0, none, none);

    ov_ldap_config config = fake_config(&server);

    /* nothing is sent without user and password, or with strings which
     * are not terminated */

    ov_ldap_config broken = config;
    broken.pass[0] = 0;
    testrun(NULL == ov_ldap_import_bind(&broken));

    broken = config;
    broken.user[0] = 0;
    testrun(NULL == ov_ldap_import_bind(&broken));

    broken = config;
    memset(broken.user, 'u', sizeof(broken.user));
    testrun(NULL == ov_ldap_import_bind(&broken));

    broken = config;
    memset(broken.pass, 'p', sizeof(broken.pass));
    testrun(NULL == ov_ldap_import_bind(&broken));

    testrun(0 == fake_count(&server, &server.connections));

    /* bound: the DN and the password of the config were sent */

    void *handle = ov_ldap_import_bind(&config);
    testrun(handle);
    testrun(1 == fake_count(&server, &server.binds));
    testrun(fake_bind_contains(&server, "cn=importer,dc=test"));
    testrun(fake_bind_contains(&server, "import-secret"));

    ov_ldap_import_unbind(handle);
    testrun(fake_wait_unbinds(&server, 1));

    /* refused by the server: no handle, and the connection is closed */

    fake_set(&server, 49, none, none);
    testrun(NULL == ov_ldap_import_bind(&config));
    testrun(2 == fake_count(&server, &server.binds));
    testrun(fake_wait_unbinds(&server, 2));

    fake_set(&server, 53, none, none);
    testrun(NULL == ov_ldap_import_bind(&config));
    testrun(fake_wait_unbinds(&server, 3));

    /* no host */

    broken = config;
    snprintf(broken.host, sizeof(broken.host), "no host/");
    testrun(NULL == ov_ldap_import_bind(&broken));
    testrun(3 == fake_count(&server, &server.binds));

    fake_stop(&server);

    // no server
    testrun(NULL == ov_ldap_import_bind(&config));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct search_collect {

    int entries;
    int fail_at;
    char *first_cn;
    bool first_has_mail;
};

static bool collect_entry_cb(LDAP *ld, LDAPMessage *entry, void *data) {

    struct search_collect *c = data;
    if (!entry)
        return false;

    c->entries++;

    if (!c->first_cn) {
        c->first_cn = entry_first_value(ld, entry, "cn");
        char *mail = entry_first_value(ld, entry, "mail");
        c->first_has_mail = (NULL != mail);
        free(mail);
    }

    return (0 == c->fail_at) || (c->entries < c->fail_at);
}

/*----------------------------------------------------------------------------*/

static int test_fetch_users_with_server(void) {

    struct fake_ldap server = {0};
    testrun(fake_start(&server));

    struct fake_search none = {0};
    ov_ldap_config config = fake_config(&server);

    /* (1) the users of the tree */

    fake_set(&server, 0, FAKE_SEARCH(fake_users), none);

    ov_value *users = ov_ldap_import_fetch_users(&config, 0, NULL);
    testrun(users);

    testrun(1 == fake_count(&server, &server.binds));
    testrun(1 == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 1));

    // what was asked for
    testrun(fake_search_contains(&server, "ou=people,dc=test"));
    testrun(fake_search_contains(&server, "objectClass"));
    testrun(fake_search_contains(&server, "posixAccount"));
    testrun(fake_search_contains(&server, "uid"));
    testrun(!fake_search_contains(&server, "ou=roles,dc=test"));

    testrun(4 == ov_value_object_count(users));

    testrun(0 == strcmp("alice", string_at(users, "/alice/id")));
    testrun(0 == strcmp("Alice A.", string_at(users, "/alice/name")));
    testrun(0 == strcmp("bob", string_at(users, "/bob/id")));
    testrun(!ov_value_pointer_get(users, "/bob/name"));
    testrun(0 == strcmp("longername", string_at(users, "/longername/id")));
    testrun(0 == strcmp("carol", string_at(users, "/carol/id")));
    testrun(!ov_value_pointer_get(users, "/carol/name"));

    testrun(!ov_value_object_get(users, "admin"));
    testrun(!ov_value_object_get(users, "nobody"));
    testrun(!ov_value_object_get(users, "empty"));
    testrun(!ov_value_object_get(users, "zero"));
    testrun(!ov_value_object_get(users, "ze"));

    users = ov_value_free(users);

    /* (2) with a check of the ids, and a timeout of the search */

    users = ov_ldap_import_fetch_users(&config, 400 * 1000, only_short_ids);
    testrun(users);
    testrun(3 == ov_value_object_count(users));
    testrun(ov_value_object_get(users, "alice"));
    testrun(ov_value_object_get(users, "bob"));
    testrun(ov_value_object_get(users, "carol"));
    testrun(!ov_value_object_get(users, "longername"));
    users = ov_value_free(users);

    testrun(fake_wait_unbinds(&server, 2));

    /* (3) no entries, or none which is usable: no users at all */

    fake_set(&server, 0, none, none);
    testrun(NULL == ov_ldap_import_fetch_users(&config, 0, NULL));
    testrun(3 == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 3));

    fake_set(&server, 0, FAKE_SEARCH(fake_unusable_users), none);
    testrun(NULL == ov_ldap_import_fetch_users(&config, 0, NULL));
    testrun(4 == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 4));

    /* (4) a search which failed: the entries which came with it are not
     * used (32: no such object, 4: size limit exceeded) */

    struct fake_search failed = FAKE_SEARCH(fake_users);
    failed.result = 4;

    fake_set(&server, 0, failed, none);
    testrun(NULL == ov_ldap_import_fetch_users(&config, 0, NULL));
    testrun(5 == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 5));

    failed = none;
    failed.result = 32;

    fake_set(&server, 0, failed, none);
    testrun(NULL == ov_ldap_import_fetch_users(&config, 0, NULL));
    testrun(fake_wait_unbinds(&server, 6));

    /* (5) a search without answer ends with its timeout */

    struct fake_search silent = FAKE_SEARCH(fake_users);
    silent.silent = true;

    fake_set(&server, 0, silent, none);
    testrun(NULL == ov_ldap_import_fetch_users(&config, 100 * 1000, NULL));
    testrun(7 == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 7));

    /* (6) the bind is refused: nothing is searched */

    fake_set(&server, 49, FAKE_SEARCH(fake_users), none);
    testrun(NULL == ov_ldap_import_fetch_users(&config, 0, NULL));
    testrun(7 == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 8));

    /* (7) no tree of the users, or one which is not terminated: the
     * server is not asked */

    fake_set(&server, 0, FAKE_SEARCH(fake_users), none);
    int connections = fake_count(&server, &server.connections);

    ov_ldap_config broken = config;
    broken.user_dn_tree[0] = 0;
    testrun(NULL == ov_ldap_import_fetch_users(&broken, 0, NULL));

    memset(broken.user_dn_tree, 'x', sizeof(broken.user_dn_tree));
    testrun(NULL == ov_ldap_import_fetch_users(&broken, 0, NULL));

    testrun(connections == fake_count(&server, &server.connections));

    /* (8) the functions of the search without what they need */

    void *handle = ov_ldap_import_bind(&config);
    testrun(handle);

    int searches = fake_count(&server, &server.searches);
    char *attrs[] = {"cn", NULL};

    struct search_collect collect = {0};
    int count = -1;

    testrun(!ldap_search_each(NULL, "ou=people,dc=test", "(a=b)", attrs, 0,
                              collect_entry_cb, &collect, &count));
    testrun(0 == count);
    testrun(!ldap_search_each(handle, NULL, "(a=b)", attrs, 0, collect_entry_cb,
                              &collect, NULL));
    testrun(!ldap_search_each(handle, "", "(a=b)", attrs, 0, collect_entry_cb,
                              &collect, NULL));
    testrun(!ldap_search_each(handle, "ou=people,dc=test", NULL, attrs, 0,
                              collect_entry_cb, &collect, NULL));
    testrun(!ldap_search_each(handle, "ou=people,dc=test", "(a=b)", attrs, 0,
                              NULL, &collect, NULL));

    testrun(NULL == fetch_users_bound(NULL, "ou=people,dc=test", 0, NULL));
    testrun(NULL == fetch_users_bound(handle, NULL, 0, NULL));
    testrun(NULL == fetch_users_bound(handle, "", 0, NULL));

    testrun(NULL == fetch_roles_bound(NULL, "ou=roles,dc=test", "*", NULL, 0,
                                      NULL, NULL));
    testrun(NULL == fetch_roles_bound(handle, NULL, "*", NULL, 0, NULL, NULL));
    testrun(NULL == fetch_roles_bound(handle, "", "*", NULL, 0, NULL, NULL));

    // a filter which is none is not sent
    testrun(NULL == fetch_roles_bound(handle, "ou=roles,dc=test", "(unclosed",
                                      NULL, 0, NULL, NULL));

    testrun(searches == fake_count(&server, &server.searches));

    // a filter the library refuses
    testrun(!ldap_search_each(handle, "ou=people,dc=test", "(((", attrs, 0,
                              collect_entry_cb, &collect, NULL));
    testrun(searches == fake_count(&server, &server.searches));

    // and the handle is still usable, the entries come one by one
    testrun(ldap_search_each(handle, "ou=people,dc=test",
                             "(objectClass=posixAccount)", attrs, 300 * 1000,
                             collect_entry_cb, &collect, &count));
    testrun(8 == count);
    testrun(8 == collect.entries);
    testrun(0 == strcmp(collect.first_cn, "Alice A."));
    testrun(!collect.first_has_mail);
    free(collect.first_cn);
    collect.first_cn = NULL;

    // a callback which fails abandons the search
    collect = (struct search_collect){.fail_at = 3};
    testrun(!ldap_search_each(handle, "ou=people,dc=test",
                              "(objectClass=posixAccount)", attrs, 300 * 1000,
                              collect_entry_cb, &collect, &count));
    testrun(3 == count);
    testrun(3 == collect.entries);
    free(collect.first_cn);

    ov_ldap_import_unbind(handle);

    fake_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_fetch_roles_with_server(void) {

    struct fake_ldap server = {0};
    testrun(fake_start(&server));

    struct fake_search none = {0};
    ov_ldap_config config = fake_config(&server);

    /* (1) the roles of the tree, without filter: each entry */

    fake_set(&server, 0, none, FAKE_SEARCH(fake_roles));

    ov_value *roles = ov_ldap_import_fetch_roles(&config, 0, NULL);
    testrun(roles);

    testrun(1 == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 1));

    testrun(fake_search_contains(&server, "ou=roles,dc=test"));
    testrun(fake_search_contains(&server, "objectClass"));
    testrun(fake_search_contains(&server, "member"));
    testrun(!fake_search_contains(&server, "posixAccount"));

    testrun(3 == ov_value_object_count(roles));

    testrun(0 == strcmp("ops", string_at(roles, "/ops/id")));
    testrun(3 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/ops/users")));
    testrun(ov_value_is_null(ov_value_pointer_get(roles, "/ops/users/alice")));
    testrun(ov_value_is_null(ov_value_pointer_get(roles, "/ops/users/bob")));
    testrun(ov_value_is_null(
        ov_value_pointer_get(roles, "/ops/users/longername")));

    testrun(0 == strcmp("empty", string_at(roles, "/empty/id")));
    testrun(ov_value_is_object(ov_value_pointer_get(roles, "/empty/users")));
    testrun(0 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/empty/users")));

    testrun(1 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/verylongrole/users")));

    testrun(!ov_value_object_get(roles, "admin"));
    testrun(!ov_value_object_get(roles, "data"));

    roles = ov_value_free(roles);

    /* (2) with a check of the ids: of the roles and of their members */

    roles = ov_ldap_import_fetch_roles(&config, 400 * 1000, only_short_ids);
    testrun(roles);
    testrun(2 == ov_value_object_count(roles));
    testrun(ov_value_object_get(roles, "ops"));
    testrun(ov_value_object_get(roles, "empty"));
    testrun(!ov_value_object_get(roles, "verylongrole"));
    testrun(2 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/ops/users")));
    testrun(!ov_value_pointer_get(roles, "/ops/users/longername"));
    roles = ov_value_free(roles);

    testrun(fake_wait_unbinds(&server, 2));

    /* (3) the filter of the config: a class, or a filter */

    snprintf(config.filter, sizeof(config.filter), "VoCSRoleExtension");
    roles = ov_ldap_import_fetch_roles(&config, 0, NULL);
    testrun(roles);
    roles = ov_value_free(roles);
    testrun(fake_search_contains(&server, "objectClass"));
    testrun(fake_search_contains(&server, "VoCSRoleExtension"));
    testrun(fake_wait_unbinds(&server, 3));

    snprintf(config.filter, sizeof(config.filter),
             "(&(objectClass=groupOfNames)(ou=vocs))");
    roles = ov_ldap_import_fetch_roles(&config, 0, NULL);
    testrun(roles);
    roles = ov_value_free(roles);
    testrun(fake_search_contains(&server, "groupOfNames"));
    testrun(fake_search_contains(&server, "vocs"));
    testrun(fake_wait_unbinds(&server, 4));

    /* A class which tries to be a filter is the value of one assertion:
     * it is sent as it is, and not as the filter (uid=*) */

    snprintf(config.filter, sizeof(config.filter), "x)(uid=*");
    roles = ov_ldap_import_fetch_roles(&config, 0, NULL);
    testrun(roles);
    roles = ov_value_free(roles);
    testrun(fake_search_contains(&server, "x)(uid=*"));
    testrun(fake_wait_unbinds(&server, 5));

    /* a filter which is none: bound, but nothing is searched */

    int searches = fake_count(&server, &server.searches);

    snprintf(config.filter, sizeof(config.filter), "(objectClass=a)(uid=*)");
    testrun(NULL == ov_ldap_import_fetch_roles(&config, 0, NULL));
    testrun(searches == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 6));

    memset(config.filter, 0, sizeof(config.filter));

    /* (4) no roles, none which is usable, a search which failed or is
     * not answered, a bind which is refused */

    fake_set(&server, 0, FAKE_SEARCH(fake_users), none);
    testrun(NULL == ov_ldap_import_fetch_roles(&config, 0, NULL));
    testrun(fake_wait_unbinds(&server, 7));

    fake_set(&server, 0, none, FAKE_SEARCH(fake_unusable_roles));
    testrun(NULL == ov_ldap_import_fetch_roles(&config, 0, NULL));
    testrun(fake_wait_unbinds(&server, 8));

    struct fake_search failed = FAKE_SEARCH(fake_roles);
    failed.result = 50;

    fake_set(&server, 0, none, failed);
    testrun(NULL == ov_ldap_import_fetch_roles(&config, 0, NULL));
    testrun(fake_wait_unbinds(&server, 9));

    struct fake_search silent = FAKE_SEARCH(fake_roles);
    silent.silent = true;

    fake_set(&server, 0, none, silent);
    testrun(NULL == ov_ldap_import_fetch_roles(&config, 100 * 1000, NULL));
    testrun(fake_wait_unbinds(&server, 10));

    searches = fake_count(&server, &server.searches);

    fake_set(&server, 49, none, FAKE_SEARCH(fake_roles));
    testrun(NULL == ov_ldap_import_fetch_roles(&config, 0, NULL));
    testrun(searches == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 11));

    /* (5) no tree of the roles, strings which are not terminated: the
     * server is not asked */

    fake_set(&server, 0, none, FAKE_SEARCH(fake_roles));
    int connections = fake_count(&server, &server.connections);

    ov_ldap_config broken = config;
    broken.role_dn_tree[0] = 0;
    testrun(NULL == ov_ldap_import_fetch_roles(&broken, 0, NULL));

    memset(broken.role_dn_tree, 'x', sizeof(broken.role_dn_tree));
    testrun(NULL == ov_ldap_import_fetch_roles(&broken, 0, NULL));

    broken = config;
    memset(broken.filter, 'x', sizeof(broken.filter));
    testrun(NULL == ov_ldap_import_fetch_roles(&broken, 0, NULL));

    testrun(connections == fake_count(&server, &server.connections));

    fake_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_fetch_with_server(void) {

    struct fake_ldap server = {0};
    testrun(fake_start(&server));

    struct fake_search none = {0};
    ov_ldap_config config = fake_config(&server);

    ov_value *users = NULL;
    ov_value *roles = NULL;

    fake_set(&server, 0, FAKE_SEARCH(fake_users), FAKE_SEARCH(fake_roles));

    /* (1) users only: the roles are not asked for if not configured */

    testrun(ov_ldap_import_fetch(&config, 0, NULL, &users, &roles));
    testrun(users);
    testrun(NULL == roles);
    testrun(4 == ov_value_object_count(users));
    testrun(1 == fake_count(&server, &server.searches));
    testrun(1 == fake_count(&server, &server.connections));
    testrun(fake_wait_unbinds(&server, 1));
    users = ov_value_free(users);

    /* (2) users and roles with one connection and one bind */

    config.roles = true;

    testrun(ov_ldap_import_fetch(&config, 0, only_short_ids, &users, &roles));
    testrun(users);
    testrun(roles);
    testrun(3 == ov_value_object_count(users));
    testrun(2 == ov_value_object_count(roles));
    testrun(0 == strcmp("Alice A.", string_at(users, "/alice/name")));
    testrun(ov_value_pointer_get(roles, "/ops/users/alice"));
    testrun(3 == fake_count(&server, &server.searches));
    testrun(2 == fake_count(&server, &server.connections));
    testrun(2 == fake_count(&server, &server.binds));
    testrun(fake_wait_unbinds(&server, 2));
    users = ov_value_free(users);
    roles = ov_value_free(roles);

    // configured, but not wanted by the caller
    testrun(ov_ldap_import_fetch(&config, 0, NULL, &users, NULL));
    testrun(users);
    testrun(4 == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 3));
    users = ov_value_free(users);

    /* (3) all or nothing: no users without the roles, and what the
     * caller had in its pointers is not kept */

    fake_set(&server, 0, FAKE_SEARCH(fake_users), none);

    users = (ov_value *)&server;
    roles = (ov_value *)&server;

    testrun(!ov_ldap_import_fetch(&config, 0, NULL, &users, &roles));
    testrun(NULL == users);
    testrun(NULL == roles);
    testrun(6 == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 4));

    // no users: the roles are not asked for
    fake_set(&server, 0, none, FAKE_SEARCH(fake_roles));

    testrun(!ov_ldap_import_fetch(&config, 0, NULL, &users, &roles));
    testrun(NULL == users);
    testrun(NULL == roles);
    testrun(7 == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 5));

    // the bind is refused
    fake_set(&server, 49, FAKE_SEARCH(fake_users), FAKE_SEARCH(fake_roles));

    testrun(!ov_ldap_import_fetch(&config, 0, NULL, &users, &roles));
    testrun(NULL == users);
    testrun(NULL == roles);
    testrun(7 == fake_count(&server, &server.searches));
    testrun(fake_wait_unbinds(&server, 6));

    /* (4) what is refused without the server */

    fake_set(&server, 0, FAKE_SEARCH(fake_users), FAKE_SEARCH(fake_roles));
    int connections = fake_count(&server, &server.connections);

    testrun(!ov_ldap_import_fetch(&config, 0, NULL, NULL, &roles));

    ov_ldap_config broken = config;
    memset(broken.user_dn_tree, 'x', sizeof(broken.user_dn_tree));
    testrun(!ov_ldap_import_fetch(&broken, 0, NULL, &users, &roles));

    broken = config;
    memset(broken.role_dn_tree, 'x', sizeof(broken.role_dn_tree));
    testrun(!ov_ldap_import_fetch(&broken, 0, NULL, &users, &roles));

    broken = config;
    memset(broken.filter, 'x', sizeof(broken.filter));
    testrun(!ov_ldap_import_fetch(&broken, 0, NULL, &users, &roles));

    testrun(connections == fake_count(&server, &server.connections));

    /* (5) from the server into the file of the domain */

    char path[] = "/tmp/ov_ldap_import_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(fd >= 0);
    close(fd);
    unlink(path);

    testrun(ov_ldap_import_fetch(&config, 0, NULL, &users, &roles));
    testrun(ov_ldap_import_write_domain_file(path, "dom", users, roles));

    struct stat st = {0};
    testrun(0 == stat(path, &st));
    testrun((S_IRUSR | S_IWUSR) == (st.st_mode & 0777));

    ov_value *loaded =
        ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(loaded);
    testrun(0 == strcmp("dom", string_at(loaded, "/id")));
    testrun(0 == strcmp("Alice A.", string_at(loaded, "/users/alice/name")));
    testrun(ov_value_is_true(ov_value_pointer_get(loaded, "/users/bob/ldap")));
    testrun(ov_value_is_true(ov_value_pointer_get(loaded, "/roles/ops/ldap")));
    testrun(ov_value_pointer_get(loaded, "/roles/ops/users/bob"));
    testrun(!ov_value_pointer_get(loaded, "/roles/admin"));
    testrun(!ov_value_pointer_get(loaded, "/users/admin"));
    loaded = ov_value_free(loaded);

    unlink(path);
    users = ov_value_free(users);
    roles = ov_value_free(roles);

    /* (5) more entries than a search may return: refused, not cut off
     * (counted while read, the search abandoned). The server answers
     * with 8 entries: limit - 1, limit. */

    fake_set(&server, 0, FAKE_SEARCH(fake_users), FAKE_SEARCH(fake_roles));

    g_max_search_entries = 7;
    users = (ov_value *)1;
    testrun(!ov_ldap_import_fetch(&config, 0, NULL, &users, &roles));
    testrun(NULL == users);
    testrun(NULL == ov_ldap_import_fetch_users(&config, 0, NULL));

    g_max_search_entries = 8;
    users = ov_ldap_import_fetch_users(&config, 0, NULL);
    testrun(4 == ov_value_object_count(users));
    users = ov_value_free(users);

    g_max_search_entries = IMPL_MAX_SEARCH_ENTRIES;

    fake_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static const struct fake_entry fake_roles_foreign[] = {

    {.dn = "cn=ops,ou=roles,dc=test",
     .attrs = {{.name = "cn", .count = 1, .values = {"ops"}},
               {.name = "member",
                .count = 6,
                .values = {"uid=alice,ou=people,dc=test",
                           // the uid of a user of ours, in another tree
                           "uid=bob,ou=partners,dc=test",
                           "uid=carol,ou=people,dc=other",
                           // a tree with a longer name
                           "uid=dave,ou=xpeople,dc=test",
                           // below the tree: case, spaces and depth are fine
                           "UID=erin, OU=People, DC=Test",
                           "uid=frank,ou=staff,ou=people,dc=test"}}}},
};

static int test_role_members_below_user_tree(void) {

    /* dn_is_below */

    const char *base = "ou=people,dc=test";
    const char *dn = "uid=alice,ou=people,dc=test";

    testrun(dn_is_below(dn, strlen(dn), base));
    testrun(dn_is_below(dn, strlen(dn), "OU=People , DC=TEST"));
    testrun(!dn_is_below(dn, strlen(dn), "ou=other,dc=test"));
    testrun(!dn_is_below(dn, strlen(dn), "ou=people,dc=test,dc=org"));
    testrun(!dn_is_below(dn, strlen(dn), dn));
    testrun(!dn_is_below(base, strlen(base), base));
    testrun(!dn_is_below(dn, strlen(dn), NULL));
    testrun(!dn_is_below(dn, strlen(dn), ""));
    testrun(!dn_is_below(dn, strlen(dn), "no dn"));
    testrun(!dn_is_below(NULL, 3, base));
    testrun(!dn_is_below(dn, 0, base));
    testrun(!dn_is_below("not a dn", 8, base));
    testrun(!dn_is_below("uid=a\0b,ou=people,dc=test", 26, base));

    // an escaped comma is part of a value and no border of an RDN: the
    // second one ends with the text of the tree, but is not below it
    dn = "uid=x\\,y,ou=people,dc=test";
    testrun(dn_is_below(dn, strlen(dn), base));
    dn = "uid=x\\,ou=people,dc=test";
    testrun(!dn_is_below(dn, strlen(dn), base));

    /* The import: a member of another tree is no user of ours, whatever
     * its uid is */

    struct fake_ldap server = {0};
    testrun(fake_start(&server));

    struct fake_search none = {0};
    ov_ldap_config config = fake_config(&server);

    fake_set(&server, 0, none, FAKE_SEARCH(fake_roles_foreign));

    ov_value *roles = ov_ldap_import_fetch_roles(&config, 0, NULL);
    testrun(roles);

    const ov_value *users = ov_value_pointer_get(roles, "/ops/users");
    testrun(ov_value_object_get(users, "alice"));
    testrun(ov_value_object_get(users, "erin"));
    testrun(ov_value_object_get(users, "frank"));
    testrun(!ov_value_object_get(users, "bob"));
    testrun(!ov_value_object_get(users, "carol"));
    testrun(!ov_value_object_get(users, "dave"));
    testrun(3 == ov_value_object_count(users));
    roles = ov_value_free(roles);

    ov_value *all_users = NULL;
    fake_set(&server, 0, FAKE_SEARCH(fake_users),
             FAKE_SEARCH(fake_roles_foreign));
    config.roles = true;
    testrun(ov_ldap_import_fetch(&config, 0, NULL, &all_users, &roles));

    /* Users and roles are read together: only who was read as a user is a
     * member. erin and frank are below the tree, but no users of ours. */
    testrun(ov_value_pointer_get(all_users, "/alice"));
    testrun(!ov_value_pointer_get(all_users, "/erin"));
    testrun(1 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/ops/users")));
    testrun(ov_value_pointer_get(roles, "/ops/users/alice"));
    testrun(!ov_value_pointer_get(roles, "/ops/users/bob"));
    testrun(!ov_value_pointer_get(roles, "/ops/users/erin"));
    all_users = ov_value_free(all_users);
    roles = ov_value_free(roles);

    /* Without a tree of users (the role import tool) nothing can be
     * checked: as before */

    config.user_dn_tree[0] = 0;
    roles = ov_ldap_import_fetch_roles(&config, 0, NULL);
    testrun(roles);
    testrun(6 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/ops/users")));
    roles = ov_value_free(roles);

    fake_stop(&server);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_merge_roles_without_members(void) {

    /* "users" of a role of LDAP which is no object is no list of members */

    ov_value *domain = parse_json(
        "{\"roles\":{"
        "\"synced\":{\"id\":\"synced\",\"ldap\":true,\"users\":{\"old\":null}},"
        "\"local\":{\"id\":\"local\",\"users\":{\"alice\":null}},"
        "\"broken\":{\"id\":\"broken\",\"users\":7}}}");
    testrun(domain);

    ov_value *ldap_roles = parse_json(
        "{\"synced\":{\"id\":\"synced\",\"users\":5},"
        "\"local\":{\"id\":\"local\",\"users\":\"bob\"},"
        "\"broken\":{\"id\":\"broken\",\"users\":{\"bob\":null}}}");
    testrun(ldap_roles);

    /* the users of the local role "broken" are no object: they are not
     * replaced, the merge fails */

    testrun(!ov_ldap_import_merge_roles(domain, ldap_roles, false));
    testrun(7 == ov_value_get_number(
                     ov_value_pointer_get(domain, "/roles/broken/users")));

    testrun(ov_value_object_del(ldap_roles, "broken"));

    testrun(ov_ldap_import_merge_roles(domain, ldap_roles, false));

    testrun(ov_value_is_object(
        ov_value_pointer_get(domain, "/roles/synced/users")));
    testrun(0 == ov_value_object_count(
                     ov_value_pointer_get(domain, "/roles/synced/users")));

    testrun(1 == ov_value_object_count(
                     ov_value_pointer_get(domain, "/roles/local/users")));
    testrun(ov_value_pointer_get(domain, "/roles/local/users/alice"));
    testrun(ov_value_pointer_get(domain, "/roles/broken"));

    ldap_roles = ov_value_free(ldap_roles);
    domain = ov_value_free(domain);

    /* a path which is too long for the temporary file next to it */

    ov_value *users = parse_json("{\"u1\":{\"id\":\"u1\"}}");
    testrun(users);

    char path[PATH_MAX] = {0};
    memset(path, 'a', sizeof(path) - 1);
    memcpy(path, "/tmp/", 5);

    testrun(!ov_ldap_import_write_domain_file(path, "dom", users, NULL));

    // a directory is no file to write
    testrun(!ov_ldap_import_write_domain_file("/tmp", "dom", users, NULL));

    users = ov_value_free(users);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct terminal_writer {

    int master;
    bool echo_was_off;
};

static void *terminal_writer_run(void *arg) {

    struct terminal_writer *writer = arg;

    /* Typed once the echo is off (the input before is flushed) */

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {

        struct termios state = {0};

        if ((0 == tcgetattr(writer->master, &state)) &&
            (0 == (state.c_lflag & ECHO))) {
            writer->echo_was_off = true;
            break;
        }

        usleep(1000);
    }

    usleep(20 * 1000);

    const char *typed = "typed-secret\n";
    if (0 > write(writer->master, typed, strlen(typed)))
        writer->echo_was_off = false;

    return NULL;
}

static int test_read_secret_of_terminal(void) {

    /* A secret which is typed is not shown: the echo of the terminal is
     * off while it is read, and as it was afterwards. */

    // posix_openpt is not declared with _POSIX_C_SOURCE alone (glibc
    // wants _XOPEN_SOURCE), /dev/ptmx is what it opens
    int master = open("/dev/ptmx", O_RDWR | O_NOCTTY);
    testrun(master >= 0);
    testrun(0 == grantpt(master));
    testrun(0 == unlockpt(master));

    const char *name = ptsname(master);
    testrun(name);

    int slave = open(name, O_RDWR | O_NOCTTY);
    testrun(slave >= 0);
    testrun(isatty(slave));

    struct termios before = {0};
    testrun(0 == tcgetattr(slave, &before));
    before.c_lflag |= (tcflag_t)(ECHO | ICANON);
    testrun(0 == tcsetattr(slave, TCSANOW, &before));

    FILE *in = fdopen(slave, "r");
    testrun(in);

    struct terminal_writer writer = {.master = master};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, terminal_writer_run, &writer));

    char *secret = ov_ldap_import_read_secret(in);

    pthread_join(thread, NULL);

    testrun(writer.echo_was_off);
    testrun(secret);
    testrun(0 == strcmp(secret, "typed-secret"));
    ov_ldap_import_free_secret(secret);

    struct termios after = {0};
    testrun(0 == tcgetattr(slave, &after));
    testrun(0 != (after.c_lflag & ECHO));

    // nothing of the secret was echoed to the terminal
    char echoed[64] = {0};
    int flags = fcntl(master, F_GETFL, 0);
    testrun(0 == fcntl(master, F_SETFL, flags | O_NONBLOCK));
    ssize_t bytes = read(master, echoed, sizeof(echoed) - 1);
    testrun((bytes <= 0) || (NULL == strstr(echoed, "typed-secret")));

    fclose(in);
    close(master);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_map_members(void) {

    ov_value *users = parse_json(
        "{\"alice\":{\"id\":\"alice\"},\"BOB\":{\"id\":\"BOB\"},"
        "\"eve\":{\"id\":\"eve\"},\"Eve\":{\"id\":\"Eve\"}}");
    ov_value *roles = parse_json(
        "{\"ops\":{\"id\":\"ops\",\"users\":{\"ALICE\":null,\"bob\":null,"
        "\"Eve\":null,\"EVE\":null,\"mallory\":null}},"
        "\"empty\":{\"id\":\"empty\",\"users\":{}},"
        "\"none\":{\"id\":\"none\"}}");
    testrun(users && roles);

    testrun(!ov_ldap_import_map_members(NULL, users));
    testrun(!ov_ldap_import_map_members(roles, NULL));
    testrun(ov_ldap_import_map_members(roles, users));

    const ov_value *ops = ov_value_pointer_get(roles, "/ops/users");
    testrun(3 == ov_value_object_count(ops));
    testrun(ov_value_object_get(ops, "alice"));
    testrun(ov_value_object_get(ops, "BOB"));
    // spelled as one of two users, the other spelling is not guessed
    testrun(ov_value_object_get(ops, "Eve"));
    testrun(0 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/empty/users")));
    testrun(!ov_value_pointer_get(roles, "/none/users"));

    // again: nothing changes
    testrun(ov_ldap_import_map_members(roles, users));
    testrun(3 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/ops/users")));

    users = ov_value_free(users);
    roles = ov_value_free(roles);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_valid_id(void) {

    testrun(!ov_ldap_import_valid_id(NULL));
    testrun(!ov_ldap_import_valid_id(""));
    testrun(!ov_ldap_import_valid_id(".name"));
    testrun(!ov_ldap_import_valid_id("Config.json"));
    testrun(!ov_ldap_import_valid_id("host/a"));
    testrun(!ov_ldap_import_valid_id("a\\b"));
    testrun(!ov_ldap_import_valid_id("a\nb"));
    testrun(!ov_ldap_import_valid_id("a\x7f"));
    testrun(ov_ldap_import_valid_id("user@domain"));

    char id[OV_LDAP_IMPORT_ID_MAX + 2] = {0};
    memset(id, 'a', OV_LDAP_IMPORT_ID_MAX);
    testrun(ov_ldap_import_valid_id(id));
    id[OV_LDAP_IMPORT_ID_MAX] = 'a';
    testrun(!ov_ldap_import_valid_id(id));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool file_put(const char *dir, const char *name, const char *content) {

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, name);

    for (char *c = path + strlen(dir) + 1; *c; c++) {
        if ('/' != *c)
            continue;
        *c = 0;
        bool ok = (0 == mkdir(path, 0700)) || (EEXIST == errno);
        *c = '/';
        if (!ok)
            return false;
    }

    FILE *f = fopen(path, "w");
    if (!f)
        return false;
    bool ok = (0 <= fputs(content, f));
    return (0 == fclose(f)) && ok;
}

static ov_value *file_get(const char *path) {

    return ov_value_json_read_file(path, ov_value_config_default(), NULL);
}

/* What ov_cc would not load is not written */
static int test_ids_refused_by_the_db(void) {

    char dir[] = "/tmp/ov_ldap_ids_XXXXXX";
    char path[PATH_MAX] = {0};
    testrun(mkdtemp(dir));

    testrun(file_put(dir, "auth/d2/config.json",
                     "{\"id\":\"d2\",\"users\":{\"other\":{\"id\":\"other\"},"
                     "\"data\":{\"id\":\"data\"}},"
                     "\"roles\":{\"r2\":{\"id\":\"r2\"},"
                     "\"admin\":{\"id\":\"admin\"}}}"));
    testrun(file_put(dir, "auth/d2/p2/config.json",
                     "{\"id\":\"p2\",\"users\":{\"in_p2\":{\"id\":\"in_p2\"}}}"));
    testrun(file_put(dir, "auth/d1/p1/config.json",
                     "{\"id\":\"p1\",\"users\":{\"in_p1\":{\"id\":\"in_p1\"}}}"));
    testrun(file_put(dir, "auth/.old/config.json", "no json"));
    testrun(file_put(dir, "auth/file", "no json"));

    snprintf(path, sizeof(path), "%s/auth/d1/config.json", dir);

    ov_value *users = parse_json(
        "{\"good\":{\"id\":\"good\"},\"host/a\":{\"id\":\"host/a\"},"
        "\"other\":{\"id\":\"other\"},\"data\":{\"id\":\"data\"},"
        "\"in_p1\":{\"id\":\"in_p1\"},\"in_p2\":{\"id\":\"in_p2\"}}");
    ov_value *roles = parse_json(
        "{\"r1\":{\"id\":\"r1\",\"users\":{\"good\":null,\"other\":null,"
        "\"host/a\":null,\"later\":null}},"
        "\"r/1\":{\"id\":\"r/1\"},\"r2\":{\"id\":\"r2\"}}");
    testrun(users && roles);

    testrun(ov_ldap_import_write_domain_file(path, "d1", users, roles));
    // what the caller has is not changed
    testrun(6 == ov_value_object_count(users));
    testrun(4 == ov_value_object_count(
                     ov_value_pointer_get(roles, "/r1/users")));

    ov_value *written = file_get(path);
    testrun(1 ==
            ov_value_object_count(ov_value_object_get(written, "users")));
    testrun(ov_value_pointer_get(written, "/users/good"));
    testrun(1 ==
            ov_value_object_count(ov_value_object_get(written, "roles")));
    // one which is nowhere is no error, the DB drops it
    testrun(2 == ov_value_object_count(
                     ov_value_pointer_get(written, "/roles/r1/users")));
    testrun(ov_value_pointer_get(written, "/roles/r1/users/good"));
    testrun(ov_value_pointer_get(written, "/roles/r1/users/later"));
    written = ov_value_free(written);

    // what a former version wrote is repaired
    testrun(file_put(dir, "auth/d1/config.json",
                     "{\"id\":\"d1\",\"users\":{"
                     "\"host/a\":{\"id\":\"host/a\",\"ldap\":true},"
                     "\"other\":{\"id\":\"other\",\"ldap\":true}}}"));
    testrun(ov_ldap_import_write_domain_file(path, "d1", users, NULL));
    written = file_get(path);
    testrun(1 ==
            ov_value_object_count(ov_value_object_get(written, "users")));
    testrun(ov_value_pointer_get(written, "/users/good"));
    written = ov_value_free(written);

    // a local user with the id: nothing is changed
    testrun(file_put(dir, "auth/d1/config.json",
                     "{\"id\":\"d1\",\"users\":{\"other\":{\"id\":\"other\","
                     "\"password\":\"x\"}}}"));
    testrun(!ov_ldap_import_write_domain_file(path, "d1", users, NULL));
    written = file_get(path);
    testrun(ov_value_pointer_get(written, "/users/other/password"));
    testrun(!ov_value_pointer_get(written, "/users/good"));
    written = ov_value_free(written);

    // none left: not an import which removes all users
    testrun(file_put(dir, "auth/d1/config.json",
                     "{\"id\":\"d1\",\"users\":{\"good\":{\"id\":\"good\","
                     "\"ldap\":true}}}"));
    ov_value *none = parse_json("{\"host/a\":{\"id\":\"host/a\"}}");
    testrun(!ov_ldap_import_write_domain_file(path, "d1", none, NULL));
    none = ov_value_free(none);
    none = ov_value_object();
    testrun(!ov_ldap_import_write_domain_file(path, "d1", none, NULL));
    testrun(!ov_ldap_import_write_domain_file(path, "d1", NULL, none));
    none = ov_value_free(none);
    written = file_get(path);
    testrun(ov_value_pointer_get(written, "/users/good"));
    written = ov_value_free(written);

    // a DB of a later version is not changed, one of this format is
    const struct {
        const char *text;
        bool known;
    } formats[] = {{"{\"format\":2,\"written_by\":\"5.0.0\"}", false},
                   {"{}", false},
                   {"no json", false},
                   {"{\"format\":1,\"minor\":4}", true}};

    for (size_t i = 0; i < 4; i++) {
        testrun(file_put(dir, "format", formats[i].text));
        testrun(formats[i].known ==
                ov_ldap_import_write_domain_file(path, "d1", users, NULL));
    }

    // the id of the domain
    char other[PATH_MAX] = {0};
    snprintf(other, sizeof(other), "%s/auth/d3/config.json", dir);
    testrun(file_put(dir, "auth/d3/empty", ""));
    testrun(!ov_ldap_import_write_domain_file(other, "d/3", users, NULL));
    testrun(!ov_ldap_import_write_domain_file(other, "d2", users, NULL));
    testrun(0 != access(other, F_OK));

    // a DB which cannot be read as a whole does not load
    testrun(file_put(dir, "auth/d2/config.json", "no json"));
    testrun(!ov_ldap_import_write_domain_file(path, "d1", users, NULL));

    // no DB: only the ids themselves are known
    snprintf(other, sizeof(other), "%s/import.json", dir);
    testrun(ov_ldap_import_write_domain_file(other, "d1", users, NULL));
    written = file_get(other);
    testrun(5 ==
            ov_value_object_count(ov_value_object_get(written, "users")));
    testrun(!ov_value_object_get(ov_value_object_get(written, "users"),
                                 "host/a"));
    written = ov_value_free(written);

    users = ov_value_free(users);
    roles = ov_value_free(roles);
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int all_tests(void) {

    testrun_init();
    testrun_test(test_filter_escape_and_build);
    testrun_test(test_member_uid);
    testrun_test(test_valid_id);
    testrun_test(test_ids_refused_by_the_db);
    testrun_test(test_bind_refuses_anonymous);
    testrun_test(test_merge_users_and_roles);
    testrun_test(test_merge_users_reserved);
    testrun_test(test_read_secret_and_domain_file);
    testrun_test(test_filter_limits);
    testrun_test(test_berval_and_member_uid);
    testrun_test(test_config_is_valid);
    testrun_test(test_add_entries);
    testrun_test(test_map_members);
    testrun_test(test_merge_details);
    testrun_test(test_secret_and_file_details);
    testrun_test(test_file_keeps_owner);
    testrun_test(test_bind_with_server);
    testrun_test(test_fetch_users_with_server);
    testrun_test(test_fetch_roles_with_server);
    testrun_test(test_fetch_with_server);
    testrun_test(test_merge_roles_without_members);
    testrun_test(test_role_members_below_user_tree);
    testrun_test(test_read_secret_of_terminal);
    return testrun_counter;
}

testrun_run(all_tests);
