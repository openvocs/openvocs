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
        @file           ov_vocs_db_auth_test.c
        @author         Markus Töpfer

        @ingroup        ov_vocs_db

        ------------------------------------------------------------------------
*/
#include <ov_auth/ov_password.h>

/* The checks of a password asked for: a refusal takes the time of the
 * parameters given, see check_padded of ov_password_test.c */
static size_t padded_calls = 0;
static size_t padded_known = 0;
static uint32_t padded_workfactor = 0;
static size_t padded_length = 0;
static size_t hashes_created = 0;

static bool counted_padded(const char *password, const ov_value *input,
                           ov_password_hash_parameter params, size_t length) {

    padded_calls++;
    if (input)
        padded_known++;
    padded_workfactor = params.workfactor;
    padded_length = length;
    return ov_password_is_valid_padded(password, input, params, length);
}

static ov_value *counted_hash(const char *password,
                              ov_password_hash_parameter params,
                              size_t length) {

    hashes_created++;
    return ov_password_hash(password, params, length);
}

#define ov_password_is_valid_padded counted_padded
#define ov_password_hash counted_hash
#include "ov_vocs_db_auth.c"
#undef ov_password_is_valid_padded
#undef ov_password_hash
#include "ov_vocs_db_test_helper.h"
#include <ov_test/testrun.h>

int test_ov_vocs_db_set_password(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // ov_vocs_db_dump(stdout, db);

    ov_value *user = ov_dict_get(db->index.users, "user11");
    testrun(user);
    testrun(1 == ov_value_object_count(user));
    testrun(ov_value_pointer_get(user, "/id"));

    testrun(!ov_vocs_db_set_password(NULL, NULL, NULL));
    testrun(!ov_vocs_db_set_password(NULL, "user11", "pass"));
    testrun(!ov_vocs_db_set_password(db, NULL, "pass"));
    testrun(!ov_vocs_db_set_password(db, "user11", NULL));

    testrun(ov_vocs_db_set_password(db, "user11", "pass"));

    testrun(2 == ov_value_object_count(user));
    testrun(ov_value_pointer_get(user, "/id"));
    testrun(ov_value_pointer_get(user, "/password"));

    testrun(ov_vocs_db_authenticate(db, "user11", "pass"));

    db->config.password.params.workfactor = 2048;
    db->config.password.params.blocksize = 16;
    db->config.password.params.parallel = 32;

    testrun(ov_vocs_db_set_password(db, "user11", "pass"));
    testrun(ov_vocs_db_authenticate(db, "user11", "pass"));

    db->config.password.params.workfactor = 0;
    db->config.password.params.blocksize = 0;
    db->config.password.params.parallel = 0;

    testrun(ov_vocs_db_authenticate(db, "user11", "pass"));

    testrun(ov_vocs_db_set_password(db, "user11", "pass1"));
    testrun(!ov_vocs_db_authenticate(db, "user11", "pass"));
    testrun(ov_vocs_db_authenticate(db, "user11", "pass1"));

    // ov_vocs_db_dump(stdout, db);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_authenticate(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // ov_vocs_db_dump(stdout, db);

    ov_value *user = ov_dict_get(db->index.users, "user11");
    testrun(user);
    testrun(1 == ov_value_object_count(user));
    testrun(ov_value_pointer_get(user, "/id"));

    // no password set

    testrun(!ov_vocs_db_authenticate(db, "user11", "pass"));

    testrun(ov_vocs_db_set_password(db, "user11", "pass"));

    testrun(!ov_vocs_db_authenticate(NULL, NULL, NULL));
    testrun(!ov_vocs_db_authenticate(NULL, "user11", "pass"));
    testrun(!ov_vocs_db_authenticate(db, NULL, "pass"));
    testrun(!ov_vocs_db_authenticate(db, "user11", NULL));

    testrun(ov_vocs_db_authenticate(db, "user11", "pass"));
    testrun(!ov_vocs_db_authenticate(db, "user11", "pass1"));
    testrun(!ov_vocs_db_authenticate(db, "user11", "Pass"));
    testrun(!ov_vocs_db_authenticate(db, "user11", "pas"));
    testrun(!ov_vocs_db_authenticate(db, "user11", "PASS"));
    testrun(!ov_vocs_db_authenticate(db, "user11", "pss"));

    // ov_vocs_db_dump(stdout, db);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_authorize(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // ov_vocs_db_dump(stdout, db);

    testrun(ov_vocs_db_authorize(db, "user31", "role31"));

    testrun(!ov_vocs_db_authorize(NULL, "user31", "role31"));
    testrun(!ov_vocs_db_authorize(db, NULL, "role31"));
    testrun(!ov_vocs_db_authorize(db, "user31", NULL));
    testrun(!ov_vocs_db_authorize(db, "user31", "role32"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

int test_ov_vocs_db_get_permission(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // ov_vocs_db_dump(stdout, db);

    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, "role22", "loop11"));
    testrun(OV_VOCS_RECV == ov_vocs_db_get_permission(db, "role21", "loop11"));
    testrun(OV_VOCS_RECV == ov_vocs_db_get_permission(db, "role31", "loop11"));
    testrun(OV_VOCS_SEND == ov_vocs_db_get_permission(db, "role11", "loop11"));
    testrun(OV_VOCS_SEND == ov_vocs_db_get_permission(db, "role12", "loop11"));

    testrun(OV_VOCS_NONE ==
            ov_vocs_db_get_permission(NULL, "role12", "loop11"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, NULL, "loop11"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, "role12", NULL));

    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, "role12", "unknown"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, "unknown", "loop11"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_authorize_project_admin(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // create some project admin
    ov_value *out = ov_value_object();
    ov_value *adm = ov_value_object();
    ov_value *usr = ov_value_object();
    ov_value *val = ov_value_null();
    ov_value_object_set(out, OV_KEY_ADMIN, adm);
    ov_value_object_set(adm, OV_KEY_USERS, usr);
    ov_value_object_set(usr, "user11", val);
    ov_value_object_set(usr, "user12", ov_value_null());
    ov_value_object_set(usr, "user13", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project1",
                                         OV_KEY_ROLES, out));

    // create some other project admins

    ov_value_object_del(usr, "user11");
    ov_value_object_del(usr, "user12");
    ov_value_object_del(usr, "user13");

    ov_value_object_set(usr, "user21", ov_value_null());
    ov_value_object_set(usr, "user22", ov_value_null());
    ov_value_object_set(usr, "user23", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project2",
                                         OV_KEY_ROLES, out));

    // create some domain admins

    ov_value_object_del(usr, "user21");
    ov_value_object_del(usr, "user22");
    ov_value_object_del(usr, "user23");

    ov_value_object_set(usr, "user11", ov_value_null());
    ov_value_object_set(usr, "user21", ov_value_null());
    ov_value_object_set(usr, "user31", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain1",
                                         OV_KEY_ROLES, out));

    out = ov_value_free(out);

    // ov_vocs_db_dump(stdout, db);

    testrun(ov_vocs_db_authorize_project_admin(db, "user11", "project1"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user12", "project1"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user13", "project1"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user21", "project2"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user22", "project2"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user23", "project2"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user21", "project1"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user31", "project1"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "user11", "project2"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user21", "project1"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "user22", "project1"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "user23", "project1"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_authorize_domain_admin(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // create some project admin
    ov_value *out = ov_value_object();
    ov_value *adm = ov_value_object();
    ov_value *usr = ov_value_object();
    ov_value *val = ov_value_null();
    ov_value_object_set(out, OV_KEY_ADMIN, adm);
    ov_value_object_set(adm, OV_KEY_USERS, usr);
    ov_value_object_set(usr, "user11", val);
    ov_value_object_set(usr, "user12", ov_value_null());
    ov_value_object_set(usr, "user13", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project1",
                                         OV_KEY_ROLES, out));

    // create some other project admins

    ov_value_object_del(usr, "user11");
    ov_value_object_del(usr, "user12");
    ov_value_object_del(usr, "user13");

    ov_value_object_set(usr, "user21", ov_value_null());
    ov_value_object_set(usr, "user22", ov_value_null());
    ov_value_object_set(usr, "user23", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project2",
                                         OV_KEY_ROLES, out));

    // create some domain admins

    ov_value_object_del(usr, "user21");
    ov_value_object_del(usr, "user22");
    ov_value_object_del(usr, "user23");

    ov_value_object_set(usr, "user11", ov_value_null());
    ov_value_object_set(usr, "user21", ov_value_null());
    ov_value_object_set(usr, "user31", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain1",
                                         OV_KEY_ROLES, out));

    out = ov_value_free(out);

    // ov_vocs_db_dump(stdout, db);

    testrun(ov_vocs_db_authorize_domain_admin(db, "user11", "domain1"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user12", "domain1"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user13", "domain1"));
    testrun(ov_vocs_db_authorize_domain_admin(db, "user21", "domain1"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user22", "domain1"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user23", "domain1"));
    testrun(ov_vocs_db_authorize_domain_admin(db, "user31", "domain1"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_get_admin_domains(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // create some project admin
    ov_value *out = ov_value_object();
    ov_value *adm = ov_value_object();
    ov_value *usr = ov_value_object();
    ov_value *val = ov_value_null();
    ov_value_object_set(out, OV_KEY_ADMIN, adm);
    ov_value_object_set(adm, OV_KEY_USERS, usr);
    ov_value_object_set(usr, "user11", val);
    ov_value_object_set(usr, "user12", ov_value_null());
    ov_value_object_set(usr, "user13", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project1",
                                         OV_KEY_ROLES, out));

    // create some other project admins

    ov_value_object_set(usr, "user21", ov_value_null());
    ov_value_object_set(usr, "user22", ov_value_null());
    ov_value_object_set(usr, "user23", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project2",
                                         OV_KEY_ROLES, out));

    // create some domain admins

    ov_value_object_del(usr, "user11");
    ov_value_object_del(usr, "user12");
    ov_value_object_del(usr, "user13");
    ov_value_object_del(usr, "user21");
    ov_value_object_del(usr, "user22");
    ov_value_object_del(usr, "user23");

    ov_value_object_set(usr, "user11", ov_value_null());
    ov_value_object_set(usr, "user21", ov_value_null());
    ov_value_object_set(usr, "user31", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain1",
                                         OV_KEY_ROLES, out));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain2",
                                         OV_KEY_ROLES, out));

    out = ov_value_free(out);

    // ov_vocs_db_dump(stdout, db);

    out = ov_vocs_db_get_admin_domains(db, "user11");
    testrun(out);
    testrun(2 == ov_value_array_count(out));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_domains(db, "user22");
    testrun(out);
    testrun(0 == ov_value_array_count(out));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_domains(db, "user23");
    testrun(out);
    testrun(0 == ov_value_array_count(out));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_domains(db, "user21");
    testrun(out);
    testrun(2 == ov_value_array_count(out));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_get_admin_projects(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // create some project admin
    ov_value *out = ov_value_object();
    ov_value *adm = ov_value_object();
    ov_value *usr = ov_value_object();
    ov_value *val = ov_value_null();
    ov_value_object_set(out, OV_KEY_ADMIN, adm);
    ov_value_object_set(adm, OV_KEY_USERS, usr);
    ov_value_object_set(usr, "user11", val);
    ov_value_object_set(usr, "user12", ov_value_null());
    ov_value_object_set(usr, "user13", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project1",
                                         OV_KEY_ROLES, out));

    // create some other project admins

    ov_value_object_set(usr, "user21", ov_value_null());
    ov_value_object_set(usr, "user22", ov_value_null());
    ov_value_object_set(usr, "user23", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project2",
                                         OV_KEY_ROLES, out));

    // create some domain admins

    ov_value_object_del(usr, "user11");
    ov_value_object_del(usr, "user12");
    ov_value_object_del(usr, "user13");
    ov_value_object_del(usr, "user21");
    ov_value_object_del(usr, "user22");
    ov_value_object_del(usr, "user23");

    ov_value_object_set(usr, "user11", ov_value_null());
    ov_value_object_set(usr, "user21", ov_value_null());
    ov_value_object_set(usr, "user31", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain1",
                                         OV_KEY_ROLES, out));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain2",
                                         OV_KEY_ROLES, out));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "domain3",
                                         OV_KEY_ROLES, out));

    out = ov_value_free(out);

    // ov_vocs_db_dump(stdout, db);

    out = ov_vocs_db_get_admin_projects(db, "user11");
    testrun(out);
    testrun(3 == ov_value_object_count(out));
    val = ov_value_object_get(out, "project1");
    testrun(val);
    testrun(3 == ov_value_object_count(val));
    testrun(ov_value_object_get(val, OV_KEY_ID));
    testrun(ov_value_object_get(val, OV_KEY_NAME));
    testrun(ov_value_object_get(val, OV_KEY_DOMAIN));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_projects(db, "user22");
    testrun(out);
    testrun(1 == ov_value_object_count(out));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_projects(db, "user23");
    testrun(out);
    testrun(1 == ov_value_object_count(out));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_projects(db, "user12");
    testrun(out);
    testrun(2 == ov_value_object_count(out));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_projects(db, "user13");
    testrun(out);
    testrun(2 == ov_value_object_count(out));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_projects(db, "user21");
    testrun(out);
    testrun(3 == ov_value_object_count(out));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_projects(db, "user32");
    testrun(out);
    testrun(0 == ov_value_object_count(out));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

int check_admin_role(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "admin",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain1"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "admin",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "domain2"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "admin",
                                     OV_VOCS_DB_SCOPE_PROJECT, "project1"));

    testrun(ov_vocs_db_add_domain_admin(db, "domain1", "user11"));
    testrun(ov_vocs_db_add_domain_admin(db, "domain2", "user11"));
    testrun(ov_vocs_db_add_domain_admin(db, "domain1", "user31"));

    testrun(ov_vocs_db_authorize_domain_admin(db, "user11", "domain1"));
    testrun(ov_vocs_db_authorize_domain_admin(db, "user11", "domain2"));
    testrun(ov_vocs_db_authorize_domain_admin(db, "user31", "domain1"));

    // takes the lock of the DB itself, with or without the caller holding it
    testrun(!ov_vocs_db_is_admin(NULL, "user11"));
    testrun(!ov_vocs_db_is_admin(db, NULL));
    testrun(ov_vocs_db_is_admin(db, "user11"));
    testrun(!ov_vocs_db_is_admin(db, "user12"));
    testrun(ov_vocs_db_lock(db));
    testrun(ov_vocs_db_is_admin(db, "user31"));
    testrun(ov_vocs_db_unlock(db));

    testrun(ov_vocs_db_add_project_admin(db, "project1", "user12"));
    testrun(ov_vocs_db_add_project_admin(db, "project1", "user21"));
    testrun(ov_vocs_db_add_project_admin(db, "project2", "user21"));

    testrun(ov_vocs_db_authorize_project_admin(db, "user12", "project1"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user21", "project1"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user21", "project2"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user11", "project1"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user31", "project1"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user11", "project2"));

    // ov_vocs_db_dump(stdout, db);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

static int check_no_account_takeover(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));
    testrun(ov_vocs_db_set_password(db, "bob", "secret"));

    /* eve, admin of B, takes bob of A: the index pointed to B's copy, its
     * password was the one set by eve */
    ov_value *users = ov_value_json_decode("{\"eve\":{},\"bob\":{}}");
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_DOMAIN, "B",
                                          OV_KEY_USERS, users));
    users = ov_value_free(users);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "pB",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "B"));

    users = ov_value_json_decode("{\"bob\":{\"password\":{\"hash\":\"x\"}}}");
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "pB",
                                          OV_KEY_USERS, users));
    users = ov_value_free(users);

    // passwords are set with set_password only
    ov_value *pass = ov_value_object();
    testrun(!ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "bob",
                                          OV_KEY_PASSWORD, pass));
    pass = ov_value_free(pass);

    testrun(ov_vocs_db_authenticate(db, "bob", "secret"));

    ov_vocs_db_parent parent =
        ov_vocs_db_get_parent(db, OV_VOCS_DB_USER, "bob");
    testrun(OV_VOCS_DB_SCOPE_DOMAIN == parent.scope);
    testrun(0 == strcmp("A", parent.id));
    ov_vocs_db_parent_clear(&parent);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

static int check_admin_roles_scoped(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    /* A second admin role replaced the first, all admins gone */
    testrun(!ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, OV_KEY_ADMIN,
                                      OV_VOCS_DB_SCOPE_DOMAIN, "A"));
    testrun(ov_vocs_db_authorize_domain_admin(db, "alice", "A"));

    /* "admin" was the admin role indexed last */
    testrun(ov_vocs_db_authorize(db, "alice", OV_KEY_ADMIN));
    testrun(ov_vocs_db_authorize(db, "eve", OV_KEY_ADMIN));
    testrun(!ov_vocs_db_authorize(db, "bob", OV_KEY_ADMIN));

    /* ... and gave the loops of all admin roles */
    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, OV_KEY_ADMIN, "lB"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, OV_KEY_ADMIN, "lA"));

    ov_value *out =
        ov_vocs_db_get_user_role_loops(db, "alice", OV_KEY_ADMIN);
    testrun(out);
    testrun(0 == ov_value_object_count(out));
    out = ov_value_free(out);

    out = ov_vocs_db_get_user_roles(db, "alice");
    testrun(ov_value_pointer_get(out, "/admin"));
    out = ov_value_free(out);

    out = ov_vocs_db_get_user_roles(db, "bob");
    testrun(!ov_value_pointer_get(out, "/admin"));
    testrun(ov_value_pointer_get(out, "/rA"));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

static int check_auth_invalid(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    // an empty password is none, unknown users have none
    testrun(!ov_vocs_db_set_password(db, "user11", ""));
    testrun(!ov_vocs_db_set_password(db, "nouser", "pass"));
    testrun(!ov_dict_get(db->index.users, "nouser"));
    testrun(!ov_value_pointer_get(ov_dict_get(db->index.users, "user11"),
                                  "/" OV_KEY_PASSWORD));

    bool known = true;
    testrun(!ov_vocs_db_get_password_hash(NULL, "user11", &known));
    testrun(!ov_vocs_db_get_password_hash(db, NULL, &known));
    testrun(!ov_vocs_db_get_password_hash(db, "user11", NULL));
    testrun(known);

    /* users without password get one dummy hash, the same every time */
    testrun(!db->dummy_password);
    ov_value *dummy = ov_vocs_db_get_password_hash(db, "nouser", &known);
    testrun(dummy);
    testrun(!known);
    testrun(db->dummy_password);

    known = true;
    ov_value *again = ov_vocs_db_get_password_hash(db, "user11", &known);
    testrun(!known);
    testrun(ov_value_equals(dummy, again));
    again = ov_value_free(again);

    // a password which is no hash is none
    ov_value *user12 = ov_dict_get(db->index.users, "user12");
    testrun(ov_value_object_set(user12, OV_KEY_PASSWORD,
                                ov_value_string("plain")));
    known = true;
    again = ov_vocs_db_get_password_hash(db, "user12", &known);
    testrun(!known);
    testrun(ov_value_equals(dummy, again));
    again = ov_value_free(again);
    dummy = ov_value_free(dummy);

    testrun(!ov_vocs_db_authenticate(NULL, "user11", "pass"));
    testrun(!ov_vocs_db_authenticate(db, NULL, "pass"));
    testrun(!ov_vocs_db_authenticate(db, "user11", NULL));
    testrun(!ov_vocs_db_authenticate(db, "user11", ""));
    testrun(!ov_vocs_db_authenticate(db, "user12", "plain"));

    testrun(!ov_vocs_db_authorize(NULL, "user31", "role31"));
    testrun(!ov_vocs_db_authorize(db, NULL, "role31"));
    testrun(!ov_vocs_db_authorize(db, "user31", NULL));
    testrun(ov_vocs_db_authorize(db, "user31", "role31"));
    testrun(!ov_vocs_db_authorize(db, "nouser", "role31"));
    testrun(!ov_vocs_db_authorize(db, "user31", "norole"));
    testrun(!ov_vocs_db_authorize(db, "user31", OV_KEY_ADMIN));

    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(NULL, "role11", "loop11"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, NULL, "loop11"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, "role11", NULL));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, "role11", "noloop"));
    testrun(OV_VOCS_SEND == ov_vocs_db_get_permission(db, "role11", "loop11"));
    testrun(OV_VOCS_RECV == ov_vocs_db_get_permission(db, "role21", "loop11"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_permission(db, OV_KEY_ADMIN, "loop11"));

    testrun(!ov_vocs_db_authorize_domain_admin(NULL, "user11", "domain1"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, NULL, "domain1"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user11", NULL));
    testrun(!ov_vocs_db_authorize_project_admin(NULL, "user11", "project1"));
    testrun(!ov_vocs_db_authorize_project_admin(db, NULL, "project1"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "user11", NULL));
    testrun(!ov_vocs_db_authorize_project_admin(db, "user11", "noproject"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "nouser", "project1"));

    testrun(!ov_vocs_db_add_domain_admin(NULL, "domain1", "user11"));
    testrun(!ov_vocs_db_add_domain_admin(db, NULL, "user11"));
    testrun(!ov_vocs_db_add_domain_admin(db, "domain1", NULL));
    testrun(!ov_vocs_db_add_domain_admin(db, "nodomain", "user11"));
    testrun(!ov_vocs_db_add_domain_admin(db, "domain1", "nouser"));
    testrun(!ov_vocs_db_add_project_admin(NULL, "project1", "user11"));
    testrun(!ov_vocs_db_add_project_admin(db, NULL, "user11"));
    testrun(!ov_vocs_db_add_project_admin(db, "project1", NULL));
    testrun(!ov_vocs_db_add_project_admin(db, "noproject", "user11"));
    testrun(!ov_vocs_db_add_project_admin(db, "project1", "nouser"));

    // the admin role is created, with its id
    testrun(!ov_value_pointer_get(ov_dict_get(db->index.projects, "project2"),
                                  "/" OV_KEY_ROLES "/" OV_KEY_ADMIN));
    testrun(ov_vocs_db_add_project_admin(db, "project2", "user22"));
    testrun(0 == strcmp(OV_KEY_ADMIN,
                        ov_value_get_string(ov_value_pointer_get(
                            ov_dict_get(db->index.projects, "project2"),
                            "/" OV_KEY_ROLES "/" OV_KEY_ADMIN "/" OV_KEY_ID))));
    testrun(ov_vocs_db_authorize(db, "user22", OV_KEY_ADMIN));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user22", "domain2"));

    testrun(!ov_vocs_db_get_admin_domains(NULL, "user11"));
    testrun(!ov_vocs_db_get_admin_domains(db, NULL));
    testrun(!ov_vocs_db_get_admin_projects(NULL, "user11"));
    testrun(!ov_vocs_db_get_admin_projects(db, NULL));

    // a project without name
    ov_value *out = ov_vocs_db_get_admin_projects(db, "user22");
    testrun(1 == ov_value_object_count(out));
    testrun(0 == strcmp("domain2", ov_value_get_string(ov_value_pointer_get(
                                       out, "/project2/" OV_KEY_DOMAIN))));
    testrun(ov_value_is_null(
        ov_value_pointer_get(out, "/project2/" OV_KEY_NAME)));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_domains(db, "user22");
    testrun(0 == ov_value_array_count(out));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_new_passwords(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(IMPL_DEFAULT_PASSWORD_MIN_LENGTH == db->config.password.min_length);
    testrun(12 == db->config.password.min_length);

    testrun(OV_VOCS_DB_PASSWORD_OK !=
            ov_vocs_db_check_password(NULL, "bob", "a password of bob"));
    testrun(OV_VOCS_DB_PASSWORD_OK !=
            ov_vocs_db_check_password(db, NULL, "a password of bob"));
    testrun(OV_VOCS_DB_PASSWORD_OK !=
            ov_vocs_db_check_password(db, "bob", NULL));

    testrun(OV_VOCS_DB_PASSWORD_OK ==
            ov_vocs_db_check_password(db, "bob", "a password of bob"));
    testrun(OV_VOCS_DB_PASSWORD_OK ==
            ov_vocs_db_check_password(db, "bob", "123456789012"));
    testrun(OV_VOCS_DB_PASSWORD_TOO_SHORT ==
            ov_vocs_db_check_password(db, "bob", "12345678901"));
    testrun(OV_VOCS_DB_PASSWORD_TOO_SHORT ==
            ov_vocs_db_check_password(db, "bob", ""));
    testrun(OV_VOCS_DB_PASSWORD_TOO_SHORT ==
            ov_vocs_db_check_password(db, "bob", "bob"));

    // characters, not bytes: 11 of 2 bytes each, then 12
    testrun(OV_VOCS_DB_PASSWORD_TOO_SHORT ==
            ov_vocs_db_check_password(
                db, "bob",
                "\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4"
                "\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4"));
    testrun(OV_VOCS_DB_PASSWORD_OK ==
            ov_vocs_db_check_password(
                db, "bob",
                "\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4"
                "\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4"));

    // the id of the user, in any case
    testrun(OV_VOCS_DB_PASSWORD_IS_USER ==
            ov_vocs_db_check_password(db, "bob@example.org",
                                      "bob@example.org"));
    testrun(OV_VOCS_DB_PASSWORD_IS_USER ==
            ov_vocs_db_check_password(db, "bob@example.org",
                                      "Bob@Example.ORG"));
    testrun(OV_VOCS_DB_PASSWORD_OK ==
            ov_vocs_db_check_password(db, "bob@example.org",
                                      "bob@example.org1"));

    testrun(NULL == ov_vocs_db_free(db));

    ov_vocs_db_config config = {0};
    config.password.min_length = 3;

    db = ov_vocs_db_create(config);
    testrun(db);
    testrun(two_domains(db));
    testrun(OV_VOCS_DB_PASSWORD_TOO_SHORT ==
            ov_vocs_db_check_password(db, "bob", "ab"));
    testrun(OV_VOCS_DB_PASSWORD_OK ==
            ov_vocs_db_check_password(db, "bob", "abc"));
    testrun(OV_VOCS_DB_PASSWORD_IS_USER ==
            ov_vocs_db_check_password(db, "bob", "bob"));

    // no rule for the ones set by the functions, or checked
    testrun(ov_vocs_db_set_password(db, "bob", "b"));
    testrun(ov_vocs_db_authenticate(db, "bob", "b"));
    testrun(ov_vocs_db_set_password(db, "bob", "bob"));
    testrun(ov_vocs_db_authenticate(db, "bob", "bob"));

    testrun(NULL == ov_vocs_db_free(db));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Set a hash of pass as former versions created it: without workfactor */
static bool set_legacy_hash(ov_vocs_db *db, const char *user,
                            const char *pass) {

    ov_value *hash = ov_password_hash(
        pass,
        (ov_password_hash_parameter){.workfactor =
                                         OV_PASSWORD_WORKFACTOR_LEGACY},
        64);

    if (!ov_value_object_del(hash, OV_AUTH_KEY_WORKFACTOR) ||
        !ov_vocs_db_i_set_password_hash(db, user, hash)) {
        ov_value_free(hash);
        return false;
    }

    return true;
}

static uint64_t workfactor_of(ov_vocs_db *db, const char *user) {

    const ov_value *number = ov_value_pointer_get(
        ov_dict_get(db->index.users, user),
        "/" OV_KEY_PASSWORD "/" OV_AUTH_KEY_WORKFACTOR);

    return number ? (uint64_t)ov_value_get_number(number) : 0;
}

static int check_upgrade(void) {

    ov_vocs_db_config config = {0};
    config.password.params.workfactor = 2000;

    ov_vocs_db *db = ov_vocs_db_create(config);
    testrun(db);
    testrun(!db->config.password.no_upgrade);
    testrun(two_domains(db));

    testrun(set_legacy_hash(db, "bob", "secret"));
    testrun(0 == workfactor_of(db, "bob"));

    ov_value *legacy = NULL;
    testrun(ov_value_copy(
        (void **)&legacy,
        ov_value_object_get(ov_dict_get(db->index.users, "bob"),
                            OV_KEY_PASSWORD)));

    // not by a wrong password, and not if not asked for
    testrun(!ov_vocs_db_authenticate(db, "bob", "secrez"));
    testrun(0 == workfactor_of(db, "bob"));
    testrun(ov_vocs_db_i_authenticate(db, "bob", "secret", false));
    testrun(0 == workfactor_of(db, "bob"));
    testrun(0 == ov_vocs_db_rehashed(db));
    testrun(0 == ov_vocs_db_rehashed(NULL));

    // replaced with the first login, the password is the same
    testrun(ov_vocs_db_authenticate(db, "bob", "secret"));
    testrun(2000 == workfactor_of(db, "bob"));
    testrun(1 == ov_vocs_db_rehashed(db));

    ov_value *upgraded = NULL;
    testrun(ov_value_copy(
        (void **)&upgraded,
        ov_value_object_get(ov_dict_get(db->index.users, "bob"),
                            OV_KEY_PASSWORD)));
    testrun(!ov_value_equals(legacy, upgraded));
    testrun(ov_password_is_valid("secret", upgraded));
    testrun(!ov_password_needs_rehash(upgraded, db->config.password.params,
                                      db->config.password.length));

    testrun(!ov_vocs_db_authenticate(db, "bob", "secrez"));
    testrun(ov_vocs_db_authenticate(db, "bob", "secret"));

    // and stays as it is from then on
    testrun(ov_value_equals(
        upgraded, ov_value_object_get(ov_dict_get(db->index.users, "bob"),
                                      OV_KEY_PASSWORD)));
    testrun(1 == ov_vocs_db_rehashed(db));

    // a hash which is stronger than asked for stays
    db->config.password.params.workfactor = 1500;
    testrun(ov_vocs_db_authenticate(db, "bob", "secret"));
    testrun(2000 == workfactor_of(db, "bob"));

    // the hash checked is not the one of the user any more: not replaced
    testrun(ov_vocs_db_set_password(db, "bob", "another"));
    upgrade_password_hash(db, "bob", "secret", upgraded);
    testrun(ov_vocs_db_authenticate(db, "bob", "another"));
    testrun(!ov_vocs_db_authenticate(db, "bob", "secret"));
    upgrade_password_hash(db, "nobody", "secret", upgraded);
    testrun(!ov_vocs_db_authenticate(db, "nobody", "secret"));
    testrun(1 == ov_vocs_db_rehashed(db));

    legacy = ov_value_free(legacy);
    upgraded = ov_value_free(upgraded);
    testrun(NULL == ov_vocs_db_free(db));

    // a copy of the DB of somebody else
    config.password.no_upgrade = true;

    db = ov_vocs_db_create(config);
    testrun(db);
    testrun(two_domains(db));
    testrun(set_legacy_hash(db, "bob", "secret"));
    testrun(ov_vocs_db_authenticate(db, "bob", "secret"));
    testrun(!ov_vocs_db_authenticate(db, "bob", "secrez"));
    testrun(0 == workfactor_of(db, "bob"));
    testrun(NULL == ov_vocs_db_free(db));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Whoever is refused is so after the same derivations: a hash of former
 * versions, or one which cannot be used, told the account from the others */
static int check_refused_alike(void) {

    ov_vocs_db_config config = {0};
    config.password.params.workfactor = 2000;

    ov_vocs_db *db = ov_vocs_db_create(config);
    testrun(db);
    testrun(two_domains(db));

    const char *records[] = {
        NULL, // a hash of former versions
        "{\"hash\":\"!!!\",\"salt\":\"!!!\"}",
        "{\"hash\":\"YWJj\",\"salt\":\"YWJj\",\"workfactor\":-1}",
        "{}",
        "\"secret\"",
    };

    for (size_t i = 0; i < sizeof(records) / sizeof(records[0]); i++) {

        if (!records[i])
            testrun(set_legacy_hash(db, "bob", "secret"));
        else
            testrun(ov_value_object_set(ov_dict_get(db->index.users, "bob"),
                                        OV_KEY_PASSWORD,
                                        ov_value_json_decode(records[i])));

        padded_calls = padded_known = hashes_created = 0;
        padded_workfactor = 0;
        testrun(!ov_vocs_db_authenticate(db, "bob", "wrong"));
        testrun(1 == padded_calls);
        testrun((i < 3 ? 1 : 0) == padded_known);
        testrun(2000 == padded_workfactor);
        testrun(db->config.password.length == padded_length);
        testrun(0 == hashes_created);
    }

    // no such user, no password: one derivation as well, the first one too
    const char *user[] = {"nobody", "alice", "bob"};
    const char *pass[] = {"wrong", "wrong", ""};

    for (size_t i = 0; i < 3; i++) {

        padded_calls = padded_known = hashes_created = 0;
        testrun(!ov_vocs_db_authenticate(db, user[i], pass[i]));
        testrun(1 == padded_calls);
        testrun(0 == padded_known);
        testrun(0 == hashes_created);
    }

    // valid, and replaced: the check and the new hash
    testrun(set_legacy_hash(db, "bob", "secret"));
    padded_calls = hashes_created = 0;
    testrun(ov_vocs_db_authenticate(db, "bob", "secret"));
    testrun(1 == padded_calls);
    testrun(1 == hashes_created);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A DB which is injected is the DB, whatever the config tells about new
 * hashes and new passwords */
static int check_inject_as_sent(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    // of a former version, weaker than any new one, and the id of the user
    testrun(set_legacy_hash(db, "alice", "secret"));
    testrun(ov_vocs_db_i_set_password_hash(
        db, "bob",
        ov_password_hash("b", (ov_password_hash_parameter){.workfactor = 1},
                         16)));
    testrun(ov_vocs_db_set_password(db, "eve", "eve"));

    ov_value *sent = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(sent);
    testrun(NULL == ov_vocs_db_free(db));

    ov_vocs_db_config config = {0};
    config.password.min_length = 20;
    config.password.params.workfactor = 5000;

    for (int i = 0; i < 2; i++) {

        config.password.no_upgrade = (0 == i);

        db = ov_vocs_db_create(config);
        testrun(db);

        ov_value *copy = NULL;
        testrun(ov_value_copy((void **)&copy, sent));
        testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, copy));

        ov_value *now = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
        testrun(ov_value_equals(sent, now));
        now = ov_value_free(now);

        testrun(OV_VOCS_DB_PASSWORD_OK !=
                ov_vocs_db_check_password(db, "eve", "eve"));
        testrun(ov_vocs_db_authenticate(db, "alice", "secret"));
        testrun(ov_vocs_db_authenticate(db, "bob", "b"));
        testrun(ov_vocs_db_authenticate(db, "eve", "eve"));
        testrun(!ov_vocs_db_authenticate(db, "eve", "b"));

        // the same from then on, unless hashes are to be replaced by a login
        now = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
        testrun(config.password.no_upgrade == ov_value_equals(sent, now));
        now = ov_value_free(now);

        testrun(NULL == ov_vocs_db_free(db));
    }

    sent = ov_value_free(sent);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_password_hashes(void) {

    /* a DB whose passwords cannot be hashed: none is set, none is valid */
    ov_vocs_db_config config = {0};

    ov_vocs_db *db = ov_vocs_db_create(config);
    testrun(db);
    // (not taken by ov_vocs_db_create)
    db->config.password.length = 2000;
    testrun(two_domains(db));

    testrun(!ov_vocs_db_set_password(db, "bob", "secret"));
    testrun(!ov_value_object_get(ov_dict_get(db->index.users, "bob"),
                                 OV_KEY_PASSWORD));

    bool known = true;
    testrun(!ov_vocs_db_get_password_hash(db, "bob", &known));
    testrun(!known);
    testrun(!db->dummy_password);
    testrun(!ov_vocs_db_authenticate(db, "bob", "secret"));
    testrun(!ov_vocs_db_authenticate(db, "nobody", "secret"));
    testrun(NULL == ov_vocs_db_free(db));

    /* a hash which is none is the one of an unknown user */
    db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    testrun(!ov_vocs_db_get_password_hash(NULL, "bob", &known));
    testrun(!ov_vocs_db_get_password_hash(db, NULL, &known));
    testrun(!ov_vocs_db_get_password_hash(db, "bob", NULL));
    testrun(!db->dummy_password);

    testrun(!ov_vocs_db_set_password(NULL, "bob", "secret"));
    testrun(!ov_vocs_db_set_password(db, NULL, "secret"));
    testrun(!ov_vocs_db_set_password(db, "bob", NULL));
    testrun(!ov_vocs_db_set_password(db, "nobody", "secret"));
    testrun(ov_vocs_db_set_password(db, "bob", "secret"));

    known = false;
    ov_value *hash = ov_vocs_db_get_password_hash(db, "bob", &known);
    testrun(known);
    testrun(ov_value_is_string(ov_value_object_get(hash, OV_AUTH_KEY_HASH)));
    testrun(ov_value_is_string(ov_value_object_get(hash, OV_AUTH_KEY_SALT)));
    testrun(!db->dummy_password);

    ov_value *bob = ov_dict_get(db->index.users, "bob");
    testrun(hash != ov_value_object_get(bob, OV_KEY_PASSWORD));
    testrun(ov_value_equals(hash, ov_value_object_get(bob, OV_KEY_PASSWORD)));

    const char *broken[] = {
        "\"secret\"",
        "{}",
        "{\"" OV_AUTH_KEY_HASH "\":\"abc\"}",
        "{\"" OV_AUTH_KEY_SALT "\":\"abc\"}",
        "{\"" OV_AUTH_KEY_HASH "\":5,\"" OV_AUTH_KEY_SALT "\":\"abc\"}",
        "{\"" OV_AUTH_KEY_HASH "\":\"abc\",\"" OV_AUTH_KEY_SALT "\":null}",
    };

    ov_value *dummy = NULL;

    for (size_t i = 0; i < sizeof(broken) / sizeof(broken[0]); i++) {

        testrun(ov_value_object_set(bob, OV_KEY_PASSWORD,
                                    ov_value_json_decode(broken[i])));

        known = true;
        ov_value *out = ov_vocs_db_get_password_hash(db, "bob", &known);
        testrun(out);
        testrun(!known);

        // one for all
        testrun(db->dummy_password);
        if (!dummy)
            dummy = db->dummy_password;
        testrun(dummy == db->dummy_password);
        testrun(out != dummy);
        testrun(ov_value_equals(out, dummy));
        testrun(ov_value_is_string(ov_value_object_get(out, OV_AUTH_KEY_HASH)));
        out = ov_value_free(out);

        // (hashing is slow: not done for each of them)
        if ((0 == i) || (2 == i))
            testrun(!ov_vocs_db_authenticate(db, "bob", "secret"));
    }

    // the hash set again
    ov_value *copy = NULL;
    testrun(ov_value_copy((void **)&copy, hash));
    testrun(ov_value_object_set(bob, OV_KEY_PASSWORD, copy));
    testrun(ov_vocs_db_authenticate(db, "bob", "secret"));
    testrun(!ov_vocs_db_authenticate(db, "bob", "Secret"));
    testrun(!ov_vocs_db_authenticate(db, "bob", NULL));
    testrun(!ov_vocs_db_authenticate(db, NULL, "secret"));
    testrun(!ov_vocs_db_authenticate(NULL, "bob", "secret"));
    hash = ov_value_free(hash);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_admins_added(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    testrun(!ov_vocs_db_add_domain_admin(NULL, "domain1", "user1"));
    testrun(!ov_vocs_db_add_domain_admin(db, NULL, "user1"));
    testrun(!ov_vocs_db_add_domain_admin(db, "domain1", NULL));
    testrun(!ov_vocs_db_add_domain_admin(db, "domain4", "user1"));
    testrun(!ov_vocs_db_add_domain_admin(db, "domain1", "nobody"));
    testrun(!ov_vocs_db_add_domain_admin(db, "project1", "user1"));
    testrun(!ov_vocs_db_add_project_admin(NULL, "project1", "user11"));
    testrun(!ov_vocs_db_add_project_admin(db, NULL, "user11"));
    testrun(!ov_vocs_db_add_project_admin(db, "project1", NULL));
    testrun(!ov_vocs_db_add_project_admin(db, "project4", "user11"));
    testrun(!ov_vocs_db_add_project_admin(db, "project1", "nobody"));
    testrun(!ov_vocs_db_add_project_admin(db, "domain1", "user11"));

    ov_value *domain = ov_dict_get(db->index.domains, "domain1");
    ov_value *project = ov_dict_get(db->index.projects, "project1");
    testrun(domain && project);
    testrun(!ov_value_object_get(domain, OV_KEY_ROLES));

    /* the admin role is created with the first admin */
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user1", "domain1"));
    testrun(ov_vocs_db_add_domain_admin(db, "domain1", "user1"));
    testrun(ov_vocs_db_authorize_domain_admin(db, "user1", "domain1"));
    testrun(0 == strcmp(OV_KEY_ADMIN,
                        ov_value_get_string(ov_value_pointer_get(
                            domain, "/roles/admin/" OV_KEY_ID))));
    testrun(1 == ov_value_object_count(
                     ov_value_pointer_get(domain, "/roles/admin/users")));

    testrun(ov_vocs_db_add_domain_admin(db, "domain1", "user11"));
    testrun(ov_vocs_db_add_domain_admin(db, "domain1", "user1"));
    testrun(2 == ov_value_object_count(
                     ov_value_pointer_get(domain, "/roles/admin/users")));
    testrun(ov_value_is_null(
        ov_value_pointer_get(domain, "/roles/admin/users/user11")));

    // a user of another domain may be admin
    testrun(ov_vocs_db_add_domain_admin(db, "domain1", "user2"));
    testrun(ov_vocs_db_authorize_domain_admin(db, "user2", "domain1"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user2", "domain2"));

    /* admins of a domain are admins of its projects */
    testrun(ov_vocs_db_authorize_project_admin(db, "user1", "project1"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "user1", "project2"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "user12", "project1"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "nobody", "project1"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "user1", "project4"));
    testrun(!ov_vocs_db_authorize_project_admin(NULL, "user1", "project1"));
    testrun(!ov_vocs_db_authorize_project_admin(db, NULL, "project1"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "user1", NULL));

    // ... of the domain the project is known to be of
    ov_value *projects = ov_value_object_get(domain, OV_KEY_PROJECTS);
    testrun(projects);

    testrun(ov_dict_del(db->index.parents, project));
    testrun(!ov_vocs_db_authorize_project_admin(db, "user1", "project1"));
    testrun(ov_dict_set(db->index.parents, project, projects, NULL));
    testrun(ov_vocs_db_authorize_project_admin(db, "user1", "project1"));

    testrun(ov_dict_del(db->index.parents, projects));
    testrun(!ov_vocs_db_authorize_project_admin(db, "user1", "project1"));
    testrun(ov_dict_set(db->index.parents, projects, domain, NULL));
    testrun(ov_vocs_db_authorize_project_admin(db, "user1", "project1"));

    /* admins of a project */
    testrun(ov_vocs_db_add_project_admin(db, "project1", "user12"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user12", "project1"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user12", "domain1"));
    testrun(0 == strcmp(OV_KEY_ADMIN,
                        ov_value_get_string(ov_value_pointer_get(
                            project, "/roles/admin/" OV_KEY_ID))));

    // the admins of the project stay, also without its parents known
    testrun(ov_dict_del(db->index.parents, project));
    testrun(ov_vocs_db_authorize_project_admin(db, "user12", "project1"));
    testrun(ov_dict_set(db->index.parents, project, projects, NULL));

    /* an admin role or its users, which are no objects, get no admin */
    domain = ov_dict_get(db->index.domains, "domain2");
    testrun(ov_value_object_set(domain, OV_KEY_ROLES,
                                ov_value_json_decode("{\"admin\":5}")));
    testrun(!ov_vocs_db_add_domain_admin(db, "domain2", "user2"));
    testrun(ov_value_is_number(ov_value_pointer_get(domain, "/roles/admin")));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user2", "domain2"));

    testrun(ov_value_object_set(domain, OV_KEY_ROLES, ov_value_string("x")));
    testrun(!ov_vocs_db_add_domain_admin(db, "domain2", "user2"));
    testrun(ov_value_is_string(ov_value_object_get(domain, OV_KEY_ROLES)));

    testrun(ov_value_object_set(
        domain, OV_KEY_ROLES,
        ov_value_json_decode("{\"admin\":{\"id\":\"admin\",\"users\":[]}}")));
    testrun(!ov_vocs_db_add_domain_admin(db, "domain2", "user2"));
    testrun(ov_value_is_array(
        ov_value_pointer_get(domain, "/roles/admin/users")));

    // an admin role without an id gets one
    testrun(ov_value_object_set(
        domain, OV_KEY_ROLES,
        ov_value_json_decode("{\"admin\":{\"users\":{\"user21\":null}}}")));
    testrun(ov_vocs_db_add_domain_admin(db, "domain2", "user2"));
    testrun(ov_value_pointer_get(domain, "/roles/admin/" OV_KEY_ID));
    testrun(2 == ov_value_object_count(
                     ov_value_pointer_get(domain, "/roles/admin/users")));
    testrun(ov_vocs_db_authorize_domain_admin(db, "user2", "domain2"));
    testrun(ov_vocs_db_authorize_domain_admin(db, "user21", "domain2"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_admin_lists(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    testrun(ov_vocs_db_add_project_admin(db, "project3", "user31"));
    testrun(ov_vocs_db_add_domain_admin(db, "domain2", "user31"));

    /* without a key nothing is listed */
    ov_value *array = ov_value_array();
    ov_value *object = ov_value_object();
    ov_value *project = ov_dict_get(db->index.projects, "project3");
    testrun(array && object && project);

    struct container_id c = {.id = "user31", .db = db, .out = array};
    testrun(get_admin_domains(NULL, project, &c));
    testrun(0 == ov_value_array_count(array));

    testrun(get_admin_domains("domain1", NULL, &c));
    testrun(0 == ov_value_array_count(array));
    testrun(get_admin_domains("domain2", NULL, &c));
    testrun(1 == ov_value_array_count(array));
    testrun(0 == strcmp("domain2",
                        ov_value_get_string(ov_value_array_get(array, 0))));
    array = ov_value_free(array);

    c.out = object;
    testrun(get_admin_projects(NULL, project, &c));
    testrun(0 == ov_value_object_count(object));

    testrun(get_admin_projects("project1", project, &c));
    testrun(0 == ov_value_object_count(object));

    /* a project of no domain, without id and name */
    ov_value *detached = ov_value_object();
    testrun(get_admin_projects("project3", detached, &c));
    testrun(1 == ov_value_object_count(object));
    testrun(ov_value_is_null(
        ov_value_pointer_get(object, "/project3/" OV_KEY_ID)));
    testrun(ov_value_is_null(
        ov_value_pointer_get(object, "/project3/" OV_KEY_DOMAIN)));
    testrun(ov_value_is_null(
        ov_value_pointer_get(object, "/project3/" OV_KEY_NAME)));
    detached = ov_value_free(detached);
    object = ov_value_free(object);

    /* the projects of a user: its own and all of its domains */
    ov_value *name = ov_value_string("Project 3");
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_PROJECT, "project3",
                                         OV_KEY_NAME, name));
    name = ov_value_free(name);

    ov_value *out = ov_vocs_db_get_admin_projects(db, "user31");
    testrun(2 == ov_value_object_count(out));
    testrun(0 == strcmp("project3",
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/project3/" OV_KEY_ID))));
    testrun(0 == strcmp("domain3",
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/project3/" OV_KEY_DOMAIN))));
    testrun(0 == strcmp("Project 3",
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/project3/" OV_KEY_NAME))));
    testrun(0 == strcmp("domain2",
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/project2/" OV_KEY_DOMAIN))));
    testrun(ov_value_is_null(
        ov_value_pointer_get(out, "/project2/" OV_KEY_NAME)));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_domains(db, "user31");
    testrun(1 == ov_value_array_count(out));
    testrun(0 ==
            strcmp("domain2", ov_value_get_string(ov_value_array_get(out, 0))));
    out = ov_value_free(out);

    // someone who is no admin, and someone who is not there
    out = ov_vocs_db_get_admin_projects(db, "user32");
    testrun(out);
    testrun(0 == ov_value_object_count(out));
    out = ov_value_free(out);

    out = ov_vocs_db_get_admin_domains(db, "nobody");
    testrun(out);
    testrun(0 == ov_value_array_count(out));
    out = ov_value_free(out);

    testrun(!ov_vocs_db_get_admin_projects(NULL, "user31"));
    testrun(!ov_vocs_db_get_admin_projects(db, NULL));
    testrun(!ov_vocs_db_get_admin_domains(NULL, "user31"));
    testrun(!ov_vocs_db_get_admin_domains(db, NULL));

    /* a project and a domain which lost their ids */
    project = ov_dict_get(db->index.projects, "project3");
    testrun(ov_value_object_del(project, OV_KEY_ID));
    testrun(ov_value_object_del(ov_dict_get(db->index.domains, "domain3"),
                                OV_KEY_ID));

    out = ov_vocs_db_get_admin_projects(db, "user31");
    testrun(2 == ov_value_object_count(out));
    testrun(ov_value_is_null(
        ov_value_pointer_get(out, "/project3/" OV_KEY_ID)));
    // (the key of the domain is its id then)
    testrun(0 == strcmp("domain3",
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/project3/" OV_KEY_DOMAIN))));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_vocs_db_set_password);
    testrun_test(test_ov_vocs_db_authenticate);
    testrun_test(test_ov_vocs_db_authorize);
    testrun_test(test_ov_vocs_db_get_permission);
    testrun_test(test_ov_vocs_db_authorize_project_admin);
    testrun_test(test_ov_vocs_db_authorize_domain_admin);
    testrun_test(test_ov_vocs_db_get_admin_domains);
    testrun_test(test_ov_vocs_db_get_admin_projects);
    testrun_test(check_admin_role);
    testrun_test(check_no_account_takeover);
    testrun_test(check_admin_roles_scoped);
    testrun_test(check_auth_invalid);
    testrun_test(check_new_passwords);
    testrun_test(check_upgrade);
    testrun_test(check_refused_alike);
    testrun_test(check_inject_as_sent);
    testrun_test(check_password_hashes);
    testrun_test(check_admins_added);
    testrun_test(check_admin_lists);

    return testrun_counter;
}

testrun_run(all_tests);
