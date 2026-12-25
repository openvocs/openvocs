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
        @file           ov_vocs_db_state_test.c
        @author         Markus Töpfer

        @ingroup        ov_vocs_db

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_state.c"
#include "ov_vocs_db_test_helper.h"
#include <ov_test/testrun.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <unistd.h>

int check_sip_permissions(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    ov_value *loop = ov_dict_get(db->index.loops, "loop11");
    testrun(loop);

    /* A whitelist as it is configured: dates as strings, and one entry
     * which is no permission (its date is none). */

    const char *string =
        "{\"whitelist\":["
        "{\"caller\":\"broken\",\"callee\":\"b\",\"loop\":\"loop11\","
        "\"valid_from\":true},"
        "{\"caller\":\"a\",\"callee\":\"b\",\"loop\":\"loop11\","
        "\"valid_from\":\"2017-11-20T14:57:01Z\","
        "\"valid_until\":\"2037-11-20T14:57:01Z\"}"
        "]}";

    ov_value *sip = ov_value_json_parse(string, strlen(string), ov_value_config_default(), NULL);
    testrun(sip);
    testrun(ov_value_object_set(loop, OV_KEY_SIP, sip));

    ov_value *whitelist = ov_value_object_get(sip, OV_KEY_WHITELIST);
    testrun(2 == ov_value_array_count(whitelist));

    // the permission which is there is not added again
    ov_sip_permission dated = {.caller = "a",
                               .callee = "b",
                               .loop = "loop11",
                               .from_epoch = 1511189821,
                               .until_epoch = 2142341821};

    testrun(ov_vocs_db_add_permission(db, dated));
    testrun(2 == ov_value_array_count(whitelist));

    // some other one is, the broken entry is none to compare with
    ov_sip_permission other = {
        .caller = "broken", .callee = "b", .loop = "loop11"};

    testrun(ov_vocs_db_add_permission(db, other));
    testrun(3 == ov_value_array_count(whitelist));

    // other dates: not the entry to remove
    ov_sip_permission wrong_dates = dated;
    wrong_dates.from_epoch = 5;

    ov_vocs_db_remove_permission(db, wrong_dates);
    testrun(3 == ov_value_array_count(whitelist));

    // a revoke without dates removes the entry, whatever its dates are
    ov_sip_permission undated = {
        .caller = "a", .callee = "b", .loop = "loop11"};

    testrun(ov_vocs_db_remove_permission(db, undated));
    testrun(2 == ov_value_array_count(whitelist));

    // gone
    ov_vocs_db_remove_permission(db, undated);
    testrun(2 == ov_value_array_count(whitelist));

    // the broken entry is still there, the added one is removed
    testrun(ov_vocs_db_remove_permission(db, other));
    testrun(1 == ov_value_array_count(whitelist));
    testrun(ov_value_is_true(ov_value_pointer_get(whitelist, "/0/valid_from")));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/* Permissions which ended are removed with the next one, some days later */
int check_ended_permissions(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    ov_value *loop = ov_dict_get(db->index.loops, "loop11");
    testrun(loop);

    const uint64_t now = (uint64_t)time(NULL);
    ov_sip_permission p = {.callee = "b", .loop = "loop11", .from_epoch = 1};

    // (one is added even if it ended: the next one removes it)
    p.caller = "old";
    p.until_epoch = now - PERMISSION_KEPT_SEC - 100;
    testrun(ov_vocs_db_add_permission(db, p));
    p.caller = "lately";
    p.until_epoch = now - 100;
    testrun(ov_vocs_db_add_permission(db, p));
    p.caller = "valid";
    p.until_epoch = now + 1000;
    testrun(ov_vocs_db_add_permission(db, p));
    p.caller = "always";
    p.until_epoch = 0;
    testrun(ov_vocs_db_add_permission(db, p));

    const ov_value *whitelist =
        ov_value_pointer_get(loop, "/" OV_KEY_SIP "/" OV_KEY_WHITELIST);
    testrun(3 == ov_value_array_count(whitelist));

    for (size_t i = 0; i < 3; i++)
        testrun(0 != ov_string_compare(
                         "old", ov_value_get_string(ov_value_object_get(
                                    ov_value_array_get(whitelist, i),
                                    OV_KEY_CALLER))));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_get_user_roles(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // ov_vocs_db_dump(stdout, db);

    ov_value *out = ov_vocs_db_get_user_roles(db, "user31");
    testrun(out);
    testrun(1 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/role31/project"));
    testrun(ov_value_pointer_get(out, "/role31/id"));
    // ov_value_dump(stdout, out);
    out = ov_value_free(out);

    out = ov_value_object();

    ov_value_object_set(out, "user31", ov_value_null());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_ROLE, "role11",
                                         OV_KEY_USERS, out));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_ROLE, "role21",
                                         OV_KEY_USERS, out));

    out = ov_value_free(out);

    uint64_t start = ov_time_get_current_time_usecs();
    out = ov_vocs_db_get_user_roles(db, "user31");
    uint64_t stop = ov_time_get_current_time_usecs();
    fprintf(stdout, "user roles in %" PRIu64 " usec\n", stop - start);
    testrun(out);
    testrun(3 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/role31/project"));
    testrun(ov_value_pointer_get(out, "/role31/id"));
    testrun(ov_value_pointer_get(out, "/role11/project"));
    testrun(ov_value_pointer_get(out, "/role11/id"));
    testrun(ov_value_pointer_get(out, "/role21/project"));
    testrun(ov_value_pointer_get(out, "/role21/id"));
    // ov_value_dump(stdout, out);
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_get_role_loops(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // ov_vocs_db_dump(stdout, db);

    ov_value *out = ov_vocs_db_get_role_loops(db, "role11");
    testrun(out);
    // ov_value_dump(stdout, out);
    testrun(1 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/loop11/permission"));
    testrun(ov_value_pointer_get(out, "/loop11/name"));
    testrun(ov_value_pointer_get(out, "/loop11/type"));
    testrun(ov_value_pointer_get(out, "/loop11/id"));
    out = ov_value_free(out);

    out = ov_value_object();
    ov_value_object_set(out, "role11", ov_value_true());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, "loop21",
                                         OV_KEY_ROLES, out));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, "loop31",
                                         OV_KEY_ROLES, out));

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, "loop33",
                                         OV_KEY_ROLES, out));

    out = ov_value_free(out);

    out = ov_vocs_db_get_role_loops(db, "role11");
    testrun(out);
    // ov_value_dump(stdout, out);
    testrun(4 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/loop11/permission"));
    testrun(ov_value_pointer_get(out, "/loop11/name"));
    testrun(ov_value_pointer_get(out, "/loop11/type"));
    testrun(ov_value_pointer_get(out, "/loop11/id"));
    testrun(ov_value_pointer_get(out, "/loop21/permission"));
    testrun(ov_value_pointer_get(out, "/loop21/name"));
    testrun(ov_value_pointer_get(out, "/loop21/type"));
    testrun(ov_value_pointer_get(out, "/loop21/id"));
    testrun(ov_value_pointer_get(out, "/loop31/permission"));
    testrun(ov_value_pointer_get(out, "/loop31/name"));
    testrun(ov_value_pointer_get(out, "/loop31/type"));
    testrun(ov_value_pointer_get(out, "/loop31/id"));
    testrun(ov_value_pointer_get(out, "/loop33/permission"));
    testrun(ov_value_pointer_get(out, "/loop33/name"));
    testrun(ov_value_pointer_get(out, "/loop33/type"));
    testrun(ov_value_pointer_get(out, "/loop33/id"));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_get_user_role_loops(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // ov_vocs_db_dump(stdout, db);

    ov_value *out = ov_vocs_db_get_user_role_loops(db, "user11", "role11");
    testrun(out);
    // ov_value_dump(stdout, out);
    testrun(1 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/loop11/permission"));
    testrun(ov_value_pointer_get(out, "/loop11/name"));
    testrun(ov_value_pointer_get(out, "/loop11/type"));
    testrun(ov_value_pointer_get(out, "/loop11/id"));
    testrun(ov_value_pointer_get(out, "/loop11/state"));
    testrun(ov_value_pointer_get(out, "/loop11/volume"));
    out = ov_value_free(out);

    out = ov_value_object();
    ov_value_object_set(out, "role11", ov_value_true());

    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, "loop21",
                                         OV_KEY_ROLES, out));

    out = ov_value_free(out);

    out = ov_vocs_db_get_user_role_loops(db, "user11", "role11");
    testrun(out);
    // ov_value_dump(stdout, out);
    testrun(2 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/loop11/permission"));
    testrun(ov_value_pointer_get(out, "/loop11/name"));
    testrun(ov_value_pointer_get(out, "/loop11/type"));
    testrun(ov_value_pointer_get(out, "/loop11/id"));
    testrun(ov_value_pointer_get(out, "/loop11/state"));
    testrun(ov_value_pointer_get(out, "/loop11/volume"));
    testrun(ov_value_pointer_get(out, "/loop21/permission"));
    testrun(ov_value_pointer_get(out, "/loop21/name"));
    testrun(ov_value_pointer_get(out, "/loop21/type"));
    testrun(ov_value_pointer_get(out, "/loop21/id"));
    testrun(ov_value_pointer_get(out, "/loop21/state"));
    testrun(ov_value_pointer_get(out, "/loop21/volume"));
    testrun(0 == strcmp(ov_vocs_permission_to_string(OV_VOCS_NONE),
                        ov_value_get_string(ov_value_pointer_get(out, "/loop21/state"))));
    testrun(50 == ov_value_get_number(ov_value_pointer_get(out, "/loop21/volume")));
    out = ov_value_free(out);

    testrun(
        ov_vocs_db_set_state(db, "user11", "role11", "loop11", OV_VOCS_SEND));
    testrun(
        ov_vocs_db_set_state(db, "user11", "role21", "loop11", OV_VOCS_RECV));
    testrun(ov_vocs_db_set_volume(db, "user11", "role11", "loop11", 60));
    testrun(ov_vocs_db_set_volume(db, "user11", "role21", "loop11", 70));

    out = ov_vocs_db_get_user_role_loops(db, "user11", "role11");
    testrun(out);
    // ov_value_dump(stdout, out);
    testrun(2 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/loop11/permission"));
    testrun(ov_value_pointer_get(out, "/loop11/name"));
    testrun(ov_value_pointer_get(out, "/loop11/type"));
    testrun(ov_value_pointer_get(out, "/loop11/id"));
    testrun(ov_value_pointer_get(out, "/loop11/state"));
    testrun(ov_value_pointer_get(out, "/loop11/volume"));
    testrun(ov_value_pointer_get(out, "/loop21/permission"));
    testrun(ov_value_pointer_get(out, "/loop21/name"));
    testrun(ov_value_pointer_get(out, "/loop21/type"));
    testrun(ov_value_pointer_get(out, "/loop21/id"));
    testrun(ov_value_pointer_get(out, "/loop21/state"));
    testrun(ov_value_pointer_get(out, "/loop21/volume"));
    testrun(0 == strcmp(ov_vocs_permission_to_string(OV_VOCS_NONE),
                        ov_value_get_string(ov_value_pointer_get(out, "/loop21/state"))));
    testrun(0 == strcmp(ov_vocs_permission_to_string(OV_VOCS_SEND),
                        ov_value_get_string(ov_value_pointer_get(out, "/loop11/state"))));
    testrun(60 == ov_value_get_number(ov_value_pointer_get(out, "/loop11/volume")));
    out = ov_value_free(out);

    out = ov_vocs_db_get_user_role_loops(db, "user11", "role21");
    testrun(out);
    // ov_value_dump(stdout, out);
    testrun(1 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/loop11/permission"));
    testrun(ov_value_pointer_get(out, "/loop11/name"));
    testrun(ov_value_pointer_get(out, "/loop11/type"));
    testrun(ov_value_pointer_get(out, "/loop11/id"));
    testrun(ov_value_pointer_get(out, "/loop11/state"));
    testrun(ov_value_pointer_get(out, "/loop11/volume"));
    testrun(0 == strcmp(ov_vocs_permission_to_string(OV_VOCS_RECV),
                        ov_value_get_string(ov_value_pointer_get(out, "/loop11/state"))));
    testrun(70 == ov_value_get_number(ov_value_pointer_get(out, "/loop11/volume")));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_set_state(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    testrun(!ov_vocs_db_set_state(NULL, "user11", "role11", "loop11",
                                  OV_VOCS_NONE));
    testrun(!ov_vocs_db_set_state(db, NULL, "role11", "loop11", OV_VOCS_NONE));
    testrun(!ov_vocs_db_set_state(db, "user11", NULL, "loop11", OV_VOCS_NONE));
    testrun(!ov_vocs_db_set_state(db, "user11", "role11", NULL, OV_VOCS_NONE));
    testrun(
        ov_vocs_db_set_state(db, "user11", "role11", "loop11", OV_VOCS_NONE));
    testrun(
        ov_vocs_db_set_state(db, "user11", "role12", "loop11", OV_VOCS_RECV));
    testrun(
        ov_vocs_db_set_state(db, "user11", "role13", "loop11", OV_VOCS_SEND));
    testrun(
        ov_vocs_db_set_state(db, "user11", "role11", "loop12", OV_VOCS_SEND));

    testrun(OV_VOCS_NONE ==
            ov_vocs_db_get_state(db, "user11", "role11", "loop11"));
    testrun(OV_VOCS_RECV ==
            ov_vocs_db_get_state(db, "user11", "role12", "loop11"));
    testrun(OV_VOCS_SEND ==
            ov_vocs_db_get_state(db, "user11", "role13", "loop11"));
    testrun(OV_VOCS_SEND ==
            ov_vocs_db_get_state(db, "user11", "role11", "loop12"));

    // ov_vocs_db_dump(stdout, db);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_get_state(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    testrun(OV_VOCS_NONE ==
            ov_vocs_db_get_state(NULL, "user11", "role11", "loop11"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_state(db, NULL, "role11", "loop11"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_state(db, "user11", NULL, "loop11"));
    testrun(OV_VOCS_NONE == ov_vocs_db_get_state(db, "user11", "role11", NULL));

    testrun(
        ov_vocs_db_set_state(db, "user11", "role11", "loop11", OV_VOCS_NONE));
    testrun(
        ov_vocs_db_set_state(db, "user11", "role12", "loop11", OV_VOCS_RECV));
    testrun(
        ov_vocs_db_set_state(db, "user11", "role13", "loop11", OV_VOCS_SEND));
    testrun(
        ov_vocs_db_set_state(db, "user11", "role11", "loop12", OV_VOCS_SEND));

    testrun(OV_VOCS_NONE ==
            ov_vocs_db_get_state(db, "user21", "role11", "loop11"));
    testrun(OV_VOCS_NONE ==
            ov_vocs_db_get_state(db, "user31", "role11", "loop11"));
    testrun(OV_VOCS_NONE ==
            ov_vocs_db_get_state(db, "user11", "role31", "loop11"));
    testrun(OV_VOCS_NONE ==
            ov_vocs_db_get_state(db, "user11", "role11", "loop31"));
    testrun(OV_VOCS_NONE ==
            ov_vocs_db_get_state(db, "user31", "role31", "loop31"));

    testrun(OV_VOCS_NONE ==
            ov_vocs_db_get_state(db, "user11", "role11", "loop11"));
    testrun(OV_VOCS_RECV ==
            ov_vocs_db_get_state(db, "user11", "role12", "loop11"));
    testrun(OV_VOCS_SEND ==
            ov_vocs_db_get_state(db, "user11", "role13", "loop11"));
    testrun(OV_VOCS_SEND ==
            ov_vocs_db_get_state(db, "user11", "role11", "loop12"));

    // ov_vocs_db_dump(stdout, db);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_set_volume(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    testrun(!ov_vocs_db_set_volume(NULL, "user11", "role11", "loop11", 100));
    testrun(!ov_vocs_db_set_volume(db, NULL, "role11", "loop11", 100));
    testrun(!ov_vocs_db_set_volume(db, "user11", NULL, "loop11", 100));
    testrun(!ov_vocs_db_set_volume(db, "user11", "role11", NULL, 100));
    testrun(!ov_vocs_db_set_volume(db, "user11", "role11", "loop11", 101));
    testrun(ov_vocs_db_set_volume(db, "user11", "role12", "loop11", 100));
    testrun(ov_vocs_db_set_volume(db, "user11", "role13", "loop11", 0));
    testrun(ov_vocs_db_set_volume(db, "user11", "role11", "loop12", 1));

    testrun(OV_VOCS_DB_DEFAULT_VOLUME ==
            ov_vocs_db_get_volume(db, "user11", "role11", "loop11"));
    testrun(100 == ov_vocs_db_get_volume(db, "user11", "role12", "loop11"));
    testrun(0 == ov_vocs_db_get_volume(db, "user11", "role13", "loop11"));
    testrun(1 == ov_vocs_db_get_volume(db, "user11", "role11", "loop12"));

    // ov_vocs_db_dump(stdout, db);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_get_volume(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    testrun(0 == ov_vocs_db_get_volume(NULL, "user11", "role11", "loop11"));
    testrun(0 == ov_vocs_db_get_volume(db, NULL, "role11", "loop11"));
    testrun(0 == ov_vocs_db_get_volume(db, "user11", NULL, "loop11"));
    testrun(0 == ov_vocs_db_get_volume(db, "user11", "role11", NULL));
    testrun(OV_VOCS_DB_DEFAULT_VOLUME ==
            ov_vocs_db_get_volume(db, "user11", "role11", "loop11"));

    testrun(ov_vocs_db_set_volume(db, "user11", "role12", "loop11", 100));
    testrun(ov_vocs_db_set_volume(db, "user11", "role13", "loop11", 0));
    testrun(ov_vocs_db_set_volume(db, "user11", "role11", "loop12", 1));

    testrun(OV_VOCS_DB_DEFAULT_VOLUME ==
            ov_vocs_db_get_volume(db, "user11", "role11", "loop11"));
    testrun(100 == ov_vocs_db_get_volume(db, "user11", "role12", "loop11"));
    testrun(0 == ov_vocs_db_get_volume(db, "user11", "role13", "loop11"));
    testrun(1 == ov_vocs_db_get_volume(db, "user11", "role11", "loop12"));

    // ov_vocs_db_dump(stdout, db);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

int test_ov_vocs_db_get_layout(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    // no layout set

    ov_value *layout = ov_vocs_db_get_layout(db, "role11");
    testrun(layout);
    testrun(ov_value_object_is_empty(layout));
    layout = ov_value_free(layout);

    // set some layout
    layout = ov_value_object();
    ov_value_object_set(layout, "loop11", ov_value_number(1));
    ov_value_object_set(layout, "loop21", ov_value_number(2));
    ov_value_object_set(layout, "loop31", ov_value_number(3));
    testrun(ov_vocs_db_set_layout(db, "role11", layout));
    layout = ov_value_free(layout);

    layout = ov_vocs_db_get_layout(db, "role11");
    testrun(layout);
    testrun(!ov_value_object_is_empty(layout));
    testrun(3 == ov_value_object_count(layout));
    testrun(1 == ov_value_get_number(ov_value_pointer_get(layout, "/loop11")));
    testrun(2 == ov_value_get_number(ov_value_pointer_get(layout, "/loop21")));
    testrun(3 == ov_value_get_number(ov_value_pointer_get(layout, "/loop31")));
    layout = ov_value_free(layout);

    // loop unknown

    testrun(!ov_vocs_db_get_layout(db, "unknown"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_set_layout(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(create_test_db(db));

    ov_value *layout = ov_value_object();
    ov_value_object_set(layout, "loop11", ov_value_number(1));
    ov_value_object_set(layout, "loop21", ov_value_number(2));
    ov_value_object_set(layout, "loop31", ov_value_number(3));
    testrun(!ov_vocs_db_set_layout(db, "unknown", layout));
    testrun(ov_vocs_db_set_layout(db, "role11", layout));

    layout = ov_value_free(layout);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

static int check_sip_and_ports(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    /* Allowed for any role, if the loop had no SIP roles */
    testrun(!ov_vocs_db_sip_allow_callout(db, "lA", "rB"));
    testrun(ov_vocs_db_sip_allow_callout(db, "lA", "rA"));
    testrun(!ov_vocs_db_sip_allow_callout(db, "lA", OV_KEY_ADMIN));

    // unknown loops were allowed to end calls
    testrun(!ov_vocs_db_sip_allow_callend(db, "unknown", "rA"));
    testrun(ov_vocs_db_sip_allow_callend(db, "lA", "rA"));

    /* Ports were converted unchecked: 70000, -5 as 4294967291 */
    testrun(12000 == ov_vocs_db_get_highest_port(db));

    /* A read created the layouts of the domain */
    ov_value *layout = ov_vocs_db_get_keyset_layout(db, "A", "x");
    testrun(layout);
    layout = ov_value_free(layout);
    testrun(!ov_value_pointer_get(db->data.domains, "/A/layout"));

    // state for unknown users, roles and loops
    testrun(
        !ov_vocs_db_set_state(db, "nouser", "norole", "noloop", OV_VOCS_SEND));
    testrun(!ov_vocs_db_set_volume(db, "bob", "rA", "noloop", 10));
    testrun(ov_vocs_db_set_volume(db, "bob", "rA", "lA", 10));
    testrun(10 == ov_vocs_db_get_volume(db, "bob", "rA", "lA"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *json(const char *str) {

    return ov_value_json_parse(str, strlen(str), ov_value_config_default(),
                               NULL);
}

/*----------------------------------------------------------------------------*/

static int check_user_data(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    testrun(!ov_vocs_db_get_user_data(NULL, "user11"));
    testrun(!ov_vocs_db_get_user_data(db, NULL));
    testrun(!ov_vocs_db_get_user_data(db, "nouser"));

    // no data yet: an empty object
    ov_value *out = ov_vocs_db_get_user_data(db, "user11");
    testrun(ov_value_is_object(out));
    testrun(0 == ov_value_object_count(out));
    out = ov_value_free(out);

    ov_value *data = json("{\"theme\":\"dark\",\"size\":3}");
    testrun(data);

    testrun(!ov_vocs_db_set_user_data(NULL, "user11", data));
    testrun(!ov_vocs_db_set_user_data(db, NULL, data));
    testrun(!ov_vocs_db_set_user_data(db, "user11", NULL));
    testrun(!ov_vocs_db_set_user_data(db, "nouser", data));
    testrun(!ov_value_object_get(db->data.state, "nouser"));

    testrun(ov_vocs_db_set_user_data(db, "user11", data));

    // a copy was stored
    testrun(ov_value_object_set(data, "theme", ov_value_string("light")));

    out = ov_vocs_db_get_user_data(db, "user11");
    testrun(out);
    testrun(2 == ov_value_object_count(out));
    testrun(0 == strcmp("dark", ov_value_get_string(
                                    ov_value_object_get(out, "theme"))));

    // a copy is returned
    testrun(ov_value_object_set(out, "theme", ov_value_string("x")));
    out = ov_value_free(out);

    out = ov_vocs_db_get_user_data(db, "user11");
    testrun(0 == strcmp("dark", ov_value_get_string(
                                    ov_value_object_get(out, "theme"))));
    out = ov_value_free(out);

    // other users have none
    out = ov_vocs_db_get_user_data(db, "user12");
    testrun(0 == ov_value_object_count(out));
    out = ov_value_free(out);

    // who has it
    testrun(!ov_vocs_db_find_user_data(NULL, "/theme"));
    testrun(!ov_vocs_db_find_user_data(db, NULL));
    testrun(!ov_vocs_db_find_user_data(db, "theme"));
    testrun(!ov_vocs_db_find_user_data(db, "/nothing"));
    char *who = ov_vocs_db_find_user_data(db, "/theme");
    testrun(who && (0 == strcmp("user11", who)));
    free(who);

    // replaced
    testrun(ov_vocs_db_set_user_data(db, "user11", data));
    out = ov_vocs_db_get_user_data(db, "user11");
    testrun(0 == strcmp("light", ov_value_get_string(
                                     ov_value_object_get(out, "theme"))));
    out = ov_value_free(out);

    data = ov_value_free(data);
    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_recorded_loops(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    testrun(!ov_vocs_db_get_recorded_loops(NULL));
    testrun(!ov_vocs_db_set_recorded(NULL, "lB", true));
    testrun(!ov_vocs_db_set_recorded(db, NULL, true));
    testrun(!ov_vocs_db_set_recorded(db, "noloop", true));

    ov_value *out = ov_vocs_db_get_recorded_loops(db);
    testrun(ov_value_is_array(out));
    testrun(0 == ov_value_array_count(out));
    out = ov_value_free(out);

    testrun(ov_vocs_db_set_recorded(db, "lB", true));
    testrun(ov_vocs_db_set_recorded(db, "lA", false));

    out = ov_vocs_db_get_recorded_loops(db);
    testrun(1 == ov_value_array_count(out));
    testrun(0 == strcmp("lB", ov_value_get_string(
                                  ov_value_pointer_get(out, "/0/loop"))));
    testrun(12000 == ov_value_get_number(
                         ov_value_pointer_get(out, "/0/multicast/port")));
    out = ov_value_free(out);

    testrun(ov_vocs_db_set_recorded(db, "lB", false));
    out = ov_vocs_db_get_recorded_loops(db);
    testrun(0 == ov_value_array_count(out));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));

    /* a loop without multicast group is not recorded */

    db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(create_test_db(db));
    testrun(ov_vocs_db_set_recorded(db, "loop11", true));
    testrun(ov_value_is_true(ov_value_pointer_get(
        ov_dict_get(db->index.loops, "loop11"), "/" OV_KEY_RECORDED)));
    out = ov_vocs_db_get_recorded_loops(db);
    testrun(0 == ov_value_array_count(out));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_multicast_group(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    ov_socket_configuration config = ov_vocs_db_get_multicast_group(NULL, "lB");
    testrun(0 == config.port);
    testrun(0 == config.host[0]);

    config = ov_vocs_db_get_multicast_group(db, NULL);
    testrun(0 == config.port);

    config = ov_vocs_db_get_multicast_group(db, "lB");
    testrun(12000 == config.port);
    testrun(UDP == config.type);

    // unknown loop: no group, but UDP
    config = ov_vocs_db_get_multicast_group(db, "noloop");
    testrun(0 == config.port);
    testrun(UDP == config.type);

    testrun(0 == ov_vocs_db_get_highest_port(NULL));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_get_sip(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    testrun(!ov_vocs_db_get_sip(NULL));

    ov_value *out = ov_vocs_db_get_sip(db);
    testrun(ov_value_is_array(out));
    testrun(0 == ov_value_array_count(out));
    out = ov_value_free(out);

    ov_value *lA = ov_dict_get(db->index.loops, "lA");
    ov_value *lB = ov_dict_get(db->index.loops, "lB");

    testrun(ov_value_object_set(
        lA, OV_KEY_SIP, json("{\"roles\":{\"rA\":true,\"admin\":false}}")));

    // no object: no SIP
    testrun(ov_value_object_set(lB, OV_KEY_SIP, ov_value_string("x")));

    out = ov_vocs_db_get_sip(db);
    testrun(1 == ov_value_array_count(out));
    testrun(0 == strcmp("lA", ov_value_get_string(
                                  ov_value_pointer_get(out, "/0/loop"))));
    testrun(ov_value_is_true(ov_value_pointer_get(out, "/0/roles/rA")));
    out = ov_value_free(out);

    /* listed with true: allowed, with false: not, without a permission
     * for the loop: never */
    testrun(ov_vocs_db_sip_allow_callout(db, "lA", "rA"));
    testrun(ov_vocs_db_sip_allow_callend(db, "lA", "rA"));
    testrun(!ov_vocs_db_sip_allow_callout(db, "lA", OV_KEY_ADMIN));
    testrun(!ov_vocs_db_sip_allow_callend(db, "lA", "rB"));
    testrun(!ov_vocs_db_sip_allow_callout(NULL, "lA", "rA"));
    testrun(!ov_vocs_db_sip_allow_callout(db, NULL, "rA"));
    testrun(!ov_vocs_db_sip_allow_callout(db, "lA", NULL));

    testrun(ov_value_object_set(lA, OV_KEY_SIP,
                                json("{\"roles\":{\"rA\":false}}")));
    testrun(!ov_vocs_db_sip_allow_callout(db, "lA", "rA"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_all_loops(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    testrun(!ov_vocs_db_get_all_loops(NULL));
    testrun(!ov_vocs_db_get_all_loops_incl_domain(NULL));
    testrun(!ov_vocs_db_get_loops(NULL));

    ov_value *loop11 = ov_dict_get(db->index.loops, "loop11");
    testrun(ov_value_object_set(loop11, OV_KEY_SIP,
                                json("{\"roles\":{\"role11\":true}}")));

    ov_value *out = ov_vocs_db_get_all_loops(db);
    testrun(9 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/loop11/id"));
    testrun(!ov_value_pointer_get(out, "/loop11/roles"));
    testrun(!ov_value_pointer_get(out, "/loop11/sip"));
    out = ov_value_free(out);

    // the loops have their roles still
    testrun(ov_value_pointer_get(loop11, "/roles/role11"));

    // without roles and users, but SIP
    out = ov_vocs_db_get_loops(db);
    testrun(9 == ov_value_object_count(out));
    testrun(!ov_value_pointer_get(out, "/loop11/roles"));
    testrun(ov_value_pointer_get(out, "/loop11/sip/roles/role11"));
    out = ov_value_free(out);

    out = ov_vocs_db_get_all_loops_incl_domain(db);
    testrun(9 == ov_value_object_count(out));
    testrun(!ov_value_pointer_get(out, "/loop11/roles"));
    testrun(!ov_value_pointer_get(out, "/loop11/sip"));
    testrun(0 == strcmp("project1",
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/loop11/project/id"))));
    testrun(0 == strcmp("domain1",
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/loop11/domain/id"))));
    testrun(!ov_value_pointer_get(out, "/loop11/project/loops"));
    testrun(!ov_value_pointer_get(out, "/loop11/project/roles"));
    testrun(!ov_value_pointer_get(out, "/loop11/domain/projects"));
    testrun(0 == strcmp("domain3",
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/loop33/domain/id"))));
    out = ov_value_free(out);
    testrun(NULL == ov_vocs_db_free(db));

    /* loops of a domain: the domain, no project */

    db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(two_domains(db));

    out = ov_vocs_db_get_all_loops_incl_domain(db);
    testrun(3 == ov_value_object_count(out));
    testrun(0 == strcmp("A", ov_value_get_string(ov_value_pointer_get(
                                 out, "/lA/domain/id"))));
    testrun(!ov_value_pointer_get(out, "/lA/domain/users"));
    testrun(!ov_value_pointer_get(out, "/lA/domain/loops"));
    testrun(!ov_value_pointer_get(out, "/lA/project"));
    testrun(0 == strcmp("B", ov_value_get_string(ov_value_pointer_get(
                                 out, "/lC/domain/id"))));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What ov_vocs_db_get_all_loops_incl_domain did up to 4.6.10: whole copies, the
 * members of which are deleted. The answer has to stay the same, byte by byte. */
struct former_loops {

    ov_value *out;
    ov_value *domains;
    const db_index *index;
};

static bool former_loop(const void *key, void *val,
                                          void *data) {

    if (!key)
        return true;

    ov_value *copy = NULL;
    const ov_value *project = NULL;
    const ov_value *domain = NULL;

    if (!ov_value_copy((void **)&copy, val))
        goto error;

    ov_value_object_del(copy, OV_KEY_ROLES);
    ov_value_object_del(copy, OV_KEY_USERS);
    ov_value_object_del(copy, OV_KEY_SIP);

    struct former_loops *c = data;

    if (!ov_value_object_set(c->out, key, copy)) {
        copy = ov_value_free(copy);
        goto error;
    }

    ov_value *loop = ov_value_cast(val);

    ov_value *loops = ov_vocs_db_index_get_parent(c->index, loop);
    if (!loops)
        goto done;

    ov_value *project_or_domain = ov_vocs_db_index_get_parent(c->index, loops);
    if (!project_or_domain)
        goto done;

    /* A domain has a parent too, the domains: every loop was taken for
     * one of a project, its domain for the project */

    if (ov_vocs_db_index_get_parent(c->index, project_or_domain) != c->domains) {

        project = project_or_domain;

        ov_value *domain_projects = ov_vocs_db_index_get_parent(c->index, project);
        if (!domain_projects)
            goto error;

        domain = ov_vocs_db_index_get_parent(c->index, domain_projects);

    } else {

        project = NULL;
        domain = project_or_domain;
    }

    if (domain) {

        ov_value *dom = NULL;
        if (!ov_value_copy((void **)&dom, domain) || !dom)
            goto error;

        ov_value_object_del(dom, OV_KEY_PROJECTS);
        ov_value_object_del(dom, OV_KEY_LOOPS);
        ov_value_object_del(dom, OV_KEY_ROLES);
        ov_value_object_del(dom, OV_KEY_USERS);

        if (!ov_value_object_set(copy, OV_KEY_DOMAIN, dom)) {
            ov_value_free(dom);
            goto error;
        }
    }

    if (project) {

        ov_value *pro = NULL;
        if (!ov_value_copy((void **)&pro, project) || !pro)
            goto error;

        ov_value_object_del(pro, OV_KEY_PROJECTS);
        ov_value_object_del(pro, OV_KEY_LOOPS);
        ov_value_object_del(pro, OV_KEY_ROLES);
        ov_value_object_del(pro, OV_KEY_USERS);

        if (!ov_value_object_set(copy, OV_KEY_PROJECT, pro)) {
            ov_value_free(pro);
            goto error;
        }
    }

done:
    return true;
error:
    return false;
}

static ov_value *former_all_loops(ov_vocs_db *db) {

    struct former_loops c = {.out = ov_value_object(),
                             .domains = db->data.domains,
                             .index = &db->index};
    ov_dict_for_each(db->index.loops, &c, former_loop);
    return c.out;
}

static bool same_bytes(ov_value *a, ov_value *b) {

    char *x = ov_value_json_encode(a);
    char *y = ov_value_json_encode(b);
    bool same = x && y && (0 == strcmp(x, y));
    free(x);
    free(y);
    ov_value_free(a);
    ov_value_free(b);
    return same;
}

struct wanted {

    const char *domain;
    size_t calls;
};

static bool want_domain(const char *domain, void *data) {

    struct wanted *wanted = data;
    wanted->calls++;
    return 0 == strcmp(domain, wanted->domain);
}

static int check_all_loops_as_before(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    testrun(same_bytes(former_all_loops(db),
                       ov_vocs_db_get_all_loops_incl_domain(db)));
    testrun(NULL == ov_vocs_db_free(db));

    db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(ov_vocs_db_inject(
        db, OV_VOCS_DB_TYPE_AUTH,
        json("{\"D\":{\"name\":\"D\",\"users\":{\"u\":{\"id\":\"u\"}},"
             "\"keyset_layout\":{\"b\":{\"x\":[1,2]},\"a\":null},"
             "\"roles\":{\"r\":{\"id\":\"r\",\"users\":{\"u\":null}}},"
             "\"loops\":{"
             "\"l1\":{\"name\":\"one\",\"roles\":{\"r\":true},\"zz\":1,"
             "\"domain\":\"own\",\"users\":{},\"sip\":{\"a\":1},\"aa\":2},"
             "\"l2\":{\"project\":7}},"
             "\"other\":true,"
             "\"projects\":{\"P\":{\"x\":1,\"projects\":2,\"loops\":{"
             "\"l3\":{\"name\":\"three\"},\"l4\":{}},\"y\":[]}}},"
             "\"E\":{\"id\":\"E\",\"loops\":{\"l5\":{},\"l6\":{}}}}")));

    testrun(same_bytes(former_all_loops(db),
                       ov_vocs_db_get_all_loops_incl_domain(db)));

    // the domains wanted only, each asked for once
    struct wanted wanted = {.domain = "D"};
    ov_value *out = ov_vocs_db_i_get_loops_of_domains(db, want_domain, &wanted);
    testrun(2 == wanted.calls);
    testrun(4 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/l3/project/x"));
    testrun(!ov_value_pointer_get(out, "/l5"));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_keyset_layout(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(two_domains(db));

    ov_value *layout = json("{\"layout\":\"grid\",\"loop_size\":\"10rem\"}");
    testrun(layout);

    testrun(!ov_vocs_db_set_keyset_layout(NULL, "A", "k", layout));
    testrun(!ov_vocs_db_set_keyset_layout(db, NULL, "k", layout));
    testrun(!ov_vocs_db_set_keyset_layout(db, "A", NULL, layout));
    testrun(!ov_vocs_db_set_keyset_layout(db, "A", "k", NULL));
    testrun(!ov_vocs_db_set_keyset_layout(db, "nodomain", "k", layout));

    testrun(!ov_vocs_db_get_keyset_layout(NULL, "A", "k"));
    testrun(!ov_vocs_db_get_keyset_layout(db, NULL, "k"));
    testrun(!ov_vocs_db_get_keyset_layout(db, "A", NULL));
    testrun(!ov_vocs_db_get_keyset_layout(db, "nodomain", "k"));

    // the default
    ov_value *out = ov_vocs_db_get_keyset_layout(db, "A", "k");
    testrun(out);
    testrun(0 == strcmp("auto_grid", ov_value_get_string(
                                         ov_value_object_get(out, "layout"))));
    testrun(1.5 == ov_value_get_number(ov_value_object_get(out, "name_scaling")));
    testrun(5 == ov_value_object_count(out));
    out = ov_value_free(out);

    testrun(ov_vocs_db_set_keyset_layout(db, "A", "k", layout));
    layout = ov_value_free(layout);

    out = ov_vocs_db_get_keyset_layout(db, "A", "k");
    testrun(2 == ov_value_object_count(out));
    testrun(0 == strcmp("grid", ov_value_get_string(
                                    ov_value_object_get(out, "layout"))));
    out = ov_value_free(out);

    // per domain and name
    out = ov_vocs_db_get_keyset_layout(db, "B", "k");
    testrun(0 == strcmp("auto_grid", ov_value_get_string(
                                         ov_value_object_get(out, "layout"))));
    out = ov_value_free(out);

    out = ov_vocs_db_get_keyset_layout(db, "A", "other");
    testrun(5 == ov_value_object_count(out));
    out = ov_value_free(out);

    // the layout of a role, invalid arguments
    testrun(!ov_vocs_db_get_layout(NULL, "rA"));
    testrun(!ov_vocs_db_get_layout(db, NULL));
    testrun(!ov_vocs_db_set_layout(NULL, "rA", db->data.domains));
    testrun(!ov_vocs_db_set_layout(db, NULL, db->data.domains));
    testrun(!ov_vocs_db_set_layout(db, "rA", NULL));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_user_role_loops_state(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    testrun(!ov_vocs_db_get_user_role_loops(NULL, "user11", "role11"));
    testrun(!ov_vocs_db_get_user_role_loops(db, NULL, "role11"));
    testrun(!ov_vocs_db_get_user_role_loops(db, "user11", NULL));
    testrun(!ov_vocs_db_get_role_loops(NULL, "role11"));
    testrun(!ov_vocs_db_get_role_loops(db, NULL));
    testrun(!ov_vocs_db_get_user_roles(NULL, "user11"));
    testrun(!ov_vocs_db_get_user_roles(db, NULL));

    ov_value *layout = json("{\"loop11\":7}");
    testrun(ov_vocs_db_set_layout(db, "role11", layout));
    layout = ov_value_free(layout);

    // defaults: no state, volume 50, the position of the layout
    ov_value *out = ov_vocs_db_get_user_role_loops(db, "user11", "role11");
    testrun(1 == ov_value_object_count(out));
    testrun(7 == ov_value_get_number(
                     ov_value_pointer_get(out, "/loop11/layout_position")));
    testrun(50 == ov_value_get_number(ov_value_pointer_get(out, "/loop11/volume")));
    testrun(OV_VOCS_NONE == ov_vocs_permission_from_value(
                                ov_value_pointer_get(out, "/loop11/state")));
    testrun(0 == strcmp(OV_KEY_AUDIO, ov_value_get_string(ov_value_pointer_get(
                                          out, "/loop11/type"))));
    testrun(0 == strcmp("loop11", ov_value_get_string(ov_value_pointer_get(
                                      out, "/loop11/name"))));
    testrun(!ov_value_pointer_get(out, "/loop11/roles"));
    out = ov_value_free(out);

    testrun(ov_vocs_db_set_state(db, "user11", "role11", "loop11",
                                 OV_VOCS_RECV));
    testrun(ov_vocs_db_set_volume(db, "user11", "role11", "loop11", 30));

    // name and type of the loop are kept
    ov_value *loop11 = ov_dict_get(db->index.loops, "loop11");
    testrun(ov_value_object_set(loop11, OV_KEY_NAME, ov_value_string("Ops")));
    testrun(ov_value_object_set(loop11, OV_KEY_TYPE, ov_value_string("radio")));

    out = ov_vocs_db_get_user_role_loops(db, "user11", "role11");
    testrun(30 == ov_value_get_number(ov_value_pointer_get(out, "/loop11/volume")));
    testrun(OV_VOCS_RECV == ov_vocs_permission_from_value(
                                ov_value_pointer_get(out, "/loop11/state")));
    testrun(0 == strcmp("Ops", ov_value_get_string(
                                   ov_value_pointer_get(out, "/loop11/name"))));
    testrun(0 == strcmp("radio", ov_value_get_string(ov_value_pointer_get(
                                     out, "/loop11/type"))));
    out = ov_value_free(out);

    // another user has the defaults still
    out = ov_vocs_db_get_user_role_loops(db, "user12", "role11");
    testrun(50 == ov_value_get_number(ov_value_pointer_get(out, "/loop11/volume")));
    out = ov_value_free(out);

    out = ov_vocs_db_get_role_loops(db, "role11");
    testrun(1 == ov_value_object_count(out));
    testrun(0 == strcmp("Ops", ov_value_get_string(
                                   ov_value_pointer_get(out, "/loop11/name"))));
    testrun(!ov_value_pointer_get(out, "/loop11/volume"));
    out = ov_value_free(out);

    // false is receive only
    out = ov_vocs_db_get_role_loops(db, "role21");
    testrun(1 == ov_value_object_count(out));
    testrun(OV_VOCS_RECV ==
            ov_vocs_permission_from_value(
                ov_value_pointer_get(out, "/loop11/" OV_KEY_PERMISSION)));
    out = ov_value_free(out);

    // no loops for a role without permission
    out = ov_vocs_db_get_role_loops(db, "role22");
    testrun(0 == ov_value_object_count(out));
    out = ov_value_free(out);

    /* volumes stored which are none */
    ov_value *settings = (ov_value *)ov_value_pointer_get(
        db->data.state, "/user11/role11/loop11");
    testrun(settings);

    testrun(ov_value_object_set(settings, OV_KEY_VOLUME, ov_value_number(200)));
    testrun(OV_VOCS_DB_DEFAULT_VOLUME ==
            ov_vocs_db_get_volume(db, "user11", "role11", "loop11"));

    testrun(ov_value_object_set(settings, OV_KEY_VOLUME, ov_value_number(-1)));
    testrun(OV_VOCS_DB_DEFAULT_VOLUME ==
            ov_vocs_db_get_volume(db, "user11", "role11", "loop11"));

    testrun(ov_value_object_set(settings, OV_KEY_VOLUME, ov_value_string("70")));
    testrun(OV_VOCS_DB_DEFAULT_VOLUME ==
            ov_vocs_db_get_volume(db, "user11", "role11", "loop11"));

    testrun(NULL == ov_vocs_db_free(db));

    /* the admin of a domain has the role "admin" */
    db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(two_domains(db));

    out = ov_vocs_db_get_user_roles(db, "alice");
    testrun(1 == ov_value_object_count(out));
    testrun(0 == strcmp(OV_KEY_ADMIN, ov_value_get_string(ov_value_pointer_get(
                                          out, "/admin/id"))));
    out = ov_value_free(out);

    out = ov_vocs_db_get_user_roles(db, "bob");
    testrun(1 == ov_value_object_count(out));
    testrun(0 == strcmp("A", ov_value_get_string(
                                 ov_value_pointer_get(out, "/rA/project"))));
    testrun(!ov_value_pointer_get(out, "/rA/users"));
    out = ov_value_free(out);

    out = ov_vocs_db_get_user_roles(db, "nouser");
    testrun(0 == ov_value_object_count(out));
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_permission_errors(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    ov_sip_permission perm = {.caller = "a", .callee = "b", .loop = "loop12"};
    ov_sip_permission noloop = {.caller = "a", .callee = "b"};
    ov_sip_permission unknown = {.caller = "a", .callee = "b", .loop = "x"};

    testrun(!ov_vocs_db_add_permission(NULL, perm));
    testrun(!ov_vocs_db_add_permission(db, noloop));
    testrun(!ov_vocs_db_add_permission(db, unknown));
    testrun(!ov_vocs_db_remove_permission(NULL, perm));
    testrun(!ov_vocs_db_remove_permission(db, noloop));
    testrun(!ov_vocs_db_remove_permission(db, unknown));

    // no SIP yet: nothing to remove, an add creates the whitelist
    testrun(!ov_vocs_db_remove_permission(db, perm));
    testrun(ov_vocs_db_add_permission(db, perm));

    ov_value *loop12 = ov_dict_get(db->index.loops, "loop12");
    ov_value *whitelist = (ov_value *)ov_value_pointer_get(
        loop12, "/" OV_KEY_SIP "/" OV_KEY_WHITELIST);
    testrun(1 == ov_value_array_count(whitelist));
    testrun(0 == strcmp("loop12", ov_value_get_string(ov_value_pointer_get(
                                      whitelist, "/0/" OV_KEY_LOOP))));

    // twice is once
    testrun(ov_vocs_db_add_permission(db, perm));
    testrun(1 == ov_value_array_count(whitelist));

    testrun(ov_vocs_db_remove_permission(db, perm));
    testrun(0 == ov_value_array_count(whitelist));

    /* entries without "loop", as they are configured, are the
     * permissions of their loop; entries which are no permissions are
     * skipped */
    testrun(ov_value_array_push(whitelist, json("{\"caller\":\"a\","
                                                "\"callee\":\"b\"}")));
    testrun(ov_value_array_push(whitelist, ov_value_number(1)));
    testrun(ov_value_array_push(whitelist, json("{\"caller\":\"a\","
                                                "\"callee\":\"b\","
                                                "\"valid_from\":true}")));

    testrun(ov_vocs_db_add_permission(db, perm));
    testrun(3 == ov_value_array_count(whitelist));

    ov_sip_permission other = {.caller = "c", .callee = "b", .loop = "loop12"};
    testrun(!ov_vocs_db_remove_permission(db, other));
    testrun(3 == ov_value_array_count(whitelist));

    testrun(ov_vocs_db_remove_permission(db, perm));
    testrun(2 == ov_value_array_count(whitelist));
    testrun(ov_value_is_number(ov_value_array_get(whitelist, 0)));

    // a whitelist which is no array
    testrun(ov_value_object_set(ov_value_object_get(loop12, OV_KEY_SIP),
                                OV_KEY_WHITELIST, ov_value_string("x")));
    testrun(!ov_vocs_db_add_permission(db, perm));
    testrun(!ov_vocs_db_remove_permission(db, perm));

    // SIP which is no object
    testrun(ov_value_object_set(loop12, OV_KEY_SIP, ov_value_number(1)));
    testrun(!ov_vocs_db_add_permission(db, perm));
    testrun(!ov_vocs_db_remove_permission(db, perm));
    testrun(1 == ov_value_get_number(ov_value_object_get(loop12, OV_KEY_SIP)));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct add_permission_thread {

    ov_vocs_db *db;
    ov_sip_permission permission;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool started;
    atomic_bool done;
    bool result;
};

static void *add_permission_run(void *arg) {

    struct add_permission_thread *t = arg;
    pthread_mutex_lock(&t->mu);
    t->started = true;
    pthread_cond_signal(&t->cv);
    pthread_mutex_unlock(&t->mu);

    t->result = ov_vocs_db_add_permission(t->db, t->permission);
    atomic_store(&t->done, true);
    return NULL;
}

/* ov_vocs_db_add_permission changed the whitelist without the lock of the
 * DB: it did not wait for a holder of ov_vocs_db_lock */
static int check_add_permission_locks(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    struct add_permission_thread t = {
        .db = db,
        .permission = {.caller = "a", .callee = "b", .loop = "loop11"},
        .mu = PTHREAD_MUTEX_INITIALIZER,
        .cv = PTHREAD_COND_INITIALIZER,
    };
    atomic_init(&t.done, false);

    testrun(ov_vocs_db_lock(db));

    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, add_permission_run, &t));

    /* Wait deterministically until the worker has entered and is about to
     * acquire DB_LOCK(db), then yield so it blocks on the lock. */
    pthread_mutex_lock(&t.mu);
    while (!t.started)
        pthread_cond_wait(&t.cv, &t.mu);
    pthread_mutex_unlock(&t.mu);

    for (int i = 0; i < 64; ++i)
        sched_yield();

    testrun(!atomic_load(&t.done));
    testrun(!ov_value_pointer_get(ov_dict_get(db->index.loops, "loop11"),
                                  "/" OV_KEY_SIP));

    testrun(ov_vocs_db_unlock(db));
    testrun(0 == pthread_join(thread, NULL));

    pthread_cond_destroy(&t.cv);
    pthread_mutex_destroy(&t.mu);

    testrun(atomic_load(&t.done));
    testrun(t.result);
    testrun(1 == ov_value_array_count(ov_value_pointer_get(
                     ov_dict_get(db->index.loops, "loop11"),
                     "/" OV_KEY_SIP "/" OV_KEY_WHITELIST)));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_state_callbacks_without_key(void) {

    /* The callbacks of the iterations do nothing without a key */

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    ov_value *loop = ov_dict_get(db->index.loops, "loop11");
    ov_value *role = ov_dict_get(db->index.roles, "role31");
    testrun(loop && role);

    ov_value *out = ov_value_object();
    ov_value *array = ov_value_array();

    struct container_id c = {
        .id = "role11", .db = db, .out = out, .user = "user11"};

    testrun(add_loop_for_export(NULL, loop, &c));
    testrun(add_user_loop_for_export(NULL, loop, &c));
    testrun(add_loop_for_loop_export(NULL, loop, out));
    testrun(add_loop_to_result(NULL, loop, out));

    c.id = "user31";
    testrun(add_role_for_export(NULL, role, &c));

    struct container_loops loops = {
        .out = out, .domains = db->data.domains, .index = &db->index};
    testrun(add_loop_and_domain_to_result(NULL, loop, &loops));
    testrun(0 == ov_value_object_count(out));

    testrun(ov_vocs_db_set_recorded(db, "loop11", true));
    testrun(ov_value_object_set(loop, OV_KEY_MULTICAST,
                                json("{\"host\":\"224.0.0.1\",\"port\":5}")));
    testrun(ov_value_object_set(loop, OV_KEY_SIP, json("{\"whitelist\":[]}")));

    testrun(add_recorded_loop(NULL, loop, array));
    testrun(get_sip_information(NULL, loop, array));
    testrun(0 == ov_value_array_count(array));

    uint32_t port = 0;
    testrun(get_highest_port(NULL, loop, &port));
    testrun(0 == port);

    /* ... and what they do with one */
    testrun(get_highest_port("loop11", loop, &port));
    testrun(5 == port);

    testrun(add_recorded_loop("loop11", loop, array));
    testrun(1 == ov_value_array_count(array));
    testrun(0 == strcmp("loop11", ov_value_get_string(ov_value_pointer_get(
                                      array, "/0/" OV_KEY_LOOP))));

    testrun(get_sip_information("loop11", loop, array));
    testrun(2 == ov_value_array_count(array));
    testrun(ov_value_pointer_get(array, "/1/" OV_KEY_WHITELIST));
    testrun(0 == strcmp("loop11", ov_value_get_string(ov_value_pointer_get(
                                      array, "/1/" OV_KEY_LOOP))));

    testrun(add_loop_to_result("loop11", loop, out));
    testrun(ov_value_pointer_get(out, "/loop11/" OV_KEY_MULTICAST));
    testrun(!ov_value_pointer_get(out, "/loop11/" OV_KEY_SIP));
    testrun(!ov_value_pointer_get(out, "/loop11/" OV_KEY_ROLES));

    array = ov_value_free(array);
    out = ov_value_free(out);

    /* the settings of a loop, of a user, the layouts of a domain */
    testrun(!get_loop_settings(NULL, "user11", "role11", "loop11"));
    testrun(!get_loop_settings(db, NULL, "role11", "loop11"));
    testrun(!get_loop_settings(db, "user11", NULL, "loop11"));
    testrun(!get_loop_settings(db, "user11", "role11", NULL));
    testrun(!get_loop_settings(db, "user11", "role11", "loop11"));

    testrun(!get_set_loop(NULL, "user11", "role11", "loop11"));
    testrun(!get_set_loop(db, NULL, "role11", "loop11"));
    testrun(!get_set_loop(db, "user11", NULL, "loop11"));
    testrun(!get_set_loop(db, "user11", "role11", NULL));
    testrun(!db->data.state);

    ov_value *settings = get_set_loop(db, "user11", "role11", "loop11");
    testrun(settings);
    testrun(db->data.state);
    testrun(settings == get_set_loop(db, "user11", "role11", "loop11"));
    testrun(settings == get_loop_settings(db, "user11", "role11", "loop11"));
    testrun(settings == ov_value_pointer_get(db->data.state,
                                             "/user11/role11/loop11"));
    testrun(!get_loop_settings(db, "user11", "role11", "loop12"));
    testrun(!get_loop_settings(db, "user11", "role12", "loop11"));
    testrun(!get_loop_settings(db, "user12", "role11", "loop11"));

    testrun(!get_set_user(NULL, "user12"));
    testrun(!get_set_user(db, NULL));
    testrun(!ov_value_object_get(db->data.state, "user12"));

    ov_value *user = get_set_user(db, "user12");
    testrun(user);
    testrun(user == ov_value_object_get(db->data.state, "user12"));
    testrun(user == get_set_user(db, "user12"));
    testrun(ov_value_object_get(db->data.state, "user11") ==
            get_set_user(db, "user11"));

    testrun(!get_set_layout(NULL));

    ov_value *domain = ov_dict_get(db->index.domains, "domain1");
    testrun(!ov_value_object_get(domain, OV_KEY_LAYOUT));
    ov_value *layout = get_set_layout(domain);
    testrun(layout);
    testrun(layout == ov_value_object_get(domain, OV_KEY_LAYOUT));
    testrun(layout == get_set_layout(domain));

    // without a state, a user has none
    ov_vocs_db *fresh = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(fresh);
    testrun(!get_set_user(NULL, "user"));
    user = get_set_user(fresh, "user");
    testrun(user);
    testrun(user == ov_value_object_get(fresh->data.state, "user"));
    testrun(NULL == ov_vocs_db_free(fresh));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_export_without_parents(void) {

    /* Roles and loops, whose scope is not known, are exported without it */

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    ov_value *project = ov_dict_get(db->index.projects, "project3");
    ov_value *roles = ov_value_object_get(project, OV_KEY_ROLES);
    ov_value *role = ov_value_object_get(roles, "role31");
    testrun(project && roles && role);

    ov_value *out = ov_vocs_db_get_user_roles(db, "user31");
    testrun(1 == ov_value_object_count(out));
    testrun(0 == strcmp("project3", ov_value_get_string(ov_value_pointer_get(
                                        out, "/role31/" OV_KEY_PROJECT))));
    testrun(!ov_value_pointer_get(out, "/role31/" OV_KEY_USERS));
    out = ov_value_free(out);

    testrun(ov_dict_del(db->index.parents, role));
    out = ov_vocs_db_get_user_roles(db, "user31");
    testrun(1 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/role31/" OV_KEY_ID));
    testrun(!ov_value_pointer_get(out, "/role31/" OV_KEY_PROJECT));
    out = ov_value_free(out);
    testrun(ov_dict_set(db->index.parents, role, roles, NULL));

    testrun(ov_dict_del(db->index.parents, roles));
    out = ov_vocs_db_get_user_roles(db, "user31");
    testrun(1 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/role31/" OV_KEY_ID));
    testrun(!ov_value_pointer_get(out, "/role31/" OV_KEY_PROJECT));
    out = ov_value_free(out);
    testrun(ov_dict_set(db->index.parents, roles, project, NULL));

    // a user which is in no role, and one which is not there
    out = ov_vocs_db_get_user_roles(db, "user11");
    testrun(out);
    testrun(0 == ov_value_object_count(out));
    out = ov_value_free(out);

    out = ov_vocs_db_get_user_roles(db, "nobody");
    testrun(out);
    testrun(0 == ov_value_object_count(out));
    out = ov_value_free(out);

    /* loops */
    project = ov_dict_get(db->index.projects, "project1");
    ov_value *domain = ov_dict_get(db->index.domains, "domain1");
    ov_value *projects = ov_value_object_get(domain, OV_KEY_PROJECTS);
    ov_value *loops = ov_value_object_get(project, OV_KEY_LOOPS);
    ov_value *loop = ov_value_object_get(loops, "loop11");
    testrun(project && domain && projects && loops && loop);

    out = ov_vocs_db_get_all_loops_incl_domain(db);
    testrun(9 == ov_value_object_count(out));
    testrun(0 == strcmp("domain1",
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/loop11/" OV_KEY_DOMAIN "/" OV_KEY_ID))));
    testrun(0 == strcmp("project1",
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/loop11/" OV_KEY_PROJECT "/" OV_KEY_ID))));
    testrun(!ov_value_pointer_get(out, "/loop11/" OV_KEY_ROLES));
    testrun(!ov_value_pointer_get(
        out, "/loop11/" OV_KEY_DOMAIN "/" OV_KEY_PROJECTS));
    testrun(!ov_value_pointer_get(out,
                                  "/loop11/" OV_KEY_PROJECT "/" OV_KEY_LOOPS));
    testrun(!ov_value_pointer_get(out,
                                  "/loop11/" OV_KEY_PROJECT "/" OV_KEY_USERS));
    testrun(!ov_value_pointer_get(out,
                                  "/loop11/" OV_KEY_PROJECT "/" OV_KEY_ROLES));
    out = ov_value_free(out);

    // the loop is of no loops
    testrun(ov_dict_del(db->index.parents, loop));
    out = ov_vocs_db_get_all_loops_incl_domain(db);
    testrun(9 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/loop11/" OV_KEY_ID));
    testrun(!ov_value_pointer_get(out, "/loop11/" OV_KEY_DOMAIN));
    testrun(!ov_value_pointer_get(out, "/loop11/" OV_KEY_PROJECT));
    testrun(ov_value_pointer_get(out, "/loop12/" OV_KEY_DOMAIN));
    testrun(ov_value_pointer_get(out, "/loop12/" OV_KEY_PROJECT));
    out = ov_value_free(out);
    testrun(ov_dict_set(db->index.parents, loop, loops, NULL));

    // the loops are of no project
    testrun(ov_dict_del(db->index.parents, loops));
    out = ov_vocs_db_get_all_loops_incl_domain(db);
    testrun(9 == ov_value_object_count(out));
    testrun(!ov_value_pointer_get(out, "/loop11/" OV_KEY_DOMAIN));
    testrun(!ov_value_pointer_get(out, "/loop12/" OV_KEY_PROJECT));
    testrun(ov_value_pointer_get(out, "/loop21/" OV_KEY_DOMAIN));
    out = ov_value_free(out);
    testrun(ov_dict_set(db->index.parents, loops, project, NULL));

    // the projects are of no domain
    testrun(ov_dict_del(db->index.parents, projects));
    out = ov_vocs_db_get_all_loops_incl_domain(db);
    testrun(9 == ov_value_object_count(out));
    testrun(!ov_value_pointer_get(out, "/loop11/" OV_KEY_DOMAIN));
    testrun(ov_value_pointer_get(out, "/loop11/" OV_KEY_PROJECT));
    testrun(ov_value_pointer_get(out, "/loop21/" OV_KEY_DOMAIN));
    out = ov_value_free(out);
    testrun(ov_dict_set(db->index.parents, projects, domain, NULL));

    // the project is of no projects: nothing is exported
    testrun(ov_dict_del(db->index.parents, project));
    testrun(!ov_vocs_db_get_all_loops_incl_domain(db));
    testrun(ov_dict_set(db->index.parents, project, projects, NULL));

    out = ov_vocs_db_get_all_loops_incl_domain(db);
    testrun(9 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/loop11/" OV_KEY_DOMAIN));
    out = ov_value_free(out);

    testrun(!ov_vocs_db_get_all_loops_incl_domain(NULL));
    testrun(!ov_vocs_db_get_all_loops(NULL));
    testrun(!ov_vocs_db_get_loops(NULL));

    /* the position of a loop within the layout of a role */
    ov_value *layout = json("{\"loop12\":7}");
    testrun(ov_vocs_db_set_layout(db, "role11", layout));
    layout = ov_value_free(layout);

    out = ov_vocs_db_get_user_role_loops(db, "user11", "role11");
    testrun(1 == ov_value_object_count(out));
    testrun(ov_value_pointer_get(out, "/loop11/" OV_KEY_PERMISSION));
    testrun(!ov_value_pointer_get(out, "/loop11/" OV_KEY_LAYOUT_POSITION));
    out = ov_value_free(out);

    layout = json("{\"loop12\":7,\"loop11\":3}");
    testrun(ov_vocs_db_set_layout(db, "role11", layout));
    layout = ov_value_free(layout);

    out = ov_vocs_db_get_user_role_loops(db, "user11", "role11");
    testrun(3 == ov_value_get_number(ov_value_pointer_get(
                     out, "/loop11/" OV_KEY_LAYOUT_POSITION)));
    out = ov_value_free(out);

    testrun(!ov_vocs_db_set_layout(db, "norole", db->data.domains));
    testrun(!ov_vocs_db_get_layout(db, "norole"));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_parse_whitelist_entry(void) {

    bool ok = false;

    /* an entry with a loop is a permission */
    ov_value *entry = json("{\"caller\":\"a\",\"callee\":\"b\","
                           "\"loop\":\"l1\",\"valid_from\":10,"
                           "\"valid_until\":20}");
    testrun(entry);

    ov_sip_permission perm = parse_whitelist_entry(entry, "l2", &ok);
    testrun(ok);
    testrun(0 == strcmp("a", perm.caller));
    testrun(0 == strcmp("b", perm.callee));
    testrun(0 == strcmp("l1", perm.loop));
    testrun(10 == perm.from_epoch);
    testrun(20 == perm.until_epoch);

    perm = parse_whitelist_entry(entry, NULL, NULL);
    testrun(0 == strcmp("l1", perm.loop));
    entry = ov_value_free(entry);

    /* the entries of a whitelist of a loop have none: it is the loop */
    entry = json("{\"caller\":\"a\",\"valid_until\":20}");
    testrun(entry);

    ok = false;
    perm = parse_whitelist_entry(entry, "l2", &ok);
    testrun(ok);
    testrun(0 == strcmp("a", perm.caller));
    testrun(perm.caller ==
            ov_value_get_string(ov_value_object_get(entry, OV_KEY_CALLER)));
    testrun(!perm.callee);
    testrun(0 == strcmp("l2", perm.loop));
    testrun(0 == perm.from_epoch);
    testrun(20 == perm.until_epoch);

    // the entry is left as it is
    testrun(!ov_value_object_get(entry, OV_KEY_LOOP));

    perm = parse_whitelist_entry(entry, "l2", NULL);
    testrun(0 == strcmp("l2", perm.loop));
    testrun(0 == strcmp("a", perm.caller));

    // without a loop to take
    ok = true;
    perm = parse_whitelist_entry(entry, NULL, &ok);
    testrun(!ok);
    testrun(!perm.caller && !perm.loop);
    perm = parse_whitelist_entry(entry, NULL, NULL);
    testrun(!perm.caller && !perm.loop);
    entry = ov_value_free(entry);

    /* what is no permission, with the loop either */
    entry = json("{\"valid_until\":20}");
    ok = true;
    perm = parse_whitelist_entry(entry, "l2", &ok);
    testrun(!ok);
    testrun(!perm.caller && !perm.callee);
    perm = parse_whitelist_entry(entry, "l2", NULL);
    testrun(!perm.caller && !perm.callee);
    entry = ov_value_free(entry);

    entry = json("{\"caller\":\"a\",\"valid_from\":30,\"valid_until\":20}");
    ok = true;
    perm = parse_whitelist_entry(entry, "l2", &ok);
    testrun(!ok);
    entry = ov_value_free(entry);

    // a loop which is none is not replaced
    entry = json("{\"caller\":\"a\",\"loop\":5}");
    ok = true;
    perm = parse_whitelist_entry(entry, "l2", &ok);
    testrun(!ok);
    testrun(!perm.loop);
    perm = parse_whitelist_entry(entry, "l2", NULL);
    testrun(!perm.loop);
    entry = ov_value_free(entry);

    // no object
    entry = json("[\"a\"]");
    ok = true;
    perm = parse_whitelist_entry(entry, "l2", &ok);
    testrun(!ok);
    testrun(!perm.loop);
    entry = ov_value_free(entry);

    ok = true;
    perm = parse_whitelist_entry(NULL, "l2", &ok);
    testrun(!ok);
    perm = parse_whitelist_entry(NULL, "l2", NULL);
    testrun(!perm.loop);

    /* entries of a whitelist, which are no permissions, are neither removed
     * nor taken for the one to add */
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db(db));

    ov_value *loop = ov_dict_get(db->index.loops, "loop11");
    testrun(ov_value_object_set(
        loop, OV_KEY_SIP,
        json("{\"whitelist\":[7,{\"caller\":\"a\"},{\"callee\":\"b\"},"
             "{\"caller\":\"a\",\"loop\":\"loop12\"},"
             "{\"caller\":\"a\",\"valid_until\":4102444800}]}")));

    ov_value *whitelist = (ov_value *)ov_value_pointer_get(
        loop, "/" OV_KEY_SIP "/" OV_KEY_WHITELIST);
    testrun(5 == ov_value_array_count(whitelist));

    // there already
    testrun(ov_vocs_db_add_permission(
        db, (ov_sip_permission){.caller = "a", .loop = "loop11"}));
    testrun(5 == ov_value_array_count(whitelist));

    testrun(ov_vocs_db_add_permission(
        db, (ov_sip_permission){.caller = "c", .loop = "loop11"}));
    testrun(6 == ov_value_array_count(whitelist));

    // removes both entries of caller a of this loop, whatever their dates
    testrun(ov_vocs_db_remove_permission(
        db, (ov_sip_permission){.caller = "a", .loop = "loop11"}));
    testrun(4 == ov_value_array_count(whitelist));
    testrun(ov_value_is_number(ov_value_array_get(whitelist, 0)));
    testrun(0 == strcmp("b", ov_value_get_string(ov_value_pointer_get(
                                 whitelist, "/1/" OV_KEY_CALLEE))));
    testrun(0 == strcmp("loop12", ov_value_get_string(ov_value_pointer_get(
                                      whitelist, "/2/" OV_KEY_LOOP))));
    testrun(0 == strcmp("c", ov_value_get_string(ov_value_pointer_get(
                                 whitelist, "/3/" OV_KEY_CALLER))));

    testrun(!ov_vocs_db_remove_permission(
        db, (ov_sip_permission){.caller = "a", .loop = "loop11"}));
    testrun(4 == ov_value_array_count(whitelist));

    /* a SIP or a whitelist which is none */
    loop = ov_dict_get(db->index.loops, "loop12");
    testrun(ov_value_object_set(loop, OV_KEY_SIP, json("[]")));

    ov_sip_permission p12 = {.caller = "a", .loop = "loop12"};
    testrun(!ov_vocs_db_add_permission(db, p12));
    testrun(!ov_vocs_db_remove_permission(db, p12));
    testrun(ov_value_is_array(ov_value_object_get(loop, OV_KEY_SIP)));

    testrun(ov_value_object_set(loop, OV_KEY_SIP, json("{\"whitelist\":{}}")));
    testrun(!ov_vocs_db_add_permission(db, p12));
    testrun(!ov_vocs_db_remove_permission(db, p12));
    testrun(ov_value_is_object(ov_value_pointer_get(
        loop, "/" OV_KEY_SIP "/" OV_KEY_WHITELIST)));

    // a SIP without a whitelist gets one
    testrun(ov_value_object_set(loop, OV_KEY_SIP, json("{\"roles\":{}}")));
    testrun(!ov_vocs_db_remove_permission(db, p12));
    testrun(ov_vocs_db_add_permission(db, p12));
    testrun(1 == ov_value_array_count(ov_value_pointer_get(
                     loop, "/" OV_KEY_SIP "/" OV_KEY_WHITELIST)));
    testrun(ov_value_pointer_get(loop, "/" OV_KEY_SIP "/" OV_KEY_ROLES));

    testrun(NULL == ov_vocs_db_free(db));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(check_sip_permissions);
    testrun_test(check_ended_permissions);
    testrun_test(test_ov_vocs_db_get_user_roles);
    testrun_test(test_ov_vocs_db_get_role_loops);
    testrun_test(test_ov_vocs_db_get_user_role_loops);
    testrun_test(test_ov_vocs_db_set_state);
    testrun_test(test_ov_vocs_db_get_state);
    testrun_test(test_ov_vocs_db_set_volume);
    testrun_test(test_ov_vocs_db_get_volume);
    testrun_test(test_ov_vocs_db_get_layout);
    testrun_test(test_ov_vocs_db_set_layout);
    testrun_test(check_sip_and_ports);
    testrun_test(check_user_data);
    testrun_test(check_recorded_loops);
    testrun_test(check_multicast_group);
    testrun_test(check_get_sip);
    testrun_test(check_all_loops);
    testrun_test(check_all_loops_as_before);
    testrun_test(check_keyset_layout);
    testrun_test(check_user_role_loops_state);
    testrun_test(check_permission_errors);
    testrun_test(check_add_permission_locks);
    testrun_test(check_state_callbacks_without_key);
    testrun_test(check_export_without_parents);
    testrun_test(check_parse_whitelist_entry);

    return testrun_counter;
}

testrun_run(all_tests);
