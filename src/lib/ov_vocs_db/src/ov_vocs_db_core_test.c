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
        @file           ov_vocs_db_core_test.c
        @author         Markus Töpfer

        @ingroup        ov_vocs_db

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_core.c"
#include "ov_vocs_db_test_helper.h"
#include <ov_test/testrun.h>
#include <stdatomic.h>
#include <ov_base/ov_dir.h>
#include <ov_net/ov_event_loop.h>
#include <unistd.h>

int test_ov_vocs_db_create(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(ov_vocs_db_cast(db));

    testrun(db->index.domains);
    testrun(db->index.projects);
    testrun(db->index.users);
    testrun(db->index.roles);
    testrun(db->index.loops);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_cast(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(ov_vocs_db_cast(db));

    for (size_t i = 0; i < 0xffff; i++) {

        db->magic_byte = i;
        if (i == OV_VOCS_DB_MAGIC_BYTE) {
            testrun(ov_vocs_db_cast(db));
        } else {
            testrun(!ov_vocs_db_cast(db));
        }
    }

    db->magic_byte = OV_VOCS_DB_MAGIC_BYTE;
    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_free(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(ov_vocs_db_cast(db));
    testrun(NULL == ov_vocs_db_free(db));

    db = ov_vocs_db_create((ov_vocs_db_config){0});
    db->magic_byte = 0;
    testrun(db == ov_vocs_db_free(db));

    db->magic_byte = OV_VOCS_DB_MAGIC_BYTE;
    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_dump(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(!ov_vocs_db_dump(NULL, NULL));
    testrun(!ov_vocs_db_dump(NULL, db));
    testrun(!ov_vocs_db_dump(stdout, NULL));

    testrun(ov_vocs_db_dump(stdout, db));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop_project",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role_project",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user_project",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project"));

    testrun(ov_vocs_db_dump(stdout, db));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

static bool vocs_db_clear(ov_vocs_db *self) {

    if (!self)
        return false;

    index_free(&self->index);
    self->dummy_password = ov_value_free(self->dummy_password);
    self->data.domains = ov_value_free(self->data.domains);
    self->data.state = ov_value_free(self->data.state);
    return index_create(&self->index);
}

int test_ov_vocs_db_inject(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(12 == ov_dict_count(db->index.users));
    testrun(9 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));

    ov_value *data = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(data);

    testrun(vocs_db_clear(db));
    testrun(0 == db->data.domains);
    testrun(0 == ov_dict_count(db->index.domains));
    testrun(0 == ov_dict_count(db->index.projects));
    testrun(0 == ov_dict_count(db->index.users));
    testrun(0 == ov_dict_count(db->index.roles));
    testrun(0 == ov_dict_count(db->index.loops));

    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, data));
    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(12 == ov_dict_count(db->index.users));
    testrun(9 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));
    testrun(data == db->data.domains);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_eject(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    // nothing within is no failure
    errno = EINVAL;
    testrun(!ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH));
    testrun(0 == errno);

    testrun(create_test_db(db));

    // ov_vocs_db_dump(stdout, db);

    testrun(3 == ov_dict_count(db->index.domains));
    testrun(3 == ov_dict_count(db->index.projects));
    testrun(12 == ov_dict_count(db->index.users));
    testrun(9 == ov_dict_count(db->index.roles));
    testrun(9 == ov_dict_count(db->index.loops));

    ov_value *data = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(data);
    testrun(data != db->data.domains);

    testrun(ov_value_pointer_get(data, "/domain1"));
    testrun(ov_value_pointer_get(data, "/domain2"));
    testrun(ov_value_pointer_get(data, "/domain3"));
    testrun(ov_value_pointer_get(data, "/domain1/projects/project1/loops/loop11"));
    testrun(ov_value_pointer_get(data, "/domain2/projects/project2/users/user21"));
    testrun(ov_value_pointer_get(data, "/domain3/projects/project3/roles/role31"));

    data = ov_value_free(data);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

static int check_index_consistent(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "pA",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "A"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "LP",
                                     OV_VOCS_DB_SCOPE_PROJECT, "pA"));

    /* Project ids were checked against the loops: B took pA, deleting A
     * left LP indexed and freed */
    ov_value *val = ov_value_json_decode("{\"projects\":{\"pA\":{}}}");
    testrun(
        !ov_vocs_db_update_entity_item(db, OV_VOCS_DB_DOMAIN, "B", val, NULL));
    val = ov_value_free(val);

    /* A failing update was applied as far as it got: L indexed, p not */
    val = ov_value_json_decode("{\"p\":{\"loops\":{\"L\":{}},\"roles\":\"x\"}}");
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "A",
                                          OV_KEY_PROJECTS, val));
    val = ov_value_free(val);
    testrun(!ov_dict_get(db->index.loops, "L"));
    testrun(ov_dict_get(db->index.loops, "LP"));

    // ids used twice in one request
    val = ov_value_json_decode(
        "{\"p2\":{\"loops\":{\"X\":{}}},\"p3\":{\"loops\":{\"X\":{}}}}");
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "A",
                                          OV_KEY_PROJECTS, val));
    val = ov_value_free(val);

    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_DOMAIN, "A"));
    testrun(!ov_dict_get(db->index.loops, "LP"));
    testrun(!ov_dict_get(db->index.projects, "pA"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, "rA", "LP"));

    /* An inject which failed kept the data, the caller freed it */
    val = ov_value_json_decode("{\"X\":{\"users\":[]}}");
    testrun(!ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, val));
    val = ov_value_free(val);
    testrun(ov_vocs_db_authorize(db, "eve", "rB"));

    // a number as id crashed strcmp
    val = ov_value_json_decode("{\"id\":1}");
    testrun(
        !ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_USER, "eve", val, NULL));
    testrun(
        !ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_LOOP, "lB", val, NULL));
    val = ov_value_free(val);

    // ids are names of directories
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "../escaped",
                                      OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "B"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, OV_KEY_DATA,
                                      OV_VOCS_DB_SCOPE_DOMAIN, "B"));

    // a key not set is deleted
    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_DOMAIN, "B", "none"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

static int check_deleted_references(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    /* A deleted user stayed in the admin role: a new user of its id, in
     * any domain, was admin */
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "alice"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "alice",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "B"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "alice", "A"));

    /* A deleted role kept the permissions of its loops */
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_ROLE, "rA"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "rA",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "B"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, "rA", "lA"));

    /* Users dropped with the users of a domain stayed members of roles */
    testrun(
        ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_DOMAIN, "B", OV_KEY_USERS));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "eve",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "A"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "eve", "B"));
    testrun(!ov_vocs_db_authorize(db, "eve", "rB"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

int test_security_and_bug_regressions(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    /* C1: ov_vocs_db_get_entity_key must never return password hashes/salts */
    testrun(ov_vocs_db_set_password(db, "user11", "s3cr3t"));
    ov_value *pw =
        ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "user11", OV_KEY_PASSWORD);
    testrun(pw);
    testrun(ov_value_is_null(pw));
    pw = ov_value_free(pw);

    /* C2: deleting user "admin" must prune "admin" from all admin roles and
     * recreating "admin" in another domain must not grant admin on domain1 */
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "admin",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    ov_value *d1_roles = ov_vocs_db_get_entity_key(
        db, OV_VOCS_DB_DOMAIN, "domain1", OV_KEY_ROLES);
    if (!ov_value_is_object(d1_roles)) {
        d1_roles = ov_value_free(d1_roles);
        d1_roles = ov_value_object();
    }
    testrun(d1_roles);
    ov_value *d1_admin = ov_value_object_get(d1_roles, OV_KEY_ADMIN);
    if (!d1_admin) {
        d1_admin = ov_value_object();
        testrun(ov_value_object_set(d1_admin, OV_KEY_ID,
                                   ov_value_string(OV_KEY_ADMIN)));
        testrun(ov_value_object_set(d1_roles, OV_KEY_ADMIN, d1_admin));
    }
    ov_value *d1_admin_users = ov_value_object_get(d1_admin, OV_KEY_USERS);
    if (!d1_admin_users) {
        d1_admin_users = ov_value_object();
        testrun(ov_value_object_set(d1_admin, OV_KEY_USERS, d1_admin_users));
    }
    testrun(ov_value_object_set(d1_admin_users, "admin", ov_value_null()));
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain1",
                                         OV_KEY_ROLES, d1_roles));
    d1_roles = ov_value_free(d1_roles);

    testrun(ov_vocs_db_authorize_domain_admin(db, "admin", "domain1"));
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "admin"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "admin", "domain1"));

    /* Recreate "admin" in domain2 -> must NOT be admin of domain1 */
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "admin",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "admin", "domain1"));
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "admin"));

    /* C3: updating domain OV_KEY_PROJECTS must strip injected passwords,
     * preserve existing project users' passwords, and strip nested projects */
    testrun(ov_vocs_db_set_password(db, "user12", "orig_pass"));
    testrun(ov_vocs_db_authenticate(db, "user12", "orig_pass"));

    ov_value *proj_payload = ov_value_json_decode(
        "{"
        "  \"project1\": {"
        "    \"id\": \"project1\","
        "    \"projects\": {\"nested\": {\"id\": \"nested\"}},"
        "    \"users\": {"
        "      \"user11\": {\"id\": \"user11\"},"
        "      \"user12\": {\"id\": \"user12\", \"name\": \"renamed\","
        "        \"password\": {\"hash\":\"deadbeef\",\"salt\":\"aa\"}},"
        "      \"injected_u\": {\"id\": \"injected_u\","
        "        \"password\": {\"hash\":\"deadbeef\",\"salt\":\"aa\"}}"
        "    }"
        "  }"
        "}");
    testrun(proj_payload);
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain1",
                                         OV_KEY_PROJECTS, proj_payload));
    proj_payload = ov_value_free(proj_payload);

    /* Existing user12 kept original password */
    testrun(ov_vocs_db_authenticate(db, "user12", "orig_pass"));
    /* Injected password on new user was stripped */
    ov_value *auth_snap = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(auth_snap);
    testrun(NULL == ov_value_pointer_get(
                        auth_snap,
                        "/domain1/projects/project1/users/injected_u/password"));
    testrun(NULL == ov_value_pointer_get(auth_snap, "/domain1/projects/project1/projects"));
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, auth_snap));

    /* H1 & H2: user state pruning on bulk delete + no DoS/pre-seeding on
     * nonexistent user */
    ov_value *u_data = ov_value_json_decode("{\"webauthn\":\"secret_cred\"}");
    testrun(u_data);
    testrun(!ov_vocs_db_set_user_data(db, "ghost_user", u_data));
    testrun(NULL == ov_vocs_db_get_user_data(db, "ghost_user"));
    testrun(NULL == ov_value_object_get(db->data.state, "ghost_user"));

    testrun(ov_vocs_db_set_user_data(db, "user12", u_data));
    u_data = ov_value_free(u_data);
    ov_value *got_data = ov_vocs_db_get_user_data(db, "user12");
    testrun(got_data);
    testrun(0 == strcmp("secret_cred",
                        ov_value_get_string(
                            ov_value_object_get(got_data, "webauthn"))));
    got_data = ov_value_free(got_data);

    /* Delete project1 -> user12 disappears and its state must be pruned */
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_PROJECT, "project1"));
    testrun(NULL == ov_vocs_db_get_user_data(db, "user12"));
    testrun(NULL == ov_value_object_get(db->data.state, "user12"));
    /* Recreate user12 -> must NOT inherit old state and read must not mutate state */
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user12",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    got_data = ov_vocs_db_get_user_data(db, "user12");
    testrun(got_data && ov_value_object_is_empty(got_data));
    got_data = ov_value_free(got_data);
    testrun(NULL == ov_value_object_get(db->data.state, "user12"));

    /* Reserved filename "config.json" rejected as ID; nested projects rejected */
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "config.json",
                                      OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "CONFIG.JSON",
                                      OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "proj_nest",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));
    ov_value *empty_obj = ov_value_object();
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "proj_nest",
                                          OV_KEY_PROJECTS, empty_obj));
    empty_obj = ov_value_free(empty_obj);

    /* H4: loop-less whitelist removal, wildcard multi-removal, unknown loop */
    ov_value *sip_cfg = ov_value_json_decode(
        "{\"whitelist\":["
        "{\"caller\":\"c1\",\"callee\":\"d1\"},"
        "{\"caller\":\"c1\",\"callee\":\"d1\"},"
        "{\"caller\":\"c3\",\"callee\":\"d2\"}"
        "]}");
    testrun(sip_cfg);
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, "loop21",
                                         OV_KEY_SIP, sip_cfg));
    sip_cfg = ov_value_free(sip_cfg);

    /* Remove all duplicate loop-less entries matching caller="c1", callee="d1" */
    testrun(ov_vocs_db_remove_permission(
        db,
        (ov_sip_permission){.loop = "loop21", .caller = "c1", .callee = "d1"}));
    ov_value *rem_sip =
        ov_vocs_db_get_entity_key(db, OV_VOCS_DB_LOOP, "loop21", OV_KEY_SIP);
    testrun(rem_sip);
    ov_value *rem_wl = ov_value_object_get(rem_sip, OV_KEY_WHITELIST);
    testrun(rem_wl && 1 == ov_value_array_count(rem_wl));
    rem_sip = ov_value_free(rem_sip);

    /* Unknown loop returns false on add_permission */
    testrun(!ov_vocs_db_add_permission(
        db, (ov_sip_permission){
                .loop = "no_such_loop", .caller = "a", .callee = "b"}));

    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_LOOP, "loop21",
                                         OV_KEY_SIP));
    rem_sip =
        ov_vocs_db_get_entity_key(db, OV_VOCS_DB_LOOP, "loop21", OV_KEY_SIP);
    testrun(ov_value_is_null(rem_sip));
    rem_sip = ov_value_free(rem_sip);

    /* Non-object "sip" on a loop must not abort ov_vocs_db_get_sip */
    /* val is const: copied, still the caller's */
    ov_value *non_object_sip = ov_value_true();
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, "loop22",
                                         OV_KEY_SIP, non_object_sip));
    non_object_sip = ov_value_free(non_object_sip);
    ov_value *all_sip = ov_vocs_db_get_sip(db);
    testrun(all_sip);
    testrun(NULL == ov_value_object_get(all_sip, "loop22"));
    all_sip = ov_value_free(all_sip);

    /* H5 & M2: negative/NaN numbers in config_from_value & DOMAIN in
     * get_entity_domain */
    ov_value *bad_cfg = ov_value_json_decode(
        "{\"db\":{\"timeout\":{\"thread_lock_usec\":-5,"
        "\"ldap_request_usec\":-1},"
        "\"password\":{\"length\":-10}}}");
    testrun(bad_cfg);
    ov_vocs_db_config parsed = ov_vocs_db_config_from_value(bad_cfg);
    testrun(0 == parsed.timeout.thread_lock_usec);
    testrun(0 == parsed.timeout.ldap_request_usec);
    testrun(0 == parsed.password.length);
    bad_cfg = ov_value_free(bad_cfg);

    ov_value *dom_info =
        ov_vocs_db_get_entity_domain(db, OV_VOCS_DB_DOMAIN, "domain1");
    testrun(dom_info);
    testrun(0 == strcmp("domain1",
                        ov_value_get_string(
                            ov_value_object_get(dom_info, OV_KEY_DOMAIN))));
    dom_info = ov_value_free(dom_info);

    /* Malformed password object falls through safely without crash */
    ov_value *raw_u21 = ov_dict_get(db->index.users, "user21");
    testrun(raw_u21);
    testrun(ov_value_object_set(raw_u21, OV_KEY_PASSWORD, ov_value_string("bad")));
    testrun(!ov_vocs_db_authenticate(db, "user21", "s3cr3t"));

    testrun(NULL == ov_vocs_db_free(db));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define THREADS 4
#define THREAD_ROUNDS 100

static atomic_int thread_errors;

struct thread_arg {

    ov_vocs_db *db;
    int nbr;
};

static void *use_db_in_thread(void *data) {

    struct thread_arg *arg = data;
    ov_vocs_db *db = arg->db;

    char id[32] = {0};
    snprintf(id, sizeof(id), "thread_user%i", arg->nbr);

    for (size_t i = 0; i < THREAD_ROUNDS; ++i) {

        // replaces all data and the index
        if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, id,
                                      OV_VOCS_DB_SCOPE_DOMAIN, "domain1"))
            atomic_fetch_add(&thread_errors, 1);

        bool known = true;
        ov_value *val = ov_vocs_db_get_password_hash(db, "user11", &known);
        if (!val || !known) atomic_fetch_add(&thread_errors, 1);
        val = ov_value_free(val);

        val = ov_vocs_db_get_entity(db, OV_VOCS_DB_DOMAIN, "domain1");
        if (!val) atomic_fetch_add(&thread_errors, 1);
        val = ov_value_free(val);

        val = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
        val = ov_value_free(val);

        ov_vocs_db_authorize(db, "user31", "role31");
        ov_vocs_db_get_permission(db, "role11", "loop11");

        // read, change and write must not be mixed with those of others
        ov_vocs_db_lock(db);
        val = ov_vocs_db_get_user_data(db, "user11");
        double count = ov_value_get_number(ov_value_object_get(val, "count"));
        ov_value_object_set(val, "count", ov_value_number(count + 1));
        ov_vocs_db_set_user_data(db, "user11", val);
        val = ov_value_free(val);
        ov_vocs_db_unlock(db);

        if (!ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, id))
            atomic_fetch_add(&thread_errors, 1);
    }

    return NULL;
}

int check_threads(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));
    testrun(ov_vocs_db_set_password(db, "user11", "pass"));

    testrun(!ov_vocs_db_lock(NULL));
    testrun(!ov_vocs_db_unlock(NULL));

    pthread_t threads[THREADS];
    struct thread_arg args[THREADS];
    atomic_store(&thread_errors, 0);

    for (int i = 0; i < THREADS; ++i) {
        args[i] = (struct thread_arg){.db = db, .nbr = i};
        testrun(0 ==
                pthread_create(&threads[i], NULL, use_db_in_thread, &args[i]));
    }

    for (int i = 0; i < THREADS; ++i) {
        testrun(0 == pthread_join(threads[i], NULL));
    }

    testrun(0 == atomic_load(&thread_errors));

    ov_value *val = ov_vocs_db_get_user_data(db, "user11");
    testrun(THREADS * THREAD_ROUNDS ==
            ov_value_get_number(ov_value_object_get(val, "count")));
    val = ov_value_free(val);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_vocs_db_config config_of(const char *str) {

    ov_value *val = ov_value_json_decode(str);
    ov_vocs_db_config config = ov_vocs_db_config_from_value(val);
    val = ov_value_free(val);
    return config;
}

/* Numbers of the config, which are none for their field, are 0 */
static int check_config_from_value(void) {

    ov_vocs_db_config config = ov_vocs_db_config_from_value(NULL);
    testrun(0 == config.timeout.ldap_request_usec);
    testrun(0 == config.password.length);

    // with or without "db"
    config = config_of("{\"db\":{\"timeout\":{\"ldap_request_usec\":7},"
                       "\"password\":{\"length\":20,\"workfactor\":1024,"
                       "\"blocksize\":8,\"parallel\":2}}}");
    testrun(7 == config.timeout.ldap_request_usec);
    testrun(20 == config.password.length);
    testrun(1024 == config.password.params.workfactor);
    testrun(8 == config.password.params.blocksize);
    testrun(2 == config.password.params.parallel);

    testrun(0 == config.password.min_length);
    testrun(!config.password.no_upgrade);

    config = config_of("{\"timeout\":{\"ldap_request_usec\":9},"
                       "\"password\":{\"length\":1024}}");
    testrun(9 == config.timeout.ldap_request_usec);
    testrun(1024 == config.password.length);

    // rules for new passwords, and hashes of former versions
    config = config_of("{\"password\":{\"min_length\":16,"
                       "\"upgrade\":false}}");
    testrun(16 == config.password.min_length);
    testrun(config.password.no_upgrade);

    config = config_of("{\"password\":{\"min_length\":1025,"
                       "\"upgrade\":true}}");
    testrun(0 == config.password.min_length);
    testrun(!config.password.no_upgrade);

    config = config_of("{\"password\":{\"min_length\":\"16\","
                       "\"upgrade\":0}}");
    testrun(0 == config.password.min_length);
    testrun(!config.password.no_upgrade);

    // above the maximum of the field
    config = config_of("{\"password\":{\"length\":1025,"
                       "\"workfactor\":4294967296,"
                       "\"blocksize\":65536,\"parallel\":65536}}");
    testrun(0 == config.password.length);
    testrun(0 == config.password.params.workfactor);
    testrun(0 == config.password.params.blocksize);
    testrun(0 == config.password.params.parallel);

    // the maximum
    config = config_of("{\"password\":{\"workfactor\":4294967295,"
                       "\"blocksize\":65535,\"parallel\":65535}}");
    testrun(UINT32_MAX == config.password.params.workfactor);
    testrun(UINT16_MAX == config.password.params.blocksize);
    testrun(UINT16_MAX == config.password.params.parallel);

    // no numbers and no whole numbers
    config = config_of("{\"timeout\":{\"ldap_request_usec\":\"7\"},"
                       "\"password\":{\"length\":true,\"workfactor\":2.9}}");
    testrun(0 == config.timeout.ldap_request_usec);
    testrun(0 == config.password.length);
    testrun(0 == config.password.params.workfactor);

    /* (double)UINT64_MAX is 2^64: 2^64 was taken, converted undefined (to
     * UINT64_MAX here) */
    config = config_of("{\"timeout\":{\"ldap_request_usec\":"
                       "18446744073709551616}}");
    testrun(0 == config.timeout.ldap_request_usec);

    config = config_of("{\"timeout\":{\"ldap_request_usec\":1e30}}");
    testrun(0 == config.timeout.ldap_request_usec);

    // the largest double below 2^64
    config = config_of("{\"timeout\":{\"ldap_request_usec\":"
                       "18446744073709549568}}");
    testrun(18446744073709549568ULL == config.timeout.ldap_request_usec);

    // the defaults of create
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(5000000 == db->config.timeout.ldap_request_usec);
    testrun(IMPL_DEFAULT_PASSWORD_LENGTH == db->config.password.length);
    testrun(IMPL_DEFAULT_PASSWORD_MIN_LENGTH == db->config.password.min_length);
    testrun(0 == db->config.password.params.workfactor);
    testrun(!db->config.password.no_upgrade);
    testrun(NULL == ov_vocs_db_free(db));

    // a workfactor below the one of former versions is not used
    config = (ov_vocs_db_config){0};
    config.password.min_length = 20;
    config.password.params.workfactor = 1;

    db = ov_vocs_db_create(config);
    testrun(db);
    testrun(20 == db->config.password.min_length);
    testrun(OV_PASSWORD_WORKFACTOR_LEGACY ==
            db->config.password.params.workfactor);
    testrun(NULL == ov_vocs_db_free(db));

    config.password.params.workfactor = OV_PASSWORD_WORKFACTOR_LEGACY + 1;

    db = ov_vocs_db_create(config);
    testrun(db);
    testrun(OV_PASSWORD_WORKFACTOR_LEGACY + 1 ==
            db->config.password.params.workfactor);
    testrun(NULL == ov_vocs_db_free(db));

    // no password could be hashed with them: the defaults
    config = (ov_vocs_db_config){.password.params.blocksize = 2000,
                                 .password.length = 32};
    db = ov_vocs_db_create(config);
    testrun(db);
    testrun(0 == db->config.password.params.blocksize);
    testrun(IMPL_DEFAULT_PASSWORD_LENGTH == db->config.password.length);
    testrun(NULL == ov_vocs_db_free(db));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_entity_strings_and_index(void) {

    testrun(OV_VOCS_DB_ENTITY_ERROR == ov_vocs_db_entity_from_string(NULL));
    testrun(OV_VOCS_DB_ENTITY_ERROR == ov_vocs_db_entity_from_string("x"));
    testrun(OV_VOCS_DB_USER == ov_vocs_db_entity_from_string(OV_KEY_USER));
    testrun(OV_VOCS_DB_ROLE == ov_vocs_db_entity_from_string(OV_KEY_ROLE));
    testrun(OV_VOCS_DB_LOOP == ov_vocs_db_entity_from_string(OV_KEY_LOOP));
    testrun(OV_VOCS_DB_PROJECT ==
            ov_vocs_db_entity_from_string(OV_KEY_PROJECT));
    testrun(OV_VOCS_DB_DOMAIN == ov_vocs_db_entity_from_string(OV_KEY_DOMAIN));

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    testrun(db->index.domains ==
            ov_vocs_db_get_index_dict(db, OV_VOCS_DB_DOMAIN));
    testrun(db->index.projects ==
            ov_vocs_db_get_index_dict(db, OV_VOCS_DB_PROJECT));
    testrun(db->index.users == ov_vocs_db_get_index_dict(db, OV_VOCS_DB_USER));
    testrun(db->index.roles == ov_vocs_db_get_index_dict(db, OV_VOCS_DB_ROLE));
    testrun(db->index.loops == ov_vocs_db_get_index_dict(db, OV_VOCS_DB_LOOP));
    testrun(!ov_vocs_db_get_index_dict(db, OV_VOCS_DB_ENTITY_ERROR));

    /* errors are "exists": an id is not taken then */
    testrun(ov_vocs_db_check_id_exists(NULL, "x"));
    testrun(ov_vocs_db_check_id_exists(db, NULL));
    testrun(!ov_vocs_db_check_id_exists(db, "x"));
    testrun(ov_vocs_db_check_id_exists(db, "domain1"));
    testrun(ov_vocs_db_check_id_exists(db, "project2"));
    testrun(ov_vocs_db_check_id_exists(db, "user33"));
    testrun(ov_vocs_db_check_id_exists(db, "role12"));
    testrun(ov_vocs_db_check_id_exists(db, "loop23"));

    testrun(ov_vocs_db_check_entity_id_exists(NULL, OV_VOCS_DB_USER, "x"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, NULL));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_ENTITY_ERROR, "x"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_DOMAIN, "domain1"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_DOMAIN, "user11"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_PROJECT, "project1"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_PROJECT, "domain1"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_LOOP, "loop11"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_LOOP, "role11"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_ROLE, "role11"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_ROLE, "loop11"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "user1"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "role11"));

    /* Fail-closed existence check returns false on invalid inputs */
    testrun(!ov_vocs_db_entity_exists(NULL, OV_VOCS_DB_USER, "x"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, NULL));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_ENTITY_ERROR, "x"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user1"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "role11"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_DOMAIN, "domain1"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_DOMAIN, "user1"));

    testrun(!ov_vocs_db_set_persistance(NULL, NULL));
    testrun(ov_vocs_db_set_persistance(db, NULL));

    testrun(!ov_vocs_db_lock(NULL));
    testrun(!ov_vocs_db_unlock(NULL));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Data which can not be indexed is refused, the DB keeps what it had */
static int check_inject_invalid(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    ov_value *state = ov_value_json_decode(
        "{\"bob\":{\"rA\":{\"lA\":{\"volume\":10}}},"
        "\"ghost\":{\"rA\":{\"lA\":{\"volume\":20}}}}");
    testrun(state);

    testrun(!ov_vocs_db_inject(NULL, OV_VOCS_DB_TYPE_STATE, state));
    testrun(!ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_STATE, NULL));
    testrun(!ov_vocs_db_inject(db, (ov_vocs_db_type)99, state));

    ov_value *arr = ov_value_array();
    testrun(!ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_STATE, arr));
    arr = ov_value_free(arr);

    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_STATE, state));
    testrun(10 == ov_vocs_db_get_volume(db, "bob", "rA", "lA"));

    ov_value *out = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_STATE);
    testrun(out);
    testrun(out != state);
    testrun(ov_value_pointer_get(out, "/bob"));
    // the state of a user the DB does not have is not taken
    testrun(!ov_value_pointer_get(out, "/ghost"));
    out = ov_value_free(out);

    testrun(!ov_vocs_db_eject(NULL, OV_VOCS_DB_TYPE_AUTH));
    testrun(!ov_vocs_db_eject(db, (ov_vocs_db_type)99));

    const char *invalid[] = {
        "[]",
        "{\"A\":[]}",
        "{\"A\":{\"users\":{\"bad/id\":{}}}}",
        "{\"A\":{\"users\":{\"u\":1}}}",
        "{\"A\":{\"roles\":{\"data\":{}}}}",
        "{\"A\":{\"loops\":[]}}",
        "{\"A\":{\"projects\":[]}}",
        "{\"A\":{\"projects\":{\"p\":{\"roles\":[]}}}}",
        "{\"A\":{\"users\":{\"u\":{}}},\"B\":{\"users\":{\"u\":{}}}}",
        "{\"A\":{\"projects\":{\"p\":{}}},\"B\":{\"projects\":{\"p\":{}}}}",
        "{\".hidden\":{}}",
        NULL};

    for (size_t i = 0; invalid[i]; ++i) {

        ov_value *data = ov_value_json_decode(invalid[i]);
        testrun(data);
        testrun(!ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, data));
        data = ov_value_free(data);

        // unchanged
        testrun(ov_dict_get(db->index.users, "bob"));
        testrun(2 == ov_dict_count(db->index.domains));
    }

    /* the ids of the data are its keys, references to entities which do
     * not exist are dropped, the state of users which do not exist too */
    ov_value *data = ov_value_json_decode(
        "{\"A\":{\"id\":\"other\",\"users\":{\"bob\":{\"id\":\"x\"}},"
        "\"roles\":{\"rA\":{\"users\":{\"bob\":null,\"gone\":null}}},"
        "\"loops\":{\"lA\":{\"roles\":{\"rA\":true,\"gone\":false}}}}}");
    testrun(data);
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, data));

    testrun(0 == strcmp("A", ov_value_get_string(ov_value_pointer_get(
                                 db->data.domains, "/A/id"))));
    testrun(0 == strcmp("bob", ov_value_get_string(ov_value_pointer_get(
                                   db->data.domains, "/A/users/bob/id"))));
    testrun(!ov_value_pointer_get(db->data.domains, "/A/roles/rA/users/gone"));
    testrun(ov_value_pointer_get(db->data.domains, "/A/roles/rA/users/bob"));
    testrun(!ov_value_pointer_get(db->data.domains, "/A/loops/lA/roles/gone"));
    testrun(!ov_value_object_get(db->data.state, "ghost"));
    testrun(10 == ov_vocs_db_get_volume(db, "bob", "rA", "lA"));

    testrun(!ov_vocs_db_dump(NULL, db));
    testrun(!ov_vocs_db_dump(stdout, NULL));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool count_scope(ov_value *scope, void *data) {

    size_t *count = data;
    if (!ov_value_is_object(scope))
        return false;

    (*count)++;
    return true;
}

static bool refuse_scope(ov_value *scope, void *data) {

    UNUSED(scope);
    size_t *count = data;
    (*count)++;
    return false;
}

/*----------------------------------------------------------------------------*/

static int check_index_helpers(void) {

    /* parents */
    ov_dict *parents = ov_dict_create(ov_dict_intptr_key_config(255));
    ov_value *child = ov_value_object();
    ov_value *parent = ov_value_object();
    testrun(parents && child && parent);

    // nothing to set is fine, and sets nothing
    testrun(index_set_parent(NULL, child, parent));
    testrun(index_set_parent(parents, NULL, parent));
    testrun(index_set_parent(parents, child, NULL));
    testrun(0 == ov_dict_count(parents));

    testrun(index_set_parent(parents, child, parent));
    testrun(1 == ov_dict_count(parents));

    db_index index = {.parents = parents};
    testrun(parent == ov_vocs_db_index_get_parent(&index, child));
    testrun(!ov_vocs_db_index_get_parent(&index, parent));
    testrun(!ov_vocs_db_index_get_parent(&index, NULL));
    testrun(!ov_vocs_db_index_get_parent(NULL, child));

    index.parents = NULL;
    testrun(!ov_vocs_db_index_get_parent(&index, child));

    parents = ov_dict_free(parents);

    /* ids */
    testrun(!ov_vocs_db_valid_id(NULL));
    testrun(!ov_vocs_db_valid_id(""));
    testrun(!ov_vocs_db_valid_id("."));
    testrun(!ov_vocs_db_valid_id(".."));
    testrun(!ov_vocs_db_valid_id(".name"));
    testrun(!ov_vocs_db_valid_id("config.json"));
    testrun(!ov_vocs_db_valid_id("CONFIG.JSON"));
    testrun(!ov_vocs_db_valid_id("a/b"));
    testrun(!ov_vocs_db_valid_id("a\\b"));
    testrun(!ov_vocs_db_valid_id("a\nb"));
    testrun(!ov_vocs_db_valid_id("a\x7f"));
    testrun(ov_vocs_db_valid_id("name.json"));
    testrun(ov_vocs_db_valid_id("user@domain"));
    testrun(ov_vocs_db_valid_id("a b"));

    char id[IMPL_ID_MAX + 2] = {0};
    memset(id, 'a', IMPL_ID_MAX);
    testrun(ov_vocs_db_valid_id(id));
    id[IMPL_ID_MAX] = 'a';
    testrun(!ov_vocs_db_valid_id(id));

    /* entities added: their id is their key */
    ov_dict *dict = ov_dict_create(ov_dict_string_key_config(255));
    testrun(dict);

    testrun(!index_add(NULL, dict, "a/b", child, OV_KEY_USER));
    testrun(!index_add(NULL, dict, NULL, child, OV_KEY_USER));
    testrun(!index_add(NULL, dict, "user", NULL, OV_KEY_USER));

    ov_value *string = ov_value_string("user");
    testrun(!index_add(NULL, dict, "user", string, OV_KEY_USER));
    string = ov_value_free(string);
    testrun(0 == ov_dict_count(dict));
    testrun(!ov_value_object_get(child, OV_KEY_ID));

    // without a dict the id is set only
    testrun(index_add(NULL, NULL, "user", child, OV_KEY_USER));
    testrun(0 == strcmp("user", ov_value_get_string(
                                    ov_value_object_get(child, OV_KEY_ID))));

    // an id which is not the key is replaced
    testrun(ov_value_object_set(parent, OV_KEY_ID, ov_value_string("other")));
    testrun(index_add(NULL, dict, "user", parent, OV_KEY_USER));
    testrun(0 == strcmp("user", ov_value_get_string(
                                    ov_value_object_get(parent, OV_KEY_ID))));
    testrun(parent == ov_dict_get(dict, "user"));

    testrun(ov_value_object_set(child, OV_KEY_ID, ov_value_number(5)));
    testrun(!index_add(NULL, dict, "user", child, OV_KEY_USER));

    // an id used twice is counted for the index
    db_index counted = {0};
    testrun(!index_add(&counted, dict, "user", child, OV_KEY_USER));
    testrun(1 == counted.duplicates);
    testrun(parent == ov_dict_get(dict, "user"));
    testrun(index_add(NULL, dict, "user2", child, OV_KEY_USER));
    testrun(0 == strcmp("user2", ov_value_get_string(
                                     ov_value_object_get(child, OV_KEY_ID))));
    testrun(2 == ov_dict_count(dict));

    dict = ov_dict_free(dict);
    child = ov_value_free(child);
    parent = ov_value_free(parent);

    /* callbacks without a key do nothing */
    ov_value *val = ov_value_json_decode(
        "{\"users\":{\"gone\":null},\"roles\":{\"gone\":true}}");
    testrun(val);

    struct index_section section = {0};
    testrun(index_entity(NULL, val, &section));

    struct index_projects_ctx pctx = {0};
    testrun(index_project(NULL, val, &pctx));

    struct index_domains_ctx dctx = {0};
    testrun(index_domain(NULL, val, &dctx));

    size_t count = 0;
    struct scope_walk walk = {.func = count_scope, .data = &count};
    testrun(walk_project(NULL, val, &walk));
    testrun(walk_domain(NULL, val, &walk));
    testrun(0 == count);

    struct prune prune = {0};
    testrun(collect_missing(NULL, val, &prune));
    testrun(!prune.out);

    testrun(prune_role(NULL, val, &index));
    testrun(prune_loop(NULL, val, &index));
    testrun(1 == ov_value_object_count(ov_value_object_get(val, OV_KEY_USERS)));
    testrun(1 == ov_value_object_count(ov_value_object_get(val, OV_KEY_ROLES)));

    /* ... and with one: members which do not exist are dropped */
    testrun(index_create(&index));
    testrun(prune_role("role", val, &index));
    testrun(0 == ov_value_object_count(ov_value_object_get(val, OV_KEY_USERS)));
    testrun(1 == ov_value_object_count(ov_value_object_get(val, OV_KEY_ROLES)));
    testrun(prune_loop("loop", val, &index));
    testrun(0 == ov_value_object_count(ov_value_object_get(val, OV_KEY_ROLES)));

    // members which are no object are left alone
    string = ov_value_string("members");
    testrun(prune_members(string, index.users));
    testrun(prune_members(NULL, index.users));
    string = ov_value_free(string);
    index_free(&index);
    testrun(!index.users && !index.parents);
    val = ov_value_free(val);

    /* an index without domains is an empty one */
    testrun(index_build(&index, NULL));
    testrun(index.domains && index.projects && index.users && index.roles &&
            index.loops && index.parents);
    testrun(0 == ov_dict_count(index.domains));
    index_free(&index);

    // domains which are no object
    val = ov_value_array();
    testrun(!index_build(&index, val));
    testrun(!index.domains && !index.parents);
    val = ov_value_free(val);

    /* every domain and project is a scope */
    testrun(ov_vocs_db_for_each_scope(NULL, count_scope, &count));
    testrun(0 == count);

    val = ov_value_json_decode(
        "{\"A\":{\"projects\":{\"p1\":{},\"p2\":{}}},\"B\":{},"
        "\"C\":{\"projects\":{\"p3\":{}}}}");
    testrun(val);
    testrun(ov_vocs_db_for_each_scope(val, count_scope, &count));
    testrun(6 == count);

    // stopped by the first which is refused
    count = 0;
    testrun(!ov_vocs_db_for_each_scope(val, refuse_scope, &count));
    testrun(1 == count);
    val = ov_value_free(val);

    val = ov_value_json_decode("{\"A\":{\"projects\":{\"p1\":7}}}");
    count = 0;
    testrun(!ov_vocs_db_for_each_scope(val, count_scope, &count));
    testrun(1 == count);
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_config_and_dump(void) {

    /* what is configured is kept, what is not is the default */
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(5000000 == db->config.timeout.ldap_request_usec);
    testrun(IMPL_DEFAULT_PASSWORD_LENGTH == db->config.password.length);

    /* nothing in it yet */
    FILE *stream = tmpfile();
    testrun(stream);
    testrun(ov_vocs_db_dump(stream, db));
    testrun(!ov_vocs_db_dump(NULL, db));
    testrun(!ov_vocs_db_dump(stream, NULL));

    char buffer[4000] = {0};
    rewind(stream);
    size_t bytes = fread(buffer, 1, sizeof(buffer) - 1, stream);
    testrun(0 < bytes);
    testrun(strstr(buffer, "DOMAINS ----->\n(null)\n"));
    testrun(strstr(buffer, "STATE ----->\n(null)\n"));
    testrun(strstr(buffer, "INDEX loops ----->"));
    fclose(stream);

    testrun(NULL == ov_vocs_db_free(db));

    ov_vocs_db_config config = {0};
    config.timeout.ldap_request_usec = 17;
    config.password.length = 8;

    db = ov_vocs_db_create(config);
    testrun(db);
    testrun(17 == db->config.timeout.ldap_request_usec);
    testrun(8 == db->config.password.length);

    testrun(two_domains(db));
    testrun(ov_vocs_db_set_state(db, "bob", "rA", "lA", OV_VOCS_RECV));

    stream = tmpfile();
    testrun(stream);
    testrun(ov_vocs_db_dump(stream, db));

    memset(buffer, 0, sizeof(buffer));
    rewind(stream);
    bytes = fread(buffer, 1, sizeof(buffer) - 1, stream);
    testrun(0 < bytes);
    testrun(!strstr(buffer, "(null)"));
    testrun(strstr(buffer, "alice"));
    testrun(strstr(buffer, "STATE ----->\n{"));
    fclose(stream);

    /* which entities exist */
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_DOMAIN, "A"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "bob"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_ROLE, "rA"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "lA"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_PROJECT, "A"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_DOMAIN, "bob"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "A"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_ROLE, "lA"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_LOOP, "rA"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_ENTITY_ERROR, "A"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_DOMAIN, NULL));
    testrun(!ov_vocs_db_entity_exists(NULL, OV_VOCS_DB_DOMAIN, "A"));

    ov_value *no_db = ov_value_object();
    testrun(!ov_vocs_db_entity_exists((ov_vocs_db *)no_db, OV_VOCS_DB_DOMAIN,
                                      "A"));
    testrun(no_db == (ov_value *)ov_vocs_db_free((ov_vocs_db *)no_db));
    no_db = ov_value_free(no_db);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "pA",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "A"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_PROJECT, "pA"));

    // errors are taken for "exists"
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_ENTITY_ERROR,
                                              "nothing"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, NULL));
    testrun(ov_vocs_db_check_entity_id_exists(NULL, OV_VOCS_DB_USER, "x"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "x"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_DOMAIN, "x"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_PROJECT, "x"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_ROLE, "x"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_LOOP, "x"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_PROJECT, "pA"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_DOMAIN, "B"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_ROLE, "rB"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_LOOP, "lB"));

    testrun(ov_vocs_db_check_id_exists(db, "A"));
    testrun(ov_vocs_db_check_id_exists(db, "pA"));
    testrun(ov_vocs_db_check_id_exists(db, "eve"));
    testrun(ov_vocs_db_check_id_exists(db, "rB"));
    testrun(ov_vocs_db_check_id_exists(db, "lC"));
    testrun(!ov_vocs_db_check_id_exists(db, "nothing"));
    testrun(ov_vocs_db_check_id_exists(db, NULL));
    testrun(ov_vocs_db_check_id_exists(NULL, "nothing"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_persistance_of_db(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loop);
    testrun(db);
    testrun(two_domains(db));
    testrun(ov_vocs_db_set_state(db, "bob", "rA", "lA", OV_VOCS_RECV));

    char root[PATH_MAX] = "/tmp/ov_vocs_db_core_test.XXXXXX";
    testrun(mkdtemp(root));

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/state.json", root);

    // without a persistance there is nothing to do
    testrun(!ov_vocs_db_save_state(NULL));
    testrun(ov_vocs_db_save_state(db));
    testrun(0 != access(path, F_OK));

    ov_vocs_db_persistance_config config = {.loop = loop, .db = db};
    strncpy(config.path, root, PATH_MAX - 1);

    ov_vocs_db_persistance *persistance = ov_vocs_db_persistance_create(config);
    testrun(persistance);

    /* a persistance is detached, if it is the one of the DB */
    ov_vocs_db_persistance *other = (ov_vocs_db_persistance *)root;

    testrun(ov_vocs_db_set_persistance(db, persistance));
    testrun(persistance == db->persistance);

    ov_vocs_db_i_detach_persistance(NULL, persistance);
    ov_vocs_db_i_detach_persistance(db, NULL);
    ov_vocs_db_i_detach_persistance((ov_vocs_db *)persistance, persistance);
    ov_vocs_db_i_detach_persistance(db, other);
    testrun(persistance == db->persistance);

    ov_vocs_db_i_detach_persistance(db, persistance);
    testrun(!db->persistance);
    testrun(ov_vocs_db_save_state(db));
    testrun(0 != access(path, F_OK));

    /* the state is saved with the persistance set */
    testrun(ov_vocs_db_set_persistance(db, persistance));
    testrun(ov_vocs_db_save_state(db));
    testrun(0 == access(path, F_OK));
    testrun(0 == unlink(path));
    testrun(ov_vocs_db_persistance_save(persistance));
    testrun(0 == access(path, F_OK));
    testrun(0 == unlink(path));

    /* the DB freed: its persistance has nothing to save any more */
    testrun(NULL == ov_vocs_db_free(db));
    testrun(!ov_vocs_db_persistance_save(persistance));
    testrun(!ov_vocs_db_persistance_save_state(persistance));
    testrun(0 != access(path, F_OK));

    testrun(NULL == ov_vocs_db_persistance_free(persistance));

    /* the persistance freed: the DB has none any more */
    db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));
    testrun(ov_vocs_db_set_state(db, "bob", "rA", "lA", OV_VOCS_RECV));

    config.db = db;
    persistance = ov_vocs_db_persistance_create(config);
    testrun(persistance);
    testrun(ov_vocs_db_set_persistance(db, persistance));
    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    testrun(!db->persistance);
    testrun(ov_vocs_db_save_state(db));
    testrun(0 != access(path, F_OK));

    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Ids of domains, and of projects of a domain, are names of directories of
 * the persistance: one which differs from another only in case is refused
 * (a file system without case took both for one, every save failed), ones
 * loaded are kept. */
int check_case_collisions(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "D",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "d",
                                      OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "D2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "P",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "D"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "p",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "D"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "P",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "D2"));
    // another directory: no collision
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "pp",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "D2"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "Pp2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "D"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "PP2",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "D"));

    // users, roles, loops are no directories: their case is theirs
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "U",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "D"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "u",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "D"));

    testrun(!db->index.case_collisions);
    testrun(!ov_dict_get(db->index.domains, "d"));
    testrun(!ov_dict_get(db->index.projects, "p"));

    /* Loaded with collisions (e.g. of a file system with case): kept, a
     * change which adds none is taken, one which adds one is not. */

    ov_value *data = ov_value_json_decode(
        "{\"A\":{\"id\":\"A\"},\"a\":{\"id\":\"a\"},"
        "\"B\":{\"id\":\"B\",\"projects\":{\"X\":{\"id\":\"X\"},"
        "\"x\":{\"id\":\"x\"}}}}");
    testrun(data);
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, data));
    testrun(4 == ov_dict_count(db->index.case_collisions));
    testrun(ov_dict_is_set(db->index.case_collisions, "A"));
    testrun(ov_dict_is_set(db->index.case_collisions, "a"));
    testrun(ov_dict_is_set(db->index.case_collisions, "B/X"));
    testrun(ov_dict_is_set(db->index.case_collisions, "B/x"));
    testrun(ov_dict_get(db->index.domains, "a"));
    testrun(ov_dict_get(db->index.projects, "x"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "Y",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "B"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "y",
                                      OV_VOCS_DB_SCOPE_DOMAIN, "B"));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "b",
                                      OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(4 == ov_dict_count(db->index.case_collisions));

    // one of them deleted: fewer, and not to be created again
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_DOMAIN, "a"));
    testrun(2 == ov_dict_count(db->index.case_collisions));
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "a",
                                      OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    // replaced by somebody (ov_vocs_db_i_replace_auth): none added
    data = ov_value_json_decode(
        "{\"A\":{\"id\":\"A\"},\"a\":{\"id\":\"a\"},"
        "\"B\":{\"id\":\"B\",\"projects\":{\"X\":{\"id\":\"X\"},"
        "\"x\":{\"id\":\"x\"}}}}");
    testrun(data);
    testrun(!ov_vocs_db_i_replace_auth(db, data));
    data = ov_value_free(data);
    testrun(!ov_dict_get(db->index.domains, "a"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* One collision removed and another one added: as many as before, but the new
 * one was taken */
int check_case_collisions_swapped(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    ov_value *data = ov_value_json_decode(
        "{\"d\":{\"id\":\"d\",\"projects\":{\"pa\":{},\"PA\":{},\"pb\":{}}},"
        "\"e\":{},\"E\":{}}");
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, data));

    ov_value *swap =
        ov_value_json_decode("{\"pa\":{},\"pb\":{},\"PB\":{}}");
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "d",
                                          OV_KEY_PROJECTS, swap));
    testrun(0 == strcmp(OV_VOCS_DB_REFUSED_CASE, ov_vocs_db_refused(db)));
    testrun(!ov_dict_get(db->index.projects, "PB"));
    testrun(ov_dict_get(db->index.projects, "PA"));
    swap = ov_value_free(swap);

    // another spelling of the same id is a new one
    swap = ov_value_json_decode("{\"pa\":{},\"Pa\":{},\"pb\":{}}");
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "d",
                                          OV_KEY_PROJECTS, swap));
    swap = ov_value_free(swap);

    // the ones there are kept, without them it is taken
    swap = ov_value_json_decode("{\"PA\":{},\"pa\":{},\"pc\":{}}");
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "d",
                                         OV_KEY_PROJECTS, swap));
    testrun(!ov_vocs_db_refused(db));
    testrun(!ov_vocs_db_refused(NULL));
    swap = ov_value_free(swap);

    // the same with all of the data (ov_vocs_db_i_replace_auth)
    const char *refused[] = {
        "{\"d\":{},\"D\":{},\"e\":{}}",
        "{\"d\":{\"projects\":{\"pc\":{},\"PC\":{}}},\"e\":{}}",
        "{\"e\":{\"projects\":{\"pa\":{},\"PA\":{}}}}", // another domain
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        data = ov_value_json_decode(refused[i]);
        testrun(data);
        testrun(!ov_vocs_db_i_replace_auth(db, data));
        testrun(0 == strcmp(OV_VOCS_DB_REFUSED_CASE, ov_vocs_db_refused(db)));
        data = ov_value_free(data);
    }

    data = ov_value_json_decode(
        "{\"d\":{\"projects\":{\"pa\":{},\"PA\":{}}},\"E\":{},\"e\":{}}");
    testrun(ov_vocs_db_i_replace_auth(db, data));
    testrun(!ov_vocs_db_refused(db));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What is refused at a change is not told to be free, or OK, before */
int check_case_of_checks(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(ov_vocs_db_inject(
        db, OV_VOCS_DB_TYPE_AUTH,
        ov_value_json_decode("{\"d\":{\"projects\":{\"pa\":{},\"q\":{},"
                             "\"Q\":{}},\"users\":{\"bob\":{}},"
                             "\"loops\":{\"l\":{}}}}")));

    testrun(ov_vocs_db_check_id_exists(db, "pa"));
    testrun(ov_vocs_db_check_id_exists(db, "PA"));
    testrun(ov_vocs_db_check_id_exists(db, "D"));
    testrun(!ov_vocs_db_check_id_exists(db, "pab"));
    testrun(!ov_vocs_db_check_id_exists(db, "P"));
    // no directory: its case is its own
    testrun(!ov_vocs_db_check_id_exists(db, "BOB"));
    testrun(ov_vocs_db_check_id_exists(db, NULL));

    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_PROJECT, "Pa"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_DOMAIN, "D"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_DOMAIN, "PA"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "BOB"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_LOOP, "L"));

    // exactly this one, still
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_PROJECT, "PA"));

    const char *item[] = {
        "{\"projects\":{\"pa\":{},\"PA\":{}}}",
        "{\"projects\":{\"n\":{},\"N\":{}}}",
        "{\"projects\":{\"pa\":{},\"q\":{},\"Q\":{}}}", // there already
        "{\"projects\":{\"PA\":{}}}",                    // instead of pa
    };

    for (size_t i = 0; i < sizeof(item) / sizeof(item[0]); i++) {

        ov_value *val = ov_value_json_decode(item[i]);
        ov_value *errors = NULL;
        testrun(val);

        const bool ok = (2 <= i);
        testrun(ok == ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "d",
                                                    val, &errors));
        testrun(ok == (NULL == errors));
        if (!ok) {
            testrun(1 == ov_value_object_count(errors));
            const ov_value *text = ov_value_object_get(errors, i ? "N" : "PA");
            if (!text)
                text = ov_value_object_get(errors, i ? "n" : "pa");
            testrun(text);
            testrun(0 == strcmp(OV_VOCS_DB_REFUSED_CASE,
                                ov_value_get_string(text)));
        }
        errors = ov_value_free(errors);

        // as the change does
        testrun(ok == ov_vocs_db_update_entity_item(db, OV_VOCS_DB_DOMAIN, "d",
                                                    val, NULL));
        val = ov_value_free(val);
    }

    // a domain which is not there yet
    ov_value *val = ov_value_object();
    ov_value *errors = NULL;
    testrun(!ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "D", val,
                                           &errors));
    testrun(ov_value_object_get(errors, "D"));
    errors = ov_value_free(errors);
    testrun(ov_vocs_db_verify_entity_item(db, OV_VOCS_DB_DOMAIN, "d2", val,
                                          &errors));
    testrun(!errors);
    val = ov_value_free(val);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Data which is refused stays the one of the caller, as it was: the users of
 * LDAP with a reserved name were taken out of it */
int check_inject_refused_unchanged(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    ov_value *reserved = ov_value_json_decode("[\"alice\"]");
    testrun(ov_vocs_db_set_ldap_reserved_users(db, reserved));
    reserved = ov_value_free(reserved);

#define USERS "\"users\":{\"alice\":{\"id\":\"alice\",\"ldap\":true}}"
#define ROLES                                                                  \
    "\"roles\":{\"r\":{\"id\":\"r\",\"users\":{\"alice\":true}}}"

    // a role used twice: refused
    ov_value *data = ov_value_json_decode(
        "{\"d\":{\"id\":\"d\"," USERS "," ROLES "},"
        "\"e\":{\"id\":\"e\"," ROLES "}}");
    ov_value *copy = ov_value_clone(data);
    testrun(data);
    testrun(!ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, data));
    testrun(ov_value_equals(data, copy));
    data = ov_value_free(data);
    copy = ov_value_free(copy);

    // by one of the checks of a change
    data = ov_value_json_decode("{\"d\":{\"id\":\"d\"," USERS "," ROLES
                                "},\"D\":{\"id\":\"D\"}}");
    copy = ov_value_clone(data);
    testrun(!ov_vocs_db_i_replace_auth(db, data));
    testrun(ov_value_equals(data, copy));
    copy = ov_value_free(copy);

    // taken: dropped, with its references
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, data));
    testrun(!ov_dict_get(db->index.users, "alice"));
    testrun(!ov_value_pointer_get(db->data.domains, "/d/users/alice"));
    testrun(!ov_value_pointer_get(db->data.domains, "/d/roles/r/users/alice"));

#undef USERS
#undef ROLES
    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The log tells where an id is which keeps ov_cc from its start */
/* The state of a role or loop goes with it: a new one with its id got it */
int check_state_of_deleted(void) {

    const char *auth =
        "{\"d\":{\"id\":\"d\",\"users\":{\"u\":{\"id\":\"u\"}},"
        "\"roles\":{\"r\":{\"id\":\"r\",\"users\":{\"u\":null}},"
        "\"r2\":{\"id\":\"r2\",\"users\":{\"u\":null}}},"
        "\"loops\":{\"l\":{\"id\":\"l\",\"roles\":{\"r\":true,\"r2\":true}},"
        "\"l2\":{\"id\":\"l2\",\"roles\":{\"r\":true,\"r2\":true}}},"
        "\"projects\":{\"p\":{\"id\":\"p\","
        "\"roles\":{\"pr\":{\"id\":\"pr\",\"users\":{\"u\":null}}},"
        "\"loops\":{\"pl\":{\"id\":\"pl\",\"roles\":{\"r\":true}}}}}},"
        "\"e\":{\"id\":\"e\","
        "\"loops\":{\"el\":{\"id\":\"el\",\"roles\":{\"r\":true}}}}}";

    const char *state =
        "{\"u\":{\"r\":{\"l\":{\"state\":\"send\"},\"l2\":{\"state\":\"recv\"},"
        "\"pl\":{\"state\":\"recv\"},\"el\":{\"state\":\"recv\"},"
        "\"gone\":{\"state\":\"send\"}},"
        "\"r2\":{\"l\":{\"state\":\"recv\"}},"
        "\"pr\":{\"l\":{\"state\":\"recv\"}},"
        "\"gone\":{\"l\":{\"state\":\"send\"}},"
        "\"data\":{\"any\":{\"thing\":1}}},"
        "\"other\":{\"r\":{\"l\":{\"state\":\"recv\"}}}}";

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    // pruned with the load
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH,
                              ov_value_json_decode(auth)));
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_STATE,
                              ov_value_json_decode(state)));

    const ov_value *now = db->data.state;
    testrun(!ov_value_pointer_get(now, "/other"));
    testrun(!ov_value_pointer_get(now, "/u/gone"));
    testrun(!ov_value_pointer_get(now, "/u/r/gone"));
    testrun(4 == ov_value_object_count(ov_value_pointer_get(now, "/u/r")));
    testrun(ov_value_pointer_get(now, "/u/r2/l"));
    testrun(ov_value_pointer_get(now, "/u/data/any/thing"));

    // a loop: of each role
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_LOOP, "l"));
    testrun(!ov_value_pointer_get(now, "/u/r/l"));
    testrun(!ov_value_pointer_get(now, "/u/r2/l"));
    testrun(ov_value_pointer_get(now, "/u/r/l2"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "l",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "e"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_state(db, "u", "r", "l"));

    // a role
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_ROLE, "r2"));
    testrun(!ov_value_pointer_get(now, "/u/r2"));

    // with their project, their domain
    testrun(ov_value_pointer_get(now, "/u/pr"));
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_PROJECT, "p"));
    testrun(!ov_value_pointer_get(now, "/u/pr"));
    testrun(!ov_value_pointer_get(now, "/u/r/pl"));
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_DOMAIN, "e"));
    testrun(!ov_value_pointer_get(now, "/u/r/el"));

    testrun(1 == ov_value_object_count(ov_value_pointer_get(now, "/u/r")));
    testrun(OV_VOCS_RECV == ov_vocs_db_get_state(db, "u", "r", "l2"));
    testrun(ov_value_pointer_get(now, "/u/data/any/thing"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_scope_names(void) {

    db_index index = {0};
    char name[SCOPE_NAME_MAX] = {0};

    ov_value *domains = ov_value_json_decode(
        "{\"D\":{\"users\":{\"u\":{}},"
        "\"projects\":{\"P\":{\"users\":{\"v\":{}}}}}}");
    testrun(domains);
    testrun(index_build(&index, domains));

    testrun(0 == strcmp("domain D",
                        scope_name(&index,
                                   ov_value_pointer_get(domains, "/D/users"),
                                   name, sizeof(name))));
    testrun(0 == strcmp("project P of domain D",
                        scope_name(&index,
                                   ov_value_pointer_get(
                                       domains, "/D/projects/P/users"),
                                   name, sizeof(name))));
    testrun(0 == strcmp("domain D",
                        scope_name(&index,
                                   ov_value_pointer_get(domains, "/D/projects"),
                                   name, sizeof(name))));
    testrun(0 == strcmp("the DB",
                        scope_name(&index, domains, name, sizeof(name))));

    index_free(&index);
    domains = ov_value_free(domains);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(check_scope_names);
    testrun_test(check_state_of_deleted);

    testrun_test(test_ov_vocs_db_create);
    testrun_test(test_ov_vocs_db_cast);
    testrun_test(test_ov_vocs_db_free);
    testrun_test(test_ov_vocs_db_dump);
    testrun_test(test_ov_vocs_db_inject);
    testrun_test(test_ov_vocs_db_eject);
    testrun_test(check_index_consistent);
    testrun_test(check_deleted_references);
    testrun_test(test_security_and_bug_regressions);
    testrun_test(check_threads);
    testrun_test(check_config_from_value);
    testrun_test(check_entity_strings_and_index);
    testrun_test(check_inject_invalid);
    testrun_test(check_index_helpers);
    testrun_test(check_config_and_dump);
    testrun_test(check_persistance_of_db);
    testrun_test(check_case_collisions);
    testrun_test(check_case_collisions_swapped);
    testrun_test(check_case_of_checks);
    testrun_test(check_inject_refused_unchanged);

    return testrun_counter;
}

testrun_run(all_tests);
