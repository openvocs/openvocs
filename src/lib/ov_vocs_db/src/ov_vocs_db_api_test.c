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
        @file           ov_vocs_db_api_test.c
        @author         Markus Töpfer
        @date           2026-12-13

        user1 is admin of the domain, user2 of the project, user3 of nothing,
        see ov_vocs_test_db.c.

        ------------------------------------------------------------------------
*/
/* the copies of the auth data the events take */
#include "../include/ov_vocs_db.h"
static size_t g_ejected = 0;
static ov_value *count_eject(ov_vocs_db *db, ov_vocs_db_type type) {
    g_ejected++;
    return ov_vocs_db_eject(db, type);
}
#define ov_vocs_db_eject count_eject

#include "ov_vocs_db_api.c"
#undef ov_vocs_db_eject

#include "ov_vocs_db_persistance_internal.h"

#include <ov_base/ov_dir.h>
#include <ov_test/ov_test.h>

#include "../include/ov_vocs_test_db.h"

#include <stdio.h>

static ov_value *g_out;   // response of the last event
static ov_value *g_users; // users of the last event to be logged out

static void clear(void) {
    g_out = ov_value_free(g_out);
    g_users = ov_value_free(g_users);
}

/* User the check of the caller refuses (see may_change_user), NULL: none */
static const char *g_kept;

static bool check_kept(const ov_vocs_db_api_call *call, const char *other) {

    return call->user && other && (0 != strcmp(g_kept, other));
}

static bool g_want_users; // of each event

/* The check of who creates a domain (see may_create_domain) refuses it */
static bool g_no_domains;

static bool check_no_domains(const ov_vocs_db_api_call *call) {

    return !call->user;
}

/* Run an event with the parameter, which is freed
 * @returns the error code */
static uint64_t run_input(ov_vocs_db *db, const ov_ldap_config *ldap,
                          const char *user, const char *name,
                          ov_value *input) {

    size_t count = 0;
    const ov_vocs_db_api_event *list = ov_vocs_db_api_events(&count);
    if (!input) abort();

    for (size_t i = 0; i < count; i++) {

        if (0 != strcmp(list[i].name, name)) continue;

        ov_vocs_db_api_call call = {
            .db = db,
            .ldap = ldap,
            .user = user,
            .input = input,
            .out = ov_value_object(),
            .may_change_user = g_kept ? check_kept : NULL,
            .may_create_domain = g_no_domains ? check_no_domains : NULL,
            .want_users = g_want_users};
        uint64_t code = list[i].run(&call);
        ov_value_free(input);
        clear();
        g_out = call.out;
        g_users = call.users;
        return code;
    }

    abort();
}

/* Run an event with the JSON parameter, ' instead of "
 * @returns the error code */
static uint64_t run_with(ov_vocs_db *db, const ov_ldap_config *ldap,
                         const char *user, const char *name,
                         const char *parameter) {

    char buffer[1000] = {0};
    snprintf(buffer, sizeof(buffer), "%s", parameter ? parameter : "{}");
    for (char *c = buffer; *c; c++)
        if ('\'' == *c) *c = '"';

    return run_input(db, ldap, user, name, ov_value_json_decode(buffer));
}

#define RUN(user, name, par) run_with(db, NULL, user, name, par)

static const ov_value *out(const char *path) {

    return ov_value_pointer_get(g_out, path);
}

static bool out_is(const char *path, const char *expect) {

    const char *string = ov_value_get_string(out(path));
    return string && (0 == strcmp(string, expect));
}

#define PARAMETER OV_ERROR_CODE_PARAMETER_ERROR
#define AUTH OV_ERROR_CODE_AUTH
#define PROCESSING OV_ERROR_CODE_PROCESSING_ERROR

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES
 *
 *      ------------------------------------------------------------------------
 */

/* Whatever is missing: an error, never a crash */
int test_parameter(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);
    testrun(!ov_vocs_db_api_events(NULL));

    const char *no_parameter[] = {
        "db_get_user_roles",   "db_get_admin_domains", "db_get_admin_projects",
        "db_get_user_data",    "db_get_highest_port",  "db_get_all_loops",
        "db_set_user_data"};

    size_t count = 0;
    const ov_vocs_db_api_event *list = ov_vocs_db_api_events(&count);
    testrun(24 == count);

    for (size_t i = 0; i < count; i++) {

        bool none = false;
        for (size_t k = 0; k < 7; k++)
            if (0 == strcmp(no_parameter[k], list[i].name)) none = true;

        testrun((none ? 0 : PARAMETER) == RUN("user1", list[i].name, NULL));
        testrun((none ? 0 : PARAMETER) ==
                RUN("user1", list[i].name, "{'unknown':1}"));

        // no object at all
        uint64_t code = RUN("user1", list[i].name, "[1]");
        bool accepted = none && (0 != strcmp(list[i].name, "db_set_user_data"));
        testrun((accepted ? 0 : PARAMETER) == code);
    }

    testrun(PARAMETER == RUN("user1", "db_get", "{'type':'x','id':'user1'}"));
    testrun(PARAMETER == RUN("user1", "db_get", "{'type':1,'id':2}"));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Who changes the DB is up to the control: nothing is missing there, and
 * nothing of it is offered by a vocs */
int test_kind(void) {

    const char *change[] = {
        "db_create",         "db_delete",           "db_update",
        "db_update_key",     "db_delete_key",       "db_set_layout",
        "db_set_keyset_layout", "db_add_domain_admin", "db_add_project_admin",
        "db_update_password", "db_ldap_import"};
    const size_t changes = sizeof(change) / sizeof(change[0]);

    for (size_t i = 0; i < changes; i++)
        testrun(OV_VOCS_DB_API_CHANGE == ov_vocs_db_api_find(change[i])->kind);

    testrun(OV_VOCS_DB_API_OWN ==
            ov_vocs_db_api_find("db_set_user_data")->kind);
    testrun(OV_VOCS_DB_API_OWN ==
            ov_vocs_db_api_find("db_get_user_data")->kind);

    size_t count = 0;
    size_t found = 0;
    const ov_vocs_db_api_event *list = ov_vocs_db_api_events(&count);

    for (size_t i = 0; i < count; i++) {
        testrun(list + i == ov_vocs_db_api_find(list[i].name));
        if (OV_VOCS_DB_API_CHANGE == list[i].kind) found++;
    }

    testrun(changes == found);
    testrun(!ov_vocs_db_api_find("unknown"));
    testrun(!ov_vocs_db_api_find(NULL));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_get(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    // itself, with its domain, and never a password
    testrun(0 == RUN("user3", "db_get", "{'type':'user','id':'user3'}"));
    testrun(out_is("/data/id", "user3"));
    testrun(out_is("/type", "user"));
    testrun(out_is("/data/origin/domain", "localhost"));
    testrun(out_is("/data/origin/project", "project@localhost"));
    testrun(!out("/data/password"));

    // others by their admin only
    testrun(AUTH == RUN("user3", "db_get", "{'type':'user','id':'user2'}"));
    testrun(0 == RUN("user1", "db_get", "{'type':'user','id':'user3'}"));
    testrun(out_is("/data/id", "user3"));

    testrun(0 == RUN("user3", "db_get", "{'type':'role','id':'role3'}"));
    testrun(AUTH == RUN("user3", "db_get", "{'type':'role','id':'role2'}"));
    testrun(0 == RUN("user3", "db_get", "{'type':'loop','id':'loop2'}"));
    testrun(AUTH == RUN("user3", "db_get", "{'type':'loop','id':'unknown'}"));
    testrun(AUTH == RUN("user3", "db_get", "{'type':'domain','id':'other'}"));
    testrun(AUTH == RUN("user3", "db_get",
                        "{'type':'domain','id':'localhost'}"));
    testrun(0 == RUN("user1", "db_get",
                     "{'type':'domain','id':'localhost'}"));
    testrun(0 == RUN("user3", "db_get",
                     "{'type':'project','id':'project@localhost'}"));
    testrun(!out("/data/users"));
    testrun(!out("/data/roles"));
    testrun(!out("/data/loops"));
    testrun(AUTH == RUN("user3", "db_get_key",
                        "{'type':'project','id':'project@localhost','key':'users'}"));
    testrun(AUTH == RUN("user3", "db_get_key",
                        "{'type':'project','id':'project@localhost','key':'roles'}"));
    testrun(AUTH == RUN("user3", "db_get_key",
                        "{'type':'project','id':'project@localhost','key':'loops'}"));
    testrun(0 == RUN("user1", "db_get",
                     "{'type':'project','id':'project@localhost'}"));
    testrun(out("/data/users"));
    testrun(out("/data/roles"));
    testrun(out("/data/loops"));

    testrun(AUTH == RUN("user1", "db_get_key",
                        "{'type':'user','id':'user3','key':'password'}"));
    testrun(AUTH == RUN("user3", "db_get_key",
                        "{'type':'user','id':'user1','key':'id'}"));
    testrun(0 == RUN("user3", "db_get_key",
                     "{'type':'loop','id':'loop2','key':'roles'}"));
    testrun(out("/result/role1"));

    testrun(0 == RUN("user3", "db_get_user_roles", NULL));
    testrun(out("/roles/role1"));
    testrun(!out("/roles/role2"));

    testrun(0 == RUN("user1", "db_get_admin_domains", NULL));
    testrun(1 == ov_value_array_count(out("/domains")));
    testrun(0 == RUN("user3", "db_get_admin_domains", NULL));
    testrun(0 == ov_value_array_count(out("/domains")));
    testrun(AUTH == RUN("user3", "db_get_admin_domains", "{'user':'user1'}"));
    testrun(0 == RUN("user1", "db_get_admin_projects", "{'user':'user2'}"));
    testrun(1 == ov_value_object_count(out("/projects")));

    testrun(AUTH == RUN("user3", "db_check_id_exists", "{'id':'loop1'}"));
    testrun(0 == RUN("user2", "db_check_id_exists", "{'id':'loop1'}"));
    testrun(ov_value_is_true(g_out));
    testrun(0 == RUN("user1", "db_check_id_exists", "{'id':'nothing'}"));
    testrun(ov_value_is_false(g_out));
    testrun(0 == RUN("user1", "db_check_id_exists",
                     "{'id':'loop1','scope':'user'}"));
    testrun(ov_value_is_false(g_out));
    testrun(PARAMETER == RUN("user1", "db_check_id_exists",
                             "{'id':'loop1','scope':'none'}"));

    testrun(AUTH == RUN("user3", "db_get_highest_port", NULL));
    testrun(0 == RUN("user2", "db_get_highest_port", NULL));
    testrun(out("/port"));

    testrun(AUTH == RUN("user3", "db_get_all_loops", NULL));
    testrun(AUTH == RUN("user2", "db_get_all_loops", NULL));
    testrun(0 == RUN("user1", "db_get_all_loops", NULL));
    testrun(out("/loops"));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Nothing of a domain is read by the ones of another */
int test_other_domain(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "other",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop_other",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "other"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role_other",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "other"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "admin_other",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "other"));
    testrun(ov_vocs_db_add_domain_admin(db, "other", "admin_other"));

    testrun(0 == RUN("admin_other", "db_get_all_loops", NULL));
    testrun(out("/loops/loop_other"));
    testrun(1 == ov_value_object_count(out("/loops")));
    testrun(0 == RUN("user1", "db_get_all_loops", NULL));
    testrun(out("/loops/loop1"));
    testrun(!out("/loops/loop_other"));

    testrun(AUTH == RUN("user1", "db_get_layout", "{'role':'role_other'}"));
    testrun(AUTH == RUN("admin_other", "db_get_layout", "{'role':'role1'}"));
    testrun(0 == RUN("admin_other", "db_get_layout",
                     "{'role':'role_other'}"));

    const char *keyset = "{'domain':'other','layout':'keys'}";
    testrun(0 == RUN("admin_other", "db_set_keyset_layout",
                     "{'domain':'other','name':'keys','layout':{'a':1}}"));
    testrun(0 == RUN("admin_other", "db_get_keyset_layout", keyset));
    testrun(AUTH == RUN("user3", "db_get_keyset_layout", keyset));

    // (a user of the domain)
    testrun(0 == RUN("user3", "db_get_keyset_layout",
                     "{'domain':'localhost','layout':'keys'}"));

    // a role there is enough, it is used with the client of this domain
    ov_value *users = ov_value_object();
    testrun(ov_value_object_set(users, "user3", ov_value_null()));
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_ROLE, "role_other",
                                         OV_KEY_USERS, users));
    users = ov_value_free(users);
    testrun(0 == RUN("user3", "db_get_keyset_layout", keyset));
    testrun(1 == ov_value_get_number(out("/layout/a")));

    // admins only of the scope a user is part of
    testrun(AUTH == RUN("user1", "db_add_domain_admin",
                        "{'domain':'localhost','user':'admin_other'}"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "admin_other",
                                               "localhost"));
    testrun(AUTH == RUN("admin_other", "db_add_domain_admin",
                        "{'domain':'other','user':'user3'}"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "user3", "other"));
    testrun(AUTH == RUN("user1", "db_add_project_admin",
                        "{'project':'project@localhost',"
                        "'user':'admin_other'}"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "admin_other",
                                                "project@localhost"));
    testrun(0 == RUN("user1", "db_add_project_admin",
                     "{'project':'project@localhost','user':'user3'}"));
    testrun(ov_vocs_db_authorize_project_admin(db, "user3",
                                               "project@localhost"));

    // a user of the domain may be admin of its projects
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "domain_user",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));
    testrun(0 == RUN("user1", "db_add_project_admin",
                     "{'project':'project@localhost','user':'domain_user'}"));
    testrun(0 == RUN("user1", "db_add_domain_admin",
                     "{'domain':'localhost','user':'domain_user'}"));

    /* nor by the roles of a scope: the admin role gets users of the scope
     * (or the ones it had) */
    const char *admins_ok =
        "{'type':'project','id':'project@localhost','key':'roles',"
        "'data':{'admin':{'id':'admin','users':"
        "{'user3':null,'domain_user':null}}}}";
    const char *admins_other =
        "{'type':'project','id':'project@localhost','key':'roles',"
        "'data':{'admin':{'id':'admin','users':"
        "{'user3':null,'domain_user':null,'admin_other':null}}}}";
    testrun(0 == RUN("user1", "db_update_key", admins_ok));
    testrun(AUTH == RUN("user1", "db_update_key", admins_other));
    testrun(!ov_vocs_db_authorize_project_admin(db, "admin_other",
                                                "project@localhost"));
    testrun(AUTH == RUN("user1", "db_update",
                        "{'type':'project','id':'project@localhost',"
                        "'data':{'roles':{'admin':{'id':'admin','users':"
                        "{'admin_other':null}}}}}"));
    testrun(AUTH == RUN("user1", "db_update",
                        "{'type':'domain','id':'localhost','data':"
                        "{'projects':{'project@localhost':{'roles':"
                        "{'admin':{'id':'admin','users':"
                        "{'admin_other':null}}}}}}}"));
    testrun(!ov_vocs_db_authorize_project_admin(db, "admin_other",
                                                "project@localhost"));
    testrun(AUTH == RUN("user1", "db_update_key",
                        "{'type':'domain','id':'localhost','key':'roles',"
                        "'data':{'admin':{'id':'admin','users':"
                        "{'user1':null,'admin_other':null}}}}"));
    testrun(!ov_vocs_db_authorize_domain_admin(db, "admin_other",
                                               "localhost"));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_change(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    const char *create = "{'type':'loop','id':'new','scope':"
                         "{'type':'project','id':'project@localhost'}}";

    testrun(AUTH == RUN("user3", "db_create", create));
    testrun(0 == RUN("user2", "db_create", create));
    testrun(0 < RUN("user2", "db_create", create));
    testrun(AUTH == RUN("user2", "db_create",
                        "{'type':'user','id':'u','scope':{'type':'domain',"
                        "'id':'localhost'}}"));
    testrun(PARAMETER == RUN("user1", "db_create",
                             "{'type':'user','id':'u','scope':{'type':'loop',"
                             "'id':'loop1'}}"));
    testrun(ov_vocs_db_check_id_exists(db, "new"));

    const char *update =
        "{'type':'loop','id':'new','key':'name','data':'some name'}";
    testrun(AUTH == RUN("user3", "db_update_key", update));
    testrun(0 == RUN("user2", "db_update_key", update));
    testrun(0 == RUN("user2", "db_get_key",
                     "{'type':'loop','id':'new','key':'name'}"));
    testrun(out_is("/result", "some name"));

    const char *del = "{'type':'loop','id':'new','key':'name'}";
    testrun(AUTH == RUN("user3", "db_delete_key", del));
    testrun(0 == RUN("user2", "db_delete_key", del));
    testrun(0 == RUN("user2", "db_get_key", del));
    testrun(ov_value_is_null(out("/result")));

    testrun(AUTH == RUN("user3", "db_verify",
                        "{'type':'project','id':'project@localhost',"
                        "'data':{}}"));
    testrun(AUTH == RUN("user3", "db_update",
                        "{'type':'domain','id':'localhost','data':{}}"));
    testrun(AUTH == RUN("user2", "db_update",
                        "{'type':'domain','id':'localhost','data':{}}"));

    testrun(AUTH == RUN("user3", "db_delete", "{'type':'loop','id':'new'}"));
    testrun(0 == RUN("user2", "db_delete", "{'type':'loop','id':'new'}"));
    testrun(!ov_vocs_db_check_id_exists(db, "new"));

    // a project by the admin of the domain, not by its own
    const char *project = "{'type':'project','id':'project@localhost'}";
    testrun(AUTH == RUN("user2", "db_delete", project));

    const char *layout = "{'role':'role1','layout':{'loop1':1}}";
    testrun(AUTH == RUN("user3", "db_set_layout", layout));
    testrun(0 == RUN("user1", "db_set_layout", layout));
    testrun(0 == RUN("user3", "db_get_layout", "{'role':'role1'}"));
    testrun(1 == ov_value_get_number(out("/layout/loop1")));

    const char *keyset =
        "{'domain':'localhost','name':'keys','layout':{'a':1}}";
    testrun(AUTH == RUN("user2", "db_set_keyset_layout", keyset));
    testrun(0 == RUN("user1", "db_set_keyset_layout", keyset));
    testrun(0 == RUN("user3", "db_get_keyset_layout",
                     "{'domain':'localhost','layout':'keys'}"));
    testrun(1 == ov_value_get_number(out("/layout/a")));

    const char *admin = "{'domain':'localhost','user':'user3'}";
    testrun(AUTH == RUN("user3", "db_add_domain_admin", admin));
    testrun(AUTH == RUN("user2", "db_add_domain_admin", admin));
    testrun(!ov_vocs_db_api_is_domain_admin(db, "user3"));
    testrun(0 == RUN("user1", "db_add_domain_admin", admin));
    testrun(ov_vocs_db_api_is_domain_admin(db, "user3"));

    // who creates a domain is its admin
    const char *domain = "{'type':'domain','id':'second','scope':"
                         "{'type':'domain','id':'localhost'}}";
    testrun(AUTH == RUN("user2", "db_create", domain));
    testrun(0 == RUN("user1", "db_create", domain));
    testrun(0 < RUN("user1", "db_create", domain));
    testrun(0 == RUN("user1", "db_update",
                     "{'type':'domain','id':'second','data':"
                     "{'id':'second','name':'x','projects':{'p':{'id':'p'}},"
                     "'roles':{'admin':{'id':'admin','users':"
                     "{'user1':null}}}}}"));
    testrun(AUTH == RUN("user2", "db_delete", "{'type':'domain','id':'second'}"));
    testrun(0 == RUN("user1", "db_delete", "{'type':'domain','id':'second'}"));

    // (user1 is part of it)
    testrun(0 == RUN("user1", "db_delete", project));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* ' instead of " */
static uint64_t apply(ov_vocs_db *db, const char *user, const char *changes) {

    char buffer[1000] = {0};
    snprintf(buffer, sizeof(buffer), "%s", changes);
    for (char *c = buffer; *c; c++)
        if ('\'' == *c) *c = '"';

    ov_value *input = ov_value_json_decode(buffer);
    if (!input) abort();

    ov_value *old = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    ov_value *users = NULL;
    uint64_t code = ov_vocs_db_api_apply_changes(db, false, user, input, &users);
    ov_value *now = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);

    // all of them or none
    if ((0 != code) && (users || !ov_value_equals(old, now))) abort();

    ov_value_free(g_out);
    g_out = users;
    ov_value_free(old);
    ov_value_free(now);
    ov_value_free(input);
    return code;
}

#define PROJECT "'localhost','projects','project@localhost'"

/* user1 is admin of the domain, user2 of the project, user3 of none */
int test_apply_changes(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    testrun(PARAMETER ==
            ov_vocs_db_api_apply_changes(db, false, "user1", NULL, NULL));
    testrun(AUTH == apply(NULL, "user1", "[]"));
    testrun(AUTH == apply(db, NULL, "[]"));
    testrun(0 == apply(db, "user1", "[]"));
    testrun(AUTH == apply(db, "user1", "[{}]"));
    testrun(AUTH == apply(db, "user1", "[{'path':[]}]"));
    testrun(PARAMETER == apply(db, "user1", "[{'path':['localhost',1]}]"));

    // within the project
    const char *loop = "[{'path':[" PROJECT ",'loops','new'],"
                       "'value':{'id':'new'}}]";
    testrun(AUTH == apply(db, "user3", loop));
    testrun(0 == apply(db, "user2", loop));
    testrun(0 == ov_value_array_count(g_out));
    testrun(ov_vocs_db_check_id_exists(db, "new"));

    // an id in use: refused as a whole
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            apply(db, "user1", "[{'path':[" PROJECT ",'loops','l'],"
                               "'value':{'id':'l'}},"
                               "{'path':['localhost','loops'],"
                               "'value':{'new':{'id':'new'}}}]"));
    testrun(!ov_vocs_db_check_id_exists(db, "l"));

    // the domain, and the project as a whole
    const char *domain[] = {
        "[{'path':['localhost','name'],'value':'x'}]",
        "[{'path':[" PROJECT ",'name'],'value':'x'},"
        "{'path':['localhost','name'],'value':'y'}]",
        "[{'path':['localhost','roles','admin'],"
        "'value':{'id':'admin','users':{'user1':null,'user2':null}}}]",
        "[{'path':[" PROJECT "]}]", "[{'path':['localhost']}]"};

    for (size_t i = 0; i < 5; i++)
        testrun(AUTH == apply(db, "user2", domain[i]));

    testrun(0 == apply(db, "user1", domain[0]));
    testrun(0 == apply(db, "user1", domain[1]));

    // another domain
    const char *second = "[{'path':['second'],'value':{'id':'second'}}]";
    testrun(AUTH == apply(db, "user2", second));
    testrun(0 == apply(db, "user1", second));
    testrun(AUTH == apply(db, "user1", "[{'path':['second']}]"));

    // passwords, but not the one of somebody with more rights
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "other",
                                     OV_VOCS_DB_SCOPE_PROJECT,
                                     "project@localhost"));
    const char *password = "[{'path':[" PROJECT ",'users','other','password'],"
                           "'value':{'h':1}}]";
    testrun(0 == apply(db, "user2", password));
    testrun(1 == ov_value_array_count(g_out));
    testrun(0 == strcmp("other",
                        ov_value_get_string(ov_value_array_get(g_out, 0))));
    testrun(ov_vocs_db_add_domain_admin(db, "localhost", "other"));
    testrun(AUTH == apply(db, "user2",
                          "[{'path':[" PROJECT ",'users','other','password'],"
                          "'value':{'h':2}}]"));
    testrun(AUTH == apply(db, "user2", "[{'path':[" PROJECT ",'users','other'],"
                                       "'value':{'id':'other'}}]"));

    // project admin cannot delete a domain admin residing in its project,
    // while a domain admin can
    const char *del_other = "{'type':'user','id':'other'}";
    testrun(AUTH == RUN("user2", "db_delete", del_other));

    // nor by leaving it out of the users of the project
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "plain",
                                     OV_VOCS_DB_SCOPE_PROJECT,
                                     "project@localhost"));
    const char *users_without[] = {
        "{'type':'project','id':'project@localhost','data':{'users':{"
        "'user1':{},'user2':{},'user3':{},'plain':{}}}}",
        "{'type':'project','id':'project@localhost','data':{'users':{}}}"};
    for (size_t i = 0; i < 2; i++)
        testrun(AUTH == RUN("user2", "db_update", users_without[i]));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "other"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "plain"));

    // one without more rights is
    testrun(0 == RUN("user2", "db_update",
                     "{'type':'project','id':'project@localhost','data':{"
                     "'users':{'user1':{},'user2':{},'user3':{},"
                     "'other':{}}}}"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "other"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "plain"));

    // the admin of a domain cannot delete the one of another domain with the
    // project either
    testrun(ov_vocs_db_add_domain_admin(db, "second", "user1"));
#define OF_PROJECT "{'type':'project','id':'project@localhost'"
    testrun(AUTH == RUN("other", "db_delete", OF_PROJECT "}"));
    testrun(AUTH == RUN("other", "db_update_key",
                        OF_PROJECT ",'key':'users','data':{}}"));
    testrun(AUTH ==
            RUN("other", "db_delete_key", OF_PROJECT ",'key':'users'}"));
    testrun(AUTH == RUN("other", "db_update",
                        "{'type':'domain','id':'localhost','data':{"
                        "'projects':{}}}"));
    testrun(AUTH == RUN("other", "db_delete_key",
                        "{'type':'domain','id':'localhost',"
                        "'key':'projects'}"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "user1"));
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "other"));
    testrun(0 == RUN("user1", "db_delete", del_other));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "other"));

    // the multicast group of another loop, as with "db_update"
    testrun(0 == apply(db, "user1",
                       "[{'path':['localhost','loops','group1'],'value':{"
                       "'id':'group1','multicast':{'host':'239.1.1.1',"
                       "'port':12345,'type':'UDP'}}}]"));
    const char *group[] = {
        "[{'path':[" PROJECT ",'loops','group2'],'value':{'id':'group2',"
        "'multicast':{'host':'239.1.1.1','port':12345,'type':'UDP'}}}]",
        "[{'path':[" PROJECT ",'loops','group2'],'value':{'id':'group2',"
        "'multicast':{'host':'239.1.1.1','port':12346,'type':'UDP'}}}]"};
    testrun(OV_ERROR_CODE_PARAMETER_ERROR == apply(db, "user2", group[0]));
    testrun(0 == apply(db, "user2", group[1]));

    // the same group written in another way
    testrun(0 == apply(db, "user1",
                       "[{'path':['localhost','loops','group3'],'value':{"
                       "'id':'group3','multicast':{'host':'ff15::1',"
                       "'port':5000,'type':'UDP'}}}]"));
    const char *spelled[] = {"FF15::1", "ff15:0::1", "ff15:0:0:0:0:0:0:1",
                             "::ffff:239.1.1.1"};
    for (size_t i = 0; i < 4; i++) {
        char change[300] = {0};
        snprintf(change, sizeof(change),
                 "[{'path':[" PROJECT ",'loops','group4'],'value':{"
                 "'id':'group4','multicast':{'host':'%s','port':%d,"
                 "'type':'UDP'}}}]",
                 spelled[i], (3 == i) ? 12345 : 5000);
        testrun(OV_ERROR_CODE_PARAMETER_ERROR == apply(db, "user2", change));
    }
    testrun(0 == apply(db, "user2",
                       "[{'path':[" PROJECT ",'loops','group4'],'value':{"
                       "'id':'group4','multicast':{'host':'ff15::2',"
                       "'port':5000,'type':'UDP'}}}]"));

    /* Nested deeper with each change: nobody was able to read the DB any more,
     * and after some hundred of them the next one took all of the stack */
    ov_value *deep = ov_value_null();
    for (int i = 0; i < 100000; i++) {
        ov_value *outer = ov_value_array();
        testrun(ov_value_array_push(outer, deep));
        deep = outer;
    }
    ov_value *path = ov_value_json_decode("[\"localhost\",\"deep\"]");
    ov_value *change = ov_value_object();
    testrun(ov_value_object_set(change, "path", path));
    testrun(ov_value_object_set(change, "value", deep));
    ov_value *all = ov_value_array();
    testrun(ov_value_array_push(all, change));
    testrun(OV_ERROR_CODE_PARAMETER_ERROR ==
            ov_vocs_db_api_apply_changes(db, true, NULL, all, NULL));
    ov_value_free(all);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "some_role",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));

    for (int i = 0; i < 2; i++) {

        char layout[300] = "{\"a\":";
        const size_t levels = (0 == i) ? 57 : 58;
        memset(layout + 5, '[', levels);
        memset(layout + 5 + levels, ']', levels);
        strcpy(layout + 5 + 2 * levels, "}");
        ov_value *value = ov_value_json_decode(layout);
        testrun(value);
        testrun((0 == i) == ov_vocs_db_set_keyset_layout(db, "localhost",
                                                         "deep", value));
        testrun((0 == i) == ov_vocs_db_set_layout(db, "some_role", value));
        ov_value_free(value);
    }

    // trusted: without user, but what is wrong is refused as well
    ov_value *input =
        ov_value_json_decode("[{\"path\":[\"localhost\",\"name\"],"
                             "\"value\":\"trusted\"}]");
    testrun(AUTH == ov_vocs_db_api_apply_changes(db, false, NULL, input, NULL));
    testrun(0 == ov_vocs_db_api_apply_changes(db, true, NULL, input, NULL));
    testrun(AUTH == ov_vocs_db_api_apply_changes(NULL, true, NULL, input, NULL));
    ov_value_free(input);
    input = ov_value_json_decode("[{}]");
    testrun(PARAMETER ==
            ov_vocs_db_api_apply_changes(db, true, NULL, input, NULL));
    ov_value_free(input);

    // untrusted cannot set or modify "ldap" on local/new users
    input = ov_value_json_decode(
        "[{\"path\":[\"localhost\",\"projects\",\"project@localhost\","
        "\"users\",\"user1\",\"ldap\"],\"value\":true}]");
    testrun(input);
    testrun(AUTH ==
            ov_vocs_db_api_apply_changes(db, false, "user1", input, NULL));
    testrun(0 == ov_vocs_db_api_apply_changes(db, true, NULL, input, NULL));
    ov_value_free(input);

    // untrusted cannot clear "ldap" on an existing user either
    input = ov_value_json_decode(
        "[{\"path\":[\"localhost\",\"projects\",\"project@localhost\","
        "\"users\",\"user1\",\"ldap\"]}]");
    testrun(input);
    testrun(AUTH ==
            ov_vocs_db_api_apply_changes(db, false, "user1", input, NULL));
    testrun(0 == ov_vocs_db_api_apply_changes(db, true, NULL, input, NULL));
    ov_value_free(input);

    // untrusted cannot add a new user with "ldap" set
    input = ov_value_json_decode(
        "[{\"path\":[\"localhost\",\"users\",\"fake_ldap\"],"
        "\"value\":{\"id\":\"fake_ldap\",\"ldap\":true}}]");
    testrun(input);
    testrun(AUTH ==
            ov_vocs_db_api_apply_changes(db, false, "user1", input, NULL));
    ov_value_free(input);

    // nor set, change or clear the members LDAP gave a role
    input = ov_value_json_decode(
        "[{\"path\":[\"localhost\",\"projects\",\"project@localhost\","
        "\"roles\",\"role1\",\"ldap_users\"],\"value\":{\"user9\":null}}]");
    testrun(input);
    testrun(AUTH ==
            ov_vocs_db_api_apply_changes(db, false, "user1", input, NULL));
    testrun(0 == ov_vocs_db_api_apply_changes(db, true, NULL, input, NULL));
    ov_value_free(input);

    input = ov_value_json_decode(
        "[{\"path\":[\"localhost\",\"projects\",\"project@localhost\","
        "\"roles\",\"role1\",\"ldap_users\"]}]");
    testrun(input);
    testrun(AUTH ==
            ov_vocs_db_api_apply_changes(db, false, "user1", input, NULL));
    testrun(0 == ov_vocs_db_api_apply_changes(db, true, NULL, input, NULL));
    ov_value_free(input);

    input = ov_value_json_decode(
        "[{\"path\":[\"localhost\",\"projects\",\"project@localhost\","
        "\"roles\",\"new_role\"],\"value\":{\"id\":\"new_role\","
        "\"ldap_users\":{\"user9\":null}}}]");
    testrun(input);
    testrun(AUTH ==
            ov_vocs_db_api_apply_changes(db, false, "user1", input, NULL));
    ov_value_free(input);

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_user_data(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    // as ov_webauthn stores it
    ov_value *data = ov_value_json_decode(
        "{\"auth\":{\"key\":1},\"webauthn_user_id\":\"id\",\"old\":1}");
    testrun(ov_vocs_db_set_user_data(db, "user3", data));
    ov_value_free(data);

    testrun(0 == RUN("user3", "db_get_user_data", NULL));
    testrun(out("/data/old"));
    testrun(!out("/data/auth"));
    testrun(!out("/data/webauthn_user_id"));

    // neither replaced nor dropped
    testrun(0 == RUN("user3", "db_set_user_data",
                     "{'new':2,'auth':{'key':7},'webauthn_user_id':'x'}"));
    testrun(out("/data/new"));
    testrun(!out("/data/auth"));

    data = ov_vocs_db_get_user_data(db, "user3");
    testrun(1 == ov_value_get_number(ov_value_pointer_get(data, "/auth/key")));
    testrun(0 == strcmp("id", ov_value_get_string(ov_value_object_get(
                                  data, "webauthn_user_id"))));
    testrun(ov_value_object_get(data, "new"));
    testrun(!ov_value_object_get(data, "old"));
    ov_value_free(data);

    // nor added
    testrun(0 == RUN("user2", "db_set_user_data", "{'auth':{'key':7}}"));

    // neither nested too deep, nor too large
    char deep[200] = "{'a':";
    for (int i = 0; i < 40; i++) strcat(deep, "[");
    for (int i = 0; i < 40; i++) strcat(deep, "]");
    strcat(deep, "}");
    testrun(PARAMETER == RUN("user2", "db_set_user_data", deep));

    char *large = calloc(1, USER_DATA_MAX_BYTES + 1);
    memset(large, 'x', USER_DATA_MAX_BYTES);
    ov_value *big = ov_value_object();
    testrun(ov_value_object_set(big, "a", ov_value_string(large)));
    free(large);
    testrun(!user_data_fits(big));
    ov_value_free(big);
    data = ov_vocs_db_get_user_data(db, "user2");
    testrun(!ov_value_object_get(data, "auth"));
    ov_value_free(data);

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The password a user has in the test DB is its id */
#define OWN(user, password)                                                    \
    "{'user':'" user "','password':'" password "','current_password':'" user   \
    "'}"

int test_ldap(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    const char *password = "{'user':'user3','password':'changed password'}";
    const ov_ldap_config ldap = {.host = "127.0.0.1:1", .domain = "other"};

    // user2 is admin of the project of user1, which is admin of the domain
    testrun(AUTH == RUN("user2", "db_update_password",
                        "{'user':'user1','password':'changed password'}"));
    testrun(OV_ERROR_CODE_AUTH_LDAP_USED ==
            run_with(db, &ldap, "user3", "db_update_password",
                     OWN("user3", "changed password")));
    testrun(ov_vocs_db_authenticate(db, "user3", "user3"));
    testrun(0 == RUN("user3", "db_update_password",
                     OWN("user3", "changed password")));
    testrun(ov_vocs_db_authenticate(db, "user3", "changed password"));
    testrun(0 == RUN("user1", "db_update_password", password));
    testrun(0 == RUN("user2", "db_update_password", password));
    testrun(AUTH == RUN("user3", "db_update_password",
                        "{'user':'user2','password':'changed password'}"));
    testrun(0 == RUN("user1", "db_update_password",
                     "{'user':'user2','password':'changed password'}"));

    // the admin of a project does not get the rights for another one
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "project9",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));
    testrun(0 == RUN("user2", "db_update_password", password));
    testrun(ov_vocs_db_add_project_admin(db, "project9", "user3"));
    testrun(AUTH == RUN("user2", "db_update_password", password));
    testrun(0 == RUN("user1", "db_update_password", password));
    testrun(0 == RUN("user3", "db_update_password",
                     "{'user':'user3','password':'another password',"
                     "'current_password':'changed password'}"));

    const char *domain = "{'domain':'localhost'}";
    testrun(AUTH == run_with(db, &ldap, "user3", "db_ldap_import", domain));
    testrun(OV_ERROR_CODE_NOT_ENABLED_ERROR ==
            RUN("user1", "db_ldap_import", domain));

    // the import would change some other domain
    testrun(AUTH == run_with(db, &ldap, "user1", "db_ldap_import", domain));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_update_password(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    // the own password: not without the one the user has
    testrun(PARAMETER == RUN("user3", "db_update_password",
                             "{'user':'user3','password':'a new password'}"));
    testrun(out("/errors/current_password"));
    testrun(PARAMETER == RUN("user3", "db_update_password",
                             "{'user':'user3','password':'a new password',"
                             "'current_password':5}"));
    testrun(AUTH == RUN("user3", "db_update_password",
                        "{'user':'user3','password':'a new password',"
                        "'current_password':'user2'}"));
    testrun(out_is("/errors/current_password", "wrong password"));
    testrun(AUTH == RUN("user3", "db_update_password",
                        "{'user':'user3','password':'a new password',"
                        "'current_password':''}"));
    testrun(ov_vocs_db_authenticate(db, "user3", "user3"));
    testrun(!ov_vocs_db_authenticate(db, "user3", "a new password"));

    testrun(0 == RUN("user3", "db_update_password",
                     OWN("user3", "a new password")));
    testrun(!out("/errors"));
    testrun(!ov_vocs_db_authenticate(db, "user3", "user3"));
    testrun(ov_vocs_db_authenticate(db, "user3", "a new password"));

    // the former one is not the current one any more
    testrun(AUTH == RUN("user3", "db_update_password",
                        OWN("user3", "one more password")));
    testrun(ov_vocs_db_authenticate(db, "user3", "a new password"));

    // an admin as well, for its own one
    testrun(PARAMETER == RUN("user1", "db_update_password",
                             "{'user':'user1','password':'a new password'}"));
    testrun(AUTH == RUN("user1", "db_update_password",
                        "{'user':'user1','password':'a new password',"
                        "'current_password':'a new password'}"));
    testrun(0 == RUN("user1", "db_update_password",
                     OWN("user1", "a new password")));
    testrun(ov_vocs_db_authenticate(db, "user1", "a new password"));

    /* the one of somebody else: without, and whatever is sent as the current
     * one is not used - neither the one of the user nor the one of the admin */
    testrun(0 == RUN("user1", "db_update_password",
                     "{'user':'user3','password':'set by the admin'}"));
    testrun(ov_vocs_db_authenticate(db, "user3", "set by the admin"));
    testrun(0 == RUN("user1", "db_update_password",
                     "{'user':'user3','password':'set by the admin 2',"
                     "'current_password':'wrong'}"));
    testrun(ov_vocs_db_authenticate(db, "user3", "set by the admin 2"));

    // nobody else
    testrun(AUTH == RUN("user3", "db_update_password",
                        "{'user':'user2','password':'a new password',"
                        "'current_password':'user2'}"));
    testrun(ov_vocs_db_authenticate(db, "user2", "user2"));

    // rules for the new one, the same for an admin
    testrun(PARAMETER ==
            RUN("user2", "db_update_password", OWN("user2", "11 chars.."
                                                            ".")));
    testrun(out_is("/errors/password", "too short"));
    testrun(PARAMETER ==
            RUN("user1", "db_update_password",
                "{'user':'user2','password':'short'}"));
    testrun(out_is("/errors/password", "too short"));
    testrun(OV_ERROR_CODE_PROCESSING_ERROR ==
            RUN("user1", "db_update_password",
                "{'user':'user2','password':''}"));
    testrun(ov_vocs_db_authenticate(db, "user2", "user2"));
    testrun(0 == RUN("user2", "db_update_password",
                     OWN("user2", "12 chars....")));
    testrun(ov_vocs_db_authenticate(db, "user2", "12 chars...."));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user@localhost",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));
    testrun(PARAMETER ==
            RUN("user1", "db_update_password",
                "{'user':'user@localhost','password':'User@Localhost'}"));
    testrun(out_is("/errors/password", "must not be the id of the user"));
    testrun(!ov_vocs_db_authenticate(db, "user@localhost", "User@Localhost"));
    testrun(0 == RUN("user1", "db_update_password",
                     "{'user':'user@localhost',"
                     "'password':'User@Localhost1'}"));
    testrun(ov_vocs_db_authenticate(db, "user@localhost", "User@Localhost1"));

    // a new password which is refused is no wrong current one
    for (size_t i = 0; i < 20; i++)
        testrun(PARAMETER ==
                RUN("user2", "db_update_password",
                    "{'user':'user2','password':'short',"
                    "'current_password':'wrong'}"));

    testrun(0 == RUN("user2", "db_update_password",
                     "{'user':'user2','password':'13 chars.....',"
                     "'current_password':'12 chars....'}"));

    /* Wrong current passwords are counted for the user: after the free ones
     * the right one is refused as well, for a while */
    const ov_auth_throttle_config throttle = ov_auth_throttle_config_default();

    for (uint32_t i = 0; i < throttle.free_failures; i++) {
        testrun(AUTH == RUN("user2", "db_update_password",
                            "{'user':'user2','password':'14 chars......',"
                            "'current_password':'wrong'}"));
        testrun(out_is("/errors/current_password", "wrong password"));
    }

    testrun(AUTH == RUN("user2", "db_update_password",
                        "{'user':'user2','password':'14 chars......',"
                        "'current_password':'13 chars.....'}"));
    testrun(!out_is("/errors/current_password", "wrong password"));
    testrun(out("/errors/current_password"));
    testrun(ov_vocs_db_authenticate(db, "user2", "13 chars....."));

    // others are not kept from it, nor is the admin
    testrun(0 == RUN("user3", "db_update_password",
                     "{'user':'user3','password':'14 chars......',"
                     "'current_password':'set by the admin 2'}"));
    testrun(0 == RUN("user1", "db_update_password",
                     "{'user':'user2','password':'set by the admin'}"));
    testrun(ov_vocs_db_authenticate(db, "user2", "set by the admin"));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A change the DB refuses is answered with the reason, not with an error of
 * the processing only */
static int check_refused_reason(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    const char *text = OV_VOCS_DB_REFUSED_CASE;

    testrun(PROCESSING ==
            RUN("user1", "db_create",
                "{'type':'project','id':'Project@localhost',"
                "'scope':{'type':'domain','id':'localhost'}}"));
    testrun(out_is("/errors/Project@localhost", text));

    testrun(PROCESSING ==
            RUN("user1", "db_create",
                "{'type':'domain','id':'LOCALHOST',"
                "'scope':{'type':'domain','id':'localhost'}}"));
    testrun(out_is("/errors/LOCALHOST", text));

    testrun(PROCESSING == RUN("user1", "db_create",
                              "{'type':'domain','id':'localhost',"
                              "'scope':{'type':'domain','id':'localhost'}}"));
    testrun(out_is("/errors/localhost", OV_VOCS_DB_REFUSED_EXISTS));

    testrun(PROCESSING == RUN("user1", "db_create",
                              "{'type':'user','id':'.a',"
                              "'scope':{'type':'domain','id':'localhost'}}"));
    testrun(out_is("/errors/.a", OV_VOCS_DB_REFUSED_ID));
    testrun(PROCESSING ==
            RUN("user1", "db_update",
                "{'type':'project','id':'project@localhost',"
                "'data':{'id':'project@localhost','users':{'a/b':{'id':'a/b'}}}}"));
    testrun(out_is("/errors/a~1b", OV_VOCS_DB_REFUSED_ID));

    // no reason known (in use elsewhere): none told, not the one before either
    testrun(PROCESSING ==
            RUN("user1", "db_create",
                "{'type':'user','id':'user1',"
                "'scope':{'type':'domain','id':'localhost'}}"));
    testrun(!out("/errors"));

    // it is told by the check before
    testrun(0 == RUN("user1", "db_check_id_exists",
                     "{'id':'LOCALHOST','scope':'domain'}"));
    testrun(ov_value_is_true(g_out));

    // the changes of a vocs
    testrun(PARAMETER == apply(db, "user1", "[{'path':['LOCALHOST'],"
                                            "'value':{'id':'LOCALHOST'}}]"));
    testrun(0 == strcmp(text, ov_vocs_db_refused(db)));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool drop_password(const char *key, ov_value *user, void *data) {

    UNUSED(key);
    UNUSED(data);

    ov_value_object_del(user, "password");
    return true;
}

/* The users of a project with one more, or one less, as "db_update_key" of
 * its users (item: as "db_update" of the project). Without their passwords,
 * which no update sets. */
static ov_value *users_with(ov_vocs_db *db, const char *add, const char *drop,
                            bool item) {

    ov_value *users = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_PROJECT,
                                                "project@localhost", "users");
    ov_value *input = ov_value_object();

    ov_value_object_for_each(users, NULL, drop_password);

    if (add) {
        ov_value *user = ov_value_object();
        ov_value_object_set(user, "id", ov_value_string(add));
        ov_value_object_set(users, add, user);
    }

    if (drop) ov_value_object_del(users, drop);

    ov_value_object_set(input, "type", ov_value_string("project"));
    ov_value_object_set(input, "id", ov_value_string("project@localhost"));
    if (item) {
        ov_value *data = ov_value_object();
        ov_value_object_set(data, "users", users);
        ov_value_object_set(input, "data", data);
    } else {
        ov_value_object_set(input, "key", ov_value_string("users"));
        ov_value_object_set(input, "data", users);
    }

    return input;
}

/* Whoever has the connections refuses the change of some users, whatever
 * rights the caller has within the DB: not even an admin of their scopes
 * changes, creates or deletes them. The own password stays the own one. */
/* The allowance of a first authenticator is set as a password: user2 is admin
 * of the project of user1, which is admin of the domain */
/* Whether an id is free: a few names, no list of all of them */
int test_id_exists_rate(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    const char *check = "{'id':'some_name'}";

    uint64_t code = 0;
    size_t ok = 0;
    for (size_t i = 0; (i < 2 * ID_EXISTS_BURST) && (0 == code); i++) {
        code = RUN("user2", "db_check_id_exists", check);
        if (0 == code) ok++;
    }

    testrun(OV_ERROR_CODE_AUTH_RATE == code);
    testrun(ok >= ID_EXISTS_BURST - 1);
    testrun(ok <= ID_EXISTS_BURST + 1);

    // of this user only
    testrun(0 == RUN("user1", "db_check_id_exists", check));

    // not of another one of the same slot of the hash either
    uint64_t hash = 0xcbf29ce484222325ULL;
    for (const char *c = "user2"; *c; c++) {
        hash ^= (unsigned char)*c;
        hash *= 0x100000001b3ULL;
    }
    char other[32] = {0};
    for (size_t i = 0; i < 100000; i++) {
        snprintf(other, sizeof(other), "admin%zu", i);
        uint64_t h = 0xcbf29ce484222325ULL;
        for (const char *c = other; *c; c++) {
            h ^= (unsigned char)*c;
            h *= 0x100000001b3ULL;
        }
        if ((h % ID_EXISTS_SLOTS == hash % ID_EXISTS_SLOTS) ||
            (h % ID_EXISTS_SLOTS == (hash >> 32) % ID_EXISTS_SLOTS))
            break;
        other[0] = 0;
    }
    testrun(other[0]);
    testrun(!id_exists_allowed("user2"));
    for (size_t i = 0; i < ID_EXISTS_BURST; i++) {
        testrun(id_exists_allowed(other));
    }
    testrun(!id_exists_allowed(other));

    // (the buckets are of the process, the next tests start with full ones)
    memset(g_id_exists.slot, 0, sizeof(g_id_exists.slot));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Verifications, creations and updates tell whether an id of another domain
 * is in use as db_check_id_exists does: they share its bucket. Ids of the own
 * scope and free ones cost nothing. */
int test_id_collisions_rate(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "other",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "spy",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "other"));
    testrun(ov_vocs_db_add_domain_admin(db, "other", "spy"));

    // own data and free ids, as often as wanted
    const char *own = "{'type':'domain','id':'other','data':{'users':"
                      "{'spy':{},'free_one':{}}}}";
    for (size_t i = 0; i < 3 * ID_EXISTS_BURST; i++) {
        testrun(0 == RUN("spy", "db_verify", own));
    }

    // an id of another domain costs a token
    const char *taken = "{'type':'domain','id':'other','data':{'users':"
                        "{'user1':{}}}}";
    uint64_t code = 0;
    size_t told = 0;
    for (size_t i = 0; (i < 2 * ID_EXISTS_BURST) && (0 == code ||
                       OV_ERROR_CODE_PROCESSING_ERROR == code); i++) {
        code = RUN("spy", "db_verify", taken);
        if (OV_ERROR_CODE_PROCESSING_ERROR == code) {
            testrun(out("/errors/user1"));
            told++;
        }
    }
    testrun(OV_ERROR_CODE_AUTH_RATE == code);
    testrun(told >= ID_EXISTS_BURST - 1);
    testrun(told <= ID_EXISTS_BURST + 1);

    // refused whatever it would find, the response tells nothing
    testrun(OV_ERROR_CODE_AUTH_RATE == RUN("spy", "db_verify", taken));
    testrun(!out("/errors"));
    testrun(OV_ERROR_CODE_AUTH_RATE == RUN("spy", "db_verify", own));
    testrun(OV_ERROR_CODE_AUTH_RATE == RUN("spy", "db_update", taken));
    testrun(OV_ERROR_CODE_AUTH_RATE ==
            RUN("spy", "db_update_key",
                "{'type':'domain','id':'other','key':'users','data':"
                "{'user1':{}}}"));
    testrun(OV_ERROR_CODE_AUTH_RATE ==
            RUN("spy", "db_create",
                "{'type':'user','id':'user1','scope':"
                "{'type':'domain','id':'other'}}"));
    testrun(OV_ERROR_CODE_AUTH_RATE == RUN("spy", "db_check_id_exists",
                                           "{'id':'user1'}"));
    testrun(!ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER,
                                               "free_one"));

    // another user is not affected
    testrun(0 == RUN("user1", "db_verify",
                     "{'type':'domain','id':'localhost','data':{}}"));

    // creations and updates which find an id in use cost a token as well
    memset(g_id_exists.slot, 0, sizeof(g_id_exists.slot));

    const char *create = "{'type':'user','id':'user1','scope':"
                         "{'type':'domain','id':'other'}}";
    const char *key = "{'type':'domain','id':'other','key':'users','data':"
                      "{'spy':{},'user2':{}}}";

    code = 0;
    told = 0;
    for (size_t i = 0; (i < 2 * ID_EXISTS_BURST) &&
                       (OV_ERROR_CODE_AUTH_RATE != code); i++) {
        code = RUN("spy", (i % 2) ? "db_create" : "db_update_key",
                   (i % 2) ? create : key);
        if (OV_ERROR_CODE_AUTH_RATE != code) {
            testrun(OV_ERROR_CODE_PROCESSING_ERROR == code);
            told++;
        }
    }
    testrun(OV_ERROR_CODE_AUTH_RATE == code);
    testrun(told >= ID_EXISTS_BURST - 1);
    testrun(told <= ID_EXISTS_BURST + 1);
    testrun(ov_vocs_db_check_entity_id_exists(db, OV_VOCS_DB_USER, "spy"));

    memset(g_id_exists.slot, 0, sizeof(g_id_exists.slot));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_mfa_enrol(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    const char *key = "{'type':'user','id':'user1','key':'mfa_enrol',"
                      "'data':true}";
    const char *item = "{'type':'user','id':'user1','data':{'id':'user1',"
                       "'mfa_enrol':true}}";

    testrun(AUTH == RUN("user2", "db_update_key", key));
    testrun(AUTH == RUN("user2", "db_update", item));
    ov_value *enrol = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "user1",
                                                OV_VOCS_DB_KEY_MFA_ENROL);
    testrun(!ov_value_is_true(enrol));
    enrol = ov_value_free(enrol);

    // other keys of the user as before
    testrun(0 == RUN("user2", "db_update_key",
                     "{'type':'user','id':'user1','key':'name',"
                     "'data':'one'}"));

    // the admin of the domain does
    testrun(0 == RUN("user1", "db_update_key", key));
    enrol = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "user1",
                                                OV_VOCS_DB_KEY_MFA_ENROL);
    testrun(ov_value_is_true(enrol));
    enrol = ov_value_free(enrol);

    // nor with the users of the project (their keys are copied onto them)
    testrun(0 == RUN("user1", "db_update_key",
                     "{'type':'user','id':'user1','key':'mfa_enrol',"
                     "'data':false}"));
    testrun(AUTH == RUN("user2", "db_update",
                        "{'type':'project','id':'project@localhost','data':{"
                        "'users':{'user1':{'mfa_enrol':true},'user2':{},"
                        "'user3':{}}}}"));
    testrun(AUTH == RUN("user2", "db_update_key",
                        "{'type':'project','id':'project@localhost',"
                        "'key':'users','data':{'user1':{'mfa_enrol':true},"
                        "'user2':{},'user3':{}}}"));
    enrol = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "user1",
                                      OV_VOCS_DB_KEY_MFA_ENROL);
    testrun(!ov_value_is_true(enrol));
    enrol = ov_value_free(enrol);

    // of a user of the project only: the admin of the project does
    testrun(0 == RUN("user2", "db_update_key",
                     "{'type':'user','id':'user3','key':'mfa_enrol',"
                     "'data':true}"));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The projects of a domain replace the ones stored, their users as well: a
 * user without mfa_enrol there loses it (not merged as the users of a
 * scope), which is up to whoever may set it at the user */
int test_mfa_enrol_with_projects_of_domain(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    // user3 is the admin of another domain: user1 is none of all its scopes
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "other",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_add_domain_admin(db, "other", "user3"));

    ov_value *yes = ov_value_true();
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "user3",
                                         OV_VOCS_DB_KEY_MFA_ENROL, yes));
    yes = ov_value_free(yes);

    ov_value *projects = ov_vocs_db_get_entity_key(
        db, OV_VOCS_DB_DOMAIN, "localhost", OV_KEY_PROJECTS);
    testrun(projects);

    ov_value *user3 =
        ov_value_pointer_get(projects, "/project@localhost/users/user3");
    testrun(ov_value_is_object(user3));
    testrun(
        ov_value_is_true(ov_value_object_get(user3, OV_VOCS_DB_KEY_MFA_ENROL)));

    // the same projects, user3 without mfa_enrol
    testrun(ov_value_object_del(user3, OV_VOCS_DB_KEY_MFA_ENROL));

    ov_value *input = ov_value_object();
    testrun(ov_value_object_set(input, OV_KEY_TYPE, ov_value_string("domain")));
    testrun(
        ov_value_object_set(input, OV_KEY_ID, ov_value_string("localhost")));
    testrun(ov_value_object_set(input, OV_KEY_KEY,
                                ov_value_string(OV_KEY_PROJECTS)));
    ov_value *copy = NULL;
    testrun(ov_value_copy((void **)&copy, projects));
    testrun(ov_value_object_set(input, OV_KEY_DATA, copy));

    // refused: user1 is no admin of all the scopes of user3
    testrun(AUTH == run_input(db, NULL, "user1", "db_update_key", input));

    ov_value *enrol = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "user3",
                                                OV_VOCS_DB_KEY_MFA_ENROL);
    testrun(ov_value_is_true(enrol));
    enrol = ov_value_free(enrol);

    // kept with mfa_enrol as it is: done
    testrun(
        ov_value_object_set(user3, OV_VOCS_DB_KEY_MFA_ENROL, ov_value_true()));
    input = ov_value_object();
    testrun(ov_value_object_set(input, OV_KEY_TYPE, ov_value_string("domain")));
    testrun(
        ov_value_object_set(input, OV_KEY_ID, ov_value_string("localhost")));
    testrun(ov_value_object_set(input, OV_KEY_KEY,
                                ov_value_string(OV_KEY_PROJECTS)));
    copy = NULL;
    testrun(ov_value_copy((void **)&copy, projects));
    testrun(ov_value_object_set(input, OV_KEY_DATA, copy));
    testrun(0 == run_input(db, NULL, "user1", "db_update_key", input));

    enrol = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "user3",
                                      OV_VOCS_DB_KEY_MFA_ENROL);
    testrun(ov_value_is_true(enrol));
    enrol = ov_value_free(enrol);

    // user1 the admin of the other domain as well: removed with the projects
    testrun(ov_vocs_db_add_domain_admin(db, "other", "user1"));
    testrun(ov_value_object_del(user3, OV_VOCS_DB_KEY_MFA_ENROL));
    input = ov_value_object();
    testrun(ov_value_object_set(input, OV_KEY_TYPE, ov_value_string("domain")));
    testrun(
        ov_value_object_set(input, OV_KEY_ID, ov_value_string("localhost")));
    testrun(ov_value_object_set(input, OV_KEY_KEY,
                                ov_value_string(OV_KEY_PROJECTS)));
    copy = NULL;
    testrun(ov_value_copy((void **)&copy, projects));
    testrun(ov_value_object_set(input, OV_KEY_DATA, copy));
    testrun(0 == run_input(db, NULL, "user1", "db_update_key", input));

    enrol = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "user3",
                                      OV_VOCS_DB_KEY_MFA_ENROL);
    testrun(!ov_value_is_true(enrol));
    enrol = ov_value_free(enrol);

    projects = ov_value_free(projects);
    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_may_create_domain(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    const char *create = "{'type':'domain','id':'tenant2','scope':"
                         "{'type':'domain','id':'localhost'}}";

    // the check of the caller refuses it: the admin of a domain creates none
    g_no_domains = true;
    testrun(AUTH == RUN("user1", "db_create", create));
    testrun(!ov_vocs_db_check_id_exists(db, "tenant2"));

    // without, any admin of a domain does
    g_no_domains = false;
    testrun(0 == RUN("user1", "db_create", create));
    testrun(ov_vocs_db_check_id_exists(db, "tenant2"));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_may_change_user(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    // seed a field on user3 so we can verify mutations/deletions are refused
    testrun(0 == RUN("user1", "db_update_key",
                     "{'type':'user','id':'user3','key':'name',"
                     "'data':'original'}"));

    g_kept = "user3";

    testrun(AUTH == RUN("user1", "db_update_password",
                        "{'user':'user3','password':'set by the admin'}"));
    testrun(ov_vocs_db_authenticate(db, "user3", "user3"));
    testrun(AUTH == RUN("user1", "db_delete", "{'type':'user','id':'user3'}"));
    testrun(ov_vocs_db_check_id_exists(db, "user3"));
    testrun(AUTH == run_input(db, NULL, "user1", "db_update_key",
                              users_with(db, NULL, "user3", false)));
    testrun(ov_vocs_db_check_id_exists(db, "user3"));
    testrun(AUTH == run_input(db, NULL, "user1", "db_update",
                              users_with(db, NULL, "user3", true)));
    testrun(ov_vocs_db_check_id_exists(db, "user3"));

    // direct mutations on the protected user are refused
    testrun(AUTH == RUN("user1", "db_update",
                        "{'type':'user','id':'user3',"
                        "'data':{'name':'mutated'}}"));
    testrun(AUTH == RUN("user1", "db_verify",
                        "{'type':'user','id':'user3',"
                        "'data':{'name':'mutated'}}"));
    testrun(AUTH == RUN("user1", "db_update_key",
                        "{'type':'user','id':'user3','key':'name',"
                        "'data':'mutated'}"));
    testrun(AUTH == RUN("user1", "db_delete_key",
                        "{'type':'user','id':'user3','key':'name'}"));

    // mutating the protected user inside project users is refused
    {
        ov_value *in = users_with(db, NULL, NULL, false);
        ov_value *u3 = ov_value_pointer_get(in, "/data/user3");
        testrun(u3);
        testrun(ov_value_object_set(u3, "name", ov_value_string("mutated")));
        testrun(AUTH == run_input(db, NULL, "user1", "db_update_key", in));
    }

    /* the users given are merged with the ones stored: a key left out is
     * kept, the id is the key, a user which is no object is ignored (by
     * db_update_key, db_update refuses it) */
    const char *kept_as_is[] = {"{}", "{'name':'original'}",
                                "{'id':'other id'}", "null"};

    for (size_t i = 0; i < 4; i++) {

        for (size_t item = 0; item < ((3 == i) ? 1 : 2); item++) {

            ov_value *in = users_with(db, NULL, NULL, item);
            ov_value *users = ov_value_pointer_get(
                in, item ? "/data/users" : "/data");
            char json[100] = {0};
            snprintf(json, sizeof(json), "%s", kept_as_is[i]);
            for (char *c = json; *c; c++)
                if ('\'' == *c) *c = '"';
            testrun(ov_value_object_set(users, "user3",
                                        ov_value_json_decode(json)));
            testrun(0 == run_input(db, NULL, "user1",
                                   item ? "db_update" : "db_update_key", in));
        }
    }

    testrun(0 == RUN("user1", "db_get_key",
                     "{'type':'user','id':'user3','key':'name'}"));
    testrun(out_is("/result", "original"));

    // mutating the protected user inside domain projects is refused
    {
        ov_value *projects =
            ov_vocs_db_get_entity_key(db, OV_VOCS_DB_DOMAIN, "localhost",
                                      "projects");
        ov_value *u3 =
            ov_value_pointer_get(projects, "/project@localhost/users/user3");
        testrun(u3);
        testrun(ov_value_object_set(u3, "name", ov_value_string("mutated")));

        ov_value *in = ov_value_object();
        ov_value_object_set(in, "type", ov_value_string("domain"));
        ov_value_object_set(in, "id", ov_value_string("localhost"));
        ov_value_object_set(in, "key", ov_value_string("projects"));
        ov_value_object_set(in, "data", projects);
        testrun(AUTH == run_input(db, NULL, "user1", "db_update_key", in));
    }
    {
        ov_value *projects =
            ov_vocs_db_get_entity_key(db, OV_VOCS_DB_DOMAIN, "localhost",
                                      "projects");
        ov_value *u3 =
            ov_value_pointer_get(projects, "/project@localhost/users/user3");
        testrun(u3);
        testrun(ov_value_object_set(u3, "extra", ov_value_string("forged")));

        ov_value *data = ov_value_object();
        ov_value_object_set(data, "projects", projects);
        ov_value *in = ov_value_object();
        ov_value_object_set(in, "type", ov_value_string("domain"));
        ov_value_object_set(in, "id", ov_value_string("localhost"));
        ov_value_object_set(in, "data", data);
        testrun(AUTH == run_input(db, NULL, "user1", "db_update", in));
    }
    {
        // the projects of a domain replace the stored ones, users included
        ov_value *projects =
            ov_vocs_db_get_entity_key(db, OV_VOCS_DB_DOMAIN, "localhost",
                                      "projects");
        ov_value *u3 =
            ov_value_pointer_get(projects, "/project@localhost/users/user3");
        testrun(u3);
        testrun(ov_value_object_del(u3, "name"));

        ov_value *data = ov_value_object();
        ov_value_object_set(data, "projects", projects);
        ov_value *in = ov_value_object();
        ov_value_object_set(in, "type", ov_value_string("domain"));
        ov_value_object_set(in, "id", ov_value_string("localhost"));
        ov_value_object_set(in, "data", data);
        testrun(AUTH == run_input(db, NULL, "user1", "db_update", in));
    }

    // user3 is untouched after all refused mutation attempts
    testrun(0 == RUN("user1", "db_get_key",
                     "{'type':'user','id':'user3','key':'name'}"));
    testrun(out_is("/result", "original"));

    // updating project users or domain projects while keeping user3 unchanged succeeds
    testrun(0 == run_input(db, NULL, "user1", "db_update",
                           users_with(db, "sibling", NULL, true)));
    testrun(ov_vocs_db_check_id_exists(db, "sibling"));
    {
        ov_value *projects =
            ov_vocs_db_get_entity_key(db, OV_VOCS_DB_DOMAIN, "localhost",
                                      "projects");
        ov_value *u2 =
            ov_value_pointer_get(projects, "/project@localhost/users/user2");
        testrun(u2);
        testrun(ov_value_object_set(u2, "name", ov_value_string("renamed")));
        // forging ldap on a local user via domain projects is stripped
        testrun(ov_value_object_set(u2, OV_KEY_LDAP, ov_value_true()));

        ov_value *data = ov_value_object();
        ov_value_object_set(data, "projects", projects);
        ov_value *in = ov_value_object();
        ov_value_object_set(in, "type", ov_value_string("domain"));
        ov_value_object_set(in, "id", ov_value_string("localhost"));
        ov_value_object_set(in, "data", data);
        testrun(0 == run_input(db, NULL, "user1", "db_update", in));

        ov_value *got = ov_vocs_db_get_entity(db, OV_VOCS_DB_USER, "user2");
        testrun(got);
        testrun(0 == strcmp("renamed", ov_value_get_string(
                                           ov_value_object_get(got, "name"))));
        testrun(!ov_value_object_get(got, OV_KEY_LDAP));
        ov_value_free(got);
    }

    // others as before
    testrun(0 == RUN("user1", "db_update_password",
                     "{'user':'user2','password':'set by the admin'}"));
    testrun(0 == RUN("user3", "db_update_password",
                     OWN("user3", "a new password")));
    testrun(ov_vocs_db_authenticate(db, "user3", "a new password"));

    // nor created, as a user or within the users of a project
    g_kept = "kept";
    const char *create = "{'type':'user','id':'kept','scope':"
                         "{'type':'project','id':'project@localhost'}}";
    testrun(AUTH == RUN("user1", "db_create", create));
    testrun(AUTH == run_input(db, NULL, "user1", "db_update_key",
                              users_with(db, "kept", NULL, false)));
    testrun(!ov_vocs_db_check_id_exists(db, "kept"));
    testrun(0 == RUN("user1", "db_create",
                     "{'type':'user','id':'other','scope':"
                     "{'type':'project','id':'project@localhost'}}"));

    // the same changes without the check
    g_kept = NULL;
    testrun(0 == RUN("user1", "db_update_key",
                     "{'type':'user','id':'user3','key':'name',"
                     "'data':'allowed'}"));
    testrun(0 == RUN("user1", "db_delete_key",
                     "{'type':'user','id':'user3','key':'name'}"));
    testrun(0 == RUN("user1", "db_update",
                     "{'type':'user','id':'user3',"
                     "'data':{'name':'updated'}}"));
    testrun(0 == run_input(db, NULL, "user1", "db_update_key",
                           users_with(db, "kept", NULL, false)));
    testrun(ov_vocs_db_check_id_exists(db, "kept"));
    testrun(0 == RUN("user1", "db_delete", "{'type':'user','id':'user3'}"));
    testrun(!ov_vocs_db_check_id_exists(db, "user3"));

    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_check_password(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    ov_vocs_db_api_call call = {.db = db, .user = "user3",
                                .out = ov_value_object()};

    testrun(AUTH == ov_vocs_db_api_check_password(NULL, "user3"));
    testrun(PARAMETER == ov_vocs_db_api_check_password(&call, NULL));
    testrun(ov_value_object_get(call.out, "errors"));
    testrun(AUTH == ov_vocs_db_api_check_password(&call, "user2"));
    testrun(0 == strcmp("wrong password",
                        ov_value_get_string(ov_value_pointer_get(
                            call.out, "/errors/current_password"))));
    testrun(0 == ov_vocs_db_api_check_password(&call, "user3"));

    // the one of LDAP is none of the DB
    ov_ldap_config ldap = {0};
    call.ldap = &ldap;
    testrun(OV_ERROR_CODE_AUTH_LDAP_USED ==
            ov_vocs_db_api_check_password(&call, "user3"));

    call.ldap = NULL;
    call.user = NULL;
    testrun(AUTH == ov_vocs_db_api_check_password(&call, "user3"));

    ov_value_free(call.out);
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool users_are(const char *expect) {

    char *json = ov_value_json_encode(g_users);
    bool same = json && (0 == strcmp(json, expect));
    free(json);
    return same;
}

/* The users to be logged out: a copy of the auth data is taken only by events
 * which may drop users, and only once the user is authorized */
int test_want_users(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    const char *update = "{'type':'project','id':'project@localhost','data':"
                         "{'users':{'user1':{},'user2':{}}}}";
    const char *layout = "{'role':'role1','layout':{'loop1':1}}";
    const char *loop = "{'type':'loop','id':'loop1','key':'name','data':'x'}";

    // not wanted: no copy
    g_kept = NULL;
    g_ejected = 0;
    testrun(0 == RUN("user1", "db_update_key",
                     "{'type':'user','id':'user3','key':'name','data':'a'}"));
    testrun(!g_users);
    testrun(0 == g_ejected);

    g_want_users = true;

    // refused: no copy
    testrun(AUTH == RUN("user3", "db_update", update));
    testrun(AUTH == RUN("user3", "db_delete",
                        "{'type':'project','id':'project@localhost'}"));
    testrun(AUTH == RUN("user3", "db_set_layout", layout));
    testrun(AUTH == RUN("user3", "db_update_key", loop));
    testrun(!g_users);
    testrun(0 == g_ejected);

    // nothing which may drop users: no copy
    testrun(0 == RUN("user1", "db_set_layout", layout));
    testrun(0 == RUN("user1", "db_update_key", loop));
    testrun(0 == RUN("user1", "db_create",
                     "{'type':'user','id':'user4','scope':"
                     "{'type':'project','id':'project@localhost'}}"));
    testrun(!g_users);
    testrun(0 == g_ejected);

    // the password: the user, without a copy
    testrun(0 == RUN("user1", "db_update_password",
                     "{'user':'user2','password':'set by the admin'}"));
    testrun(users_are("[\"user2\"]"));
    testrun(0 == g_ejected);

    // a change which drops nobody
    testrun(0 == RUN("user1", "db_update_key",
                     "{'type':'user','id':'user3','key':'name','data':'b'}"));
    testrun(!g_users);
    testrun(2 == g_ejected);

    // the users dropped: one copy before, one after the change
    g_ejected = 0;
    testrun(0 == RUN("user1", "db_update", update));
    testrun(users_are("[\"user3\",\"user4\"]") ||
            users_are("[\"user4\",\"user3\"]"));
    testrun(2 == g_ejected);

    testrun(0 == RUN("user1", "db_delete", "{'type':'user','id':'user2'}"));
    testrun(users_are("[\"user2\"]"));

    g_want_users = false;
    clear();
    testrun(!ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Each entity created is saved at once, as each other change */
int test_create_saved(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(loop && db);

    char root[PATH_MAX] = "/tmp/ov_vocs_db_api_test.XXXXXX";
    testrun(mkdtemp(root));

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/" IMPL_AUTH_DIR "/localhost", root);

    ov_vocs_db_persistance_config config = {.loop = loop, .db = db};
    strncpy(config.path, root, PATH_MAX - 1);

    ov_vocs_db_persistance *persistance = ov_vocs_db_persistance_create(config);
    testrun(persistance);
    testrun(ov_vocs_db_set_persistance(db, persistance));
    testrun(0 != access(path, F_OK));

    testrun(0 == RUN("user2", "db_create",
                     "{'type':'loop','id':'new','scope':"
                     "{'type':'project','id':'project@localhost'}}"));
    testrun(0 == access(path, F_OK));
    testrun(!out("/errors"));

    // it is told if it cannot be written, but it is done
    char aside[PATH_MAX] = {0};
    snprintf(aside, sizeof(aside), "%s.aside", root);
    testrun(0 == rename(root, aside));
    FILE *file = fopen(root, "w");
    testrun(file);
    testrun(0 == fclose(file));
    testrun(0 == RUN("user2", "db_create",
                     "{'type':'loop','id':'new2','scope':"
                     "{'type':'project','id':'project@localhost'}}"));
    testrun(out("/errors/db"));
    testrun(ov_vocs_db_check_id_exists(db, "new2"));
    testrun(0 == unlink(root));
    testrun(0 == rename(aside, root));

    // what was saved has it
    ov_vocs_db *copy = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(copy);
    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    config.db = copy;
    persistance = ov_vocs_db_persistance_create(config);
    testrun(persistance);
    testrun(OV_VOCS_DB_LOAD_OK == ov_vocs_db_persistance_load(persistance));
    testrun(ov_vocs_db_check_id_exists(copy, "new"));

    clear();
    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    testrun(NULL == ov_vocs_db_free(copy));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool admin_of_domain(ov_vocs_db *db, const char *user,
                            const char *domain) {

    ov_value *domains = ov_vocs_db_get_admin_domains(db, user);
    bool found = false;
    for (size_t i = 0; i < ov_value_array_count(domains); i++) {
        const char *id = ov_value_get_string(ov_value_array_get(domains, i));
        if (id && (0 == strcmp(id, domain))) found = true;
    }
    ov_value_free(domains);
    return found;
}

/* Admins of new scopes created with them in one batch of db_changes: the
 * users of the batch within the scope (for a domain: also of its projects),
 * no user which exists elsewhere already */
int test_batch_scope_admins(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    // a new domain with a new user as its admin
    testrun(0 == apply(db, "user1",
                       "[{'path':['third'],'value':{'id':'third',"
                       "'users':{'nu':{'id':'nu'}},"
                       "'roles':{'admin':{'id':'admin','users':{'nu':null}}}}}]"));
    testrun(admin_of_domain(db, "nu", "third"));

    // refused: a user of another domain, not of the batch
    testrun(AUTH == apply(db, "user1",
                          "[{'path':['fourth'],'value':{'id':'fourth',"
                          "'roles':{'admin':{'id':'admin',"
                          "'users':{'user3':null}}}}}]"));
    testrun(!ov_vocs_db_check_id_exists(db, "fourth"));

    // refused: an existing user of another domain listed again in the batch
    testrun(AUTH == apply(db, "user1",
                          "[{'path':['fifth'],'value':{'id':'fifth',"
                          "'users':{'user2':{'id':'user2'}},"
                          "'roles':{'admin':{'id':'admin',"
                          "'users':{'user2':null}}}}}]"));
    testrun(!ov_vocs_db_check_id_exists(db, "fifth"));
    testrun(!admin_of_domain(db, "user2", "fifth"));

    // a new user of the project, its admin, allowed to enrol, by the admin
    // of the project
    testrun(0 == apply(db, "user2",
                       "[{'path':[" PROJECT ",'users','np'],"
                       "'value':{'id':'np','mfa_enrol':true}},"
                       "{'path':[" PROJECT ",'roles','admin'],"
                       "'value':{'id':'admin','users':{'np':null}}}]"));
    ov_value *enrol = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "np",
                                                OV_VOCS_DB_KEY_MFA_ENROL);
    testrun(ov_value_is_true(enrol));
    enrol = ov_value_free(enrol);

    // a new user of a new domain as admin of a new project of it
    testrun(0 == apply(db, "user1",
                       "[{'path':['sixth'],'value':{'id':'sixth',"
                       "'users':{'n6':{'id':'n6','mfa_enrol':true}},"
                       "'projects':{'p6':{'id':'p6','roles':{'admin':{"
                       "'id':'admin','users':{'n6':null}}}}}}}]"));
    testrun(ov_vocs_db_authorize_project_admin(db, "n6", "p6"));

    // a new user of a new project of a new domain as admin of both
    testrun(0 == apply(db, "user1",
                       "[{'path':['seventh'],'value':{'id':'seventh',"
                       "'projects':{'p7':{'id':'p7',"
                       "'users':{'n7':{'id':'n7'}},"
                       "'roles':{'admin':{'id':'admin','users':{'n7':null}}}}},"
                       "'roles':{'admin':{'id':'admin','users':{'n7':null}}}}}]"));
    testrun(admin_of_domain(db, "n7", "seventh"));
    testrun(ov_vocs_db_authorize_project_admin(db, "n7", "p7"));

    // not as admin of the domain of a project of another domain
    testrun(AUTH == apply(db, "user1",
                          "[{'path':['eighth'],'value':{'id':'eighth',"
                          "'projects':{'p8':{'id':'p8',"
                          "'users':{'user3':{'id':'user3'}}}},"
                          "'roles':{'admin':{'id':'admin',"
                          "'users':{'user3':null}}}}}]"));
    testrun(!ov_vocs_db_check_id_exists(db, "eighth"));

    // a new user of an existing domain
    testrun(0 == apply(db, "user1",
                       "[{'path':['localhost','users','n8'],"
                       "'value':{'id':'n8'}},"
                       "{'path':['localhost','roles','admin','users','n8'],"
                       "'value':null}]"));
    testrun(admin_of_domain(db, "n8", "localhost"));

    clear();
    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* db_delete_key of mfa_enrol of a user is up to an admin of all the scopes
 * of the user, as db_update_key */
int test_delete_key_mfa_enrol(void) {

    ov_vocs_db *db = ov_vocs_test_db_create();
    testrun(db);

    // pu: a user of the project of user2, admin of another project
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "p2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "pu",
                                     OV_VOCS_DB_SCOPE_PROJECT,
                                     "project@localhost"));
    testrun(ov_vocs_db_add_project_admin(db, "p2", "pu"));

    testrun(0 == RUN("user1", "db_update_key",
                     "{'type':'user','id':'pu','key':'mfa_enrol',"
                     "'data':true}"));

    const char *del = "{'type':'user','id':'pu','key':'mfa_enrol'}";

    // the admin of the project of pu is not the one of p2
    testrun(AUTH == RUN("user2", "db_delete_key", del));
    testrun(AUTH == RUN("user3", "db_delete_key", del));
    ov_value *enrol = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "pu",
                                                OV_VOCS_DB_KEY_MFA_ENROL);
    testrun(ov_value_is_true(enrol));
    enrol = ov_value_free(enrol);

    // other keys of pu as before
    testrun(0 == RUN("user2", "db_update_key",
                     "{'type':'user','id':'pu','key':'name','data':'pu'}"));
    testrun(0 == RUN("user2", "db_delete_key",
                     "{'type':'user','id':'pu','key':'name'}"));

    // the admin of the domain does
    testrun(0 == RUN("user1", "db_delete_key", del));
    enrol = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_USER, "pu",
                                      OV_VOCS_DB_KEY_MFA_ENROL);
    testrun(!ov_value_is_true(enrol));
    enrol = ov_value_free(enrol);

    // of a user of the project only: the admin of the project does
    testrun(0 == RUN("user1", "db_update_key",
                     "{'type':'user','id':'user3','key':'mfa_enrol',"
                     "'data':true}"));
    testrun(0 == RUN("user2", "db_delete_key",
                     "{'type':'user','id':'user3','key':'mfa_enrol'}"));

    clear();
    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(check_refused_reason);
    testrun_test(test_parameter);
    testrun_test(test_kind);
    testrun_test(test_get);
    testrun_test(test_other_domain);
    testrun_test(test_change);
    testrun_test(test_apply_changes);
    testrun_test(test_user_data);
    testrun_test(test_ldap);
    testrun_test(test_update_password);
    testrun_test(test_id_exists_rate);
    testrun_test(test_id_collisions_rate);
    testrun_test(test_mfa_enrol);
    testrun_test(test_mfa_enrol_with_projects_of_domain);
    testrun_test(test_may_create_domain);
    testrun_test(test_may_change_user);
    testrun_test(test_check_password);
    testrun_test(test_want_users);
    testrun_test(test_create_saved);
    testrun_test(test_batch_scope_admins);
    testrun_test(test_delete_key_mfa_enrol);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
